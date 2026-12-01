// Organic Synthesis Planner - external-computation adapter checks
// (OSP-CALIB-04). All geometries are allowlisted low-risk educational XYZ
// (H2, H2O, CH4); all captured outputs are illustrative synthetic fixtures,
// never real engine results. Deterministic, offline, no processes spawned.
// SPDX-License-Identifier: Apache-2.0
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "core/osp/calibration.hpp"
#include "core/osp/engine_adapters.hpp"
#include "core/osp/external_compute.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

bool has_field(const std::vector<ExternalIssue>& issues,
               std::string_view field_sub) {
    for (const auto& i : issues)
        if (i.field.find(field_sub) != std::string::npos) return true;
    return false;
}

XtbConfig make_xtb() {
    XtbConfig c;
    c.method = "gfn2";
    c.charge = 0;
    c.spin_multiplicity = 1;
    c.solvent = "gas";
    c.xyz = benchmark_xyz_h2o();
    c.species_id = "bench-h2o";
    c.request_id = "req-xtb-1";
    c.timeout_ms = 60000;
    c.scratch_root = "build/osp-scratch";
    return c;
}

Cp2kConfig make_cp2k() {
    Cp2kConfig c;
    c.functional = "B3LYP";
    c.basis = "def2-SVP";
    c.dispersion = "none";
    c.solvent = "gas";
    c.charge = 0;
    c.spin_multiplicity = 1;
    c.xyz = benchmark_xyz_h2o();
    c.species_id = "bench-h2o";
    c.request_id = "req-cp2k-1";
    c.timeout_ms = 60000;
    c.scratch_root = "build/osp-scratch";
    return c;
}

Psi4Config make_psi4() {
    Psi4Config c;
    c.method = "scf";
    c.basis = "sto-3g";
    c.charge = 0;
    c.spin_multiplicity = 1;
    c.xyz = benchmark_xyz_h2o();
    c.species_id = "bench-h2o";
    c.request_id = "req-psi4-1";
    c.timeout_ms = 60000;
    c.scratch_root = "build/osp-scratch";
    return c;
}

TbliteConfig make_tblite() {
    TbliteConfig c;
    c.method = "gfn2";
    c.charge = 0;
    c.spin_multiplicity = 1;
    c.solvent = "gas";
    c.xyz = benchmark_xyz_h2o();
    c.species_id = "bench-h2o";
    c.request_id = "req-tblite-1";
    return c;
}

}  // namespace

TEST_CASE(external_allowlist_accepts_only_bare_names) {
    CHECK(is_allowlisted_executable(EngineKind::Xtb, "xtb"));
    CHECK(is_allowlisted_executable(EngineKind::Xtb, "xtb.exe"));
    CHECK(is_allowlisted_executable(EngineKind::Cp2k, "cp2k"));
    CHECK(is_allowlisted_executable(EngineKind::Cp2k, "cp2k.ssmp"));
    CHECK(is_allowlisted_executable(EngineKind::Cp2k, "cp2k.psmp.exe"));
    CHECK(is_allowlisted_executable(EngineKind::Psi4, "psi4"));
    // Cross-engine names, paths and shell spellings are rejected.
    CHECK(!is_allowlisted_executable(EngineKind::Xtb, "cp2k"));
    CHECK(!is_allowlisted_executable(EngineKind::Xtb, "psi4"));
    CHECK(!is_allowlisted_executable(EngineKind::Xtb, "/usr/bin/xtb"));
    CHECK(!is_allowlisted_executable(EngineKind::Xtb, "xtb; rm -rf /"));
    CHECK(!is_allowlisted_executable(EngineKind::Cp2k, "cp2k -i x"));
    CHECK(!is_allowlisted_executable(EngineKind::Psi4, "python -m psi4"));
    // Library-only engines have no executable runner.
    CHECK(allowlisted_executables(EngineKind::Tblite).empty());
    CHECK(allowlisted_executables(EngineKind::Rdkit).empty());
    CHECK(!is_allowlisted_executable(EngineKind::Tblite, "tblite"));
    CHECK(!runner_capable(EngineKind::Tblite));
    CHECK(!runner_capable(EngineKind::Rdkit));
    CHECK(runner_capable(EngineKind::Xtb));
    CHECK(runner_capable(EngineKind::Cp2k));
    CHECK(runner_capable(EngineKind::Psi4));
}

