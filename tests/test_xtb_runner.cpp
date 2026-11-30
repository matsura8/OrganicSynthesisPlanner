// Organic Synthesis Planner - OSP-ENGINE-01 xtb runner checks: process
// launch, live-log parsing (lines captured from a real xtb 6.8.0 run),
// CalcRequest -> xtb invocation mapping through an injected runner, and
// explicit refusals. A live xtb single point runs only when xtb is found
// (OSP_XTB or PATH); otherwise that case returns early.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>

#include "core/osp/external_compute.hpp"
#include "core/osp/geometry.hpp"
#include "core/osp/structure_check.hpp"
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

// ---------- OSP-ENGINE-02: geometry optimisation of drawn molecules ----------

namespace {

Molecule acetic_acid_heavy() {
    Molecule m;
    m.id = "drawn-acid";
    m.name = "acetic acid";
    m.stereo = StereoStatus::Absent;
    for (const char* e : {"C", "C", "O", "O"})
        m.atoms.push_back({e, static_cast<int>(m.atoms.size()), false, {}, 0, false});
    m.bonds = {{0, 1, BondOrder::Single, BondStereo::None},
               {1, 2, BondOrder::Double, BondStereo::None},
               {1, 3, BondOrder::Single, BondStereo::None}};
    return m;
}

// Excerpts of a real xtb 6.8.0 --opt run (acetic acid).
const char* kOptOk =
    "   * xtb version 6.8.0 (conda-forge)\n"
    "   *** GEOMETRY OPTIMIZATION CONVERGED AFTER 6 ITERATIONS ***\n"
    "   *** convergence criteria satisfied after 2 iterations ***\n"
    "optimized geometry written to: xtbopt.xyz\n"
    "          | TOTAL ENERGY              -14.459942210776 Eh   |\n";
const char* kOptFail =
    "   * xtb version 6.8.0 (conda-forge)\n"
    "   *** FAILED TO CONVERGE GEOMETRY OPTIMIZATION IN 2 ITERATIONS ***\n"
    "          | TOTAL ENERGY              -14.458000000000 Eh   |\n";

}  // namespace

TEST_CASE(xtb_opt_log_parser_requires_converged_optimisation) {
    const auto ok = parse_xtb_opt_output(kOptOk, "normal termination of xtb\n", 0);
    CHECK(ok.converged);
    CHECK_EQ(ok.iterations, 6);
    CHECK(std::fabs(*ok.energy_eh - (-14.459942210776)) < 1e-12);
    CHECK_EQ(ok.engine_version, std::string("6.8.0"));
    // xtb exits 0 with normal termination even when the optimisation fails.
    const auto fail = parse_xtb_opt_output(kOptFail, "normal termination of xtb\n", 0);
    CHECK(!fail.converged);
    CHECK(fail.detail.find("did not converge in 2 cycles") != std::string::npos);
    const auto crash = parse_xtb_opt_output(kOptOk, "abnormal termination of xtb\n", 1);
    CHECK(!crash.converged);
}

TEST_CASE(xtb_xyz_reader_checks_count_and_elements) {
    const std::string xyz = "2\ncomment\nO 0 0 0\nH 0 0 0.96\n";
    const auto c = parse_xyz_coordinates(xyz, {"O", "H"});
    CHECK(c.has_value());
    CHECK(std::fabs((*c)[1][2] - 0.96) < 1e-12);
    CHECK(!parse_xyz_coordinates(xyz, {"H", "O"}).has_value());
    CHECK(!parse_xyz_coordinates(xyz, {"O", "H", "H"}).has_value());
    CHECK(!parse_xyz_coordinates("x\n", {}).has_value());
}

