// Organic Synthesis Planner - batch utility and cost accounting checks.
// SPDX-License-Identifier: Apache-2.0
//
// OSP-APP-06 through normal entry points: units, energetics (barrier vs
// enthalpy separation), yields, separation energies, material balances,
// yield-scaled costs, completed utilities (heat/cooling/separation), route
// accounting aggregates, compare_routes() integration and deterministic CSV
// exports. Offline, CPU-only, synthetic low-risk educational fixtures only.
#include <cmath>
#include <string>
#include <vector>

#include "core/osp/accounting.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/route_compare.hpp"
#include "core/osp/search_fixtures.hpp"
#include "core/osp/step_evidence.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

SearchRoute one_step_route(const std::string& id, const std::string& tpl,
                            const std::string& scope,
                            const std::string& product,
                            const std::vector<std::string>& reactants,
                            int depth = 0) {
    SearchRoute r;
    r.id = id;
    r.target_molecule_id = product;
    SearchStep s;
    s.template_id = tpl;
    s.template_name = "test " + tpl;
    s.scope = scope;
    s.review_ref = "review:test#" + tpl;
    s.product_molecule_id = product;
    s.reactant_molecule_ids = reactants;
    s.depth = depth;
    r.steps.push_back(s);
    r.leaf_molecule_ids = reactants;
    return r;
}

SearchRoute two_step_route() {
    // Mirrors the approved T1+T3 chain: T1 final (target), T3 upstream.
    SearchRoute r;
    r.id = "r-demo";
    r.target_molecule_id = "mol-target";
    SearchStep t1;
    t1.template_id = "tpl-T1";
    t1.template_name = "Demo acylation";
    t1.scope = "acyl-transfer";
    t1.review_ref = "review:test#T1";
    t1.product_molecule_id = "mol-target";
    t1.reactant_molecule_ids = {"mol-intermediate", "mol-sm-b"};
    t1.reagent_ids = {"rg-cat-cheap"};
    t1.depth = 0;
    SearchStep t3;
    t3.template_id = "tpl-T3";
    t3.template_name = "Demo esterification";
    t3.scope = "acyl-transfer";
    t3.review_ref = "review:test#T3";
    t3.product_molecule_id = "mol-intermediate";
    t3.reactant_molecule_ids = {"mol-sm-a"};
    t3.reagent_ids = {"rg-cat-cheap"};
    t3.depth = 1;
    r.steps.push_back(t1);
    r.steps.push_back(t3);
    r.leaf_molecule_ids = {"mol-sm-a", "mol-sm-b"};
    return r;
}

bool has_issue(const std::vector<ValidationIssue>& issues,
               const std::string& owner, const std::string& fragment) {
    for (const auto& i : issues)
        if (i.molecule_id == owner &&
            i.message.find(fragment) != std::string::npos)
            return true;
    return false;
}

}  // namespace

TEST_CASE(accounting_units_convert_and_reject) {
    CHECK(is_supported_batch_energy_unit("kJ"));
    CHECK(is_supported_batch_energy_unit("kWh"));
    CHECK(!is_supported_batch_energy_unit("furlongs"));
    CHECK(std::fabs(*convert_batch_energy_to_kj(1.0, "kWh") - 3600.0) < 1e-9);
    CHECK(std::fabs(*convert_batch_energy_to_kj(1000.0, "J") - 1.0) < 1e-9);
    CHECK(std::fabs(*convert_batch_energy_to_kj(1.0, "kcal") - 4.184) < 1e-9);
    CHECK(!convert_batch_energy_to_kj(1.0, "furlongs").has_value());

    CHECK(is_supported_power_unit("kW"));
    CHECK(std::fabs(*convert_power_to_kw(500.0, "W") - 0.5) < 1e-9);
    CHECK(!convert_power_to_kw(1.0, "hp").has_value());

    CHECK(is_supported_amount_unit("mmol"));
    CHECK(std::fabs(*convert_amount_to_mol(2500.0, "mmol") - 2.5) < 1e-9);
    CHECK(!convert_amount_to_mol(1.0, "gallon").has_value());

    CHECK(is_supported_temp_unit("K"));
    CHECK(std::fabs(*convert_temp_to_c(298.15, "K") - 25.0) < 1e-9);
    CHECK(!convert_temp_to_c(0.0, "F").has_value());

    CHECK(is_supported_time_unit("min"));
    CHECK(std::fabs(*convert_time_to_h(30.0, "min") - 0.5) < 1e-9);
    CHECK(std::fabs(*convert_time_to_h(7200.0, "s") - 2.0) < 1e-9);
    CHECK(!convert_time_to_h(1.0, "fortnight").has_value());
}

