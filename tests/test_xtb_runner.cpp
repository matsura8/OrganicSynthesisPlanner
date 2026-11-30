// Organic Synthesis Planner - OSP-ENGINE-01 xtb runner checks: process
// launch, live-log parsing (lines captured from a real xtb 6.8.0 run),
// CalcRequest -> xtb invocation mapping through an injected runner, and
// explicit refusals. A live xtb single point runs only when xtb is found
// (OSP_XTB or PATH); otherwise that case returns early.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/osp/external_compute.hpp"
#include "engines/osp/xtb_runner.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace osp;
namespace fs = std::filesystem;

namespace {

// Excerpts of real xtb 6.8.0 output (water, GFN2 single point).
const char* kRealOk =
    "   * xtb version 6.8.0 (conda-forge) compiled by 'runner' on 2026-11-19\n"
    "          :  -> SCF convergence          0.1000000E-05 Eh   :\n"
    "   *** convergence criteria satisfied after 8 iterations ***\n"
    "         :: total energy              -5.070370764545 Eh    ::\n"
    "          | TOTAL ENERGY               -5.070370764545 Eh   |\n";
const char* kRealOkErr = "normal termination of xtb\n";
const char* kRealFail =
    "   * xtb version 6.8.0 (conda-forge)\n"
    "   *** convergence criteria cannot be satisfied within 1 iterations ***\n";
const char* kRealFailErr =
    "[ERROR] Program stopped due to fatal error\n"
    "-1- scf: Self consistent charge iterator did not converge\n"
    "abnormal termination of xtb\n";

std::string scratch() { return default_xtb_scratch_root() + "-test"; }

CalcRequest xtb_request(std::vector<std::string> species) {
    CalcRequest r;
    r.engine = EngineKind::Xtb;
    r.method = "gfn2";
    r.charge_spin = "0 / singlet";
    r.solvent_model = "gas";
    r.species_ids = std::move(species);
    r.request_id = "xtb-test-req";
    return r;
}

}  // namespace

TEST_CASE(xtb_default_scratch_root_passes_core_path_rules) {
    const std::string root = default_xtb_scratch_root();
    CHECK(validate_scratch_path(root, root).empty());
    CHECK(root.find('~') == std::string::npos);
}

TEST_CASE(xtb_species_geometries_are_valid_allowlisted_xyz) {
    const auto ids = species_with_geometry();
    CHECK(ids.size() >= 10u);
    for (const auto& id : ids) {
        const auto xyz = species_xyz(id);
        CHECK(xyz.has_value());
        CHECK(validate_xyz(*xyz).empty());
    }
    CHECK(!species_xyz("demo-mol-a").has_value());
    CHECK(!species_xyz("bench-unknown").has_value());
}

TEST_CASE(xtb_live_log_parser_accepts_only_converged_normal_runs) {
    const auto ok = parse_xtb_run_output(kRealOk, kRealOkErr, 0, "r1");
    CHECK(ok.status == RunnerStatus::Completed);
    CHECK(ok.convergence == ConvergenceState::Converged);
    CHECK(std::fabs(*ok.energy.value - (-5.070370764545)) < 1e-12);
    CHECK_EQ(ok.engine_version, std::string("6.8.0"));
    CHECK(external_result_trustworthy(ok));

    const auto nc = parse_xtb_run_output(kRealFail, kRealFailErr, 1, "r2");
    CHECK(nc.status == RunnerStatus::Failed);
    CHECK(nc.convergence == ConvergenceState::NotConverged);
    CHECK(!nc.energy.known());

    // Energy present but the process failed: never trusted.
    const auto bad_exit = parse_xtb_run_output(kRealOk, "abnormal termination of xtb\n", 1, "r3");
    CHECK(bad_exit.status == RunnerStatus::Failed);
    CHECK(!bad_exit.energy.known());
    // Normal termination without an energy line: invalid output.
    const auto no_energy = parse_xtb_run_output(
        "* xtb version 6.8.0\n*** convergence criteria satisfied after 3 iterations ***\n",
        kRealOkErr, 0, "r4");
    CHECK(no_energy.status == RunnerStatus::InvalidOutput);
}

TEST_CASE(xtb_engine_run_maps_request_to_invocations) {
    std::vector<RunnerInvocation> seen;
    ExternalRunner fake = [&seen](const RunnerInvocation& inv) {
        seen.push_back(inv);
        return parse_xtb_run_output(kRealOk, kRealOkErr, 0, inv.request_id);
    };
    XtbRunnerOptions opt;
    opt.scratch_root = scratch();
    auto run = make_xtb_engine_run(opt, fake);

    const CalcResult r = run(xtb_request({"bench-h2o", "bench-ch4"}));
    CHECK(r.status == CalcStatus::Completed);
    CHECK_EQ(r.energies.size(), 2u);
    CHECK_EQ(seen.size(), 2u);
    CHECK_EQ(seen[0].input_text, *species_xyz("bench-h2o"));
    CHECK_EQ(seen[0].argv[0], std::string("xtb"));
    CHECK(seen[0].argv[2] == "--gfn" && seen[0].argv[3] == "2");
    CHECK(seen[0].scratch_dir != seen[1].scratch_dir);  // isolated per species
    // -5.070370764545 Eh = -13312.1 kJ/mol (core conversion).
    CHECK(std::fabs(*r.energies[0].energy_kj_per_mol.value - (-13312.1)) < 0.5);
    CHECK(r.energies[0].energy_kj_per_mol.source.find("xtb@6.8.0") != std::string::npos);

    // Solvent and spin map onto xtb flags.
    CalcRequest solv = xtb_request({"bench-h2o"});
    solv.solvent_model = "ALPB(water)";
    solv.method = "GFN1";
    seen.clear();
    CHECK(run(solv).status == CalcStatus::Completed);
    bool alpb = false;
    for (std::size_t i = 0; i + 1 < seen[0].argv.size(); ++i)
        if (seen[0].argv[i] == "--alpb" && seen[0].argv[i + 1] == "water") alpb = true;
    CHECK(alpb);
    CHECK_EQ(seen[0].argv[3], std::string("1"));
}