TEST_CASE(external_scratch_paths_must_stay_isolated) {
    CHECK(validate_scratch_path("build/osp-scratch",
                                "build/osp-scratch/osp-ext-a1")
              .empty());
    CHECK(validate_scratch_path("/tmp/osp-scratch", "/tmp/osp-scratch").empty());
    CHECK(validate_scratch_path("C:/osp/osp-scratch",
                                "C:/osp/osp-scratch/osp-ext-job1")
              .empty());
    CHECK(validate_scratch_path("C:\\workspace\\osp-scratch",
                                "C:\\workspace\\osp-scratch\\osp-ext-job1")
              .empty());
    // Traversal, escape and metacharacters are rejected.
    CHECK(!validate_scratch_path("build/osp-scratch",
                                 "build/osp-scratch/../etc")
              .empty());
    CHECK(!validate_scratch_path("build/osp-scratch", "/etc/passwd").empty());
    CHECK(!validate_scratch_path("build/osp-scratch",
                                 "build/osp-scratch/a;b")
              .empty());
    CHECK(!validate_scratch_path("build/osp-scratch",
                                 "build/osp-scratch/a|b")
              .empty());
    CHECK(!validate_scratch_path("", "build/osp-scratch/osp-ext-a1").empty());
    CHECK(!validate_scratch_path("build/osp-scratch", "").empty());
    CHECK(has_field(validate_scratch_path("build/osp-scratch",
                                          "other-root/osp-ext-a1"),
                    "scratch_dir"));
}

TEST_CASE(external_job_key_validation_and_leaf_join) {
    CHECK(is_safe_job_key("a1"));
    CHECK(is_safe_job_key("job-ABC_123"));
    CHECK(!is_safe_job_key(""));
    CHECK(!is_safe_job_key("a/b"));
    CHECK(!is_safe_job_key("a..b"));
    CHECK(!is_safe_job_key("a;b"));
    CHECK(!is_safe_job_key("a b"));
    CHECK(validate_job_key("ok-1").empty());
    CHECK(!validate_job_key("bad/key").empty());
    CHECK(make_isolated_scratch_dir("build/osp-scratch", "a1") ==
          "build/osp-scratch/osp-ext-a1");
    CHECK(make_isolated_scratch_dir("build/osp-scratch/", "a1") ==
          "build/osp-scratch/osp-ext-a1");
    // Unsafe keys never produce a guessed path.
    CHECK(make_isolated_scratch_dir("build/osp-scratch", "bad/key").empty());
    CHECK(make_isolated_scratch_dir("", "a1").empty());
}

TEST_CASE(external_invocation_validation_accepts_typed_rendering) {
    const auto xtb = xtb_to_invocation(make_xtb(), "t1");
    CHECK(validate_invocation(xtb).empty());
    CHECK(xtb.argv[0] == "xtb");
    CHECK(xtb.input_name == "input.xyz");
    CHECK(xtb.expected_units == "Hartree");
    CHECK(invocation_has_timeout(xtb));

    const auto cp2k = cp2k_to_invocation(make_cp2k(), "t2");
    CHECK(validate_invocation(cp2k).empty());
    CHECK(cp2k.argv[0] == "cp2k");
    CHECK(cp2k.input_name == "cp2k.inp");

    const auto psi = psi4_to_invocation(make_psi4(), "t3");
    CHECK(validate_invocation(psi).empty());
    CHECK(psi.argv[0] == "psi4");
    CHECK(psi.input_name == "input.dat");
}

