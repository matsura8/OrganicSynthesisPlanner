// SPDX-License-Identifier: Apache-2.0
#include "engines/osp/slurm.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <sstream>
#include <system_error>
#include <utility>

#include "core/osp/external_compute.hpp"
#include "engines/osp/xtb_runner.hpp"

namespace osp {
namespace {
namespace fs = std::filesystem;

bool alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool token(std::string_view value, std::string_view extra) {
    return !value.empty() && std::ranges::all_of(value, [&](char c) {
        return alnum(c) || extra.find(c) != std::string_view::npos;
    });
}

bool valid_host(std::string_view host) {
    return !host.empty() && alnum(host.front()) && token(host, "_.-@")
        && std::ranges::count(host, '@') <= 1 && host.back() != '@';
}

bool file_name(std::string_view name) {
    return !name.empty() && alnum(name.front()) && token(name, "_.-");
}

bool absolute_remote_path(std::string_view path) {
    if (!path.starts_with('/') || !token(path, "/_.-")) return false;
    std::istringstream parts{std::string(path)};
    std::string part;
    while (std::getline(parts, part, '/')) {
        if (part == "." || part == "..") return false;
    }
    return true;
}

std::string shell_quote(std::string_view value) {
    std::string result{"'"};
    for (const char c : value) {
        if (c == '\'') result += "'\\''";
        else result += c;
    }
    return result + "'";
}

bool job_number(std::string_view value) {
    return !value.empty() && value.size() <= 20 && value.front() != '0' && std::ranges::all_of(value, [](char c) {
        return c >= '0' && c <= '9';
    });
}

std::string trim(std::string value) {
    const auto start = value.find_first_not_of(" \r\n\t");
    if (start == std::string::npos) return {};
    const auto end = value.find_last_not_of(" \r\n\t");
    return value.substr(start, end - start + 1);
}

SlurmResult fail(std::string message) {
    SlurmResult r;
    r.detail = std::move(message);
    return r;
}

SlurmResult accepted(std::string job = {}, std::string state = {}) {
    SlurmResult r;
    r.ok = true;
    r.job_id = std::move(job);
    r.state = std::move(state);
    return r;
}

SlurmResult fail_command(std::string message, const SlurmCommandResult& command) {
    if (const std::string detail = trim(command.error); !detail.empty())
        message += " (" + detail + ")";
    return fail(std::move(message));
}

struct Scratch {
    fs::path path;
    Scratch() {
        std::error_code ec;
        const auto root = fs::temp_directory_path(ec);
        if (ec) return;
        std::random_device nonce;
        for (int attempt = 0; attempt < 8; ++attempt) {
            auto dir = root / ("osp-slurm-" + std::to_string(nonce()) + "-" +
                               std::to_string(nonce()));
            if (!fs::create_directory(dir, ec)) {
                if (ec) return;
                continue;
            }
            path = std::move(dir);
#ifndef _WIN32
            fs::permissions(path, fs::perms::owner_all, fs::perm_options::replace, ec);
            if (ec) {
                fs::remove(path, ec);
                path.clear();
            }
#endif
            return;
        }
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);
    }
};

std::optional<std::string> openssh_program(std::string_view name) {
    const char* env = std::getenv("PATH");
    if (!env) return std::nullopt;
#ifdef _WIN32
    constexpr char separator = ';';
    const std::string filename = std::string(name) + ".exe";
#else
    constexpr char separator = ':';
    const std::string filename(name);
#endif
    std::istringstream dirs(env);
    std::string directory;
    while (std::getline(dirs, directory, separator)) {
        if (directory.empty()) continue;
        std::error_code ec;
        const auto candidate = fs::absolute(fs::path(directory) / filename, ec);
        if (!ec && fs::is_regular_file(candidate, ec)) return candidate.string();
    }
    return std::nullopt;
}

std::string command_output(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    std::string value(65536, '\0');
    input.read(value.data(), static_cast<std::streamsize>(value.size()));
    value.resize(static_cast<std::size_t>(input.gcount()));
    return value;
}

SlurmCommandResult run_ssh_process(std::string_view program, const std::vector<std::string>& args,
                                   const fs::path& work) {
    const auto executable = openssh_program(program);
    if (!executable) return {-1, {}, "OpenSSH " + std::string(program) + " was not found on PATH"};
    ProcessSpec spec;
    spec.executable = *executable;
    spec.argv = {*executable};
    spec.argv.insert(spec.argv.end(), args.begin(), args.end());
    spec.working_dir = work.string();
    spec.stdout_path = (work / ".stdout").string();
    spec.stderr_path = (work / ".stderr").string();
    const auto process = run_process(spec);
    if (process.timed_out) return {-1, {}, "OpenSSH command timed out"};
    if (!process.started) return {-1, {}, process.error};
    return {process.exit_code, command_output(spec.stdout_path), command_output(spec.stderr_path)};
}

std::vector<std::string> ssh_options() {
    return {"-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes", "-o", "ConnectTimeout=10"};
}

bool regular_file(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(file, ec));
}

