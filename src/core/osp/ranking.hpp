// Organic Synthesis Planner - route ranking (first draft).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/route.hpp"

namespace osp {

// User-selectable ranking objectives. All four are always computed and shown;
// the selection only controls the primary sort key.
enum class Objective : std::uint8_t {
    ReagentCost,   // lower total reagent cost is better
    Energy,        // lower total energy is better
    StepCount,     // fewer steps is better
    SaferReagents, // fewer caution/unknown-hazard reagents is better
};

[[nodiscard]] constexpr std::string_view to_string(Objective o) noexcept {
    switch (o) {
        case Objective::ReagentCost:   return "reagent-cost";
        case Objective::Energy:        return "energy";
        case Objective::StepCount:     return "step-count";
        case Objective::SaferReagents: return "safer-reagents";
    }
    return "invalid";
}

// Parses an objective name; returns nullopt for unknown input.
[[nodiscard]] std::optional<Objective> parse_objective(std::string_view name) noexcept;

// Ranking request. `prefer_safer_reagents` is a data-driven filter: when set,
// routes containing any reagent whose hazard status is ScreenedCaution are
// excluded. Reagents with Unknown hazard are NOT excluded by the filter -
// they stay visible with their unknown status reported, because absence of a
// hazard record is not evidence of safety.
struct RankingRequest {
    Objective primary{Objective::ReagentCost};
    bool prefer_safer_reagents{false};
};

struct RankedRoute {
    std::string route_id;
    std::string route_name;
    RouteFacts facts;
    int unknown_objective_fields{0};  // cost+energy unknowns, for display
};

enum class NoRouteReason : std::uint8_t {
    None,             // routes were ranked
    NoCandidateRoutes,// the dataset simply has no routes for this target
    FilteredOut,      // every candidate was removed by the safer-reagents filter
};

struct RankingResult {
    std::vector<RankedRoute> ranked;      // best first
    bool ties_present{false};             // true if any adjacent pair is fully tied
    NoRouteReason empty_reason{NoRouteReason::None};
    int filtered_out_count{0};            // how many routes the filter removed
};

// Ranks all routes for `target_molecule_id`.
// Ordering rules (first draft, deterministic):
//  1. primary objective ascending (better first);
//  2. routes whose primary-objective value is UNKNOWN sort last, and among
//     themselves keep the secondary order;
//  3. remaining ties break on the other objectives in fixed order
//     (cost, energy, steps, safety), then lexicographically on route id,
//     so output is stable and reproducible;
//  4. `ties_present` is set when two routes are tied on every objective.
[[nodiscard]] RankingResult rank_routes(const Dataset& ds,
                                        std::string_view target_molecule_id,
                                        const RankingRequest& req);

}  // namespace osp