TEST_CASE(external_invocation_validation_rejects_bad_fields) {
    RunnerInvocation base = xtb_to_invocation(make_xtb(), "ok1");
    CHECK(validate_invocation(base).empty());

    // Library-only engine has no runner.
    auto lib = base;
    lib.engine = EngineKind::Tblite;
    CHECK(has_field(validate_invocation(lib), "engine"));

    // Non-allowlisted executable.
    auto exe = base;
    exe.executable = "/usr/bin/xtb";
    exe.argv[0] = "/usr/bin/xtb";
    CHECK(has_field(validate_invocation(exe), "executable"));

    // argv must be an array with argv[0] == executable.
    auto argv0 = base;
    argv0.argv[0] = "other";
    CHECK(has_field(validate_invocation(argv0), "argv"));
    auto argv_empty = base;
    argv_empty.argv.clear();
    CHECK(has_field(validate_invocation(argv_empty), "argv"));

    // Scratch escape.
    auto scr = base;
    scr.scratch_dir = "/etc/osp-ext-ok1";
    CHECK(has_field(validate_invocation(scr), "scratch_dir"));

    // Input name must be a bare filename.
    auto nm = base;
    nm.input_name = "../evil.dat";
    CHECK(has_field(validate_invocation(nm), "input_name"));

    // Closed units, timeout range, non-empty labels.
    auto un = base;
    un.expected_units = "furlongs";
    CHECK(has_field(validate_invocation(un), "expected_units"));
    auto to = base;
    to.timeout_ms = -1;
    CHECK(has_field(validate_invocation(to), "timeout_ms"));
    auto to2 = base;
    to2.timeout_ms = 86400001LL;
    CHECK(has_field(validate_invocation(to2), "timeout_ms"));
    auto ml = base;
    ml.method_label.clear();
    CHECK(has_field(validate_invocation(ml), "method_label"));
    auto rq = base;
    rq.request_id.clear();
    CHECK(has_field(validate_invocation(rq), "request_id"));
}

TEST_CASE(external_run_without_hook_is_unavailable) {
    const auto inv = xtb_to_invocation(make_xtb(), "off1");
    const auto r = run_external(inv, ExternalRunner{});
    CHECK(r.status == RunnerStatus::EngineUnavailable);
    CHECK(r.convergence == ConvergenceState::Unknown);
    CHECK(!r.energy.known());
    CHECK(r.request_id == "req-xtb-1");
    CHECK(r.engine == EngineKind::Xtb);
    CHECK(r.units == "Hartree");
    CHECK(!r.detail.empty());
}

TEST_CASE(external_run_invalid_never_calls_runner) {
    auto inv = xtb_to_invocation(make_xtb(), "bad1");
    inv.executable = "not-allowlisted";
    inv.argv[0] = "not-allowlisted";
    bool called = false;
    ExternalRunner runner = [&](const RunnerInvocation&) {
        called = true;
        ExternalResult r;
        r.status = RunnerStatus::Completed;
        return r;
    };
    const auto r = run_external(inv, runner);
    CHECK(!called);
    CHECK(r.status == RunnerStatus::InvalidOutput);
    CHECK(r.request_id == "req-xtb-1");
}

TEST_CASE(external_timeout_enforcement_downgrades_overrun) {
    auto cfg = make_xtb();
    cfg.timeout_ms = 100;
    const auto inv = xtb_to_invocation(cfg, "to1");
    ExternalRunner slow = [](const RunnerInvocation& q) {
        ExternalResult r = parse_xtb_output(captured_xtb_h2o_output(),
                                            q.request_id);
        r.wall_seconds = 5.0;  // overruns the 100 ms limit
        return r;
    };
    const auto r = run_external(inv, slow);
    CHECK(r.status == RunnerStatus::Timeout);
    CHECK(r.convergence == ConvergenceState::Unknown);
    CHECK(!r.energy.known());
    CHECK(r.detail.find("timeout") != std::string::npos);
}

