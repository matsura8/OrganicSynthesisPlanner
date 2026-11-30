// Organic Synthesis Planner - real xtb engine runner (OSP-ENGINE-01).
// SPDX-License-Identifier: Apache-2.0
//
// See osp/xtb_runner.hpp. Reference geometries are standard experimental /
// literature equilibrium structures (bond lengths and angles from the NIST
// CCCBDB experimental geometry tables), written out with explicit hydrogens.
#include "engines/osp/xtb_runner.hpp"

#include "core/osp/structure_check.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iomanip>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#endif

namespace osp {

namespace fs = std::filesystem;

namespace {

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream os;
    os << in.rdbuf();
    return os.str();
}

std::string env_value(const char* name) {
#ifdef _MSC_VER
#pragma warning(suppress : 4996)  // read-only lookup
#endif
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

#ifdef _WIN32
std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                      nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// MSVCRT argv quoting: wrap in quotes when needed, double backslashes that
// precede a quote, escape embedded quotes.
std::wstring quote_arg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    for (std::size_t i = 0;; ++i) {
        std::size_t backslashes = 0;
        while (i < a.size() && a[i] == L'\\') {
            ++i;
            ++backslashes;
        }
        if (i == a.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (a[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(a[i]);
        }
    }
    out.push_back(L'"');
    return out;
}

HANDLE open_inheritable(const std::string& path, bool write) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    return CreateFileW(widen(path).c_str(), write ? GENERIC_WRITE : GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                       write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                       nullptr);
}

// Current environment plus overrides, as a sorted Unicode block.
std::wstring build_env_block(const std::vector<std::pair<std::string, std::string>>& extra) {
    std::map<std::wstring, std::wstring, std::less<>> vars;
    LPWCH env = GetEnvironmentStringsW();
    for (LPWCH p = env; p && *p; p += wcslen(p) + 1) {
        std::wstring kv(p);
        const auto eq = kv.find(L'=', 1);  // keys like "=C:" start with '='
        if (eq == std::wstring::npos) continue;
        vars[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
    if (env) FreeEnvironmentStringsW(env);
    for (const auto& [k, v] : extra) {
        const std::wstring wk = widen(k);
        for (auto it = vars.begin(); it != vars.end();) {
            if (_wcsicmp(it->first.c_str(), wk.c_str()) == 0)
                it = vars.erase(it);
            else
                ++it;
        }
        vars[wk] = widen(v);
    }
    std::wstring block;
    for (const auto& [k, v] : vars) {
        block += k + L"=" + v;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}
#endif

}  // namespace

ProcessOutcome run_process(const ProcessSpec& spec) {
    ProcessOutcome out;
    const auto t0 = std::chrono::steady_clock::now();
    auto elapsed = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    };
    if (spec.executable.empty() || spec.argv.empty()) {
        out.error = "no executable or argv";
        return out;
    }
#ifdef _WIN32
    std::wstring cmd;
    for (std::size_t i = 0; i < spec.argv.size(); ++i) {
        if (i) cmd.push_back(L' ');
        cmd += quote_arg(widen(spec.argv[i]));
    }
    HANDLE hout = open_inheritable(spec.stdout_path, true);
    HANDLE herr = open_inheritable(spec.stderr_path, true);
    HANDLE hin = open_inheritable("NUL", false);
    if (hout == INVALID_HANDLE_VALUE || herr == INVALID_HANDLE_VALUE) {
        out.error = "could not create output capture files";
        for (HANDLE h : {hout, herr, hin})
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        return out;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hout;
    si.hStdError = herr;
    si.hStdInput = hin;
    PROCESS_INFORMATION pi{};
    std::wstring env = build_env_block(spec.env);
    std::vector<wchar_t> cmdbuf(cmd.begin(), cmd.end());
    cmdbuf.push_back(L'\0');
    const BOOL ok = CreateProcessW(widen(spec.executable).c_str(), cmdbuf.data(), nullptr,
                                   nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                   env.data(), widen(spec.working_dir).c_str(), &si, &pi);
    CloseHandle(hout);
    CloseHandle(herr);
    if (hin != INVALID_HANDLE_VALUE) CloseHandle(hin);
    if (!ok) {
        out.error = "CreateProcess failed, error=" + std::to_string(GetLastError());
        return out;
    }
    out.started = true;
    const DWORD wait = WaitForSingleObject(
        pi.hProcess, spec.timeout_ms > 0 ? static_cast<DWORD>(spec.timeout_ms) : INFINITE);
    if (wait == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        out.timed_out = true;
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    out.exit_code = static_cast<int>(code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
#else
    int report[2];
    if (pipe(report) != 0) {
        out.error = "pipe() failed";
        return out;
    }
    fcntl(report[1], F_SETFD, FD_CLOEXEC);
    std::vector<std::string> args = spec.argv;
    std::vector<char*> argvp;
    for (auto& a : args) argvp.push_back(a.data());
    argvp.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0) {
        close(report[0]);
        close(report[1]);
        out.error = "fork() failed";
        return out;
    }
    if (pid == 0) {
        close(report[0]);
        auto fail = [&](int stage) {
            const int err[2] = {stage, errno};
            (void)!write(report[1], err, sizeof(err));
            _exit(127);
        };
        if (!spec.working_dir.empty() && chdir(spec.working_dir.c_str()) != 0) fail(1);
        const int fo = open(spec.stdout_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        const int fe = open(spec.stderr_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        const int fi = open("/dev/null", O_RDONLY);
        if (fo < 0 || fe < 0 || fi < 0) fail(2);
        dup2(fi, 0);
        dup2(fo, 1);
        dup2(fe, 2);
        for (const auto& [k, v] : spec.env) setenv(k.c_str(), v.c_str(), 1);
        execv(spec.executable.c_str(), argvp.data());
        fail(3);
    }
    close(report[1]);
    int err[2] = {0, 0};
    const ssize_t n = read(report[0], err, sizeof(err));
    close(report[0]);
    if (n == static_cast<ssize_t>(sizeof(err))) {
        int status = 0;
        waitpid(pid, &status, 0);
        out.error = std::string(err[0] == 1   ? "chdir"
                                : err[0] == 2 ? "opening capture files"
                                              : "exec") +
                    " failed: " + std::strerror(err[1]);
        return out;
    }
    out.started = true;
    int status = 0;
    for (;;) {
        const pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0) {
            out.error = "waitpid() failed";
            break;
        }
        if (spec.timeout_ms > 0 && elapsed() * 1000.0 > static_cast<double>(spec.timeout_ms)) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            out.timed_out = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    out.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
#endif
    out.wall_seconds = elapsed();
    return out;
}

std::optional<std::string> locate_xtb(std::string_view explicit_path) {
    auto usable = [](const fs::path& p) {
        std::error_code ec;
        if (!fs::is_regular_file(p, ec)) return false;
        if (!is_allowlisted_executable(EngineKind::Xtb, p.filename().string())) return false;
#ifndef _WIN32
        if (access(p.c_str(), X_OK) != 0) return false;
#endif
        return true;
    };
    if (!explicit_path.empty()) {
        const fs::path p{std::string(explicit_path)};
        if (usable(p)) return fs::absolute(p).string();
        return std::nullopt;
    }
    const std::string env = env_value("OSP_XTB");
    if (!env.empty() && usable(fs::path(env))) return fs::absolute(fs::path(env)).string();
    const std::string path = env_value("PATH");
#ifdef _WIN32
    const char sep = ';';
    const char* names[] = {"xtb.exe", "xtb"};
#else
    const char sep = ':';
    const char* names[] = {"xtb"};
#endif
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t end = path.find(sep, start);
        const std::string dir = path.substr(start, end == std::string::npos ? std::string::npos
                                                                             : end - start);
        if (!dir.empty())
            for (const char* n : names) {
                const fs::path cand = fs::path(dir) / n;
                if (usable(cand)) return cand.string();
            }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return std::nullopt;
}

std::string default_xtb_scratch_root() {
    std::error_code ec;
    auto acceptable = [](const std::string& p) {
        return !p.empty() && validate_scratch_path(p, p).empty();
    };
    fs::path temp = fs::temp_directory_path(ec);
    if (!ec) {
        const fs::path canon = fs::canonical(temp, ec);  // resolves 8.3 names
        if (!ec) temp = canon;
        const std::string cand = (temp / "osp-xtb").string();
        if (acceptable(cand)) return cand;
    }
    const std::string fallback = (fs::current_path(ec) / "osp-xtb-scratch").string();
    return acceptable(fallback) ? fallback : std::string("osp-xtb-scratch");
}

std::optional<std::string> species_xyz(std::string_view id) {
    // Experimental equilibrium geometries (Angstrom), explicit hydrogens.
    static const std::map<std::string, std::string, std::less<>> kXyz = {
        {"bench-h2", "2\nH2 (r 0.741)\nH 0.000000 0.000000 0.000000\n"
                     "H 0.000000 0.000000 0.741400\n"},
        {"bench-h2o", "3\nwater (r 0.957, 104.5 deg)\nO 0.000000 0.000000 0.117300\n"
                      "H 0.000000 0.757200 -0.469200\nH 0.000000 -0.757200 -0.469200\n"},
        {"bench-nh3", "4\nammonia (r 1.012, 106.7 deg)\nN 0.000000 0.000000 0.116200\n"
                      "H 0.000000 0.937700 -0.271100\nH 0.812100 -0.468800 -0.271100\n"
                      "H -0.812100 -0.468800 -0.271100\n"},
        {"bench-ch4", "5\nmethane (r 1.087)\nC 0.000000 0.000000 0.000000\n"
                      "H 0.627600 0.627600 0.627600\nH -0.627600 -0.627600 0.627600\n"
                      "H -0.627600 0.627600 -0.627600\nH 0.627600 -0.627600 -0.627600\n"},
        {"bench-co2", "3\ncarbon dioxide (r 1.160)\nC 0.000000 0.000000 0.000000\n"
                      "O 0.000000 0.000000 1.160000\nO 0.000000 0.000000 -1.160000\n"},
        {"bench-hcn", "3\nhydrogen cyanide\nH 0.000000 0.000000 -1.064000\n"
                      "C 0.000000 0.000000 0.000000\nN 0.000000 0.000000 1.156000\n"},
        {"bench-formaldehyde",
         "4\nformaldehyde\nC 0.000000 0.000000 0.000000\nO 0.000000 0.000000 1.205000\n"
         "H 0.000000 0.944900 -0.584700\nH 0.000000 -0.944900 -0.584700\n"},
        {"bench-ethene",
         "6\nethene\nC 0.000000 0.000000 0.667000\nC 0.000000 0.000000 -0.667000\n"
         "H 0.000000 0.923000 1.238000\nH 0.000000 -0.923000 1.238000\n"
         "H 0.000000 0.923000 -1.238000\nH 0.000000 -0.923000 -1.238000\n"},
        {"bench-ethyne",
         "4\nethyne\nC 0.000000 0.000000 0.601500\nC 0.000000 0.000000 -0.601500\n"
         "H 0.000000 0.000000 1.663500\nH 0.000000 0.000000 -1.663500\n"},
        {"bench-ethane",
         "8\nethane (staggered)\nC 0.000000 0.000000 0.765000\nC 0.000000 0.000000 -0.765000\n"
         "H 1.019000 0.000000 1.160000\nH -0.509500 0.882500 1.160000\n"
         "H -0.509500 -0.882500 1.160000\nH -1.019000 0.000000 -1.160000\n"
         "H 0.509500 -0.882500 -1.160000\nH 0.509500 0.882500 -1.160000\n"},
        {"bench-methanol",
         "6\nmethanol\nC -0.046700 0.662600 0.000000\nO -0.046700 -0.757000 0.000000\n"
         "H -1.086800 0.972600 0.000000\nH 0.437700 1.078000 0.886200\n"
         "H 0.437700 1.078000 -0.886200\nH 0.857100 -1.063400 0.000000\n"},
    };
    const auto it = kXyz.find(id);
    if (it == kXyz.end()) return std::nullopt;
    return it->second;
}

std::vector<std::string> species_with_geometry() {
    return {"bench-h2",  "bench-h2o",          "bench-nh3",    "bench-ch4",
            "bench-co2", "bench-hcn",          "bench-formaldehyde",
            "bench-ethene", "bench-ethyne",    "bench-ethane", "bench-methanol"};
}

ExternalResult parse_xtb_run_output(std::string_view so, std::string_view se, int exit_code,
                                    std::string_view request_id) {
    ExternalResult r;
    r.request_id = std::string(request_id);
    r.engine = EngineKind::Xtb;
    r.units = "Hartree";
    r.stdout_text = std::string(so);
    r.stderr_text = std::string(se);
    // Version: "* xtb version 6.8.0 (conda-forge) ..."
    if (const auto at = so.find("xtb version"); at != std::string_view::npos) {
        std::string_view rest = so.substr(at + 11);
        while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
        const auto end = rest.find_first_of(" \r\n");
        r.engine_version = std::string(rest.substr(0, end));
    }
    auto has = [&](std::string_view t) {
        return so.find(t) != std::string_view::npos || se.find(t) != std::string_view::npos;
    };
    if (has("did not converge") || has("cannot be satisfied")) {
        r.status = RunnerStatus::Failed;
        r.convergence = ConvergenceState::NotConverged;
        r.detail = "xtb SCC did not converge - energy kept unknown";
        return r;
    }
    if (exit_code != 0 || has("abnormal termination") || !has("normal termination")) {
        r.status = RunnerStatus::Failed;
        r.convergence = ConvergenceState::Unknown;
        std::string tail(se.substr(se.size() > 300 ? se.size() - 300 : 0));
        r.detail = "xtb exited with code " + std::to_string(exit_code) +
                   " without normal termination: " + tail;
        return r;
    }
    // "| TOTAL ENERGY   -5.070370764545 Eh   |"
    std::optional<double> energy;
    if (const auto at = so.find("TOTAL ENERGY"); at != std::string_view::npos) {
        std::string line(so.substr(at + 12, so.find('\n', at) - at - 12));
        std::istringstream is(line);
        double v = 0.0;
        std::string unit;
        if (is >> v >> unit && unit == "Eh") energy = v;
    }
    if (!has("convergence criteria satisfied") || !energy) {
        r.status = RunnerStatus::InvalidOutput;
        r.convergence = ConvergenceState::Unknown;
        r.detail = "xtb log lacks a converged TOTAL ENERGY (Eh) line";
        return r;
    }
    r.status = RunnerStatus::Completed;
    r.convergence = ConvergenceState::Converged;
    r.energy = TriValue<double>{*energy, "engine:xtb " + r.engine_version + " live run"};
    r.detail = "xtb " + r.engine_version + " total energy (Hartree, live single point)";
    return r;
}

ExternalRunner make_process_runner(const XtbRunnerOptions& opt) {
    return [opt](const RunnerInvocation& inv) -> ExternalResult {
        ExternalResult r;
        r.request_id = inv.request_id;
        r.engine = inv.engine;
        r.units = "Hartree";
        if (opt.xtb_path.empty()) {
            r.status = RunnerStatus::EngineUnavailable;
            r.detail = "xtb executable not found on this worker (set OSP_XTB or PATH)";
            return r;
        }
        std::error_code ec;
        fs::create_directories(inv.scratch_dir, ec);
        if (ec) {
            r.status = RunnerStatus::EngineUnavailable;
            r.detail = "could not create scratch directory: " + ec.message();
            return r;
        }
        const fs::path dir(inv.scratch_dir);
        {
            std::ofstream in(dir / inv.input_name, std::ios::binary);
            in << inv.input_text;
        }
        ProcessSpec spec;
        spec.executable = opt.xtb_path;
        spec.argv = inv.argv;
        spec.working_dir = dir.string();
        spec.stdout_path = (dir / "xtb.out").string();
        spec.stderr_path = (dir / "xtb.err").string();
        spec.timeout_ms = inv.timeout_ms;
        spec.env = {{"OMP_NUM_THREADS", std::to_string(std::max(1, opt.threads))},
                    {"OMP_STACKSIZE", "512M"}};
        const ProcessOutcome po = run_process(spec);
        if (!po.started) {
            r.status = RunnerStatus::EngineUnavailable;
            r.detail = "xtb could not be started: " + po.error;
        } else if (po.timed_out) {
            r.status = RunnerStatus::Timeout;
            r.detail = "xtb killed after the " + std::to_string(inv.timeout_ms) + " ms timeout";
        } else {
            r = parse_xtb_run_output(read_file(spec.stdout_path), read_file(spec.stderr_path),
                                     po.exit_code, inv.request_id);
        }
        r.wall_seconds = po.wall_seconds;
        if (!opt.keep_scratch) fs::remove_all(dir, ec);
        return r;
    };
}

namespace {

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool parse_charge_spin(const std::string& text, int& charge, int& mult) {
    std::istringstream is(text);
    std::string slash, word;
    if (!(is >> charge >> slash >> word) || slash != "/") return false;
    static const std::map<std::string, int> kMult = {
        {"singlet", 1}, {"doublet", 2}, {"triplet", 3}, {"quartet", 4}, {"quintet", 5}};
    const auto it = kMult.find(lower(word));
    if (it == kMult.end()) return false;
    mult = it->second;
    return true;
}

std::string safe_key(const std::string& id, std::size_t index) {
    std::string k;
    for (char c : id)
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_')
            k.push_back(c);
    if (k.size() > 48) k.resize(48);
    if (k.empty()) k = "job";
    return k + "-" + std::to_string(index);
}

}  // namespace

EngineRun make_xtb_engine_run(const XtbRunnerOptions& opt, ExternalRunner runner) {
    if (!runner) runner = make_process_runner(opt);
    return [opt, runner](const CalcRequest& req) -> CalcResult {
        CalcResult out;
        out.request_id = req.request_id;
        out.engine = req.engine;
        auto refuse = [&](std::string why) {
            out.status = CalcStatus::EngineUnavailable;
            out.detail = std::move(why);
            return out;
        };
        if (req.engine != EngineKind::Xtb)
            return refuse("this worker's runner executes xtb only, not " +
                          std::string(to_string(req.engine)));
        XtbConfig base;
        base.method = lower(req.method);
        const std::string solvent = lower(req.solvent_model);
        base.solvent = solvent == "gas" ? "gas" : solvent;
        if (!parse_charge_spin(req.charge_spin, base.charge, base.spin_multiplicity))
            return refuse("charge/spin '" + req.charge_spin + "' not understood");
        base.timeout_ms = opt.timeout_ms;
        base.scratch_root = opt.scratch_root;
        double wall = 0.0;
        for (std::size_t i = 0; i < req.species_ids.size(); ++i) {
            const std::string& sp = req.species_ids[i];
            const auto xyz = species_xyz(sp);
            if (!xyz)
                return refuse("no reference geometry for species '" + sp +
                              "' on this worker (xtb needs 3D coordinates)");
            XtbConfig cfg = base;
            cfg.xyz = *xyz;
            cfg.species_id = sp;
            cfg.request_id = req.request_id;
            const auto issues = validate_xtb_config(cfg);
            if (!issues.empty())
                return refuse("xtb config rejected: " + issues.front().field + ": " +
                              issues.front().message);
            const RunnerInvocation inv = xtb_to_invocation(cfg, safe_key(req.request_id, i));
            const ExternalResult er = run_external(inv, runner);
            wall += er.wall_seconds;
            CalcResult one = to_calc_result(er, sp);
            if (one.status != CalcStatus::Completed) {
                one.request_id = req.request_id;
                one.engine = req.engine;
                if (one.detail.empty()) one.detail = er.detail;
                return one;
            }
            out.engine_version = one.engine_version.empty() ? er.engine_version
                                                            : one.engine_version;
            for (auto& e : one.energies) out.energies.push_back(std::move(e));
        }
        out.status = CalcStatus::Completed;
        out.wall_seconds = wall;
        out.detail = "xtb " + out.engine_version + " " + base.method + "/" + base.solvent +
                     " single point(s) at reference geometries";
        return out;
    };
}

XtbOptLog parse_xtb_opt_output(std::string_view so, std::string_view se, int exit_code) {
    XtbOptLog log;
    auto has = [&](std::string_view t) {
        return so.find(t) != std::string_view::npos || se.find(t) != std::string_view::npos;
    };
    if (const auto at = so.find("xtb version"); at != std::string_view::npos) {
        std::string_view rest = so.substr(at + 11);
        while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
        log.engine_version = std::string(rest.substr(0, rest.find_first_of(" \r\n")));
    }
    log.normal_termination = exit_code == 0 && has("normal termination") &&
                             !has("abnormal termination");
    auto iterations_after = [&](std::string_view marker) {
        const auto at = so.find(marker);
        if (at == std::string_view::npos) return -1;
        std::istringstream is(std::string(so.substr(at + marker.size(), 16)));
        int n = 0;
        return (is >> n) ? n : 0;
    };
    const int ok_iter = iterations_after("GEOMETRY OPTIMIZATION CONVERGED AFTER");
    const int bad_iter = iterations_after("FAILED TO CONVERGE GEOMETRY OPTIMIZATION IN");
    // The last TOTAL ENERGY box is the final single point.
    if (const auto at = so.rfind("TOTAL ENERGY"); at != std::string_view::npos) {
        std::istringstream is(std::string(so.substr(at + 12, so.find('\n', at) - at - 12)));
        double v = 0.0;
        std::string unit;
        if (is >> v >> unit && unit == "Eh") log.energy_eh = v;
    }
    if (!log.normal_termination) {
        log.detail = "xtb did not terminate normally (exit code " + std::to_string(exit_code) +
                     ")";
    } else if (bad_iter >= 0) {
        log.iterations = bad_iter;
        log.detail = "xtb geometry optimisation did not converge in " +
                     std::to_string(bad_iter) + " cycles - geometry not trusted";
    } else if (ok_iter >= 0 && log.energy_eh) {
        log.converged = true;
        log.iterations = ok_iter;
        log.detail = "xtb geometry optimisation converged after " + std::to_string(ok_iter) +
                     " cycles";
    } else {
        log.detail = "xtb log lacks the optimisation convergence line or final energy";
    }
    return log;
}

std::optional<std::vector<std::array<double, 3>>> parse_xyz_coordinates(
    std::string_view xyz, const std::vector<std::string>& expected) {
    std::istringstream is{std::string(xyz)};
    std::string line;
    if (!std::getline(is, line)) return std::nullopt;
    std::size_t n = 0;
    try {
        n = static_cast<std::size_t>(std::stoul(line));
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (n == 0 || n > 10000 || (!expected.empty() && n != expected.size())) return std::nullopt;
    std::getline(is, line);  // comment
    std::vector<std::array<double, 3>> out;
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::getline(is, line)) return std::nullopt;
        std::istringstream ls(line);
        std::string e;
        std::array<double, 3> p{};
        if (!(ls >> e >> p[0] >> p[1] >> p[2])) return std::nullopt;
        if (!expected.empty()) {
            std::string want = expected[i] == "*" ? "C" : expected[i];
            auto lower = [](std::string s) {
                for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return s;
            };
            if (lower(e) != lower(want)) return std::nullopt;
        }
        out.push_back(p);
    }
    return out;
}

namespace {

constexpr double kHartreeToKj = 2625.4996394799;

int atomic_number(const std::string& e) {
    static const std::map<std::string, int> kZ = {
        {"H", 1}, {"B", 5}, {"C", 6}, {"N", 7}, {"O", 8}, {"F", 9}, {"Si", 14}, {"P", 15},
        {"S", 16}, {"Cl", 17}, {"Br", 35}, {"I", 53}, {"Na", 11}, {"K", 19}, {"Li", 3},
        {"Mg", 12}, {"Se", 34}};
    const auto it = kZ.find(e);
    return it != kZ.end() ? it->second : 6;
}

}  // namespace

std::string connectivity_problem(const Molecule& m, std::vector<std::array<double, 3>>& xyz) {
    const std::size_t n = m.atoms.size();
    if (xyz.size() != n) return "coordinate count does not match the molecule";
    auto elem = [&](std::size_t i) {
        std::string e = m.atoms[i].element;
        if (!e.empty() && e[0] >= 'a' && e[0] <= 'z') e[0] = static_cast<char>(e[0] - 32);
        return e;
    };
    auto d = [&](std::size_t i, std::size_t j) {
        const double dx = xyz[i][0] - xyz[j][0], dy = xyz[i][1] - xyz[j][1],
                     dz = xyz[i][2] - xyz[j][2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < n; ++i) slot[m.atoms[i].index] = i;
    std::vector<bool> is_h(n);
    for (std::size_t i = 0; i < n; ++i) is_h[i] = elem(i) == "H";
    std::set<std::pair<std::size_t, std::size_t>> heavy_bonds;
    std::map<std::size_t, std::vector<std::size_t>> expected_h;  // heavy slot -> H slots
    std::vector<std::size_t> lone_h;                              // H bonded to H (H2)
    for (const auto& b : m.bonds) {
        const auto ia = slot.find(b.begin), ib = slot.find(b.end);
        if (ia == slot.end() || ib == slot.end()) continue;
        const std::size_t x = ia->second, y = ib->second;
        if (is_h[x] && is_h[y]) return {};  // H2-type molecules: nothing to remap
        if (is_h[x]) expected_h[y].push_back(x);
        else if (is_h[y]) expected_h[x].push_back(y);
        else heavy_bonds.insert(std::minmax(x, y));
    }
    auto fmt = [](double v) {
        std::ostringstream os;
        os << std::fixed << std::setprecision(2) << v;
        return os.str();
    };
    // Heavy-atom skeleton: every drawn bond kept, no new heavy-heavy bonds.
    for (const auto& [x, y] : heavy_bonds) {
        const auto& bx = m.atoms[x];
        const auto& by = m.atoms[y];
        BondOrder order = BondOrder::Single;
        for (const auto& b : m.bonds)
            if (std::minmax(b.begin, b.end) == std::minmax(bx.index, by.index)) order = b.order;
        const double ideal = reference_bond_length(elem(x), elem(y), order);
        const double r = d(x, y) / ideal;
        if (r > 1.3 || r < 0.75)
            return "bond a" + std::to_string(bx.index) + "-a" + std::to_string(by.index) +
                   " is " + fmt(d(x, y)) + " A, expected about " + fmt(ideal);
    }
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j)
            if (!is_h[i] && !is_h[j] && !heavy_bonds.count({i, j}) && d(i, j) < 1.4)
                return "a" + std::to_string(m.atoms[i].index) + " and a" +
                       std::to_string(m.atoms[j].index) + " came within " + fmt(d(i, j)) +
                       " A without a bond";
    // Hydrogens: each sits on its nearest heavy atom; counts must match the
    // drawing. Hydrogens that swapped places between atoms are the same
    // molecule and are relabelled.
    std::map<std::size_t, std::vector<std::size_t>> actual_h;
    for (std::size_t h = 0; h < n; ++h) {
        if (!is_h[h]) continue;
        std::size_t best = n;
        double bd = 1e9;
        for (std::size_t x = 0; x < n; ++x)
            if (!is_h[x] && d(h, x) < bd) {
                bd = d(h, x);
                best = x;
            }
        if (best == n) return {};
        const double ideal = reference_bond_length(elem(best), "H", BondOrder::Single);
        if (bd > 1.3 * ideal)
            return "hydrogen a" + std::to_string(m.atoms[h].index) + " is " + fmt(bd) +
                   " A from the nearest heavy atom (no bond)";
        actual_h[best].push_back(h);
    }
    for (const auto& [x, hs] : expected_h) {
        const auto it = actual_h.find(x);
        const std::size_t have = it == actual_h.end() ? 0 : it->second.size();
        if (have != hs.size())
            return "a" + std::to_string(m.atoms[x].index) + " (" + elem(x) + ") ended with " +
                   std::to_string(have) + " hydrogen(s) instead of " + std::to_string(hs.size());
    }
    for (const auto& [x, hs] : actual_h)
        if (!expected_h.count(x))
            return "a" + std::to_string(m.atoms[x].index) + " (" + elem(x) +
                   ") gained a hydrogen";
    // Relabel: the expected H slots of each heavy atom take the coordinates
    // of the hydrogens actually found on it (in slot order).
    std::vector<std::array<double, 3>> relabelled = xyz;
    for (const auto& [x, hs] : expected_h) {
        std::vector<std::size_t> found = actual_h[x];
        std::sort(found.begin(), found.end());
        for (std::size_t k = 0; k < hs.size(); ++k) relabelled[hs[k]] = xyz[found[k]];
    }
    xyz.swap(relabelled);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j)
            if (is_h[i] && is_h[j] && d(i, j) < 1.1)
                return "hydrogens a" + std::to_string(m.atoms[i].index) + " and a" +
                       std::to_string(m.atoms[j].index) + " came within " + fmt(d(i, j)) + " A";
    return {};
}

XtbPrepared prepare_xtb_input(const Molecule& drawn, std::string method) {
    XtbPrepared out;
    out.method = method == "gfn1" ? "gfn1" : "gfn2";
    out.id = drawn.id.empty() ? std::string("drawn") : drawn.id;
    if (drawn.atoms.empty()) {
        out.detail = "nothing to optimise - the molecule has no atoms";
        return out;
    }
    const StructureCheck check = check_structure(drawn);
    for (const auto& i : check.issues)
        if (i.severity == CheckSeverity::Error) {
            out.detail = "fix the structure first: " + i.message;
            return out;
        }
    out.molecule = with_explicit_hydrogens(drawn, check);
    // Cheap checks first: size and elements decide before the (O(N^2))
    // force-field start geometry is built.
    if (out.molecule.atoms.size() > static_cast<std::size_t>(kMaxXyzAtomsDrawn)) {
        out.detail = "xtb cannot take this molecule: xyz.count: atom count must be an integer "
                     "within [1, " + std::to_string(kMaxXyzAtomsDrawn) + "] (this molecule has " +
                     std::to_string(out.molecule.atoms.size()) + " including hydrogens)";
        return out;
    }
    for (const auto& a : out.molecule.atoms) {
        std::string e = a.element;
        if (!e.empty() && e[0] >= 'a' && e[0] <= 'z') e[0] = static_cast<char>(e[0] - 32);
        if (!is_allowlisted_xyz_element(e)) {
            out.detail = "xtb cannot take this molecule: element '" + a.element + "' at a" +
                         std::to_string(a.index) + " is outside the xtb input allowlist (H, C, N, O)";
            return out;
        }
    }
    int electrons = 0;
    for (const auto& a : out.molecule.atoms) {
        out.charge += a.formal_charge;
        std::string e = a.element;
        if (!e.empty() && e[0] >= 'a' && e[0] <= 'z') e[0] = static_cast<char>(e[0] - 32);
        electrons += atomic_number(e);
    }
    electrons -= out.charge;
    out.multiplicity = (electrons % 2 == 0) ? 1 : 2;
    // Deterministic start geometry with hydrogens from the force field.
    out.start = optimize_geometry(out.molecule);
    if (!out.start.ok) {
        out.detail = "could not build a start geometry: " + out.start.detail;
        return out;
    }
    XtbConfig cfg;
    cfg.method = out.method;
    cfg.charge = out.charge;
    cfg.spin_multiplicity = out.multiplicity;
    cfg.xyz = geometry_to_xyz(out.start, "osp start geometry");
    cfg.species_id = out.id;
    cfg.request_id = "xtb-opt-" + out.id;
    cfg.max_atoms = kMaxXyzAtomsDrawn;  // user's own drawn molecule
    if (const auto issues = validate_xtb_config(cfg); !issues.empty()) {
        out.detail = "xtb cannot take this molecule: " + issues.front().field + ": " +
                     issues.front().message;
        return out;
    }
    out.ok = true;
    return out;
}

XtbOptResult run_xtb_optimisation(const XtbPrepared& prep, const std::string& start_xyz,
                                  const std::string& tag, const XtbRunnerOptions& opt) {
    XtbOptResult out;
    out.method = prep.method;
    out.charge = prep.charge;
    out.multiplicity = prep.multiplicity;
    out.molecule = prep.molecule;
    if (!prep.ok) {
        out.detail = prep.detail;
        return out;
    }
    if (opt.xtb_path.empty()) {
        out.detail = "xtb not found on this computer (set OSP_XTB or add xtb to PATH)";
        return out;
    }
    XtbConfig cfg;
    cfg.method = prep.method;
    cfg.charge = prep.charge;
    cfg.spin_multiplicity = prep.multiplicity;
    cfg.solvent = "gas";
    cfg.xyz = start_xyz;
    cfg.species_id = prep.id;
    cfg.request_id = "xtb-opt-" + prep.id;
    cfg.max_atoms = kMaxXyzAtomsDrawn;  // user's own drawn molecule
    cfg.timeout_ms = opt.timeout_ms;
    cfg.scratch_root = opt.scratch_root;
    if (const auto issues = validate_xtb_config(cfg); !issues.empty()) {
        out.detail = "xtb cannot take this molecule: " + issues.front().field + ": " +
                     issues.front().message;
        return out;
    }
    std::string key;
    for (char c : cfg.request_id + (tag.empty() ? std::string() : "-" + tag))
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') key.push_back(c);
    if (key.size() > 56) key.erase(0, key.size() - 56);  // keep the unique tail
    RunnerInvocation inv = xtb_to_invocation(cfg, key);
    inv.argv.push_back("--opt");
    if (const auto issues = validate_invocation(inv); !issues.empty()) {
        out.detail = "invalid xtb invocation: " + issues.front().field + ": " +
                     issues.front().message;
        return out;
    }
    std::error_code ec;
    const fs::path dir(inv.scratch_dir);
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    if (ec) {
        out.detail = "could not create scratch directory: " + ec.message();
        return out;
    }
    {
        std::ofstream f(dir / inv.input_name, std::ios::binary);
        f << inv.input_text;
    }
    ProcessSpec spec;
    spec.executable = opt.xtb_path;
    spec.argv = inv.argv;
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "xtb.out").string();
    spec.stderr_path = (dir / "xtb.err").string();
    spec.timeout_ms = inv.timeout_ms;
    spec.env = {{"OMP_NUM_THREADS", std::to_string(std::max(1, opt.threads))},
                {"OMP_STACKSIZE", "512M"}};
    const ProcessOutcome po = run_process(spec);
    out.wall_seconds = po.wall_seconds;
    auto finish = [&](std::string detail) {
        out.detail = std::move(detail);
        if (!opt.keep_scratch) fs::remove_all(dir, ec);
        return out;
    };
    if (!po.started) return finish("xtb could not be started: " + po.error);
    if (po.timed_out)
        return finish("xtb was stopped after the " + std::to_string(inv.timeout_ms) +
                      " ms timeout");
    const XtbOptLog log =
        parse_xtb_opt_output(read_file(spec.stdout_path), read_file(spec.stderr_path), po.exit_code);
    out.engine_version = log.engine_version;
    out.iterations = log.iterations;
    if (!log.converged) return finish(log.detail);
    std::vector<std::string> elements;
    for (const auto& a : out.molecule.atoms) elements.push_back(a.element);
    out.xyz = read_file((dir / "xtbopt.xyz").string());
    const auto coords = parse_xyz_coordinates(out.xyz, elements);
    if (!coords) return finish("xtbopt.xyz missing or does not match the input atoms");
    // OSP-ENGINE-04: a distorted start can let xtb rearrange the molecule
    // (bond broken, new bond formed): a different molecule, never a
    // conformer. Hydrogens that merely swapped places are relabelled.
    std::vector<std::array<double, 3>> pos = *coords;
    if (const std::string why = connectivity_problem(out.molecule, pos); !why.empty()) {
        out.rearranged = true;
        return finish("xtb changed the bonding (" + why + ") - result discarded");
    }
    out.geometry = measure_geometry(out.molecule, pos);
    if (!out.geometry.ok) return finish("could not measure the xtb geometry");
    {
        std::ostringstream c;
        c << "energy: " << std::setprecision(12) << *log.energy_eh << " xtb " << log.engine_version
          << " " << out.method << " (OrganicSynthesisPlanner, atoms in drawing order)";
        out.xyz = geometry_to_xyz(out.geometry, c.str());
    }
    out.energy_eh = *log.energy_eh;
    out.geometry.energy = out.energy_eh;
    out.geometry.iterations = log.iterations;
    out.ok = true;
    std::ostringstream os;
    os << "xtb " << out.engine_version << " " << (out.method == "gfn1" ? "GFN1" : "GFN2")
       << " optimisation converged after " << out.iterations << " cycles; E = " << std::fixed
       << std::setprecision(6) << out.energy_eh << " Eh (" << std::setprecision(1)
       << out.energy_eh * kHartreeToKj << " kJ/mol)";
    if (out.multiplicity > 1) os << ", multiplicity " << out.multiplicity;
    if (out.charge != 0) os << ", charge " << out.charge;
    return finish(os.str());
}

XtbOptResult optimize_with_xtb(const Molecule& drawn, const XtbRunnerOptions& opt,
                               std::string method) {
    const XtbPrepared prep = prepare_xtb_input(drawn, std::move(method));
    if (!prep.ok) {
        XtbOptResult out;
        out.method = prep.method;
        out.detail = prep.detail;
        out.molecule = prep.molecule;
        return out;
    }
    return run_xtb_optimisation(prep, geometry_to_xyz(prep.start, "osp start geometry"), "",
                                opt);
}

XtbConformerSearch search_conformers_xtb(const Molecule& drawn, const XtbRunnerOptions& opt,
                                         std::string method, int max_starts) {
    XtbConformerSearch out;
    const XtbPrepared prep = prepare_xtb_input(drawn, std::move(method));
    if (!prep.ok) {
        out.detail = prep.detail;
        return out;
    }
    if (opt.xtb_path.empty()) {
        out.detail = "xtb not found on this computer (set OSP_XTB or add xtb to PATH)";
        return out;
    }
    std::vector<std::array<double, 3>> base;
    for (const auto& a : prep.start.atoms) base.push_back({a.x, a.y, a.z});
    std::vector<Rotor> rotors;
    std::vector<RingPucker> rings;
    const auto starts =
        conformer_starts(prep.molecule, base, std::max(1, max_starts), &rotors, &rings);
    out.rotors = static_cast<int>(rotors.size());
    out.rings = static_cast<int>(rings.size());
    out.starts = static_cast<int>(starts.size());

    // Optimise every start; small molecules run fastest single-threaded, so
    // spread starts over parallel xtb processes instead of OpenMP threads.
    std::vector<XtbOptResult> results(starts.size());
    const int workers =
        std::max(1, std::min<int>(opt.threads, static_cast<int>(starts.size())));
    XtbRunnerOptions one = opt;
    one.threads = 1;
    std::atomic<std::size_t> next{0};
    auto work = [&] {
        for (std::size_t i = next++; i < starts.size(); i = next++) {
            GeometryResult g = prep.start;
            for (std::size_t k = 0; k < g.atoms.size(); ++k) {
                g.atoms[k].x = starts[i][k][0];
                g.atoms[k].y = starts[i][k][1];
                g.atoms[k].z = starts[i][k][2];
            }
            results[i] = run_xtb_optimisation(
                prep, geometry_to_xyz(g, "osp conformer start " + std::to_string(i)),
                "c" + std::to_string(i), one);
        }
    };
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> pool;
    for (int w = 1; w < workers; ++w) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
    out.wall_seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    // Converged results, lowest energy first; collapse duplicates (same
    // energy within 2e-5 Eh = 0.05 kJ/mol).
    std::vector<std::size_t> order;
    std::string first_failure;
    for (std::size_t i = 0; i < results.size(); ++i) {
        if (results[i].ok)
            order.push_back(i);
        else if (results[i].rearranged) {
            ++out.rearranged;
            if (out.notes.size() < 5)
                out.notes.push_back("start " + std::to_string(i) + ": " + results[i].detail);
        }
        else if (first_failure.empty())
            first_failure = results[i].detail;
    }
    out.converged = static_cast<int>(order.size());
    std::stable_sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) {
        return results[x].energy_eh < results[y].energy_eh;
    });
    for (std::size_t i : order) {
        bool duplicate = false;
        for (auto& c : out.conformers)
            if (std::fabs(c.result.energy_eh - results[i].energy_eh) < 2e-5) {
                ++c.duplicates;
                duplicate = true;
                break;
            }
        if (duplicate) continue;
        XtbConformer c;
        c.start_index = static_cast<int>(i);
        c.result = std::move(results[i]);
        out.conformers.push_back(std::move(c));
    }
    if (out.conformers.empty()) {
        out.detail = "no start geometry converged" +
                     (first_failure.empty() ? std::string() : ": " + first_failure);
        return out;
    }
    // Relative energies and Boltzmann populations at 298.15 K.
    const double e0 = out.conformers.front().result.energy_eh;
    constexpr double kRT = 8.314462618e-3 * 298.15;  // kJ/mol
    double z = 0.0;
    for (auto& c : out.conformers) {
        c.relative_kj = (c.result.energy_eh - e0) * kHartreeToKj;
        z += (1 + c.duplicates) * std::exp(-c.relative_kj / kRT);
    }
    for (auto& c : out.conformers)
        c.population = (1 + c.duplicates) * std::exp(-c.relative_kj / kRT) / z;
    out.ok = true;
    std::ostringstream os;
    os << "conformer search: " << out.starts << " start(s) from " << out.rotors
       << " rotatable bond(s) and " << out.rings << " flexible ring(s), " << out.converged
       << " converged, " << out.conformers.size() << " distinct";
    if (out.rearranged > 0) os << ", " << out.rearranged << " rearranged (discarded)";
    os << "; lowest E = " << std::fixed << std::setprecision(6) << e0 << " Eh ("
       << std::setprecision(1) << e0 * kHartreeToKj << " kJ/mol) in " << std::setprecision(1)
       << out.wall_seconds << " s";
    out.detail = os.str();
    return out;
}

std::string probe_xtb(const XtbRunnerOptions& opt) {
    if (opt.xtb_path.empty()) return "xtb not found (set OSP_XTB or add xtb to PATH)";
    std::error_code ec;
    const fs::path dir = fs::path(opt.scratch_root.empty() ? fs::temp_directory_path(ec).string()
                                                           : opt.scratch_root) /
                         "osp-xtb-probe";
    fs::create_directories(dir, ec);
    ProcessSpec spec;
    spec.executable = opt.xtb_path;
    spec.argv = {"xtb", "--version"};
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "v.out").string();
    spec.stderr_path = (dir / "v.err").string();
    spec.timeout_ms = 30000;
    const ProcessOutcome po = run_process(spec);
    const std::string text = read_file(spec.stdout_path) + read_file(spec.stderr_path);
    fs::remove_all(dir, ec);
    if (!po.started) return "xtb at " + opt.xtb_path + " could not be started: " + po.error;
    std::string version = "unknown version";
    if (const auto at = text.find("xtb version"); at != std::string::npos) {
        std::istringstream is(text.substr(at + 11));
        is >> version;
    }
    return "xtb " + version + " at " + opt.xtb_path;
}

std::string_view xtb_runner_provenance() noexcept {
    return "osp-xtb-runner-v1 (OSP-ENGINE-01): real xtb process per species (argv "
           "array, isolated scratch, hard timeout), single points at built-in "
           "experimental reference geometries, strict live-log parsing; energies "
           "converted Hartree -> kJ/mol by the core trust gate";
}

}  // namespace osp