TEST_CASE(accounting_boards_validate_and_reject_bad_rows) {
    CHECK(validate_energetics_board(make_demo_energetics_board()).empty());
    CHECK(validate_yield_board(make_demo_yield_board()).empty());
    CHECK(validate_separation_energy_board(
              make_demo_separation_energy_board())
              .empty());

    EnergeticsBoard eb = make_demo_energetics_board();
    eb.rows.push_back(eb.rows.front());  // duplicate
    CHECK(has_issue(validate_energetics_board(eb), "tpl-T1", "duplicate"));
    eb = make_demo_energetics_board();
    eb.rows[0].barrier_kj_per_mol.value = -5.0;  // negative barrier
    CHECK(has_issue(validate_energetics_board(eb), "tpl-T1", "barrier"));

    YieldBoard yb = make_demo_yield_board();
    yb.rows[0].yield_fraction.value = 1.50;  // > 1
    CHECK(has_issue(validate_yield_board(yb), "tpl-T1", "yield"));
    yb = make_demo_yield_board();
    yb.rows[0].yield_fraction.value = 0.0;  // zero
    CHECK(has_issue(validate_yield_board(yb), "tpl-T1", "yield"));

    SeparationEnergyBoard sb = make_demo_separation_energy_board();
    sb.rows[0].technique = "chromatotron";  // outside closed vocabulary
    CHECK(has_issue(validate_separation_energy_board(sb), "chromatotron",
                    "technique"));
}

TEST_CASE(accounting_energetics_known_and_unknown_paths) {
    const TemplateCorpus corpus = make_demo_corpus();
    const EnergeticsBoard board = make_demo_energetics_board();
    const SearchRoute r = two_step_route();
    const auto energ = assess_energetics(r, board, &corpus);
    CHECK(energ.size() == 2);
    CHECK(energ[0].template_id == "tpl-T1");
    CHECK(*energ[0].enthalpy_kj_per_mol.value == 42.0);
    CHECK(*energ[0].barrier_kj_per_mol.value == 85.0);
    CHECK(energ[0].record_present);
    CHECK(*energ[1].enthalpy_kj_per_mol.value == 15.5);
    CHECK(*energ[1].barrier_kj_per_mol.value == 60.0);

    // T4: record present but values unknown; corpus fallback has no energy
    // either, so both stay unknown (never zero).
    const SearchRoute t4 = one_step_route("r-t4", "tpl-T4", "acyl-transfer",
                                          "mol-intermediate", {"mol-sm-a"});
    const auto e4 = assess_energetics(t4, board, &corpus);
    CHECK(!e4[0].enthalpy_kj_per_mol.known());
    CHECK(!e4[0].barrier_kj_per_mol.known());
    CHECK(e4[0].record_present);

    // Out-of-scope template: unknown with explicit note, no fallback.
    const SearchRoute t5 = one_step_route("r-t5", "tpl-T5", "photoredox",
                                          "mol-target", {"mol-sm-a"});
    const auto e5 = assess_energetics(t5, board, &corpus);
    CHECK(!e5[0].enthalpy_kj_per_mol.known());
    CHECK(e5[0].out_of_scope);
}

