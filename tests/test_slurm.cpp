// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "engines/osp/slurm.hpp"

using namespace osp;
namespace fs = std::filesystem;

namespace {
struct FixtureDir {
    fs::path path = fs::temp_directory_path() /
        ("osp-slurm-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    FixtureDir() { fs::create_directory(path); }
    ~FixtureDir() { std::error_code ec; fs::remove_all(path, ec); }
};

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

SlurmCommandResult output(std::string text = {}) { return {0, std::move(text), {}}; }
}  // namespace

TEST_CASE(slurm_submission_stages_explicit_inputs_and_persists_scheduler_id) {
    const FixtureDir fixture;
    std::ofstream(fixture.path / "demo.sh", std::ios::binary) << "#!/bin/sh\r\nhostname\r\n";
    std::ofstream(fixture.path / "input.xyz", std::ios::binary) << "xyz data";
    int calls = 0;
    SlurmConnector connector({"anvil", "/scratch/user/osp/"}, [&](auto program, const auto& args,
                                                               const auto& work) {
        ++calls;
        CHECK(args[1] == "BatchMode=yes");
        CHECK(args[3] == "StrictHostKeyChecking=yes");
        if (calls == 1) {
            CHECK(program == "ssh");
            CHECK(args.back().find("mkdir -m 700 --") != std::string::npos);
            return output();
        }
        if (calls == 2) {
            CHECK(program == "scp");
            CHECK_EQ(args.back(), std::string("anvil:/scratch/user/osp/osp-pilot/"));
            CHECK_EQ(read(work / "job.sh"), std::string("#!/bin/sh\nhostname\n"));
            CHECK_EQ(read(work / "input.xyz"), std::string("xyz data"));
            return output();
        }
        CHECK(program == "ssh");
        CHECK(args.back().find("sbatch --parsable --account=project") != std::string::npos);
        CHECK(args.back().find("--job-name=osp-pilot") != std::string::npos);
        CHECK(args.back().find("--partition=shared --cpus-per-task=2") != std::string::npos);
        CHECK(args.back().find("mv -- job.id.tmp job.id") != std::string::npos);
        return output("1234\n");
    });
    const SlurmSubmission request{"pilot", fixture.path / "demo.sh", {fixture.path / "input.xyz"},
                                  "project", "shared", 5, 2};
    const auto submitted = connector.submit(request);
    CHECK(submitted.ok);
    CHECK_EQ(submitted.job_id, std::string("1234"));
    CHECK_EQ(submitted.state, std::string("SUBMITTED"));
    CHECK_EQ(calls, 3);
}

TEST_CASE(slurm_invalid_targets_and_duplicate_workspaces_prevent_submission) {
    int calls = 0;
    const SlurmTransport transport = [&](auto, const auto&, const auto&) {
        ++calls;
        return SlurmCommandResult{1, {}, "File exists"};
    };
    CHECK(!SlurmConnector({"-oProxyCommand=bad", "/scratch/user"}, transport).probe().ok);
    CHECK(!SlurmConnector({"cluster", "/scratch/../else"}, transport).status("demo").ok);
    CHECK(!SlurmConnector({"cluster", "/scratch/user"}, transport).cancel("../demo").ok);
    CHECK_EQ(calls, 0);
    const FixtureDir fixture;
    std::ofstream(fixture.path / "demo.sh") << "#!/bin/sh\ntrue\n";
    SlurmConnector connector({"cluster", "/scratch/user"}, transport);
    SlurmSubmission request{"demo", fixture.path / "demo.sh", {}, "bad;value", "", 5, 1};
    CHECK(!connector.submit(request).ok);
    CHECK_EQ(calls, 0);
    request.account = "project";
    CHECK(!connector.submit(request).ok);
    CHECK_EQ(calls, 1);
}

TEST_CASE(slurm_transfer_failure_never_submits_and_unknown_submission_is_not_retried) {
    const FixtureDir fixture;
    std::ofstream(fixture.path / "demo.sh") << "#!/bin/sh\ntrue\n";
    const SlurmSubmission request{"demo", fixture.path / "demo.sh", {}, "project", "", 5, 0};
    for (bool upload_success : {false, true}) {
        int calls = 0;
        SlurmConnector connector({"cluster", "/scratch/user"}, [&](auto, const auto&, const auto&) {
            ++calls;
            if (calls == 1 || (calls == 2 && upload_success)) return output();
            return SlurmCommandResult{-1, {}, "timeout"};
        });
        const auto result = connector.submit(request);
        CHECK(!result.ok);
        CHECK_EQ(calls, upload_success ? 3 : 2);
        CHECK(result.detail.find(upload_success ? "not confirmed" : "before Slurm submission")
              != std::string::npos);
    }
}

TEST_CASE(slurm_status_reads_queue_then_accounting_and_treats_missing_history_as_unknown) {
    for (const std::string history : {"172.batch|COMPLETED|0:0|12|2\n172|FAILED|2:0|12|2\n", ""}) {
        int calls = 0;
        SlurmConnector connector({"cluster", "/scratch/user"}, [&](auto program, const auto& args,
                                                                 const auto&) {
            CHECK(program == "ssh");
            ++calls;
            if (calls == 1) {
                CHECK(args.back().find("/osp-demo/job.id") != std::string::npos);
                return output("172\n");
            }
            if (calls == 2) {
                CHECK(args.back().find("squeue --noheader --jobs=172") != std::string::npos);
                return SlurmCommandResult{1, {}, "Invalid job id specified"};
            }
            CHECK(args.back().find("sacct -n -X -P --jobs=172") != std::string::npos);
            return output(history);
        });
        const auto state = connector.status("demo");
        CHECK(state.ok);
        CHECK_EQ(state.job_id, std::string("172"));
        CHECK_EQ(state.state, history.empty() ? std::string("UNKNOWN") : std::string("FAILED"));
        CHECK_EQ(state.exit_code, history.empty() ? std::string() : std::string("2:0"));
        CHECK_EQ(state.elapsed_seconds, history.empty() ? std::string() : std::string("12"));
        CHECK_EQ(calls, 3);
    }
}

TEST_CASE(slurm_probe_cancel_and_fetch_use_authenticated_target_and_preserve_existing_results) {
    const FixtureDir fixture;
    int calls = 0;
    SlurmConnector connector({"user@cluster", "/scratch/user"}, [&](auto program, const auto& args,
                                                                  const auto& work) {
        ++calls;
        const auto& command = args.back();
        if (command.find("OSP_SLURM_READY") != std::string::npos) return output("OSP_SLURM_READY\n");
        if (command.find("job.id") != std::string::npos) return output("172\n");
        if (command.find("scancel 172") != std::string::npos) return output();
        if (command.find("test -f") != std::string::npos) return output();
        CHECK(program == "scp");
        CHECK_EQ(args[args.size() - 2], std::string("user@cluster:/scratch/user/osp-demo/results.json"));
        std::ofstream(work / "result") << "results";
        return output();
    });
    CHECK(connector.probe().ok);
    CHECK_EQ(connector.cancel("demo").state, std::string("CANCEL_REQUESTED"));
    CHECK(connector.fetch("demo", "results.json", fixture.path).ok);
    CHECK_EQ(read(fixture.path / "results.json"), std::string("results"));
    CHECK(!connector.fetch("demo", "results.json", fixture.path).ok);
    CHECK(!connector.fetch("demo", "../escape", fixture.path).ok);
    CHECK_EQ(calls, 5);
}
