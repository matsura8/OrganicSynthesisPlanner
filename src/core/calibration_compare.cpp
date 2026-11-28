// Organic Synthesis Planner - fixed-recipe comparison engine and reviewed
// low-risk evidence fixtures (ORD-calibration increment 1).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/calibration_compare.hpp"

#include <cmath>
#include <utility>

namespace osp {

const ReferenceObservation* EvidenceRegistry::find(std::string_view id) const {
    for (const auto& o : observations)
        if (o.obs_id == id) return &o;
    return nullptr;
}

std::vector<const ReferenceObservation*> EvidenceRegistry::matching(
    std::string_view species_id, std::string_view quantity) const {
    std::vector<const ReferenceObservation*> out;
    for (const auto& o : observations)
        if (o.species_id == species_id && o.quantity == quantity)
            out.push_back(&o);
    return out;
}

std::vector<RecipeIssue> validate_evidence_registry(const EvidenceRegistry& reg) {
    std::vector<RecipeIssue> issues;
    for (std::size_t i = 0; i < reg.observations.size(); ++i) {
        const auto& o = reg.observations[i];
        for (std::size_t j = 0; j < i; ++j)
            if (reg.observations[j].obs_id == o.obs_id) {
                issues.push_back({o.obs_id, "obs_id", "duplicate observation id"});
                break;
            }
        if (o.obs_id.empty())
            issues.push_back({o.obs_id, "obs_id", "observation id must be non-empty"});
        if (o.species_id.empty())
            issues.push_back({o.obs_id, "species_id", "species id must be non-empty"});
        if (o.quantity.empty())
            issues.push_back({o.obs_id, "quantity", "quantity must be non-empty"});
        if ((o.kind == EvidenceKind::Experimental ||
             o.kind == EvidenceKind::NumericalReference) &&
            o.citation.empty())
            issues.push_back({o.obs_id, "citation",
                              "experimental and numerical-reference observations require a citation"});
        if (o.kind == EvidenceKind::NumericalReference &&
            o.reference_method.empty())
            issues.push_back({o.obs_id, "reference_method",
                              "numerical-reference observations must state the reference method"});
        if (o.value.known() && o.units.empty())
            issues.push_back({o.obs_id, "units", "a known value must state its units"});
    }
    return issues;
}

std::string_view calibration_evidence_provenance() noexcept {
    return "reviewed low-risk synthetic evidence fixture (calib-evidence-v1): "
           "explicit experimental / numerical-reference / patent-derived / "
           "synthetic-fixture classes, illustrative values only, never real data";
}

EvidenceRegistry make_calibration_evidence_fixture() {
    EvidenceRegistry reg;
    reg.name = "calib-evidence-v1";
    reg.provenance = std::string(calibration_evidence_provenance());

    // E1: experimental mol-ester/reaction-energy. val-agree-v1 (-32.0,
    // unc 1.5) vs -30.0 (unc 0.5): band 4.0+2.0=6.0, |delta| 2.0 ->
    // Agreement.
    ReferenceObservation e1;
    e1.obs_id = "obs-exp-ester-v1";
    e1.kind = EvidenceKind::Experimental;
    e1.species_id = "mol-ester";
    e1.quantity = "reaction-energy";
    e1.value = TriValue<double>{-30.0, "fixture:demo-calorimetry"};
    e1.units = "kJ/mol";
    e1.uncertainty = TriValue<double>{0.5, "fixture:stated"};
    e1.citation = "synthetic demo calorimetry record (fixture, not literature)";
    e1.confidence = Confidence::Medium;
    reg.observations.push_back(std::move(e1));

    // E2: numerical reference for mol-ester2/reaction-energy naming
    // recipe-xtb-gfn2-v1. Exercises the recipe-mismatch path (val-mismatch-v2
    // uses the def2-basis recipe) and the exact-match path (val-refmatch-v11).
    ReferenceObservation e2;
    e2.obs_id = "obs-ref-ester2-v1";
    e2.kind = EvidenceKind::NumericalReference;
    e2.species_id = "mol-ester2";
    e2.quantity = "reaction-energy";
    e2.value = TriValue<double>{-31.0, "fixture:high-level-reference"};
    e2.units = "kJ/mol";
    e2.uncertainty = TriValue<double>{1.0, "fixture:stated"};
    e2.citation = "synthetic demo high-level reference (fixture)";
    e2.confidence = Confidence::High;
    e2.reference_method = "DLPNO-CCSD(T)/cc-pV(T+d)Z-F12";
    e2.reference_recipe_id = "recipe-xtb-gfn2-v1";
    reg.observations.push_back(std::move(e2));

    // E3: experimental mol-acid/solvation-energy. val-disagree-v3 (-55.0,
    // unc 2.0) vs -10.0 (unc 0.5): band 6.5, 2x 13.0, |delta| 45.0 ->
    // Disagreement.
    ReferenceObservation e3;
    e3.obs_id = "obs-exp-acid-v1";
    e3.kind = EvidenceKind::Experimental;
    e3.species_id = "mol-acid";
    e3.quantity = "solvation-energy";
    e3.value = TriValue<double>{-10.0, "fixture:demo-solvation-measurement"};
    e3.units = "kJ/mol";
    e3.uncertainty = TriValue<double>{0.5, "fixture:stated"};
    e3.citation = "synthetic demo solvation measurement (fixture)";
    e3.confidence = Confidence::Medium;
    reg.observations.push_back(std::move(e3));

    // E4: experimental mol-alcohol/reaction-energy. val-marginal-v4 (-20.0,
    // unc 1.0) vs -25.6 (unc 0.0): band 5.0, |delta| 5.6 -> beyond band,
    // within 2x (10.0) -> Marginal.
    ReferenceObservation e4;
    e4.obs_id = "obs-exp-alcohol-v1";
    e4.kind = EvidenceKind::Experimental;
    e4.species_id = "mol-alcohol";
    e4.quantity = "reaction-energy";
    e4.value = TriValue<double>{-25.6, "fixture:demo-calorimetry"};
    e4.units = "kJ/mol";
    e4.uncertainty = TriValue<double>{0.0, "fixture:stated"};
    e4.citation = "synthetic demo calorimetry record (fixture)";
    e4.confidence = Confidence::Low;
    reg.observations.push_back(std::move(e4));

    // E5: experimental mol-nounc/reaction-energy; computed side (val-nounc-v6)
    // states no uncertainty -> capped at Marginal with an uncertainty note.
    ReferenceObservation e5;
    e5.obs_id = "obs-exp-nounc-v1";
    e5.kind = EvidenceKind::Experimental;
    e5.species_id = "mol-nounc";
    e5.quantity = "reaction-energy";
    e5.value = TriValue<double>{-41.8, "fixture:demo-calorimetry"};
    e5.units = "kJ/mol";
    e5.uncertainty = TriValue<double>{0.2, "fixture:stated"};
    e5.citation = "synthetic demo calorimetry record (fixture)";
    e5.confidence = Confidence::Medium;
    reg.observations.push_back(std::move(e5));

    // E6: patent-derived mol-nonconv/reaction-energy (present, but the
    // computed side is non-converged -> abstain before any number).
    ReferenceObservation e6;
    e6.obs_id = "obs-patent-nonconv-v1";
    e6.kind = EvidenceKind::PatentDerived;
    e6.species_id = "mol-nonconv";
    e6.quantity = "reaction-energy";
    e6.value = TriValue<double>{-24.0, "fixture:patent-derivable"};
    e6.units = "kJ/mol";
    e6.uncertainty = TriValue<double>{};
    e6.citation = "synthetic demo patent-derived record (fixture)";
    e6.confidence = Confidence::Low;
    reg.observations.push_back(std::move(e6));

    // E7: experimental mol-ester/reaction-energy-kcal in kJ/mol while the
    // computed value (val-units-v9) is kcal/mol -> units-mismatch.
    ReferenceObservation e7;
    e7.obs_id = "obs-exp-esterkcal-v1";
    e7.kind = EvidenceKind::Experimental;
    e7.species_id = "mol-ester";
    e7.quantity = "reaction-energy-kcal";
    e7.value = TriValue<double>{-8.0, "fixture:demo-calorimetry"};
    e7.units = "kJ/mol";
    e7.uncertainty = TriValue<double>{0.5, "fixture:stated"};
    e7.citation = "synthetic demo calorimetry record (fixture)";
    e7.confidence = Confidence::Medium;
    reg.observations.push_back(std::move(e7));

    // E8: numerical reference with UNKNOWN value for mol-unknown ->
    // reference-value-unknown (the computed side is also unknown; the
    // reference gate fires first).
    ReferenceObservation e8;
    e8.obs_id = "obs-ref-unknown-v1";
    e8.kind = EvidenceKind::NumericalReference;
    e8.species_id = "mol-unknown";
    e8.quantity = "reaction-energy";
    e8.units = "kJ/mol";
    e8.uncertainty = TriValue<double>{};
    e8.citation = "synthetic demo high-level reference (fixture)";
    e8.confidence = Confidence::Unknown;
    e8.reference_method = "DLPNO-CCSD(T)/cc-pV(T+d)Z-F12";
    reg.observations.push_back(std::move(e8));

    // E9: numerical reference for mol-ester3/reaction-energy naming
    // recipe-xtb-gfn2-v1 -> val-refmatch-v12 (same recipe) is comparable and
    // agrees; val-refmismatch-v11 (tblite engine) abstains as recipe-mismatch.
    ReferenceObservation e9;
    e9.obs_id = "obs-ref-ester3-v1";
    e9.kind = EvidenceKind::NumericalReference;
    e9.species_id = "mol-ester3";
    e9.quantity = "reaction-energy";
    e9.value = TriValue<double>{-31.0, "fixture:high-level-reference"};
    e9.units = "kJ/mol";
    e9.uncertainty = TriValue<double>{1.0, "fixture:stated"};
    e9.citation = "synthetic demo high-level reference (fixture)";
    e9.confidence = Confidence::High;
    e9.reference_method = "DLPNO-CCSD(T)/cc-pV(T+d)Z-F12";
    e9.reference_recipe_id = "recipe-xtb-gfn2-v1";
    reg.observations.push_back(std::move(e9));

    return reg;
}

TolerancePolicy make_fixed_tolerance_policy() noexcept {
    TolerancePolicy p;
    p.name = "fixed-tolerance-v1";
    p.tolerance_kj = 4.0;
    p.uncertainty_factor = 1.0;
    return p;
}

namespace {

// Deterministic evidence selection: Experimental first, then
// NumericalReference, then PatentDerived, then others; first in registry
// order wins ties. Never averages across classes.
int evidence_class_rank(EvidenceKind k) {
    switch (k) {
        case EvidenceKind::Experimental:         return 0;
        case EvidenceKind::NumericalReference:   return 1;
        case EvidenceKind::PatentDerived:        return 2;
        default:                                 return 3;
    }
}

const ReferenceObservation* select_reference(
    const std::vector<const ReferenceObservation*>& cands) {
    const ReferenceObservation* best = nullptr;
    int best_rank = 99;
    for (const auto* o : cands) {
        const int rank = evidence_class_rank(o->kind);
        if (rank < best_rank) {  // strict: first-in-order wins ties
            best = o;
            best_rank = rank;
        }
    }
    return best;
}

}  // namespace

ComparisonResult compare_value(const CalibrationSet& set,
                               const EvidenceRegistry& evidence,
                               const TolerancePolicy& policy,
                               std::string_view value_id) {
    ComparisonResult res;
    res.provenance.calibration_set_name = set.name;
    res.provenance.evidence_registry_name = evidence.name;

    const auto* val = set.find_value(value_id);
    if (val == nullptr) {
        res.value_id = std::string(value_id);
        res.verdict = CalibrationVerdict::Abstain;
        res.abstain_reason = AbstainReason::SchemaInvalid;
        res.notes.push_back("value id not found in calibration set");
        return res;
    }
    res.value_id = val->value_id;
    res.species_id = val->species_id;
    res.quantity = val->quantity;
    res.provenance.computed_value_id = val->value_id;
    res.provenance.computed_kind = EvidenceKind::Computed;

    const auto* recipe = set.find_recipe(val->recipe_id);
    if (recipe != nullptr) {
        res.provenance.computed_recipe_id = recipe->id;
        res.provenance.computed_recipe_version = recipe->version;
        res.provenance.computed_recipe_signature = recipe->signature();
    }

    auto abstain = [&](AbstainReason reason, std::string note) {
        res.verdict = CalibrationVerdict::Abstain;
        res.abstain_reason = reason;
        res.notes.push_back(std::move(note));
        return res;
    };

    // 1. Schema gate on the computed side (recipe must resolve and validate).
    if (recipe == nullptr || !validate_recipe(*recipe).empty())
        return abstain(AbstainReason::SchemaInvalid,
                       "computed recipe '" + val->recipe_id +
                           "' is missing or fails recipe schema validation");

    // 2. Evidence lookup: absence is itself an explicit state.
    const auto cands = evidence.matching(val->species_id, val->quantity);
    const auto* ref = select_reference(cands);
    if (ref == nullptr) {
        res.provenance.reference_kind = "missing";
        return abstain(AbstainReason::MissingEvidence,
                       "no reference observation for (" + val->species_id +
                           ", " + val->quantity + ")");
    }
    res.provenance.reference_obs_id = ref->obs_id;
    res.provenance.reference_kind = std::string(to_string(ref->kind));
    res.provenance.reference_citation = ref->citation;
    res.provenance.reference_recipe_id = ref->reference_recipe_id;

    // 3. Reference value known?
    if (!ref->value.known())
        return abstain(AbstainReason::ReferenceValueUnknown,
                       "reference observation '" + ref->obs_id +
                           "' exists but its value is unknown");

    // 4. Computed value known?
    if (!val->value.known())
        return abstain(AbstainReason::ComputedValueUnknown,
                       "computed value is unknown: " +
                           (val->failure_detail.empty()
                                ? std::string("no failure detail recorded")
                                : val->failure_detail));

    // 5. Convergence gate: a non-converged number is not evidence.
    if (val->convergence_state != "scf-converged" &&
        val->convergence_state != "converged")
        return abstain(AbstainReason::NonConverged,
                       "computed side convergence state is '" +
                           val->convergence_state + "'");

    // 6. Units must match exactly (no silent conversion in this increment).
    if (val->units != ref->units)
        return abstain(AbstainReason::UnitsMismatch,
                       "computed units '" + val->units +
                           "' != reference units '" + ref->units + "'");

    // 7. Recipe gate for numerical references that name a recipe.
    if (ref->kind == EvidenceKind::NumericalReference &&
        !ref->reference_recipe_id.empty()) {
        const auto* ref_recipe = set.find_recipe(ref->reference_recipe_id);
        if (ref_recipe == nullptr || !validate_recipe(*ref_recipe).empty())
            return abstain(AbstainReason::SchemaInvalid,
                           "reference names recipe '" + ref->reference_recipe_id +
                               "' which is missing or schema-invalid");
        if (ref_recipe->signature() != recipe->signature())
            return abstain(AbstainReason::RecipeMismatch,
                           "computed recipe '" + recipe->id +
                               "' signature differs from reference recipe '" +
                               ref_recipe->id + "'");
    }

    // 8. Numeric verdict.
    const double delta = *val->value.value - *ref->value.value;
    res.delta = TriValue<double>{delta, "derived:computed-minus-reference"};

    const bool unc_known = val->uncertainty_kj.known() && ref->uncertainty.known();
    const double combined_unc =
        unc_known ? *val->uncertainty_kj.value + *ref->uncertainty.value : 0.0;
    const double band =
        policy.tolerance_kj + policy.uncertainty_factor * combined_unc;
    res.allowed_band = TriValue<double>{band, "derived:" + policy.name};

    const double adelta = std::abs(delta);
    if (!unc_known) {
        // Uncertainty gap: never ignored. Tolerance-only band, capped at
        // Marginal; a beyond-band delta still reports Disagreement.
        const char* side =
            (!val->uncertainty_kj.known() && !ref->uncertainty.known())
                ? "both sides"
                : (!val->uncertainty_kj.known() ? "the computed side"
                                                : "the reference side");
        res.notes.push_back(std::string(
                                "stated uncertainty missing on ") + side +
                            "; verdict capped at marginal, tolerance-only band");
        if (adelta > 2.0 * band)      res.verdict = CalibrationVerdict::Disagreement;
        else                          res.verdict = CalibrationVerdict::Marginal;
        return res;
    }
    if (adelta <= band)            res.verdict = CalibrationVerdict::Agreement;
    else if (adelta <= 2.0 * band) res.verdict = CalibrationVerdict::Marginal;
    else                           res.verdict = CalibrationVerdict::Disagreement;
    return res;
}

std::vector<ComparisonResult> compare_all(const CalibrationSet& set,
                                          const EvidenceRegistry& evidence,
                                          const TolerancePolicy& policy) {
    std::vector<ComparisonResult> out;
    out.reserve(set.values.size());
    for (const auto& v : set.values)
        out.push_back(compare_value(set, evidence, policy, v.value_id));
    return out;
}

ComparisonSummary summarize(const std::vector<ComparisonResult>& results) {
    ComparisonSummary s;
    double sum_abs = 0.0;
    int n_delta = 0;
    for (const auto& r : results) {
        ++s.total;
        switch (r.verdict) {
            case CalibrationVerdict::Agreement:    ++s.agreement;    break;
            case CalibrationVerdict::Marginal:     ++s.marginal;     break;
            case CalibrationVerdict::Disagreement: ++s.disagreement; break;
            case CalibrationVerdict::Abstain:
                ++s.abstain;
                if (r.abstain_reason == AbstainReason::MissingEvidence)
                    ++s.abstain_missing_evidence;
                else if (r.abstain_reason == AbstainReason::RecipeMismatch)
                    ++s.abstain_recipe_mismatch;
                break;
        }
        if (r.delta.known()) {
            sum_abs += std::abs(*r.delta.value);
            ++n_delta;
        }
    }
    if (n_delta > 0)
        s.mean_abs_delta =
            TriValue<double>{sum_abs / n_delta, "derived:mean-abs-delta"};
    return s;
}

}  // namespace osp