TEST_CASE(accounting_barriers_never_enter_utility_totals) {
    const TemplateCorpus corpus = make_demo_corpus();
    const YieldBoard yields = make_demo_yield_board();
    const ConditionsBoard conds = make_demo_conditions_board();
    const SeparationBoard seps = make_demo_separation_board();
    const SeparationEnergyBoard sep_energy =
        make_demo_separation_energy_board();
    const Scenario sc = make_demo_scenario();
    const SearchRoute r = two_step_route();

    EnergeticsBoard a = make_demo_energetics_board();
    EnergeticsBoard b = make_demo_energetics_board();
    // Same enthalpies, wildly different barriers.
    for (auto& row : b.rows)
        if (row.barrier_kj_per_mol.known())
            row.barrier_kj_per_mol.value = 9999.0;
    const UtilityReport ua = compute_utility(r, corpus, a, yields, conds, seps,
                                             sep_energy, sc, 10.0);
    const UtilityReport ub = compute_utility(r, corpus, b, yields, conds, seps,
                                             sep_energy, sc, 10.0);
    CHECK(ua.total_energy_kj.known() && ub.total_energy_kj.known());
    CHECK(*ua.total_energy_kj.value == *ub.total_energy_kj.value);
    CHECK(*ua.heat_added_kj.value == *ub.heat_added_kj.value);
    CHECK(*ua.heat_removed_kj.value == *ub.heat_removed_kj.value);
    CHECK(*ua.peak_cooling_kw.value == *ub.peak_cooling_kw.value);
    // Barriers are still reported per step (separate, visible).
    CHECK(*ua.steps[0].barrier_kj_per_mol.value == 85.0);
    CHECK(*ub.steps[0].barrier_kj_per_mol.value == 9999.0);

    // Unknown barriers do not affect duties either.
    EnergeticsBoard c = make_demo_energetics_board();
    for (auto& row : c.rows) row.barrier_kj_per_mol.value.reset();
    const UtilityReport uc = compute_utility(r, corpus, c, yields, conds, seps,
                                             sep_energy, sc, 10.0);
    CHECK(*uc.total_energy_kj.value == *ua.total_energy_kj.value);
    CHECK(!uc.steps[0].barrier_kj_per_mol.known());
}

TEST_CASE(accounting_material_scales_through_yields) {
    const YieldBoard yields = make_demo_yield_board();
    const SearchRoute r = two_step_route();
    const MaterialBalance m = compute_material_balance(r, yields, 10.0);
    CHECK(m.steps.size() == 2);
    // T1 final: 10 mol product, 0.85 yield -> 11.7647 per reactant.
    CHECK(std::fabs(*m.steps[0].product_mol.value - 10.0) < 1e-9);
    CHECK(std::fabs(*m.steps[0].reactant_mol_each.value - 10.0 / 0.85) <
          1e-9);
    // T3 upstream: 11.7647 product, 0.90 yield -> 13.0719 SM-A.
    CHECK(std::fabs(*m.steps[1].product_mol.value - 10.0 / 0.85) < 1e-9);
    CHECK(std::fabs(*m.steps[1].reactant_mol_each.value -
                    10.0 / 0.85 / 0.90) < 1e-9);
    CHECK(std::fabs(*m.overall_yield.value - 0.85 * 0.90) < 1e-12);
    const double expect_feed = 10.0 / 0.85 / 0.90 + 10.0 / 0.85;
    CHECK(std::fabs(*m.total_feedstock_mol.value - expect_feed) < 1e-9);
    CHECK(m.unknown_fields == 0);
    // Determinism: same inputs -> identical requirements.
    const MaterialBalance m2 = compute_material_balance(r, yields, 10.0);
    CHECK(*m2.total_feedstock_mol.value == *m.total_feedstock_mol.value);
}

