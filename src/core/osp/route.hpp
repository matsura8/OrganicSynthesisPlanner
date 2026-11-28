// Organic Synthesis Planner - route graph data model (first draft).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/molecule.hpp"

namespace osp {

// Explicitly tri-state numeric value: a missing cost is never treated as zero.
template <typename T>
struct TriValue {
    std::optional<T> value;      // nullopt == unknown
    std::string source;          // provenance, e.g. "fixture:synthetic-catalog-v1"

    [[nodiscard]] constexpr bool known() const noexcept { return value.has_value(); }
    [[nodiscard]] constexpr T value_or(T fallback) const noexcept {
        return value ? *value : fallback;
    }
};

// Hazard screening status for a reagent - data-driven, never inferred.
enum class HazardStatus : std::uint8_t {
    ScreenedSafer,   // curated as acceptable under the safer-reagents filter
    ScreenedCaution, // curated as flagged under the safer-reagents filter
    Unknown,         // no hazard record available
};

[[nodiscard]] constexpr std::string_view to_string(HazardStatus h) noexcept {
    switch (h) {
        case HazardStatus::ScreenedSafer:   return "screened-safer";
        case HazardStatus::ScreenedCaution: return "screened-caution";
        case HazardStatus::Unknown:         return "hazard-unknown";
    }
    return "invalid";
}

struct Reagent {
    std::string id;
    std::string name;
    TriValue<double> cost_usd_per_mol;   // synthetic fixture value
    HazardStatus hazard{HazardStatus::Unknown};
};

// One synthetic reaction step: named reagents converting reactant ids into
// product ids. The core treats these as opaque curated records.
struct Step {
    std::string id;
    std::string name;
    std::vector<std::string> reactant_ids;  // molecule ids
    std::vector<std::string> product_ids;   // molecule ids
    std::vector<std::string> reagent_ids;
    TriValue<double> energy_kj_per_mol;     // synthetic fixture value
};

// A complete candidate route from starting materials to the target.
struct Route {
    std::string id;
    std::string name;
    std::vector<std::string> step_ids;      // ordered
    std::string target_molecule_id;
};

// A curated fixture dataset: the whole synthetic world of this milestone.
struct Dataset {
    std::string name;                        // e.g. "synthetic-fixture-v1"
    std::string provenance;                  // always states: synthetic data
    std::vector<Molecule> molecules;
    std::vector<Reagent> reagents;
    std::vector<Step> steps;
    std::vector<Route> routes;

    [[nodiscard]] const Molecule* find_molecule(std::string_view id) const;
    [[nodiscard]] const Reagent* find_reagent(std::string_view id) const;
    [[nodiscard]] const Step* find_step(std::string_view id) const;
};

// Referential-integrity validation for routes/steps/reagents/molecules.
// Returns one issue per problem (unknown ids, broken step chaining, empty
// routes, duplicate ids, missing reagent records...).
[[nodiscard]] std::vector<ValidationIssue> validate_dataset(const Dataset& ds);

// Aggregated route facts derived only from known step/reagent values.
// Unknown contributions are tracked, never zero-filled.
struct RouteFacts {
    int step_count{0};
    TriValue<double> total_cost_usd;     // unknown if any step/reagent unknown
    TriValue<double> total_energy_kj;    // unknown if any step unknown
    int unknown_cost_fields{0};
    int unknown_energy_fields{0};
    int unknown_hazard_reagents{0};
    bool any_caution_hazard{false};
    std::vector<std::string> reagent_ids;  // deduplicated, in step order
};

[[nodiscard]] RouteFacts compute_route_facts(const Dataset& ds, const Route& route);

}  // namespace osp