TEST_CASE(external_trust_gate_downgrades_nonconverged) {
    // Completed + NotConverged -> InvalidOutput, energy dropped.
    ExternalResult bad;
    bad.request_id = "q1";
    bad.engine = EngineKind::Xtb;
    bad.status = RunnerStatus::Completed;
    bad.convergence = ConvergenceState::NotConverged;
    bad.energy = TriValue<double>{-5.0, "x"};
    bad.units = "Hartree";
    const auto d1 = finalize_external_result(bad);
    CHECK(d1.status == RunnerStatus::InvalidOutput);
    CHECK(!d1.energy.known());

    // Completed + unknown energy -> InvalidOutput.
    ExternalResult unk = bad;
    unk.convergence = ConvergenceState::Converged;
    unk.energy = TriValue<double>{};
    CHECK(finalize_external_result(unk).status ==
          RunnerStatus::InvalidOutput);

    // Failed results never keep a number.
    ExternalResult fail;
    fail.request_id = "q2";
    fail.engine = EngineKind::Cp2k;
    fail.status = RunnerStatus::Failed;
    fail.convergence = ConvergenceState::NotConverged;
    fail.energy = TriValue<double>{-75.0, "x"};
    fail.units = "Hartree";
    const auto d3 = finalize_external_result(fail);
    CHECK(!d3.energy.known());
    CHECK(!external_result_trustworthy(d3));

    // Trustworthy shape passes through.
    ExternalResult good = parse_xtb_output(captured_xtb_h2o_output(), "q3");
    CHECK(external_result_trustworthy(good));
    CHECK(finalize_external_result(good).status == RunnerStatus::Completed);
}

TEST_CASE(external_unit_conversion_factors) {
    CHECK(is_supported_energy_unit("Hartree"));
    CHECK(is_supported_energy_unit("kJ/mol"));
    CHECK(!is_supported_energy_unit("furlongs"));
    const auto kj = convert_to_kj_per_mol(-5.123456789012, "Hartree");
    CHECK(kj.has_value());
    CHECK(std::abs(*kj - (-5.123456789012 * 2625.499639)) < 1e-6);
    CHECK(std::abs(*convert_to_kj_per_mol(1.0, "kcal/mol") - 4.184) < 1e-12);
    CHECK(std::abs(*convert_to_kj_per_mol(1.0, "eV") - 96.48533212) < 1e-9);
    CHECK(std::abs(*convert_to_kj_per_mol(1000.0, "J/mol") - 1.0) < 1e-12);
    CHECK(std::abs(*convert_to_kj_per_mol(-3.0, "kJ/mol") - (-3.0)) < 1e-12);
    CHECK(!convert_to_kj_per_mol(1.0, "furlongs").has_value());
}

TEST_CASE(external_to_calc_result_converts_with_provenance) {
    const auto ext = parse_psi4_output(captured_psi4_h2o_output(), "conv1");
    const auto calc = to_calc_result(ext, "bench-h2o");
    CHECK(calc.status == CalcStatus::Completed);
    CHECK(calc.request_id == "conv1");
    CHECK(calc.engine == EngineKind::Psi4);
    CHECK(calc.energies.size() == 1u);
    CHECK(calc.energies[0].species_id == "bench-h2o");
    CHECK(calc.energies[0].energy_kj_per_mol.known());
    CHECK(calc.energies[0].convergence == "scf-converged");
    CHECK(calc.energies[0].energy_kj_per_mol.source.find("converted:Hartree") !=
          std::string::npos);
    CHECK(calc.energies[0].energy_kj_per_mol.source.find("psi4@1.8.2") !=
          std::string::npos);
    // Untrustworthy inputs convert to gaps, never numbers.
    const auto bad = parse_psi4_output(captured_psi4_nonconverged_output(),
                                       "conv2");
    const auto calc2 = to_calc_result(bad, "bench-h2o");
    CHECK(calc2.status == CalcStatus::Failed);
    CHECK(calc2.energies.empty());
}

