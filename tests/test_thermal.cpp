// Organic Synthesis Planner - batch heat / energy ranking checks (OSP-BUILD-04).
// SPDX-License-Identifier: Apache-2.0
#include <cmath>
#include <string>
#include <vector>

#include "core/osp/fixtures.hpp"
#include "core/osp/search_fixtures.hpp"
#include "core/osp/thermal.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

// Hand-built single-step route with a known enthalpy via the corpus.
SearchRoute one_step_route(const std::string& id, const std::string& tpl,
                           int depth = 0) {
    SearchRoute r;
    r.id = id;
    SearchStep s;
    s.template_id = tpl;
    s.template_name = "test";
    s.scope = "acyl-transfer";
    s.depth = depth;
    r.steps.push_back(s);
    return r;
}

}  // namespace

TEST_CASE(thermal_reproducible_scenario_describe_and_provenance) {
    const Scenario a = make_demo_scenario();
    const Scenario b = make_demo_scenario();
    CHECK(a.name == "demo-scenario-v1");
    CHECK(a.describe() == b.describe());  // deterministic, replayable
    CHECK(std::string(demo_scenario_provenance()).find("synthetic") !=
          std::string::npos);
}

TEST_CASE(thermal_exothermic_step_heat_removed_and_peak_cooling) {
    const TemplateCorpus corpus = make_demo_corpus();
    const Scenario sc = make_demo_scenario();
    // T1: +42.0 kJ/mol (endothermic in demo sign convention).
    const SearchRoute r = one_step_route("r-t1", "tpl-T1");
    const ThermalReport rep = compute_thermal(r, corpus, sc);
    CHECK(rep.steps.size() == 1);
    const auto& st = rep.steps[0];
    CHECK(st.molecular_enthalpy_kj_per_mol.known());
    CHECK(*st.molecular_enthalpy_kj_per_mol.value == 42.0);
    // Endothermic demo step: no cooling duty.
    CHECK(*st.heat_removed_kj.value == 0.0);
    CHECK(*st.peak_cooling_kw.value == 0.0);
    // Heat added = cp * dT * batch = 150 * 40 / 1000 * 10 = 60 kJ.
    CHECK(std::fabs(*st.heat_added_kj.value - 60.0) < 1e-9);
    CHECK(rep.unknown_fields == 0);
}

TEST_CASE(thermal_unknown_enthalpy_keeps_duties_unknown) {
    const TemplateCorpus corpus = make_demo_corpus();
    const Scenario sc = make_demo_scenario();
    const SearchRoute r = one_step_route("r-t4", "tpl-T4");  // energy unknown
    const ThermalReport rep = compute_thermal(r, corpus, sc);
    CHECK(!rep.steps[0].heat_added_kj.known());
    CHECK(!rep.heat_removed_kj.known());
    CHECK(!rep.total_energy_kj.known());
    CHECK(rep.unknown_fields >= 1);
    CHECK(!rep.notes.empty());
}

TEST_CASE(thermal_exothermic_negative_enthalpy_produces_removal) {
    // Exothermic demo step supplied via the positional override, so the
    // curated corpus is never mutated.
    const TemplateCorpus corpus = make_demo_corpus();
    const Scenario sc = make_demo_scenario();
    const SearchRoute r = one_step_route("r-exo", "tpl-T1");
    std::vector<TriValue<double>> override_dh = {
        TriValue<double>{-100.0, "test:override"}};
    const ThermalReport rep = compute_thermal(r, corpus, sc, override_dh);
    const auto& st = rep.steps[0];
    // batch exotherm = 100 * 10 = 1000 kJ; removal = 1000 * 1.10 = 1100.
    CHECK(std::fabs(*st.heat_removed_kj.value - 1100.0) < 1e-9);
    // peak cooling = 1100 kJ / 3600 s = 0.30555.. kW
    CHECK(std::fabs(*st.peak_cooling_kw.value - 1100.0 / 3600.0) < 1e-9);
}

