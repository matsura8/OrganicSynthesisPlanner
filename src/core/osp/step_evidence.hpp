// Organic Synthesis Planner - per-step evidence and separations (OSP-APP-05).
// SPDX-License-Identifier: Apache-2.0
//
// Evidence-based checks for competing functional groups, reaction
// conditions, solvent and byproduct reporting, and LC/distillation
// separation feasibility over curated low-risk educational fixtures.
//
// Every record is explicitly synthetic demo data; nothing here is a
// chemistry prediction. Unknown stays a first-class value: a step without
// a curated record reports Unknown, never a silent default. Unsupported
// techniques (thermally labile mixtures for distillation, silica-sensitive
// mixtures for LC) report Unsupported explicitly, never Feasible.
//
// Supported-chemistry scope is enforced throughout: boards cover only the
// configured scope families, and an out-of-scope step yields explicit
// unknown verdicts with a note rather than a guess.
//
// Evidence kinds (experimental / computed / predicted / reviewed-template /
// synthetic-fixture) are kept distinct per the roadmap and preserved end
// to end into EvidenceRecord. Conditions and separation verdicts carry
// their source, citation, confidence and measurement uncertainty; when the
// uncertainty is unknown the verdict is provisional and the confidence is
// capped at Low with an explicit note.
//
// Competing-group checks validate the assessment board's free-text site
// labels against a curated per-molecule functional-group registry. A Mixed
// flag that names only groups absent from the stated reactants is reported
// as a false positive (flag not upheld); a molecule with no registry
// record yields an explicit unknown mapping, never an assumed absent.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/assessments.hpp"
#include "core/osp/evidence.hpp"
#include "core/osp/retrieval.hpp"
#include "core/osp/route.hpp"
#include "core/osp/search.hpp"

namespace osp {

// ---------- functional-group registry ----------

// Curated functional-group vocabulary for the demo molecules. Groups are
// synthetic demo annotations attached to molecule ids, NOT chemical
// perception over SMILES: the core never parses structures here.
[[nodiscard]] std::vector<std::string> demo_group_vocabulary();

// One molecule's curated functional groups.
struct MoleculeGroupRecord {
    std::string molecule_id;
    std::vector<std::string> group_ids;  // subset of demo_group_vocabulary()
    std::string source;                  // permission key, e.g. "demo-groups-v1"
    EvidenceKind kind{EvidenceKind::ReviewedTemplate};
    Confidence confidence{Confidence::Unknown};
    std::string citation;
    std::string note;  // synthetic demo rationale
};

struct GroupRegistry {
    std::string name;        // e.g. "demo-groups-v1"
    std::string provenance;  // always states: synthetic demo annotations
    std::vector<MoleculeGroupRecord> records;

    [[nodiscard]] const MoleculeGroupRecord* find(
        std::string_view molecule_id) const;
};

[[nodiscard]] GroupRegistry make_demo_group_registry();
[[nodiscard]] std::string_view demo_group_registry_provenance() noexcept;

// Validates the registry against the dataset: molecule ids must exist,
// group ids must belong to the vocabulary, sources/citations non-empty,
// no duplicate molecule ids. One issue per problem; empty means valid.
[[nodiscard]] std::vector<ValidationIssue> validate_group_registry(
    const GroupRegistry& reg, const Dataset& ds);

// ---------- competing-group check ----------

// Outcome of validating one step's chemoselectivity flag against the
// registry. `flag_upheld` is true only when at least one flagged group is
// present on a stated reactant. `false_positive` is true only when the
// board raised MixedSites but every flagged group is absent from every
// stated reactant that HAS a registry record (unknown-registry reactants
// never count toward a false positive).
struct GroupCheck {
    std::string step_key;      // "<template-id>@<depth>"
    std::string template_id;
    std::vector<std::string> reactant_ids;
    ChemoVerdict board_verdict{ChemoVerdict::UnknownChemo};
    bool flag_upheld{false};
    bool false_positive{false};
    bool registry_unknown{false};  // at least one reactant has no record
    bool unmapped_label{false};    // flag text names no known group
    std::vector<std::string> flagged_groups;    // groups named by the flag
    std::vector<std::string> matched_groups;    // flagged AND present
    std::vector<std::string> spurious_groups;   // flagged but absent
    std::vector<std::string> unflagged_present;  // present but not flagged
    std::string note;
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
};

// Validates one searched step's chemoselectivity assessment. Deterministic:
// group order follows the vocabulary order; notes are stable strings.
[[nodiscard]] GroupCheck check_competing_groups(
    const SearchStep& step, const ChemoAssessment& chemo,
    const GroupRegistry& registry);

// Route-level convenience: checks every step in route order. `assessments`
// must align with `route.steps` (as produced by assess_route); entries are
// matched positionally, and a size mismatch yields a single explicit
// unknown check per step rather than a guess.
[[nodiscard]] std::vector<GroupCheck> check_route_groups(
    const SearchRoute& route, const RouteAssessments& assessments,
    const GroupRegistry& registry);

// ---------- reaction conditions and solvent reporting ----------

// One curated conditions row per template id: the solvent identity plus the
// demo temperature / time / concentration with explicit unknowns.
struct StepConditionsRow {
    std::string template_id;
    std::string solvent_name;  // "unknown" (literal) when not curated
    TriValue<double> temp_c;
    TriValue<double> time_h;
    TriValue<double> conc_M;
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;  // permission key
    std::string citation;
    std::string note;
};

struct ConditionsBoard {
    std::string name;  // e.g. "demo-conditions-v1"
    std::string provenance;
    std::vector<std::string> covered_scopes;
    std::vector<StepConditionsRow> rows;

