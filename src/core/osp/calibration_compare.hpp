// Organic Synthesis Planner - fixed-recipe comparison and calibration
// verdicts (ORD-calibration increment 1).
// SPDX-License-Identifier: Apache-2.0
//
// Compares one computed value against one evidence-backed reference
// observation ONLY when both sides are schema-valid and, where the
// reference names a recipe, the pinned recipe signatures match exactly.
// Every other case is an explicit non-verdict (abstention) with a machine-
// readable reason - never a silently accepted or rejected number.
//
// Deterministic verdict rule (documented, no learned thresholds):
//  * comparable + |delta| <= band                        -> Agreement;
//  * comparable + |delta| <= 2*band                      -> Marginal;
//  * comparable + beyond 2*band                          -> Disagreement;
//  * anything else (missing evidence, unknown value, recipe mismatch,
//    schema-invalid recipe, non-converged side, unit mismatch) -> Abstain
//    with reason.
// band = tolerance + uncertainty_factor * (computed half-width + reference
// half-width), a conservative linear sum. An unknown uncertainty on an
// otherwise comparable pair is a gap: the verdict is capped at Marginal
// (tolerance-only band) with an explicit note - never ignored.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/calibration.hpp"
#include "core/osp/evidence.hpp"

namespace osp {

// ---------- explicit evidence-vs-reference observation classes ----------

// One reference observation attached to a (species, quantity) pair. The
// kind is a REQUIRED, explicit class drawn from EvidenceKind: Experimental
// (measured), NumericalReference (high-level calculation), PatentDerived,
// Computed (ordinary engine output) or SyntheticFixture. Missing evidence
// is represented by the ABSENCE of a record for the pair, which the
// comparator turns into an explicit missing-evidence abstention.
struct ReferenceObservation {
    std::string obs_id;              // unique
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    std::string species_id;
    std::string quantity;            // matches RecipeValue::quantity
    TriValue<double> value;          // same units as compared values
    std::string units;
    TriValue<double> uncertainty;    // stated half-width, may be unknown
    std::string citation;            // required for Experimental/NumericalReference
    Confidence confidence{Confidence::Unknown};
    // For NumericalReference: the reference method description, verbatim.
    std::string reference_method;
    // Recipe key the reference value was produced under (empty for
    // experimental observations, which carry no engine recipe). When
    // present, the computed recipe signature must match it exactly.
    std::string reference_recipe_id;
};

// Registry of reference observations forming the evidence side.
struct EvidenceRegistry {
    std::string name;
    std::string provenance;
    std::vector<ReferenceObservation> observations;