TEST_CASE(xtb_opt_prepares_hydrogens_and_refuses_bad_input) {
    // Explicit hydrogens: acetic acid heavy atoms + 4 H, 7 bonds.
    const Molecule acid = acetic_acid_heavy();
    const Molecule full = with_explicit_hydrogens(acid, check_structure(acid));
    CHECK_EQ(full.atoms.size(), 8u);
    CHECK_EQ(full.bonds.size(), 7u);
    CHECK(check_structure(full).ok());
    CHECK_EQ(check_structure(full).implicit_hydrogens, 0);
    const auto start = optimize_geometry(full);
    CHECK(validate_xyz(geometry_to_xyz(start, "t")).empty());

    XtbRunnerOptions none;  // no xtb path: refusals must not need it
    none.scratch_root = default_xtb_scratch_root() + "-test";
    Molecule bad = acid;
    bad.bonds.push_back({1, 0, BondOrder::Double, BondStereo::None});  // duplicate
    CHECK(optimize_with_xtb(bad, none).detail.find("fix the structure first") !=
          std::string::npos);
    Molecule chloro = acid;
    chloro.atoms[0].element = "Cl";
    chloro.bonds.erase(chloro.bonds.begin());  // Cl unbonded -> warning only
    chloro.atoms.pop_back();
    chloro.bonds.pop_back();
    const auto cl = optimize_with_xtb(chloro, none);
    CHECK(!cl.ok);
    CHECK(cl.detail.find("xtb cannot take this molecule") != std::string::npos);
    const auto nox = optimize_with_xtb(acid, none);
    CHECK(!nox.ok);
    CHECK(nox.detail.find("xtb not found") != std::string::npos);
}

TEST_CASE(geometry_measure_supplied_coordinates) {
    Molecule w;
    w.atoms = {{"O", 0, false, {}, 0, false}, {"H", 1, false, {}, 0, false},
               {"H", 2, false, {}, 0, false}};
    w.bonds = {{0, 1, BondOrder::Single, BondStereo::None},
               {0, 2, BondOrder::Single, BondStereo::None}};
    const auto g = measure_geometry(
        w, {{0.0, 0.0, 0.1173}, {0.0, 0.7572, -0.4692}, {0.0, -0.7572, -0.4692}});
    CHECK(g.ok);
    CHECK(std::fabs(g.bonds[0].length - 0.9572) < 0.001);
    CHECK(std::fabs(g.angles[0].degrees - 104.5) < 0.2);
    CHECK(!measure_geometry(w, {{0, 0, 0}}).ok);
}

TEST_CASE(xtb_live_optimisation_when_available) {
    XtbRunnerOptions opt;
    opt.xtb_path = locate_xtb().value_or("");
    if (opt.xtb_path.empty()) return;  // no xtb on this host
    opt.scratch_root = default_xtb_scratch_root() + "-test";
    opt.timeout_ms = 300000;
    const XtbOptResult r = optimize_with_xtb(acetic_acid_heavy(), opt);
    CHECK(r.ok);
    CHECK_EQ(r.geometry.atoms.size(), 8u);
    CHECK(std::fabs(r.energy_eh - (-14.46)) < 0.05);
    // C=O (bond index 1) near 1.20-1.22 A after GFN2 optimisation.
    CHECK(r.geometry.bonds[1].length > 1.18 && r.geometry.bonds[1].length < 1.24);
}

// ---------- OSP-ENGINE-03: conformer search ----------

namespace {

Molecule heavy_chain(std::vector<std::string> elems,
                     std::vector<std::tuple<int, int, BondOrder>> bonds) {
    Molecule m;
    m.id = "conf";
    m.stereo = StereoStatus::Absent;
    for (const auto& e : elems)
        m.atoms.push_back({e, static_cast<int>(m.atoms.size()), false, {}, 0, false});
    for (const auto& [a, b, o] : bonds) m.bonds.push_back({a, b, o, BondStereo::None});
    return m;
}

Molecule full(const Molecule& m) { return with_explicit_hydrogens(m, check_structure(m)); }

}  // namespace