TEST_CASE(accounting_material_unknown_yield_propagates) {
    const YieldBoard yields = make_demo_yield_board();
    // T4 carries an unknown yield: upstream requirements stay unknown.
    SearchRoute r;
    r.id = "r-t4chain";
    r.target_molecule_id = "mol-target";
    SearchStep t1;
    t1.template_id = "tpl-T1";
    t1.scope = "acyl-transfer";
    t1.product_molecule_id = "mol-target";
    t1.reactant_molecule_ids = {"mol-intermediate", "mol-sm-b"};
    t1.depth = 0;
    SearchStep t4;
    t4.template_id = "tpl-T4";
    t4.scope = "acyl-transfer";
    t4.product_molecule_id = "mol-intermediate";
    t4.reactant_molecule_ids = {"mol-sm-a"};
    t4.depth = 1;
    r.steps = {t1, t4};
    const MaterialBalance m = compute_material_balance(r, yields, 10.0);
    CHECK(m.steps[0].reactant_mol_each.known());  // T1 yield known
    CHECK(!m.steps[1].reactant_mol_each.known());  // T4 yield unknown
    CHECK(!m.overall_yield.known());
    CHECK(!m.total_feedstock_mol.known());
    CHECK(m.unknown_fields >= 1);
    CHECK(!m.notes.empty());
}

TEST_CASE(accounting_material_rejects_non_positive_scale) {
    const YieldBoard yields = make_demo_yield_board();
    const MaterialBalance m =
        compute_material_balance(two_step_route(), yields, 0.0);
    CHECK(!m.overall_yield.known());
    CHECK(!m.total_feedstock_mol.known());
    CHECK(!m.notes.empty());
}

TEST_CASE(accounting_scaled_costs_use_material_moles) {
    const Dataset ds = make_synthetic_dataset();
    const Inventory inv = make_demo_inventory();
    const YieldBoard yields = make_demo_yield_board();
    const SearchRoute r = two_step_route();
    const MaterialBalance m = compute_material_balance(r, yields, 10.0);
    const CostReport c = compute_scaled_costs(r, ds, inv, m);
    CHECK(c.steps.size() == 2);
    // Reagents: 12.50/mol catalytic stand-in at 1 mol per mol product.
    CHECK(std::fabs(*c.steps[0].step_reagent_cost_usd.value - 12.50 * 10.0) <
          1e-9);
    CHECK(std::fabs(*c.steps[1].step_reagent_cost_usd.value -
                    12.50 * 10.0 / 0.85) < 1e-9);
    // Feedstocks: SM-A 1.20, SM-B 3.75 scaled by required moles.
    double leaf_sum = 0.0;
    for (const auto& leaf : c.leaves) leaf_sum += *leaf.cost_usd.value;
    const double expect_leaf =
        1.20 * 10.0 / 0.85 / 0.90 + 3.75 * 10.0 / 0.85;
    CHECK(std::fabs(leaf_sum - expect_leaf) < 1e-9);
    CHECK(std::fabs(*c.total_cost_usd.value -
                    (*c.total_reagent_cost_usd.value + expect_leaf)) < 1e-9);
    CHECK(c.unknown_fields == 0);
}

TEST_CASE(accounting_scaled_costs_unknowns_stay_visible) {
    const Dataset ds = make_synthetic_dataset();
    const Inventory inv = make_demo_inventory();
    const YieldBoard yields = make_demo_yield_board();
    // Unknown-yield chain: reagent costs for the unknown-moles step and the
    // feedstock total stay unknown, never zero.
    SearchRoute r;
    r.id = "r-unk";
    r.target_molecule_id = "mol-target";
    SearchStep t1;
    t1.template_id = "tpl-T1";
    t1.scope = "acyl-transfer";
    t1.product_molecule_id = "mol-target";
    t1.reactant_molecule_ids = {"mol-intermediate", "mol-sm-b"};
    t1.reagent_ids = {"rg-cat-cheap"};
    t1.depth = 0;
    SearchStep t4;
    t4.template_id = "tpl-T4";
    t4.scope = "acyl-transfer";
    t4.product_molecule_id = "mol-intermediate";
    t4.reactant_molecule_ids = {"mol-sm-a"};
    t4.reagent_ids = {"rg-base-unknown-hazard"};
    t4.depth = 1;
    r.steps = {t1, t4};
    r.leaf_molecule_ids = {"mol-sm-a", "mol-sm-b"};
    const MaterialBalance m = compute_material_balance(r, yields, 10.0);
    const CostReport c = compute_scaled_costs(r, ds, inv, m);
    CHECK(!c.total_cost_usd.known());
    CHECK(!c.total_feedstock_cost_usd.known());
    CHECK(c.unknown_fields >= 1);
}