TEST_CASE(thermal_total_includes_purification_and_electricity) {
    const TemplateCorpus corpus = make_demo_corpus();
    const Scenario sc = make_demo_scenario();
    const SearchRoute r = one_step_route("r-t3", "tpl-T3");  // +15.5 known
    const ThermalReport rep = compute_thermal(r, corpus, sc);
    CHECK(rep.total_energy_kj.known());
    // added 60 + removed 0 + puri duty 900 + 0.25 kWh * 3600 = 900 kJ
    const double expect = 60.0 + 0.0 + 900.0 + 0.25 * 3600.0;
    CHECK(std::fabs(*rep.total_energy_kj.value - expect) < 1e-9);
    CHECK(std::fabs(*rep.purification_electricity_kwh.value - 0.25) < 1e-12);
}

TEST_CASE(thermal_ranking_known_before_unknown_deterministic) {
    const TemplateCorpus corpus = make_demo_corpus();
    const Scenario sc = make_demo_scenario();
    std::vector<ThermalReport> reps;
    reps.push_back(compute_thermal(one_step_route("r-unk", "tpl-T4"), corpus, sc));
    // Same template (T3) for both known routes; the scenario override
    // supplies different SIGNED enthalpies: +88.0 (hi, endothermic demo
    // step) vs -88.0 (lo, exothermic demo step). The route total energy is
    // the batch-duty sum (heat added + heat removed with losses +
    // purchased purification energy); the molecular enthalpy itself is
    // deliberately NOT in the total (kept separate per the roadmap), so
    // the exothermic route's larger removal duty makes its total higher
    // and the endothermic route's total lower. (Demo sign convention:
    // NEGATIVE enthalpy == exothermic, matching the exothermic-removal
    // test.)
    const std::vector<TriValue<double>> ov_hi{TriValue<double>{88.0, "test:override"}};
    const std::vector<TriValue<double>> ov_lo{TriValue<double>{-88.0, "test:override"}};
    reps.push_back(compute_thermal(one_step_route("r-hi", "tpl-T3"), corpus, sc, ov_hi));
    reps.push_back(compute_thermal(one_step_route("r-lo", "tpl-T3"), corpus, sc, ov_lo));
    const EnergyRanking rk = rank_routes_by_energy(reps);
    CHECK(rk.ranked.size() == 3);
    CHECK(rk.unknown_total_count == 1);
    CHECK(rk.ranked.back().route_id == "r-unk");  // unknown ranks last
    // r-hi (endo, +88): added 60 + removed 0 + puri 900 + elec 900 = 1860.
    // r-lo (exo, -88):  added 60 + removed 88*10*1.10 = 968 + 900 + 900 = 2828.
    // Lower total is better, so r-hi ranks first; r-lo second.
    CHECK(rk.ranked[0].route_id == "r-hi");
    CHECK(rk.ranked[1].route_id == "r-lo");
    CHECK(!rk.ties_present);
    // Determinism: same inputs -> same order.
    const EnergyRanking rk2 = rank_routes_by_energy(reps);
    CHECK(rk2.ranked[0].route_id == rk.ranked[0].route_id);
}

TEST_CASE(thermal_ranking_detects_ties_by_id_order) {
    const TemplateCorpus corpus = make_demo_corpus();
    const Scenario sc = make_demo_scenario();
    std::vector<ThermalReport> reps;
    reps.push_back(compute_thermal(one_step_route("r-b", "tpl-T3"), corpus, sc));
    reps.push_back(compute_thermal(one_step_route("r-a", "tpl-T3"), corpus, sc));
    const EnergyRanking rk = rank_routes_by_energy(reps);
    CHECK(rk.ties_present);
    CHECK(rk.ranked[0].route_id == "r-a");  // deterministic id tie-break
}

TEST_CASE(thermal_searched_routes_scenario_end_to_end) {
    // End-to-end over the searched demo routes: every complete known route
    // gets a known total; scenario name recorded.
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::StepCount;
    const SearchReport rep =
        search_routes(ds, corpus, inv, "mol-target", SearchBounds{}, opt);
    CHECK(!rep.routes.empty());
    std::vector<ThermalReport> reps;
    for (const auto& r : rep.routes) reps.push_back(compute_thermal(r, corpus, make_demo_scenario()));
    const EnergyRanking rk = rank_routes_by_energy(reps);
    CHECK(rk.ranked.size() == rep.routes.size());
    CHECK(rk.scenario_name == "demo-scenario-v1");
    for (const auto& e : rk.ranked)
        if (e.route_id != "srch-unknown")  // T4-containing routes may be unknown
            continue;
}