TEST_CASE(conformer_rotors_skip_methyl_tops_and_rings) {
    // Acetic acid: only the O-H rotor (6 steps); C-C joins a methyl top.
    const auto acid = find_rotors(full(acetic_acid_heavy()));
    CHECK_EQ(acid.size(), 1u);
    CHECK_EQ(acid.front().steps, 6);
    // Ethane: both ends are methyl tops -> no rotor.
    CHECK(find_rotors(full(heavy_chain({"C", "C"}, {{0, 1, BondOrder::Single}}))).empty());
    // Butane: the central C-C only.
    const auto butane = find_rotors(full(heavy_chain(
        {"C", "C", "C", "C"},
        {{0, 1, BondOrder::Single}, {1, 2, BondOrder::Single}, {2, 3, BondOrder::Single}})));
    CHECK_EQ(butane.size(), 1u);
    CHECK_EQ(butane.front().steps, 3);
    // Cyclohexane: ring bonds never rotate.
    std::vector<std::tuple<int, int, BondOrder>> ring;
    for (int i = 0; i < 6; ++i) ring.push_back({i, (i + 1) % 6, BondOrder::Single});
    CHECK(find_rotors(full(heavy_chain({"C", "C", "C", "C", "C", "C"}, ring))).empty());
}

namespace {

double dist(const std::array<double, 3>& x, const std::array<double, 3>& y) {
    return std::sqrt((x[0] - y[0]) * (x[0] - y[0]) + (x[1] - y[1]) * (x[1] - y[1]) +
                     (x[2] - y[2]) * (x[2] - y[2]));
}

double dihedral(const std::array<double, 3>& a, const std::array<double, 3>& b,
                const std::array<double, 3>& c, const std::array<double, 3>& d) {
    auto sub = [](auto x, auto y) { return std::array<double, 3>{x[0] - y[0], x[1] - y[1], x[2] - y[2]}; };
    auto cross = [](auto x, auto y) {
        return std::array<double, 3>{x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2],
                                     x[0] * y[1] - x[1] * y[0]};
    };
    auto dot = [](auto x, auto y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
    const auto b1 = sub(b, a), b2 = sub(c, b), b3 = sub(d, c);
    const auto n1 = cross(b1, b2), n2 = cross(b2, b3);
    const double len = std::sqrt(dot(b2, b2));
    const auto m1 = cross(n1, std::array<double, 3>{b2[0] / len, b2[1] / len, b2[2] / len});
    return std::atan2(dot(m1, n2), dot(n1, n2)) * 180.0 / 3.14159265358979;
}

}  // namespace

TEST_CASE(conformer_starts_rotate_only_the_moving_side) {
    const Molecule m = full(acetic_acid_heavy());
    const auto g = optimize_geometry(m);
    std::vector<std::array<double, 3>> base;
    for (const auto& a : g.atoms) base.push_back({a.x, a.y, a.z});
    std::vector<Rotor> rotors;
    const auto starts = conformer_starts(m, base, 24, &rotors);
    CHECK_EQ(rotors.size(), 1u);
    CHECK(starts.size() >= 4u && starts.size() <= 6u);
    CHECK(starts.front() == base);
    // Starts differ in the O=C-O-H dihedral (atoms 2-1-3-7), i.e. the
    // hydroxyl rotamer; rotation keeps every bond length.
    std::vector<double> dihedrals;
    for (const auto& st : starts) {
        const auto meas = measure_geometry(m, st);
        for (std::size_t b = 0; b < meas.bonds.size(); ++b)
            CHECK(std::fabs(meas.bonds[b].length - g.bonds[b].length) < 1e-6);
        dihedrals.push_back(dihedral(st[2], st[1], st[3], st[7]));
    }
    std::sort(dihedrals.begin(), dihedrals.end());
    CHECK(dihedrals.back() - dihedrals.front() > 90.0);
    CHECK_EQ(conformer_starts(m, base, 2).size(), 2u);
}

TEST_CASE(conformer_search_refuses_without_xtb) {
    XtbRunnerOptions none;
    none.scratch_root = default_xtb_scratch_root() + "-test";
    const auto r = search_conformers_xtb(acetic_acid_heavy(), none);
    CHECK(!r.ok);
    CHECK(r.detail.find("xtb not found") != std::string::npos);
}