bool stage_script(const fs::path& source, const fs::path& target) {
    if (!regular_file(source)) return false;
    std::ifstream input(source, std::ios::binary);
    std::ofstream output(target, std::ios::binary);
    std::string line;
    if (!std::getline(input, line) || !line.starts_with("#!")) return false;
    do {
        if (line.ends_with('\r')) line.pop_back();
        if (line.find('\0') != std::string::npos) return false;
        output << line << '\n';
    } while (std::getline(input, line));
    output.close();
    return input.eof() && !input.bad() && output.good();
}

std::vector<std::string> matching_record(std::string_view output, const std::string& job_id) {
    std::istringstream lines{std::string(output)};
    std::string line;
    while (std::getline(lines, line)) {
        std::vector<std::string> fields;
        std::istringstream columns(line);
        std::string field;
        while (std::getline(columns, field, '|')) fields.push_back(trim(std::move(field)));
        if (fields.size() >= 2 && fields[0] == job_id) return fields;
    }
    return {};
}
}  // namespace

SlurmConnector::SlurmConnector(SlurmTarget target, SlurmTransport transport)
    : target_(std::move(target)), transport_(transport ? std::move(transport) : run_ssh_process) {}

std::string SlurmConnector::job_dir(std::string_view key) const {
    if (!valid_host(target_.ssh_host) || !absolute_remote_path(target_.remote_root) ||
        !is_safe_job_key(key)) return {};
    const auto end = target_.remote_root.find_last_not_of('/');
    return (end == std::string::npos ? std::string() : target_.remote_root.substr(0, end + 1)) +
           "/osp-" + std::string(key);
}

SlurmCommandResult SlurmConnector::ssh(std::string command, const fs::path& work) const {
    auto args = ssh_options();
    args.insert(args.end(), {"-T", "--", target_.ssh_host, "sh -c " + shell_quote(command)});
    return transport_("ssh", args, work);
}

SlurmCommandResult SlurmConnector::scp(std::vector<std::string> files, const fs::path& work) const {
    auto args = ssh_options();
    args.push_back("--");
    args.insert(args.end(), files.begin(), files.end());
    return transport_("scp", args, work);
}

SlurmResult SlurmConnector::probe() const {
    if (!valid_host(target_.ssh_host)) return fail("Invalid SSH host or alias");
    const Scratch scratch;
    if (scratch.path.empty()) return fail("Could not create local SSH scratch");
    const auto response = ssh("command -v sbatch >/dev/null && command -v squeue >/dev/null && command -v sacct >/dev/null && command -v scancel >/dev/null && printf 'OSP_SLURM_READY\\n'",
                              scratch.path);
    if (response.exit_code != 0 || trim(response.output) != "OSP_SLURM_READY")
        return fail_command("SSH or Slurm probe failed", response);
    return accepted({}, "READY");
}

SlurmResult SlurmConnector::submit(const SlurmSubmission& request) const {
    const auto directory = job_dir(request.key);
    if (directory.empty()) return fail("Invalid SSH host, remote root, or job key");
    if (!token(request.account, "_-.") || request.wall_minutes <= 0 ||
        request.cpus_per_task < 0 || (!request.partition.empty() && !token(request.partition, "_-.")))
        return fail("An account and positive wall time are required. Check partition and CPU count.");

    const Scratch scratch;
    if (scratch.path.empty()) return fail("Could not create local SSH scratch");
    if (!stage_script(request.script, scratch.path / "job.sh"))
        return fail("Batch script must be a readable regular file with a shebang");
    std::vector<std::string> transfers{"./job.sh"};
    for (const auto& input : request.inputs) {
        const auto name = input.filename().string();
        if (!file_name(name) || name == "job.sh" || name.starts_with("job.id") ||
            name.starts_with("slurm-") || !regular_file(input))
            return fail("Invalid batch input filename or file type");
        std::error_code ec;
        if (!fs::copy_file(input, scratch.path / name, ec))
            return fail("Could not stage input. Check the file and duplicate filenames.");
        transfers.push_back("./" + name);
    }
    transfers.push_back(target_.ssh_host + ":" + directory + "/");

    const std::string workdir = shell_quote(directory);
    const auto reserved = ssh("umask 077; mkdir -p -- " + shell_quote(target_.remote_root) +
                              " && mkdir -m 700 -- " + workdir, scratch.path);
    if (reserved.exit_code != 0)
        return fail_command("Remote directory reservation failed. Check status before retrying this key.",
                            reserved);
    const auto staged = scp(std::move(transfers), scratch.path);
    if (staged.exit_code != 0)
        return fail_command("Input transfer failed before Slurm submission. The remote directory is reserved.",
                            staged);

    std::string submit = "set -eu; umask 077; cd " + workdir +
                         "; result=$(sbatch --parsable --account=" + request.account +
                         " --time=" + std::to_string(request.wall_minutes) +
                         " --chdir=" + workdir + " --job-name=osp-" + request.key +
                         " --output=slurm-%j.out --error=slurm-%j.err";
    if (!request.partition.empty()) submit += " --partition=" + request.partition;
    if (request.cpus_per_task > 0) submit += " --cpus-per-task=" + std::to_string(request.cpus_per_task);
    submit += " ./job.sh); id=$(printf '%s\\n' \"$result\" | cut -d ';' -f 1); "
              "case \"$id\" in ''|0*|*[!0-9]*) exit 3;; esac; "
              "printf '%s\\n' \"$id\" > job.id.tmp; mv -- job.id.tmp job.id; printf '%s\\n' \"$id\"";
    const auto submitted = ssh(std::move(submit), scratch.path);
    const auto id = trim(submitted.output);
    if (submitted.exit_code != 0 || !job_number(id))
        return fail_command("Submission was not confirmed. Check status and the scheduler for this job name before resubmitting.",
                            submitted);
    return accepted(id, "SUBMITTED");
}