TEST_CASE(accounting_utility_heat_cooling_and_separation) {
    const TemplateCorpus corpus = make_demo_corpus();
    const EnergeticsBoard energetics = make_demo_energetics_board();
    const YieldBoard yields = make_demo_yield_board();
    const ConditionsBoard conds = make_demo_conditions_board();
    const SeparationBoard seps = make_demo_separation_board();
    const SeparationEnergyBoard sep_energy =
        make_demo_separation_energy_board();
    const Scenario sc = make_demo_scenario();
    const SearchRoute r = two_step_route();
    const UtilityReport u = compute_utility(r, corpus, energetics, yields,
                                            conds, seps, sep_energy, sc, 10.0);
    CHECK(u.steps.size() == 2);
    // Sensible 6 kJ/mol: T1 60 kJ at 10 mol, T3 70.588 at 11.7647 mol.
    CHECK(std::fabs(*u.steps[0].heat_added_kj.value - 60.0) < 1e-9);
    CHECK(std::fabs(*u.steps[1].heat_added_kj.value -
                    6.0 * 10.0 / 0.85) < 1e-9);
    // Endothermic demo steps: no removal, no cooling electricity.
    CHECK(*u.steps[0].heat_removed_kj.value == 0.0);
    CHECK(*u.steps[0].cooling_electricity_kwh.value == 0.0);
    // Separation choices: T1 lc (feasible beats limited), T3 distillation
    // (both feasible, lower kJ-equivalent wins).
    CHECK(u.steps[0].separation_technique == "lc");
    CHECK(u.steps[1].separation_technique == "distillation");
    CHECK(u.separation_kj.known() && u.separation_kwh.known());
    CHECK(u.total_energy_kj.known() && u.total_purchased_kwh.known());
    CHECK(!u.assumptions.empty());
    CHECK(u.base_thermal.scenario_name == "demo-scenario-v1");
}

TEST_CASE(accounting_utility_exothermic_uses_hold_times_and_cop) {
    const TemplateCorpus corpus = make_demo_corpus();
    EnergeticsBoard energetics = make_demo_energetics_board();
    // Exothermic override via the board: T1 -100 kJ/mol.
    for (auto& row : energetics.rows)
        if (row.template_id == "tpl-T1")
            row.enthalpy_kj_per_mol.value = -100.0;
    const YieldBoard yields = make_demo_yield_board();
    const ConditionsBoard conds = make_demo_conditions_board();
    const SeparationBoard seps = make_demo_separation_board();
    const SeparationEnergyBoard sep_energy =
        make_demo_separation_energy_board();
    Scenario sc = make_demo_scenario();
    sc.cooling_cop = 2.0;
    const SearchRoute r = two_step_route();
    const UtilityReport u = compute_utility(r, corpus, energetics, yields,
                                            conds, seps, sep_energy, sc, 10.0);
    // T1: 100*10*1.10 = 1100 kJ removed; hold 2 h from conditions.
    CHECK(std::fabs(*u.steps[0].heat_removed_kj.value - 1100.0) < 1e-9);
    CHECK(std::fabs(*u.steps[0].peak_cooling_kw.value - 1100.0 / 7200.0) <
          1e-12);
    CHECK(std::fabs(*u.steps[0].cooling_electricity_kwh.value -
                    1100.0 / 2.0 / 3600.0) < 1e-12);
    // T3 stays endothermic: removal 0 even with the T1 exotherm present.
    CHECK(*u.steps[1].heat_removed_kj.value == 0.0);
}