TEST_CASE(conformer_search_live_finds_cis_acetic_acid) {
    XtbRunnerOptions opt;
    opt.xtb_path = locate_xtb().value_or("");
    if (opt.xtb_path.empty()) return;  // no xtb on this host
    opt.scratch_root = default_xtb_scratch_root() + "-test";
    opt.threads = 4;
    opt.timeout_ms = 300000;
    const auto r = search_conformers_xtb(acetic_acid_heavy(), opt);
    CHECK(r.ok);
    CHECK(r.conformers.size() >= 2u);
    // Lowest is the cis (syn) acid near -14.460 Eh; trans is ~25 kJ/mol higher.
    CHECK(std::fabs(r.conformers.front().result.energy_eh - (-14.4599)) < 0.002);
    CHECK(r.conformers[1].relative_kj > 10.0);
    CHECK(r.conformers.front().population > 0.99);
}

// ---------- OSP-ENGINE-04: ring conformers ----------

TEST_CASE(ring_detection_and_pucker_patterns) {
    std::vector<std::tuple<int, int, BondOrder>> six, five, benz;
    for (int i = 0; i < 6; ++i) six.push_back({i, (i + 1) % 6, BondOrder::Single});
    for (int i = 0; i < 6; ++i) benz.push_back({i, (i + 1) % 6, BondOrder::Aromatic});
    for (int i = 0; i < 5; ++i) five.push_back({i, (i + 1) % 5, BondOrder::Single});
    const Molecule chx = full(heavy_chain({"C", "C", "C", "C", "C", "C"}, six));
    const auto rings = find_rings(chx);
    CHECK_EQ(rings.size(), 1u);
    CHECK_EQ(rings.front().size(), 6u);
    const auto flex = find_flexible_rings(chx);
    CHECK_EQ(flex.size(), 1u);
    CHECK_EQ(flex.front().patterns.size(), 9u);  // as built, 2 chairs, 6 boats
    CHECK_EQ(flex.front().names[1], std::string("chair"));
    // Every atom (ring + 12 H) is carried by exactly one ring atom.
    std::size_t carried = 0;
    for (const auto& c : flex.front().carried) carried += c.size();
    CHECK_EQ(carried, chx.atoms.size());
    // Aromatic rings are rigid; five-membered rings get envelopes.
    CHECK(find_flexible_rings(full(heavy_chain({"C", "C", "C", "C", "C", "C"}, benz))).empty());
    const auto thf = find_flexible_rings(
        full(heavy_chain({"C", "C", "C", "C", "O"}, five)));
    CHECK_EQ(thf.size(), 1u);
    CHECK_EQ(thf.front().patterns.size(), 11u);  // as built + 10 envelopes
}

TEST_CASE(ring_pucker_starts_change_ring_shape_not_topology) {
    std::vector<std::tuple<int, int, BondOrder>> six;
    for (int i = 0; i < 6; ++i) six.push_back({i, (i + 1) % 6, BondOrder::Single});
    const Molecule chx = full(heavy_chain({"C", "C", "C", "C", "C", "C"}, six));
    const auto g = optimize_geometry(chx);
    std::vector<std::array<double, 3>> base;
    for (const auto& a : g.atoms) base.push_back({a.x, a.y, a.z});
    std::vector<RingPucker> rings;
    std::vector<Rotor> rotors;
    const auto starts = conformer_starts(chx, base, 36, &rotors, &rings);
    CHECK(rotors.empty());
    CHECK_EQ(rings.size(), 1u);
    CHECK(starts.size() >= 5u);
    // Starts move the ring atoms away from the base positions.
    bool reshaped = false;
    for (std::size_t s = 1; s < starts.size(); ++s) {
        for (std::size_t k = 0; k < 6; ++k)
            if (dist(starts[s][k], base[k]) > 0.05) reshaped = true;
    }
    CHECK(reshaped);
}