SlurmResult SlurmConnector::receipt(const std::string& directory, const fs::path& work) const {
    const auto read = ssh("cat -- " + shell_quote(directory + "/job.id"), work);
    const auto id = trim(read.output);
    if (read.exit_code != 0 || !job_number(id))
        return fail_command("No readable Slurm job receipt. Check the workspace and scheduler.", read);
    return accepted(id);
}

SlurmResult SlurmConnector::status(std::string_view key) const {
    const auto directory = job_dir(key);
    if (directory.empty()) return fail("Invalid SSH host, remote root, or job key");
    const Scratch scratch;
    if (scratch.path.empty()) return fail("Could not create local SSH scratch");
    auto result = receipt(directory, scratch.path);
    if (!result.ok) return result;

    const auto queue = ssh("squeue --noheader --jobs=" + result.job_id + " --format='%i|%T'",
                           scratch.path);
    if (queue.exit_code < 0 || queue.exit_code == 255) return fail_command("Slurm queue lookup failed", queue);
    if (queue.exit_code == 0) {
        const auto row = matching_record(queue.output, result.job_id);
        if (!row.empty() && !row[1].empty()) {
            result.state = row[1];
            return result;
        }
    }

    const auto history = ssh("sacct -n -X -P --jobs=" + result.job_id +
                             " --format=JobIDRaw,State%48,ExitCode,ElapsedRaw,AllocCPUS", scratch.path);
    if (history.exit_code != 0) return fail_command("Slurm accounting lookup failed", history);
    const auto row = matching_record(history.output, result.job_id);
    if (row.size() < 5 || row[1].empty()) {
        result.state = "UNKNOWN";
        result.detail = "The job is not visible in the queue or accounting yet.";
        return result;
    }
    result.state = row[1];
    result.exit_code = row[2];
    result.elapsed_seconds = row[3];
    result.allocated_cpus = row[4];
    return result;
}

SlurmResult SlurmConnector::cancel(std::string_view key) const {
    const auto directory = job_dir(key);
    if (directory.empty()) return fail("Invalid SSH host, remote root, or job key");
    const Scratch scratch;
    if (scratch.path.empty()) return fail("Could not create local SSH scratch");
    const auto result = receipt(directory, scratch.path);
    if (!result.ok) return result;
    const auto response = ssh("scancel " + result.job_id, scratch.path);
    if (response.exit_code != 0) return fail_command("Slurm cancellation failed", response);
    return accepted(result.job_id, "CANCEL_REQUESTED");
}

SlurmResult SlurmConnector::fetch(std::string_view key, std::string_view file,
                                  const fs::path& destination_dir) const {
    const auto directory = job_dir(key);
    if (directory.empty() || !file_name(file)) return fail("Invalid target, job key, or result filename");
    std::error_code ec;
    if (!fs::is_directory(destination_dir, ec)) return fail("Local destination must be an existing directory");
    const auto destination = destination_dir / std::string(file);
    if (fs::exists(destination, ec) || ec) return fail("Local result destination is unavailable or already exists");

    const Scratch scratch;
    if (scratch.path.empty()) return fail("Could not create local SSH scratch");
    const auto remote_file = directory + "/" + std::string(file);
    const auto quoted_file = shell_quote(remote_file);
    const auto check = ssh("test -f " + quoted_file + " && test ! -L " + quoted_file, scratch.path);
    if (check.exit_code != 0) return fail_command("Remote result is not a readable regular file", check);
    const auto transfer = scp({target_.ssh_host + ":" + remote_file, "./result"}, scratch.path);
    if (transfer.exit_code != 0) return fail_command("Result transfer failed", transfer);
    if (!fs::copy_file(scratch.path / "result", destination, ec))
        return fail("Could not store result in local destination");
    return accepted({}, "FETCHED");
}

}  // namespace osp