    [[nodiscard]] const StepConditionsRow* find_row(
        std::string_view template_id) const;
    [[nodiscard]] bool scope_covered(std::string_view scope) const noexcept;
};

[[nodiscard]] ConditionsBoard make_demo_conditions_board();
[[nodiscard]] std::string_view demo_conditions_provenance() noexcept;
[[nodiscard]] std::vector<ValidationIssue> validate_conditions_board(
    const ConditionsBoard& board);

// Per-step conditions with scope/record presence explicit.
struct StepConditions {
    std::string step_key;
    std::string solvent_name;  // literal "unknown" when not curated
    TriValue<double> temp_c;
    TriValue<double> time_h;
    TriValue<double> conc_M;
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    bool record_present{false};
    bool out_of_scope{false};
    std::string note;
};

[[nodiscard]] std::vector<StepConditions> assess_conditions(
    const SearchRoute& route, const ConditionsBoard& board);

// ---------- byproduct reporting ----------

// One curated byproduct / impurity pathway with an expected amount and its
// evidence class. Origins use a closed demo vocabulary: see
// demo_byproduct_origins(). Amounts are illustrative synthetic fixtures in
// mol byproduct per mol product; unknown stays unknown, never zero.
[[nodiscard]] std::vector<std::string> demo_byproduct_origins();

struct ByproductEntry {
    std::string label;
    std::string origin;  // one of demo_byproduct_origins()
    TriValue<double> amount_mol_per_mol;
    TriValue<double> uncertainty;  // stated half-width when available
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    std::string note;
};

struct ByproductTemplateRow {
    std::string template_id;
    bool record_present{false};  // false => no curated record (unknown)
    std::vector<ByproductEntry> byproducts;  // empty + present => none expected
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
};

struct ByproductBoard {
    std::string name;  // e.g. "demo-byproducts-v1"
    std::string provenance;
    std::vector<std::string> covered_scopes;
    std::vector<ByproductTemplateRow> rows;

    [[nodiscard]] const ByproductTemplateRow* find_row(
        std::string_view template_id) const;
    [[nodiscard]] bool scope_covered(std::string_view scope) const noexcept;
};

[[nodiscard]] ByproductBoard make_demo_byproduct_board();
[[nodiscard]] std::string_view demo_byproduct_provenance() noexcept;
[[nodiscard]] std::vector<ValidationIssue> validate_byproduct_board(
    const ByproductBoard& board);

struct ByproductAssessment {
    std::string step_key;
    std::vector<ByproductEntry> byproducts;
    bool record_present{false};
    bool out_of_scope{false};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    std::string note;
};

[[nodiscard]] std::vector<ByproductAssessment> assess_byproducts(
    const SearchRoute& route, const ByproductBoard& board);

// ---------- LC / distillation separation feasibility ----------

// Decision thresholds for the demo separation model. All comparisons are
// >= (inclusive) on the uncertainty-discounted effective value:
// effective = value - uncertainty when both are known, else value with a
// provisional note and confidence capped at Low. Deterministic, portable,
// no floating-point tricks beyond plain comparisons.
constexpr double kDistillFeasibleMinDeltaC = 30.0;
constexpr double kDistillLimitedMinDeltaC = 15.0;
constexpr double kLcFeasibleMinDeltaRf = 0.15;
constexpr double kLcLimitedMinDeltaRf = 0.08;

enum class SeparationVerdict : std::uint8_t {
    Feasible,    // curated measurement supports the technique
    Limited,     // workable only with caveats (flagged)
    Infeasible,  // curated measurement rules the technique out
    Unsupported,  // technique not applicable (labile / sensitive mixture)
    Unknown,      // no curated measurement
};

[[nodiscard]] constexpr std::string_view to_string(
    SeparationVerdict v) noexcept {
    switch (v) {
        case SeparationVerdict::Feasible:   return "separation-feasible";
        case SeparationVerdict::Limited:    return "separation-limited";
        case SeparationVerdict::Infeasible: return "separation-infeasible";
        case SeparationVerdict::Unsupported: return "separation-unsupported";
        case SeparationVerdict::Unknown:    return "separation-unknown";
    }
    return "invalid";
}

// One curated separation-measurement row per template id. Delta values are
// illustrative synthetic fixtures: boiling-point gap between product and
// closest byproduct (C) and LC retention-factor gap (unitless Rf).
struct SeparationRow {
    std::string template_id;
    TriValue<double> delta_bp_c;
    TriValue<double> delta_bp_uncertainty_c;
    TriValue<double> delta_rf;
    TriValue<double> delta_rf_uncertainty;
    bool thermally_labile{false};  // distillation unsupported when true
    bool silica_sensitive{false};  // LC unsupported when true
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;  // permission key
    std::string citation;
    std::string note;
};

struct SeparationBoard {
    std::string name;  // e.g. "demo-separation-v1"
    std::string provenance;
    std::vector<std::string> covered_scopes;
    std::vector<SeparationRow> rows;