TEST_CASE(external_xyz_validation_accepts_benchmarks_rejects_bad) {
    CHECK(validate_xyz(benchmark_xyz_h2()).empty());
    CHECK(validate_xyz(benchmark_xyz_h2o()).empty());
    CHECK(validate_xyz(benchmark_xyz_ch4()).empty());
    CHECK(!validate_xyz("").empty());
    CHECK(!validate_xyz("3\ncomment\nFe 0 0 0\nH 0 0 0\nH 0 0 0\n").empty());
    CHECK(!validate_xyz("2\nc\nH 0 0 0\n").empty());  // count mismatch
    CHECK(!validate_xyz("not-a-count\nc\nH 0 0 0\n").empty());
    CHECK(!validate_xyz("1\nc\nH not-a-number 0 0\n").empty());
    CHECK(!validate_xyz("1\nc\nH 0 0 0 extra-field\n").empty());
}

TEST_CASE(external_typed_configs_validate_and_render) {
    CHECK(validate_tblite_config(make_tblite()).empty());
    CHECK(validate_xtb_config(make_xtb()).empty());
    CHECK(validate_cp2k_config(make_cp2k()).empty());
    CHECK(validate_psi4_config(make_psi4()).empty());

    // tblite renders a CalcRequest on the adapter seam.
    const auto tq = tblite_to_calc_request(make_tblite());
    CHECK(tq.engine == EngineKind::Tblite);
    CHECK(tq.method == "gfn2");
    CHECK(tq.charge_spin == "0 / singlet");
    CHECK(tq.request_id == "req-tblite-1");

    // xTB argv carries the pinned flags in deterministic order.
    const auto xa = xtb_to_invocation(make_xtb(), "r1").argv;
    CHECK(xa.size() >= 4u);
    CHECK(xa[0] == "xtb");
    CHECK(xa[1] == "input.xyz");
    CHECK(xa[2] == "--gfn");
    CHECK(xa[3] == "2");
    auto charged = make_xtb();
    charged.charge = 1;
    charged.spin_multiplicity = 2;
    charged.solvent = "alpb(water)";
    const auto xa2 = xtb_to_invocation(charged, "r2").argv;
    bool has_charge = false, has_uhf = false, has_alpb = false;
    for (const auto& a : xa2) {
        if (a == "--charge") has_charge = true;
        if (a == "--uhf") has_uhf = true;
        if (a == "--alpb") has_alpb = true;
    }
    CHECK(has_charge);
    CHECK(has_uhf);
    CHECK(has_alpb);

    // CP2K deck names the functional, basis and coords.
    const std::string deck = cp2k_render_input(make_cp2k());
    CHECK(deck.find("B3LYP") != std::string::npos);
    CHECK(deck.find("def2-SVP") != std::string::npos);
    CHECK(deck.find("&COORD") != std::string::npos);
    CHECK(deck.find("&KIND O") != std::string::npos);
    CHECK(deck.find("RUN_TYPE ENERGY") != std::string::npos);

    // Psi4 deck names the molecule, basis and energy call.
    const std::string pin = psi4_render_input(make_psi4());
    CHECK(pin.find("molecule") != std::string::npos);
    CHECK(pin.find("sto-3g") != std::string::npos);
    CHECK(pin.find("energy('scf')") != std::string::npos);

    // Every typed config derives a schema-valid calibration recipe.
    CHECK(validate_recipe(tblite_config_recipe(make_tblite())).empty());
    CHECK(validate_recipe(xtb_config_recipe(make_xtb())).empty());
    CHECK(validate_recipe(cp2k_config_recipe(make_cp2k())).empty());
    CHECK(validate_recipe(psi4_config_recipe(make_psi4())).empty());
    CHECK(psi4_config_recipe(make_psi4()).engine == "psi4");
}