TEST_CASE(ring_conformer_search_live_cyclohexane_and_cyclohexanol) {
    XtbRunnerOptions opt;
    opt.xtb_path = locate_xtb().value_or("");
    if (opt.xtb_path.empty()) return;  // no xtb on this host
    opt.scratch_root = default_xtb_scratch_root() + "-test";
    opt.threads = 4;
    opt.timeout_ms = 300000;
    std::vector<std::tuple<int, int, BondOrder>> six;
    for (int i = 0; i < 6; ++i) six.push_back({i, (i + 1) % 6, BondOrder::Single});
    // Cyclohexane: chair lowest; a twist-boat lies ~20-30 kJ/mol higher.
    const auto chx = search_conformers_xtb(heavy_chain({"C", "C", "C", "C", "C", "C"}, six), opt);
    CHECK(chx.ok);
    CHECK_EQ(chx.rings, 1);
    CHECK(chx.conformers.size() >= 2u);
    bool twist_boat = false;
    for (const auto& c : chx.conformers)
        if (c.relative_kj > 15.0 && c.relative_kj < 35.0) twist_boat = true;
    CHECK(twist_boat);
    for (const auto& a : chx.conformers.front().result.geometry.angles)
        if (a.centre < 6 && a.a < 6 && a.c < 6) CHECK(a.degrees > 108.0 && a.degrees < 114.0);
    // Cyclohexanol: equatorial OH below axial (a few kJ/mol).
    auto ol = heavy_chain({"C", "C", "C", "C", "C", "C", "O"}, six);
    ol.bonds.push_back({0, 6, BondOrder::Single, BondStereo::None});
    const auto r = search_conformers_xtb(ol, opt);
    CHECK(r.ok);
    CHECK(r.conformers.size() >= 2u);
    CHECK(r.conformers[1].relative_kj < 15.0);  // axial / OH-rotamer minima close by
}

TEST_CASE(connectivity_check_rejects_rearranged_geometries) {
    // Methanol-like heavy skeleton C-O with explicit H.
    Molecule m;
    m.atoms = {{"C", 0, false, {}, 0, false}, {"O", 1, false, {}, 0, false},
               {"H", 2, false, {}, 0, false}, {"H", 3, false, {}, 0, false},
               {"H", 4, false, {}, 0, false}, {"H", 5, false, {}, 0, false}};
    m.bonds = {{0, 1, BondOrder::Single, BondStereo::None}, {0, 2, BondOrder::Single, BondStereo::None},
               {0, 3, BondOrder::Single, BondStereo::None}, {0, 4, BondOrder::Single, BondStereo::None},
               {1, 5, BondOrder::Single, BondStereo::None}};
    const std::vector<std::array<double, 3>> ok = {
        {-0.0467, 0.6626, 0.0}, {-0.0467, -0.7570, 0.0}, {-1.0868, 0.9726, 0.0},
        {0.4377, 1.0780, 0.8862}, {0.4377, 1.0780, -0.8862}, {0.8571, -1.0634, 0.0}};
    auto p = ok;
    CHECK(connectivity_problem(m, p).empty());
    // The hydroxyl H migrates onto the carbon (CH4 + O): different molecule.
    p = ok;
    p[5] = {-0.40, 0.95, -0.95};
    p[1] = {-0.0467, -0.7570, 0.0};
    CHECK(connectivity_problem(m, p).find("hydrogen(s) instead of") != std::string::npos);
    // Any two hydrogens swapping places (here methyl H with the hydroxyl H)
    // is the same molecule: accepted, and the labels are restored.
    p = ok;
    std::swap(p[5], p[2]);
    CHECK(connectivity_problem(m, p).empty());
    // The hydroxyl slot gets the H found on oxygen again; the three methyl
    // hydrogens are interchangeable and may come back in any order.
    for (int d = 0; d < 3; ++d) CHECK(std::fabs(p[5][d] - ok[5][d]) < 1e-12);
    // C-O stretched to 2.0 A: broken skeleton bond.
    p = ok;
    p[1] = {-0.0467, -1.35, 0.0};
    p[5] = {0.8571, -1.65, 0.0};
    CHECK(connectivity_problem(m, p).find("bond a0-a1") != std::string::npos);
    // A hydrogen drifting away from every heavy atom.
    p = ok;
    p[4] = {3.0, 3.0, 3.0};
    CHECK(connectivity_problem(m, p).find("from the nearest heavy atom") != std::string::npos);
}