TEST_CASE(accounting_utility_unknowns_and_unsupported_separation) {
    const TemplateCorpus corpus = make_demo_corpus();
    const EnergeticsBoard energetics = make_demo_energetics_board();
    const YieldBoard yields = make_demo_yield_board();
    const ConditionsBoard conds = make_demo_conditions_board();
    const SeparationEnergyBoard sep_energy =
        make_demo_separation_energy_board();
    const Scenario sc = make_demo_scenario();
    // T4: enthalpy unknown, yield unknown, separation gaps unknown.
    const SearchRoute t4 = one_step_route("r-t4", "tpl-T4", "acyl-transfer",
                                          "mol-intermediate", {"mol-sm-a"});
    const SeparationBoard seps = make_demo_separation_board();
    const UtilityReport u = compute_utility(t4, corpus, energetics, yields,
                                            conds, seps, sep_energy, sc, 10.0);
    CHECK(!u.steps[0].heat_added_kj.known());
    CHECK(!u.steps[0].separation_kj.known());
    CHECK(u.steps[0].separation_technique == "none");
    CHECK(!u.total_energy_kj.known());
    CHECK(!u.total_purchased_kwh.known());
    CHECK(u.unknown_fields >= 1);
}

TEST_CASE(accounting_scaled_heat_matches_thermal_at_unit_yield) {
    // With unit yields and target == batch, yield-scaled sensible duties
    // equal the legacy unscaled thermal duties (separation stays per-step
    // and is not compared here).
    const TemplateCorpus corpus = make_demo_corpus();
    const EnergeticsBoard energetics = make_demo_energetics_board();
    YieldBoard yields = make_demo_yield_board();
    for (auto& row : yields.rows)
        if (row.yield_fraction.known()) row.yield_fraction.value = 1.0;
    const ConditionsBoard conds = make_demo_conditions_board();
    const SeparationBoard seps = make_demo_separation_board();
    const SeparationEnergyBoard sep_energy =
        make_demo_separation_energy_board();
    const Scenario sc = make_demo_scenario();
    const SearchRoute r = two_step_route();
    const UtilityReport u = compute_utility(r, corpus, energetics, yields,
                                            conds, seps, sep_energy, sc,
                                            sc.batch_mol);
    CHECK(u.heat_added_kj.known());
    CHECK(u.base_thermal.heat_added_kj.known());
    CHECK(std::fabs(*u.heat_added_kj.value -
                    *u.base_thermal.heat_added_kj.value) < 1e-9);
}

TEST_CASE(accounting_compare_routes_integration) {
    SearchBounds bounds;
    bounds.max_depth = 4;
    bounds.max_expansions = 50;
    bounds.max_frontier = 32;
    bounds.max_routes = 16;
    SearchOptions opt;
    const RouteComparison cmp = compare_routes("mol-target", bounds, opt);
    CHECK(!cmp.abstention.abstained);
    CHECK(!cmp.compared.empty());
    CHECK(cmp.provenance.find("energetics") != std::string::npos);
    CHECK(cmp.provenance.find("yields") != std::string::npos);
    CHECK(cmp.provenance.find("sep-energy") != std::string::npos);
    bool saw_complete = false;
    bool saw_unknown = false;
    for (const auto& cr : cmp.compared) {
        CHECK(cr.accounting.route_id == cr.route.id);
        CHECK(!cr.accounting.assumptions.empty());
        CHECK(cr.accounting.target_mol == cmp.scenario.batch_mol);
        bool uses_t4 = false;
        for (const auto& s : cr.route.steps)
            if (s.template_id == "tpl-T4") uses_t4 = true;
        if (uses_t4) {
            CHECK(!cr.accounting.material.overall_yield.known());
            CHECK(!cr.accounting.costs.total_cost_usd.known());
            CHECK(!cr.accounting.utility.total_energy_kj.known());
            saw_unknown = true;
        } else {
            CHECK(cr.accounting.material.overall_yield.known());
            CHECK(cr.accounting.costs.total_cost_usd.known());
            CHECK(cr.accounting.utility.total_energy_kj.known());
            CHECK(accounting_complete(cr.accounting));
            saw_complete = true;
        }
        // Barriers are reported but never zero-filled into duties.
        for (const auto& e : cr.accounting.energetics) {
            const std::string fmt = format_energetics(e);
            CHECK(fmt.find("separate from utilities") != std::string::npos);
        }
    }
    CHECK(saw_complete && saw_unknown);
    // Determinism: same query -> identical accounting totals.
    const RouteComparison cmp2 = compare_routes("mol-target", bounds, opt);
    CHECK(cmp2.compared.size() == cmp.compared.size());
    for (std::size_t i = 0; i < cmp.compared.size(); ++i) {
        const auto& a = cmp.compared[i].accounting;
        const auto& b = cmp2.compared[i].accounting;
        CHECK(a.utility.total_energy_kj.known() ==
              b.utility.total_energy_kj.known());
        if (a.utility.total_energy_kj.known())
            CHECK(*a.utility.total_energy_kj.value ==
                  *b.utility.total_energy_kj.value);
    }
}