TEST_CASE(external_typed_configs_reject_bad_vocab) {
    auto tb = make_tblite();
    tb.method = "b3lyp";
    CHECK(has_field(validate_tblite_config(tb), "method"));
    tb = make_tblite();
    tb.charge = 9;
    CHECK(has_field(validate_tblite_config(tb), "charge"));

    auto xb = make_xtb();
    xb.method = "pbe";
    CHECK(has_field(validate_xtb_config(xb), "method"));
    xb = make_xtb();
    xb.xyz = "not xyz";
    CHECK(has_field(validate_xtb_config(xb), "xyz"));

    auto cb = make_cp2k();
    cb.functional = "M06";
    CHECK(has_field(validate_cp2k_config(cb), "functional"));
    cb = make_cp2k();
    cb.basis = "6-31G*";
    CHECK(has_field(validate_cp2k_config(cb), "basis"));
    cb = make_cp2k();
    cb.dispersion = "d4-atm";
    CHECK(has_field(validate_cp2k_config(cb), "dispersion"));

    auto pb = make_psi4();
    pb.method = "ccsd(t)-f12";
    CHECK(has_field(validate_psi4_config(pb), "method"));
    pb = make_psi4();
    pb.basis = "aug-cc-pvtz";
    CHECK(has_field(validate_psi4_config(pb), "basis"));
    pb = make_psi4();
    pb.request_id.clear();
    CHECK(has_field(validate_psi4_config(pb), "request_id"));
}

TEST_CASE(external_benchmark_cases_are_allowlisted_and_deterministic) {
    const auto a = external_benchmark_cases();
    const auto b = external_benchmark_cases();
    CHECK(a.size() == 4u);
    CHECK(a[0].case_id == "bench-xtb-h2o-gfn2-v1");
    CHECK(a[1].engine == EngineKind::Tblite);
    CHECK(a[2].engine == EngineKind::Cp2k);
    CHECK(a[3].engine == EngineKind::Psi4);
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].case_id == b[i].case_id);
        CHECK(a[i].xyz == b[i].xyz);
        CHECK(validate_xyz(a[i].xyz).empty());
        CHECK(a[i].charge_spin == "0 / singlet");
        CHECK(!a[i].method_label.empty());
        CHECK(a[i].provenance.find("allowlisted") != std::string::npos);
    }
    CHECK(std::string(external_benchmark_provenance()).find("H2") !=
          std::string::npos);
}

TEST_CASE(external_captured_parsers_completed_paths) {
    const auto xtb = parse_xtb_output(captured_xtb_h2o_output(), "p-xtb");
    CHECK(xtb.status == RunnerStatus::Completed);
    CHECK(xtb.convergence == ConvergenceState::Converged);
    CHECK(xtb.energy.known());
    CHECK(std::abs(*xtb.energy.value - (-5.123456789012)) < 1e-12);
    CHECK(xtb.units == "Hartree");
    CHECK(xtb.engine_version == "6.7.0");
    CHECK(xtb.request_id == "p-xtb");

    const auto tbl = parse_tblite_output(captured_tblite_h2o_output(), "p-tbl");
    CHECK(tbl.status == RunnerStatus::Completed);
    CHECK(tbl.convergence == ConvergenceState::Converged);
    CHECK(std::abs(*tbl.energy.value - (-5.123456789012)) < 1e-12);
    CHECK(tbl.engine_version == "0.4.0");

    const auto cp2k = parse_cp2k_output(captured_cp2k_h2o_output(), "p-cp2k");
    CHECK(cp2k.status == RunnerStatus::Completed);
    CHECK(cp2k.convergence == ConvergenceState::Converged);
    CHECK(std::abs(*cp2k.energy.value - (-75.123456789012)) < 1e-12);
    CHECK(cp2k.engine_version == "2024.1");

    const auto psi = parse_psi4_output(captured_psi4_h2o_output(), "p-psi4");
    CHECK(psi.status == RunnerStatus::Completed);
    CHECK(psi.convergence == ConvergenceState::Converged);
    CHECK(std::abs(*psi.energy.value - (-74.965432109876)) < 1e-12);
    CHECK(psi.engine_version == "1.8.2");
}