TEST_CASE(xtb_engine_run_refuses_what_it_cannot_run) {
    int calls = 0;
    ExternalRunner fake = [&calls](const RunnerInvocation& inv) {
        ++calls;
        return parse_xtb_run_output(kRealOk, kRealOkErr, 0, inv.request_id);
    };
    XtbRunnerOptions opt;
    opt.scratch_root = scratch();
    auto run = make_xtb_engine_run(opt, fake);
    CalcRequest psi4 = xtb_request({"bench-h2o"});
    psi4.engine = EngineKind::Psi4;
    CHECK(run(psi4).status == CalcStatus::EngineUnavailable);
    const CalcResult nogeo = run(xtb_request({"demo-mol-a"}));
    CHECK(nogeo.status == CalcStatus::EngineUnavailable);
    CHECK(nogeo.detail.find("no reference geometry for species 'demo-mol-a'") !=
          std::string::npos);
    CalcRequest cs = xtb_request({"bench-h2o"});
    cs.charge_spin = "zero";
    CHECK(run(cs).status == CalcStatus::EngineUnavailable);
    CalcRequest cpcm = xtb_request({"bench-h2o"});
    cpcm.solvent_model = "cpcm(water)";
    CHECK(run(cpcm).status == CalcStatus::EngineUnavailable);
    CHECK_EQ(calls, 0);  // nothing ran for refused requests

    // A non-converged run never yields a number.
    ExternalRunner failing = [](const RunnerInvocation& inv) {
        return parse_xtb_run_output(kRealFail, kRealFailErr, 1, inv.request_id);
    };
    const CalcResult f = make_xtb_engine_run(opt, failing)(xtb_request({"bench-h2o"}));
    CHECK(f.status == CalcStatus::Failed);
    CHECK(f.energies.empty());

    // No xtb on the worker: explicit, never a fake number.
    XtbRunnerOptions none;
    none.scratch_root = scratch();
    const CalcResult u = make_xtb_engine_run(none)(xtb_request({"bench-h2o"}));
    CHECK(u.status == CalcStatus::EngineUnavailable);
    CHECK(!locate_xtb("/definitely/not/here/xtb").has_value());
}

TEST_CASE(process_runner_captures_output_exit_code_and_timeout) {
    std::error_code ec;
    const fs::path dir = fs::path(scratch()) / "proc";
    fs::create_directories(dir, ec);
    ProcessSpec spec;
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "o.txt").string();
    spec.stderr_path = (dir / "e.txt").string();
    spec.timeout_ms = 20000;
#ifdef _WIN32
    char sysroot[260] = {0};
    const DWORD n = GetEnvironmentVariableA("SystemRoot", sysroot, sizeof(sysroot));
    const std::string cmd = (n ? std::string(sysroot) : std::string("C:\\Windows")) +
                            "\\System32\\cmd.exe";
    spec.executable = cmd;
    spec.argv = {"cmd.exe", "/c", "echo hello& echo %OSP_TEST_VAR%& exit 3"};
#else
    spec.executable = "/bin/sh";
    spec.argv = {"sh", "-c", "echo hello; echo $OSP_TEST_VAR; exit 3"};
#endif
    spec.env = {{"OSP_TEST_VAR", "from-env"}};
    const ProcessOutcome po = run_process(spec);
    CHECK(po.started);
    CHECK(!po.timed_out);
    CHECK_EQ(po.exit_code, 3);
    std::ifstream in(spec.stdout_path);
    std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(all.find("hello") != std::string::npos);
    CHECK(all.find("from-env") != std::string::npos);

#ifdef _WIN32
    spec.argv = {"cmd.exe", "/c", "ping -n 6 127.0.0.1 >NUL"};
#else
    spec.argv = {"sh", "-c", "sleep 5"};
#endif
    spec.timeout_ms = 300;
    const ProcessOutcome slow = run_process(spec);
    CHECK(slow.started);
    CHECK(slow.timed_out);
    CHECK(slow.wall_seconds < 4.0);

    spec.executable = (dir / "missing-binary").string();
    const ProcessOutcome missing = run_process(spec);
    CHECK(!missing.started);
    CHECK(!missing.error.empty());
    fs::remove_all(dir, ec);
}

TEST_CASE(xtb_live_single_point_when_available) {
    XtbRunnerOptions opt;
    opt.xtb_path = locate_xtb().value_or("");
    if (opt.xtb_path.empty()) return;  // no xtb on this host: nothing to run
    opt.scratch_root = scratch();
    opt.timeout_ms = 300000;
    const CalcResult r = make_xtb_engine_run(opt)(xtb_request({"bench-h2o"}));
    CHECK(r.status == CalcStatus::Completed);
    CHECK_EQ(r.energies.size(), 1u);
    // GFN2-xTB water near -5.07 Eh (about -13312 kJ/mol).
    CHECK(std::fabs(*r.energies[0].energy_kj_per_mol.value - (-13312.0)) < 30.0);
}
