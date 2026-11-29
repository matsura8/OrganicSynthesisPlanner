// Organic Synthesis Planner - route ranking implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/ranking.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <tuple>

namespace osp {

std::optional<Objective> parse_objective(std::string_view name) noexcept {
    for (auto o : {Objective::ReagentCost, Objective::Energy,
                   Objective::StepCount, Objective::SaferReagents})
        if (name == to_string(o)) return o;
    return std::nullopt;
}

namespace {

// Deterministic total order over doubles (fixture values are finite).
[[nodiscard]] std::strong_ordering cmp_double(double a, double b) noexcept {
    if (a < b) return std::strong_ordering::less;
    if (a > b) return std::strong_ordering::greater;
    return std::strong_ordering::equal;
}

// Safety score: lower is better. Caution reagents count 2, unknown hazard
// counts 1 (visible uncertainty, not proven safe).
// A non-finite value (NaN, inf) is treated as unknown so every comparison
// below stays a strict weak ordering, as std::stable_sort requires.
[[nodiscard]] std::optional<double> finite_or_unknown(
    const TriValue<double>& t) noexcept {
    if (!t.known() || !std::isfinite(*t.value)) return std::nullopt;
    return t.value;
}

[[nodiscard]] int safety_score(const RouteFacts& f) noexcept {
    return 2 * (f.any_caution_hazard ? 1 : 0) + f.unknown_hazard_reagents;
}

// Primary-key comparison where unknown sorts last.
[[nodiscard]] std::strong_ordering primary_cmp(const RouteFacts& a,
                                               const RouteFacts& b,
                                               Objective obj) noexcept {
    auto val = [&](const RouteFacts& f) -> std::optional<double> {
        switch (obj) {
            case Objective::ReagentCost:
                return finite_or_unknown(f.total_cost_usd);
            case Objective::Energy:
                return finite_or_unknown(f.total_energy_kj);
            case Objective::StepCount:
                return static_cast<double>(f.step_count);
            case Objective::SaferReagents:
                return static_cast<double>(safety_score(f));
        }
        return std::nullopt;
    };
    const auto va = val(a), vb = val(b);
    if (!va && !vb) return std::strong_ordering::equal;
    if (!va) return std::strong_ordering::greater;  // unknown last
    if (!vb) return std::strong_ordering::less;
    return cmp_double(*va, *vb);
}

// Facts-only tuple used to detect genuine ties: identical on every objective.
// Route id is deliberately excluded (it only breaks display order).
using FactsKey = std::tuple<std::pair<bool, double>, std::pair<bool, double>,
                            int, int>;

[[nodiscard]] FactsKey facts_key(const RouteFacts& f) {
    auto wrap = [](const TriValue<double>& t) {
        const auto v = finite_or_unknown(t);
        return std::pair<bool, double>{!v, v.value_or(0.0)};
    };
    return {wrap(f.total_cost_usd), wrap(f.total_energy_kj), f.step_count,
            safety_score(f)};
}

// Full tie-break tuple: all four objectives then route id, so ordering is
// deterministic even between fact-identical routes.
using TieKey = std::tuple<std::pair<bool, double>, std::pair<bool, double>,
                          int, int, std::string>;

[[nodiscard]] TieKey tie_key(const RankedRoute& r) {
    auto k = facts_key(r.facts);
    return {std::get<0>(k), std::get<1>(k), std::get<2>(k), std::get<3>(k),
            r.route_id};
}

}  // namespace

RankingResult rank_routes(const Dataset& ds, std::string_view target,
                          const RankingRequest& req) {
    RankingResult result;

    std::vector<RankedRoute> candidates;
    int filtered = 0;
    for (const auto& route : ds.routes) {
        if (route.target_molecule_id != target) continue;
        RouteFacts facts = compute_route_facts(ds, route);
        if (req.prefer_safer_reagents &&
            (facts.any_caution_hazard || facts.unknown_hazard_reagents > 0)) {
            ++filtered;
            continue;
        }
        RankedRoute rr;
        rr.route_id = route.id;
        rr.route_name = route.name;
        rr.unknown_objective_fields =
            facts.unknown_cost_fields + facts.unknown_energy_fields;
        rr.facts = std::move(facts);
        candidates.push_back(std::move(rr));
    }
    result.filtered_out_count = filtered;

    if (candidates.empty()) {
        result.empty_reason =
            filtered > 0 ? NoRouteReason::FilteredOut : NoRouteReason::NoCandidateRoutes;
        return result;
    }

    const Objective obj = req.primary;
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&](const RankedRoute& a, const RankedRoute& b) {
                         if (auto c = primary_cmp(a.facts, b.facts, obj);
                             c != std::strong_ordering::equal)
                             return c < 0;
                         return tie_key(a) < tie_key(b);
                     });

    for (std::size_t i = 1; i < candidates.size(); ++i) {
        if (primary_cmp(candidates[i - 1].facts, candidates[i].facts, obj) ==
                std::strong_ordering::equal &&
            facts_key(candidates[i - 1].facts) ==
                facts_key(candidates[i].facts)) {
            result.ties_present = true;
            break;
        }
    }

    result.ranked = std::move(candidates);
    return result;
}

}  // namespace osp