TEST_CASE(external_captured_parsers_nonconverged_explicit) {
    const auto xtb =
        parse_xtb_output(captured_xtb_nonconverged_output(), "n-xtb");
    CHECK(xtb.status == RunnerStatus::Failed);
    CHECK(xtb.convergence == ConvergenceState::NotConverged);
    CHECK(!xtb.energy.known());

    const auto tbl =
        parse_tblite_output(captured_tblite_nonconverged_output(), "n-tbl");
    CHECK(tbl.status == RunnerStatus::Failed);
    CHECK(tbl.convergence == ConvergenceState::NotConverged);
    CHECK(!tbl.energy.known());

    const auto cp2k =
        parse_cp2k_output(captured_cp2k_nonconverged_output(), "n-cp2k");
    CHECK(cp2k.status == RunnerStatus::Failed);
    CHECK(cp2k.convergence == ConvergenceState::NotConverged);
    CHECK(!cp2k.energy.known());

    const auto psi =
        parse_psi4_output(captured_psi4_nonconverged_output(), "n-psi4");
    CHECK(psi.status == RunnerStatus::Failed);
    CHECK(psi.convergence == ConvergenceState::NotConverged);
    CHECK(!psi.energy.known());
}

TEST_CASE(external_captured_parsers_invalid_output) {
    for (const std::string& bad : {std::string(""), std::string("garbage\n")}) {
        CHECK(parse_xtb_output(bad, "i").status ==
              RunnerStatus::InvalidOutput);
        CHECK(parse_tblite_output(bad, "i").status ==
              RunnerStatus::InvalidOutput);
        CHECK(parse_cp2k_output(bad, "i").status ==
              RunnerStatus::InvalidOutput);
        CHECK(parse_psi4_output(bad, "i").status ==
              RunnerStatus::InvalidOutput);
        CHECK(parse_xtb_output(bad, "i").convergence ==
              ConvergenceState::Unknown);
    }
    // Energy without a convergence statement is not trusted.
    const std::string noc = "| TOTAL ENERGY  -5.0 Hartree |\n";
    const auto r = parse_xtb_output(noc, "i2");
    CHECK(r.status == RunnerStatus::InvalidOutput);
    CHECK(!r.energy.known());
}

TEST_CASE(external_psi4_reference_adapter_compatible) {
    CHECK(to_string(EngineKind::Psi4) == "psi4");
    CHECK(!allowlisted_executables(EngineKind::Psi4).empty());
    const auto inv = psi4_to_invocation(make_psi4(), "psi-ok");
    CHECK(validate_invocation(inv).empty());
    const auto parsed = parse_psi4_output(captured_psi4_h2o_output(), "psi-p");
    CHECK(parsed.engine == EngineKind::Psi4);
    CHECK(parsed.engine_version == "1.8.2");
    const auto recipe = psi4_config_recipe(make_psi4());
    CHECK(validate_recipe(recipe).empty());
    CHECK(recipe.engine == "psi4");
    CHECK(recipe.solvent == SolventModel::Gas);
    // Psi4 probe + acceleration stay explicit and CPU-only.
    auto probe = [](EngineKind k) -> std::optional<std::string> {
        if (k == EngineKind::Psi4)
            return std::optional<std::string>("1.8.2");
        return std::nullopt;
    };
    const auto st = probe_engines(probe);
    CHECK(st.size() == 5u);
    CHECK(st[4].availability == EngineAvailability::Available);
    CHECK(st[4].version == "1.8.2");
}

TEST_CASE(external_provenance_labels_state_offline_synthetic) {
    CHECK(std::string(external_runner_provenance()).find("offline") !=
          std::string::npos);
    CHECK(std::string(external_benchmark_provenance()).find("synthetic") !=
          std::string::npos);
    CHECK(std::string(captured_output_provenance()).find("illustrative") !=
          std::string::npos);
}
