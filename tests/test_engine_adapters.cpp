// Organic Synthesis Planner - engine adapter seam checks (OSP-BUILD-04).
// SPDX-License-Identifier: Apache-2.0
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/osp/engine_adapters.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

CalcRequest req_two(const std::string& id) {
    CalcRequest q;
    q.engine = EngineKind::Tblite;
    q.method = "gfn2";
    q.charge_spin = "0 / singlet";
    q.solvent_model = "gas";
    q.species_ids = {"mol-sm-a", "mol-target"};
    q.request_id = id;
    return q;
}

CalcResult canned_completed(const CalcRequest& q) {
    CalcResult r;
    r.engine = q.engine;
    r.status = CalcStatus::Completed;
    r.engine_version = "canned-1.0";
    for (const auto& s : q.species_ids)
        r.energies.push_back({s, TriValue<double>{-100.0, "engine"}, "scf-converged"});
    return r;
}

}  // namespace

TEST_CASE(probe_engines_without_hook_is_not_probed) {
    const auto st = probe_engines(EngineProbe{});
    CHECK(st.size() == 5);
    for (const auto& s : st) {
        CHECK(s.availability == EngineAvailability::NotProbed);
        CHECK(s.version.empty());
    }
    CHECK(to_string(st[0].kind) == "rdkit");
    CHECK(to_string(st[3].kind) == "cp2k");
    CHECK(to_string(st[4].kind) == "psi4");
}

TEST_CASE(probe_engines_canned_answers) {
    auto probe = [](EngineKind k) -> std::optional<std::string> {
        if (k == EngineKind::Xtb) return std::optional<std::string>("6.7.0");
        return std::nullopt;
    };
    const auto st = probe_engines(probe);
    CHECK(st[2].availability == EngineAvailability::Available);
    CHECK(st[2].version == "6.7.0");
    CHECK(st[0].availability == EngineAvailability::NotInstalled);
    CHECK(st[1].availability == EngineAvailability::NotInstalled);
}

TEST_CASE(run_calculation_without_hook_is_unavailable) {
    const CalcResult r = run_calculation(req_two("q1"), EngineRun{});
    CHECK(r.status == CalcStatus::EngineUnavailable);
    CHECK(r.request_id == "q1");  // always echoed
    CHECK(r.energies.empty());
}

TEST_CASE(run_calculation_trust_gate_downgrades_bad_output) {
    auto run = [](const CalcRequest& /*q*/) {
        CalcResult r;
        r.status = CalcStatus::Completed;
        r.energies.push_back({"mol-sm-a",
                              TriValue<double>{-5.0, "engine"}, "not-converged"});
        return r;
    };
    const CalcResult r = run_calculation(req_two("q2"), run);
    CHECK(r.status == CalcStatus::InvalidOutput);
    CHECK(r.request_id == "q2");

    auto empty = [](const CalcRequest& /*q*/) {
        CalcResult r;
        r.status = CalcStatus::Completed;
        return r;
    };
    CHECK(run_calculation(req_two("q3"), empty).status == CalcStatus::InvalidOutput);
}

TEST_CASE(resolve_energies_engine_path_when_available) {
    const auto res = resolve_energies(req_two("q4"), canned_completed);
    CHECK(res.size() == 2);
    for (const auto& e : res) {
        CHECK(e.from_engine);
        CHECK(e.energy_kj_per_mol.known());
        CHECK(e.origin.rfind("engine:tblite@canned-1.0", 0) == 0);
    }
}

TEST_CASE(resolve_energies_falls_back_to_labelled_fixtures) {
    const auto res = resolve_energies(req_two("q5"), EngineRun{});
    CHECK(res.size() == 2);
    for (const auto& e : res) {
        CHECK(!e.from_engine);
        CHECK(e.origin.rfind("fixture:", 0) == 0);
    }
    // Known fixture values for demo species.
    CHECK(res[0].species_id == "mol-sm-a");
    CHECK(res[0].energy_kj_per_mol.known());
    CHECK(std::abs(*res[0].energy_kj_per_mol.value - (-389.1)) < 1e-9);
}

TEST_CASE(fixture_fallback_unknown_species_stays_unknown) {
    CalcRequest q = req_two("q6");
    q.species_ids = {"mol-sm-a", "mol-not-curated"};
    const auto res = resolve_energies(q, EngineRun{});
    CHECK(res[1].species_id == "mol-not-curated");
    CHECK(!res[1].energy_kj_per_mol.known());
    CHECK(res[1].origin.find("unknown kept") != std::string::npos);
}

TEST_CASE(local_probe_reports_explicit_states) {
    const auto st = probe_local_engines();
    CHECK(st.size() == 5);
    // RDKit on this host: compiled adapter flag (OSP_WITH_RDKIT off => absent).
    for (const auto& s : st) {
        if (s.kind == EngineKind::Tblite)
            CHECK(s.availability == EngineAvailability::NotProbed);
        if (s.kind == EngineKind::Rdkit)
            CHECK(s.availability == EngineAvailability::Available ||
                  s.availability == EngineAvailability::NotInstalled);
        CHECK(!s.probe_detail.empty());
    }
    CHECK(std::string(engine_probe_provenance()).find("PATH lookup") !=
          std::string::npos);
}