    [[nodiscard]] const ReferenceObservation* find(std::string_view id) const;
    // All observations for one (species, quantity) pair, in registry order.
    [[nodiscard]] std::vector<const ReferenceObservation*> matching(
        std::string_view species_id, std::string_view quantity) const;
};

// Validation: unique/non-empty ids; Experimental and NumericalReference
// kinds require a citation; NumericalReference requires reference_method;
// a known value requires non-empty units.
[[nodiscard]] std::vector<RecipeIssue> validate_evidence_registry(
    const EvidenceRegistry& reg);

// Reviewed low-risk fixture evidence registry paired with
// make_calibration_fixture_set(). Deterministic.
[[nodiscard]] EvidenceRegistry make_calibration_evidence_fixture();
[[nodiscard]] std::string_view calibration_evidence_provenance() noexcept;

// ---------- the comparison ----------

// Closed set of why a comparison could not produce a numeric verdict.
enum class AbstainReason : std::uint8_t {
    MissingEvidence,       // no reference record for (species, quantity)
    ReferenceValueUnknown, // record exists but its value is unknown
    ComputedValueUnknown,  // computed side unknown (failed/omitted)
    RecipeMismatch,        // pinned recipe signatures differ
    SchemaInvalid,         // one side fails schema validation
    NonConverged,          // computed side did not converge
    UnitsMismatch,         // units differ (no silent conversion)
};

[[nodiscard]] constexpr std::string_view to_string(AbstainReason r) noexcept {
    switch (r) {
        case AbstainReason::MissingEvidence:       return "missing-evidence";
        case AbstainReason::ReferenceValueUnknown: return "reference-value-unknown";
        case AbstainReason::ComputedValueUnknown:  return "computed-value-unknown";
        case AbstainReason::RecipeMismatch:        return "recipe-mismatch";
        case AbstainReason::SchemaInvalid:         return "schema-invalid";
        case AbstainReason::NonConverged:          return "non-converged";
        case AbstainReason::UnitsMismatch:         return "units-mismatch";
    }
    return "invalid";
}

// Closed verdict vocabulary. Abstain carries a reason; there is no fake
// numeric confidence.
enum class CalibrationVerdict : std::uint8_t {
    Agreement,    // within tolerance + combined uncertainty
    Marginal,     // beyond band, within 2x band; or uncertainty gap
    Disagreement, // beyond 2x band
    Abstain,      // no numeric verdict; see abstain_reason
};

[[nodiscard]] constexpr std::string_view to_string(CalibrationVerdict v) noexcept {
    switch (v) {
        case CalibrationVerdict::Agreement:    return "agreement";
        case CalibrationVerdict::Marginal:     return "marginal";
        case CalibrationVerdict::Disagreement: return "disagreement";
        case CalibrationVerdict::Abstain:      return "abstain";
    }
    return "invalid";
}

// Full provenance for one comparison: both sides named exactly.
struct ProvenanceRecord {
    std::string computed_value_id;
    std::string computed_recipe_id;        // empty when unresolvable
    std::string computed_recipe_version;   // empty when unresolvable
    std::string computed_recipe_signature; // empty when unresolvable
    EvidenceKind computed_kind{EvidenceKind::Computed};  // always Computed
    std::string reference_obs_id;          // empty when evidence is missing
    std::string reference_kind;            // to_string(EvidenceKind) or "missing"
    std::string reference_citation;
    std::string reference_recipe_id;       // numerical references only
    std::string evidence_registry_name;
    std::string calibration_set_name;
};

// One comparison result. `delta` is known only when both sides are known;
// it stays a TriValue so an abstention never fabricates an error bar.
struct ComparisonResult {
    std::string value_id;
    std::string species_id;
    std::string quantity;
    CalibrationVerdict verdict{CalibrationVerdict::Abstain};
    AbstainReason abstain_reason{AbstainReason::MissingEvidence};
    TriValue<double> delta;           // computed - reference, same units
    TriValue<double> allowed_band;    // tolerance + combined uncertainty
    ProvenanceRecord provenance;
    std::vector<std::string> notes;   // human-readable gap statements
};

// One tolerance policy (versioned, explicit - not fitted).
struct TolerancePolicy {
    std::string name;               // e.g. "fixed-tolerance-v1"
    double tolerance_kj{4.0};       // accepted systematic offset band
    double uncertainty_factor{1.0}; // multiplier on combined uncertainty
};
[[nodiscard]] TolerancePolicy make_fixed_tolerance_policy() noexcept;

// Compare one computed value against the best-matching reference
// observation. Selection rule (deterministic): among matching
// (species, quantity) observations prefer Experimental, then
// NumericalReference, then PatentDerived, then others; first in registry
// order wins ties. Never averages across evidence classes.
//
// Recipe-matching rule:
//  * experimental reference: no recipe on the reference side; the computed
//    recipe must be schema-valid and converged (this calibrates the recipe
//    against measurement; its signature is recorded in the provenance);
//  * numerical reference naming a recipe: that recipe must exist and be
//    schema-valid, and its signature must match the computed recipe's
//    signature exactly, otherwise recipe-mismatch / schema-invalid.
[[nodiscard]] ComparisonResult compare_value(
    const CalibrationSet& set, const EvidenceRegistry& evidence,
    const TolerancePolicy& policy, std::string_view value_id);

// Compare every value in the set, in set order. Deterministic.
[[nodiscard]] std::vector<ComparisonResult> compare_all(
    const CalibrationSet& set, const EvidenceRegistry& evidence,
    const TolerancePolicy& policy);

// Summary counts over a batch of results (for receipts/CLI reporting).
struct ComparisonSummary {
    int total{0};
    int agreement{0};
    int marginal{0};
    int disagreement{0};
    int abstain{0};
    int abstain_missing_evidence{0};
    int abstain_recipe_mismatch{0};
    TriValue<double> mean_abs_delta;  // unknown when no numeric deltas
};
[[nodiscard]] ComparisonSummary summarize(
    const std::vector<ComparisonResult>& results);

}  // namespace osp