TEST_CASE(relax_geometry_heals_a_perturbed_start) {
    const Molecule m = full(acetic_acid_heavy());
    const auto g = optimize_geometry(m);
    std::vector<std::array<double, 3>> p;
    for (const auto& a : g.atoms) p.push_back({a.x * 1.15, a.y * 0.9, a.z + 0.1});
    const auto r = relax_geometry(m, p);
    CHECK(r.ok);
    for (const auto& b : r.bonds) CHECK(std::fabs(b.length - b.ideal) < 0.02);
    CHECK(!relax_geometry(m, {{0, 0, 0}}).ok);
}

// ---------- OSP-ENGINE-05: atom limit for drawn molecules ----------

TEST_CASE(xyz_atom_limit_default_20_drawn_1000) {
    auto chain_xyz = [](int n) {
        std::string s = std::to_string(n) + "\nchain\n";
        for (int i = 0; i < n; ++i) s += "C 0 0 " + std::to_string(1.5 * i) + "\n";
        return s;
    };
    CHECK(validate_xyz(chain_xyz(20)).empty());
    CHECK(!validate_xyz(chain_xyz(21)).empty());  // benchmark/worker default unchanged
    CHECK(validate_xyz(chain_xyz(21), kMaxXyzAtomsDrawn).empty());
    CHECK(validate_xyz(chain_xyz(1000), kMaxXyzAtomsDrawn).empty());
    const auto too_big = validate_xyz(chain_xyz(1001), kMaxXyzAtomsDrawn);
    CHECK(!too_big.empty());
    CHECK(too_big.front().message.find("this molecule has 1001") != std::string::npos);

    XtbConfig cfg;
    cfg.xyz = chain_xyz(21);
    cfg.species_id = "bench-chain";
    cfg.request_id = "limit-req";
    CHECK(!validate_xtb_config(cfg).empty());  // default limit 20
    cfg.max_atoms = kMaxXyzAtomsDrawn;
    CHECK(validate_xtb_config(cfg).empty());
    cfg.max_atoms = kMaxXyzAtomsDrawn + 1;
    CHECK(!validate_xtb_config(cfg).empty());
}

TEST_CASE(drawn_molecules_over_20_atoms_are_accepted_for_xtb) {
    // Cycloheptane: 7 C + 14 H = 21 atoms (refused before OSP-ENGINE-05).
    std::vector<std::tuple<int, int, BondOrder>> seven;
    for (int i = 0; i < 7; ++i) seven.push_back({i, (i + 1) % 7, BondOrder::Single});
    const auto prep = prepare_xtb_input(heavy_chain({"C", "C", "C", "C", "C", "C", "C"}, seven));
    CHECK(prep.ok);
    CHECK_EQ(prep.molecule.atoms.size(), 21u);
    // Hexadecane C16H34 (50 atoms) is fine; a C340 chain with H (1022) is
    // refused by the cheap size check before any start geometry is built.
    std::vector<std::string> c16(16, "C"), c340(340, "C");
    std::vector<std::tuple<int, int, BondOrder>> b16, b340;
    for (int i = 0; i + 1 < 16; ++i) b16.push_back({i, i + 1, BondOrder::Single});
    for (int i = 0; i + 1 < 340; ++i) b340.push_back({i, i + 1, BondOrder::Single});
    CHECK(prepare_xtb_input(heavy_chain(c16, b16)).ok);
    const auto huge = prepare_xtb_input(heavy_chain(c340, b340));
    CHECK(!huge.ok);
    CHECK(huge.detail.find("[1, 1000]") != std::string::npos);
    CHECK(huge.detail.find("1022") != std::string::npos);
}
