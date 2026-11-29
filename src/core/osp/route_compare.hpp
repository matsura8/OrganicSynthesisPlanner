// Organic Synthesis Planner - approved route search and comparison (OSP-APP-04).
// SPDX-License-Identifier: Apache-2.0
//
// Bounded retrosynthesis search over the supported, reviewed low-risk route
// graph (approved synthetic fixtures only), with explicit abstentions for
// unsupported targets and missing evidence. Compares the four user
// objectives - safer-reagent eligibility, reagent expense, heat/energy and
// fewest steps - while keeping inventory price provenance and missing values
// visible. All corpus, inventory, scenario, board and retrieval records are
// illustrative synthetic fixtures; nothing is a chemistry prediction.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/accounting.hpp"
#include "core/osp/assessments.hpp"
#include "core/osp/evidence.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/retrieval.hpp"
#include "core/osp/search.hpp"
#include "core/osp/search_fixtures.hpp"
#include "core/osp/step_evidence.hpp"
#include "core/osp/thermal.hpp"

namespace osp {

// ---------- approved fixtures ----------

// Provenance label for the approved route-comparison world. Always states
// synthetic/reviewed demo data, offline and CPU-only.
[[nodiscard]] std::string_view approved_route_provenance() noexcept;

// Approved low-risk educational fixtures. Thin wrappers over the curated
// demo factories so the CLI, GUI and tests share one approved world.
[[nodiscard]] Dataset make_approved_dataset();
[[nodiscard]] TemplateCorpus make_approved_corpus();
[[nodiscard]] Inventory make_approved_inventory();
[[nodiscard]] Scenario make_approved_scenario();
[[nodiscard]] AssessmentBoard make_approved_board();
[[nodiscard]] RetrievalIndex make_approved_retrieval_index();
// OSP-APP-05 per-step evidence fixtures (thin wrappers over the curated
// demo factories so the CLI, GUI and tests share one approved world).
[[nodiscard]] GroupRegistry make_approved_group_registry();
[[nodiscard]] ConditionsBoard make_approved_conditions_board();
[[nodiscard]] ByproductBoard make_approved_byproduct_board();
[[nodiscard]] SeparationBoard make_approved_separation_board();
// OSP-APP-06 batch accounting fixtures (energetics, yields, separation
// energies over the same approved world).
[[nodiscard]] EnergeticsBoard make_approved_energetics_board();
[[nodiscard]] YieldBoard make_approved_yield_board();
[[nodiscard]] SeparationEnergyBoard make_approved_separation_energy_board();

// Validates the approved graph: dataset + corpus integrity plus provenance
// pins (synthetic/reviewed) and non-empty review references. Empty means the
// graph is approved for bounded search.
[[nodiscard]] std::vector<ValidationIssue> validate_approved_graph(
    const Dataset& ds, const TemplateCorpus& corpus, const Inventory& inv);

// ---------- supported targets ----------

// Molecule ids that bounded search can attempt: priced-buyable (explicit
// InStock/Orderable record with a known cost) or produced by at least one
// in-scope template. Fixture order, deterministic.
[[nodiscard]] std::vector<std::string> list_supported_targets(
    const Dataset& ds, const TemplateCorpus& corpus, const Inventory& inv);

// True when `target` is a curated molecule record and either priced-buyable
// or produced by at least one template inside supported_scopes.
[[nodiscard]] bool is_target_supported(const Dataset& ds,
                                       const TemplateCorpus& corpus,
                                       const Inventory& inv,
                                       std::string_view target) noexcept;

// Human-readable support statement for display. Names buyable status,
// in-scope producers, out-of-scope-only producers, or the missing record.
[[nodiscard]] std::string support_detail(const Dataset& ds,
                                         const TemplateCorpus& corpus,
                                         const Inventory& inv,
                                         std::string_view target);

// ---------- explicit abstentions ----------

// Why route comparison declined to present a ranking. Only unsupported
// targets (including out-of-scope chemistry) and missing review evidence
// abstain; unknown prices, energies and hazards stay visible unknowns and
// never abstain, and the safer-reagents guard exclusion is an explicit
// empty result (see SearchReport::empty_reason), not an abstention.
enum class RouteAbstainReason : std::uint8_t {
    None,               // comparison proceeded (possibly empty, see search)
    UnsupportedTarget,  // target is not a curated/supported molecule
    OutOfScope,         // only out-of-scope templates produce the target
    MissingEvidence,    // no route carries complete review evidence
};

[[nodiscard]] constexpr std::string_view to_string(
    RouteAbstainReason r) noexcept {
    switch (r) {
        case RouteAbstainReason::None:              return "none";
        case RouteAbstainReason::UnsupportedTarget: return "unsupported-target";
        case RouteAbstainReason::OutOfScope:        return "out-of-scope";
        case RouteAbstainReason::MissingEvidence:   return "missing-evidence";
    }
    return "invalid";
}

struct RouteAbstention {
    bool abstained{false};
    RouteAbstainReason reason{RouteAbstainReason::None};
    std::string message;
    std::string provenance;
};

// ---------- per-route comparison ----------

// One leaf's inventory record as shown in the comparison. Missing records
// are explicit Unknown with an unknown cost, never assumed buyable.
struct InventoryLineView {
    std::string molecule_id;
    StockStatus status{StockStatus::Unknown};
    TriValue<double> cost_usd_per_mol;
    TriValue<double> lead_time_days;
    std::string source;  // provenance label or "no inventory record"
};

// One searched route with all four objectives plus heat, provenance and
// evidence state. `route.facts` carries reagent expense (TriValue),
// molecular energy (TriValue) and step count; `thermal` carries the
// batch-dependent heat duties under the approved scenario; `safer_eligible`
// is the data-driven eligibility (no caution and no unknown hazards).
// `accounting` (OSP-APP-06) carries the yield-scaled material balance,
// scaled costs, completed utilities and barrier/enthalpy separation.
struct ComparedRoute {
    SearchRoute route;
    ThermalReport thermal;
    RouteAssessments assessments;
    RouteStepEvidence step_evidence;  // OSP-APP-05: groups/conditions/
                                      // byproducts/separations per step
    RouteAccounting accounting;       // OSP-APP-06: material/costs/utilities
    UncertaintyReport uncertainty;
    bool safer_eligible{false};
    std::string safer_detail;
    std::vector<InventoryLineView> inventory_lines;  // one per leaf, sorted
    bool evidence_complete{false};  // every fired template has a review_ref
    std::string evidence_note;
};

// ---------- whole-query comparison ----------

struct RouteComparison {
    std::string target_molecule_id;
    SearchReport search;                     // bounded search, ranked best-first
    std::vector<ComparedRoute> compared;     // empty when abstained or no routes
    std::vector<EvidenceRecord> evidence;    // reviewed-template + retrieval
    std::vector<EvidenceRecord> assessment_evidence;  // per-step board records
    std::vector<EvidenceRecord> step_evidence_records;  // OSP-APP-05 groups/
                                                        // conditions/
                                                        // byproducts/
                                                        // separations
    RouteAbstention abstention;
    Scenario scenario;  // approved scenario the thermals were computed under
    std::string provenance;
};

// Bounded search + comparison over the approved fixtures. Normal entry point
// for the CLI, the desktop workbench and the tests. Deterministic, offline,
// CPU-only. When the target is unsupported or no route carries review
// evidence, `abstention.abstained` is true and `compared` is empty (no
// ranking is presented); otherwise `compared` follows the search ranking
// (primary objective first, unknowns last, deterministic tie-break).
[[nodiscard]] RouteComparison compare_routes(std::string_view target_molecule_id,
                                             const SearchBounds& bounds,
                                             const SearchOptions& options);

// Overload with explicit fixtures for tests and scenario studies. Approved
// callers pass make_approved_*() results.
[[nodiscard]] RouteComparison compare_routes(
    const Dataset& ds, const TemplateCorpus& corpus, const Inventory& inv,
    const Scenario& scenario, const AssessmentBoard& board,
    const RetrievalIndex& retrieval, std::string_view target_molecule_id,
    const SearchBounds& bounds, const SearchOptions& options);

// ---------- presentation (shared by CLI, GUI and tests) ----------

// Tri-state formatters. Unknowns render as the literal "<unknown>", never
// zero-filled. Known values are fixed-precision with units.
[[nodiscard]] std::string format_money(const TriValue<double>& v);
[[nodiscard]] std::string format_energy_per_mol(const TriValue<double>& v);
[[nodiscard]] std::string format_energy_kj(const TriValue<double>& v);
[[nodiscard]] std::string format_power_kw(const TriValue<double>& v);
[[nodiscard]] std::string format_kwh(const TriValue<double>& v);

// One inventory line with price provenance and missing values visible.
[[nodiscard]] std::string format_inventory_line(const InventoryLineView& line);

// Data-driven safer-reagents eligibility over the dataset's hazard records.
// Lists caution and unknown-hazard reagents by id; never assumes safety.
[[nodiscard]] std::string format_safer(const Dataset& ds, const RouteFacts& facts);

// Batch heat duties under the comparison scenario, with unknowns explicit.
[[nodiscard]] std::string format_thermal(const ThermalReport& rep);

// One-line abstention statement ("OK ..." when not abstained).
[[nodiscard]] std::string format_abstention(const RouteAbstention& ab);

// One-line per-route summary across all four objectives plus thermal total
// and evidence state. Full provenance lives in the inventory/thermal/
// evidence helpers above.
[[nodiscard]] std::string format_compared_route(const Dataset& ds,
                                               const ComparedRoute& cr);

}  // namespace osp