TEST_CASE(accounting_csv_exports_deterministic_and_explicit) {
    SearchBounds bounds;
    SearchOptions opt;
    const RouteComparison cmp = compare_routes("mol-target", bounds, opt);
    CHECK(!cmp.compared.empty());
    std::vector<RouteAccounting> rows;
    for (const auto& cr : cmp.compared) rows.push_back(cr.accounting);
    const std::string csv1 =
        export_accounting_csv(rows, cmp.provenance, cmp.scenario);
    const std::string csv2 =
        export_accounting_csv(rows, cmp.provenance, cmp.scenario);
    CHECK(csv1 == csv2);  // byte-stable
    CHECK(csv1.find("accounting-export v1") != std::string::npos);
    CHECK(csv1.find(accounting_csv_header()) != std::string::npos);
    CHECK(csv1.find("unknown") != std::string::npos);  // T4 routes explicit
    CHECK(csv1.find("# assumptions=") != std::string::npos);
    CHECK(csv1.find("kWh") != std::string::npos);  // units documented

    const std::string step1 =
        export_step_accounting_csv(rows, cmp.provenance, cmp.scenario);
    const std::string step2 =
        export_step_accounting_csv(rows, cmp.provenance, cmp.scenario);
    CHECK(step1 == step2);
    CHECK(step1.find(accounting_step_csv_header()) != std::string::npos);
    CHECK(step1.find("barrier_kj_per_mol") != std::string::npos);
    CHECK(step1.find("separation_technique") != std::string::npos);

    // Route-id order is stable regardless of input order.
    std::vector<RouteAccounting> reversed = rows;
    // Reverse by hand (no <algorithm> reverse dependency assumed here).
    for (std::size_t i = 0; i < reversed.size() / 2; ++i) {
        const RouteAccounting tmp = reversed[i];
        reversed[i] = reversed[reversed.size() - 1 - i];
        reversed[reversed.size() - 1 - i] = tmp;
    }
    CHECK(export_accounting_csv(reversed, cmp.provenance, cmp.scenario) ==
          csv1);
}

TEST_CASE(accounting_formatters_keep_unknowns_explicit) {
    const TriValue<double> unk_mol{std::nullopt, "fixture:test"};
    const TriValue<double> known_mol{2.5, "fixture:test"};
    CHECK(format_amount_mol(unk_mol) == "<unknown>");
    CHECK(format_amount_mol(known_mol).find("mol") != std::string::npos);
    CHECK(format_yield(unk_mol) == "<unknown>");
    CHECK(format_yield(known_mol).find("%") != std::string::npos);
    CHECK(format_assumptions({}).find("no assumptions") != std::string::npos);
    CHECK(format_assumptions({"a", "b"}).find("[1] a") != std::string::npos);

    SearchBounds bounds;
    SearchOptions opt;
    const RouteComparison cmp = compare_routes("mol-target", bounds, opt);
    CHECK(!cmp.compared.empty());
    const std::string row_fmt =
        format_accounting(cmp.compared.front().accounting);
    CHECK(row_fmt.find("target=") != std::string::npos);
    CHECK(row_fmt.find("yield=") != std::string::npos);
    const std::string util_fmt =
        format_utility(cmp.compared.front().accounting.utility);
    CHECK(util_fmt.find("demo-scenario-v1") != std::string::npos);
}
