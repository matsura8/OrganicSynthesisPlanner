// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cmath>
#include <limits>

#include "core/osp/fixtures.hpp"
#include "core/osp/ranking.hpp"
#include "test_framework.hpp"

using namespace osp;

static RankingRequest req(Objective o, bool safer = false) {
    RankingRequest r;
    r.primary = o;
    r.prefer_safer_reagents = safer;
    return r;
}

TEST_CASE(fixtures_validate_clean) {
    const Dataset ds = make_synthetic_dataset();
    const auto ds_issues = validate_dataset(ds);
    CHECK_EQ(ds_issues.size(), 0u);
    // The molecule set intentionally contains one Unknown-stereo molecule,
    // which must be reported (kept explicit) rather than rejected.
    const auto mol_issues = validate_molecules(ds.molecules);
    bool unknown_reported = false;
    for (const auto& i : mol_issues)
        if (i.molecule_id == "mol-target") unknown_reported = true;
    CHECK(unknown_reported);
}

TEST_CASE(cost_objective_orders_known_before_unknown) {
    const Dataset ds = make_synthetic_dataset();
    const auto res = rank_routes(ds, "mol-target", req(Objective::ReagentCost));
    CHECK(!res.ranked.empty());
    // route-a and route-d (cost 12.50+9.99=22.49) beat route-b (87+4.25+9.99).
    CHECK_EQ(res.ranked.front().route_id, "route-a");
    const auto it = std::find_if(res.ranked.begin(), res.ranked.end(),
                                 [](const RankedRoute& r) { return r.route_id == "route-b"; });
    const auto uc = std::find_if(res.ranked.begin(), res.ranked.end(),
                                 [](const RankedRoute& r) { return r.route_id == "route-c"; });
    CHECK(it != res.ranked.end());
    CHECK(uc != res.ranked.end());
    CHECK(it < uc);  // unknown cost sorts last, never zero-filled
    CHECK(!uc->facts.total_cost_usd.known());
    CHECK(uc->facts.unknown_cost_fields == 1);
}

TEST_CASE(energy_objective_orders_routes) {
    const Dataset ds = make_synthetic_dataset();
    const auto res = rank_routes(ds, "mol-target", req(Objective::Energy));
    // route-a/d energy 42+65=107 < route-b 38+65=103? no: 103 < 107.
    CHECK_EQ(res.ranked.front().route_id, "route-b");
    const auto uc = std::find_if(res.ranked.begin(), res.ranked.end(),
                                 [](const RankedRoute& r) { return r.route_id == "route-c"; });
    CHECK(uc != res.ranked.end());
    CHECK(!uc->facts.total_energy_kj.known());  // unknown energy sorts last
    CHECK(uc->facts.unknown_energy_fields == 1);
}

TEST_CASE(step_count_objective_and_scoping) {
    const Dataset ds = make_synthetic_dataset();
    const auto res = rank_routes(ds, "mol-other-target", req(Objective::StepCount));
    CHECK_EQ(res.ranked.size(), 1u);
    CHECK_EQ(res.ranked.front().route_id, "route-e");
    CHECK_EQ(res.ranked.front().facts.step_count, 1);
}

TEST_CASE(ties_are_detected_and_broken_by_route_id) {
    const Dataset ds = make_synthetic_dataset();
    const auto res = rank_routes(ds, "mol-target", req(Objective::StepCount));
    CHECK(res.ties_present);  // route-a and route-d are identical in facts
    const auto a = std::find_if(res.ranked.begin(), res.ranked.end(),
                                [](const RankedRoute& r) { return r.route_id == "route-a"; });
    const auto d = std::find_if(res.ranked.begin(), res.ranked.end(),
                                [](const RankedRoute& r) { return r.route_id == "route-d"; });
    CHECK(a != res.ranked.end());
    CHECK(d != res.ranked.end());
    CHECK(a < d);  // deterministic tie-break on route id
}

TEST_CASE(safer_reagents_filter_is_data_driven_and_reports_no_eligible) {
    const Dataset ds = make_synthetic_dataset();
    const auto unfiltered = rank_routes(ds, "mol-target", req(Objective::ReagentCost));
    const auto filtered = rank_routes(ds, "mol-target", req(Objective::ReagentCost, true));
    bool has_unknown = false;
    int expected_exclusions = 0;
    for (const auto& route : unfiltered.ranked) {
        const auto& facts = route.facts;
        if (facts.unknown_hazard_reagents > 0) has_unknown = true;
        if (facts.any_caution_hazard || facts.unknown_hazard_reagents > 0)
            ++expected_exclusions;
    }
    CHECK(has_unknown);
    CHECK_EQ(filtered.filtered_out_count, expected_exclusions);
    CHECK_EQ(filtered.ranked.size() + expected_exclusions, unfiltered.ranked.size());
    for (const auto& route : filtered.ranked) {
        CHECK(!route.facts.any_caution_hazard);
        CHECK_EQ(route.facts.unknown_hazard_reagents, 0);
    }

    // A target whose only route uses a caution reagent -> explicit empty case.
    Dataset ds2 = make_synthetic_dataset();
    ds2.routes.push_back(Route{"route-f", "only-caution route",
                               {"st-esterify-alt", "st-coupling"}, "mol-target"});
    // Remove all non-caution routes for a synthetic empty scenario:
    Dataset ds3;
    ds3.name = "empty-scenario";
    ds3.provenance = ds2.provenance;
    ds3.molecules = ds2.molecules;
    ds3.reagents = ds2.reagents;
    ds3.steps = ds2.steps;
    ds3.routes = {ds2.routes.back()};  // route-f only
    const auto empty = rank_routes(ds3, "mol-target", req(Objective::ReagentCost, true));
    CHECK(empty.ranked.empty());
    CHECK_EQ(static_cast<int>(empty.empty_reason),
             static_cast<int>(NoRouteReason::FilteredOut));
}

TEST_CASE(parse_objective_accepts_all_names_and_rejects_garbage) {
    CHECK(parse_objective("reagent-cost") == Objective::ReagentCost);
    CHECK(parse_objective("energy") == Objective::Energy);
    CHECK(parse_objective("step-count") == Objective::StepCount);
    CHECK(parse_objective("safer-reagents") == Objective::SaferReagents);
    CHECK(!parse_objective("nonsense").has_value());
}

// Code review 2026-11-29: a NaN cost must rank as unknown (last), never
// break the sort's strict weak ordering.
TEST_CASE(nan_cost_ranks_as_unknown) {
    Dataset ds = make_synthetic_dataset();
    for (auto& r : ds.reagents)
        if (r.cost_usd_per_mol.known()) {
            r.cost_usd_per_mol.value = std::numeric_limits<double>::quiet_NaN();
            break;
        }
    const auto res = rank_routes(ds, "mol-target", req(Objective::ReagentCost));
    CHECK(!res.ranked.empty());
    bool seen_unknown = false;
    for (const auto& r : res.ranked) {
        const bool unknown = !r.facts.total_cost_usd.known() ||
                             !std::isfinite(*r.facts.total_cost_usd.value);
        if (unknown) seen_unknown = true;
        else CHECK(!seen_unknown);  // every known, finite cost comes first
    }
}