    [[nodiscard]] const SeparationRow* find_row(
        std::string_view template_id) const;
    [[nodiscard]] bool scope_covered(std::string_view scope) const noexcept;
};

[[nodiscard]] SeparationBoard make_demo_separation_board();
[[nodiscard]] std::string_view demo_separation_provenance() noexcept;
[[nodiscard]] std::vector<ValidationIssue> validate_separation_board(
    const SeparationBoard& board);

struct SeparationAssessment {
    std::string step_key;
    SeparationVerdict lc{SeparationVerdict::Unknown};
    SeparationVerdict distillation{SeparationVerdict::Unknown};
    std::string lc_reason;
    std::string distillation_reason;
    // Echo of the measurement inputs (unknowns preserved) so the verdict
    // is always auditable against its evidence.
    TriValue<double> delta_bp_c;
    TriValue<double> delta_bp_uncertainty_c;
    TriValue<double> delta_rf;
    TriValue<double> delta_rf_uncertainty;
    bool thermally_labile{false};
    bool silica_sensitive{false};
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    bool record_present{false};
    bool out_of_scope{false};
    std::string note;
};

[[nodiscard]] std::vector<SeparationAssessment> assess_separation(
    const SearchRoute& route, const SeparationBoard& board);

// ---------- per-step aggregate ----------

// All four evidence facets for one searched step.
struct PerStepEvidence {
    std::string step_key;
    std::string template_id;
    GroupCheck groups;
    StepConditions conditions;
    ByproductAssessment byproducts;
    SeparationAssessment separation;
};

struct RouteStepEvidence {
    std::string route_id;
    std::vector<PerStepEvidence> steps;  // route order
    bool out_of_scope{false};
    int unknown_fields{0};      // conditions/byproduct/separation unknowns
    int unsupported_count{0};   // techniques reporting Unsupported
    int false_positive_count{0};  // group flags not upheld as false positives
    std::vector<std::string> notes;  // human-readable gap statements
};

// Assesses every step of one searched route against the four boards plus
// the group registry. Deterministic: steps visited in route order; missing
// rows yield Unknown verdicts with notes. `assessments` supplies the
// chemoselectivity flags validated by the group check (positional match).
[[nodiscard]] RouteStepEvidence assess_route_evidence(
    const SearchRoute& route, const RouteAssessments& assessments,
    const GroupRegistry& groups, const ConditionsBoard& conditions,
    const ByproductBoard& byproducts, const SeparationBoard& separation);

// Aggregate view: every step has a complete record set (conditions +
// byproducts + separation present, groups mapped, no Unknown verdicts).
// Flags (Mixed, Limited, Infeasible, Unsupported) do NOT make the route
// incomplete; only missing/unknown records do. False positives are
// reported via false_positive_count, never silently dropped.
[[nodiscard]] bool step_evidence_complete(const RouteStepEvidence& ev) noexcept;

// Converts per-step evidence into evidence records, preserving each
// facet's kind/confidence/source/citation. Display follows source
// permissions; unknown sources are denied, never assumed permitted.
[[nodiscard]] std::vector<EvidenceRecord> step_evidence_records(
    const RouteStepEvidence& ev, const RetrievalIndex& index);

// ---------- presentation (shared by CLI, GUI and tests) ----------

[[nodiscard]] std::string format_group_check(const GroupCheck& g);
[[nodiscard]] std::string format_conditions(const StepConditions& c);
[[nodiscard]] std::string format_byproducts(const ByproductAssessment& b);
[[nodiscard]] std::string format_separation(const SeparationAssessment& s);
[[nodiscard]] std::string format_route_step_evidence(
    const RouteStepEvidence& ev);

}  // namespace osp
