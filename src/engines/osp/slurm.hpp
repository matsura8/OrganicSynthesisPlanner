// SSH-backed Slurm batch execution for external compute resources.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace osp {

struct SlurmTarget {
    std::string ssh_host;     // OpenSSH host alias or user@host
    std::string remote_root;  // absolute directory on shared cluster storage
};

struct SlurmSubmission {
    std::string key;
    std::filesystem::path script;
    std::vector<std::filesystem::path> inputs;
    std::string account;
    std::string partition;
    int wall_minutes{0};
    int cpus_per_task{0};      // zero uses the script or site's default
};

struct SlurmResult {
    bool ok{false};
    std::string detail;
    std::string job_id;
    std::string state;
    std::string exit_code;    // Slurm exit:signal when available
    std::string elapsed_seconds;
    std::string allocated_cpus;
};

struct SlurmCommandResult {
    int exit_code{-1};        // -1 means local launch/timeout, 255 means SSH failure
    std::string output;
    std::string error;
};

using SlurmTransport = std::function<SlurmCommandResult(
    std::string_view program, const std::vector<std::string>& arguments,
    const std::filesystem::path& working_dir)>;

class SlurmConnector {
public:
    explicit SlurmConnector(SlurmTarget target, SlurmTransport transport = {});

    [[nodiscard]] SlurmResult probe() const;
    [[nodiscard]] SlurmResult submit(const SlurmSubmission& request) const;
    [[nodiscard]] SlurmResult status(std::string_view key) const;
    [[nodiscard]] SlurmResult cancel(std::string_view key) const;
    [[nodiscard]] SlurmResult fetch(std::string_view key, std::string_view file,
                                    const std::filesystem::path& destination_dir) const;

private:
    [[nodiscard]] std::string job_dir(std::string_view key) const;
    [[nodiscard]] SlurmCommandResult ssh(std::string command,
                                         const std::filesystem::path& work) const;
    [[nodiscard]] SlurmCommandResult scp(std::vector<std::string> files,
                                         const std::filesystem::path& work) const;
    [[nodiscard]] SlurmResult receipt(const std::string& directory,
                                       const std::filesystem::path& work) const;

    SlurmTarget target_;
    SlurmTransport transport_;
};

}  // namespace osp
