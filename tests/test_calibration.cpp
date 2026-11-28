// Organic Synthesis Planner - calibration recipe/schema/comparison tests
// (ORD-calibration increment 1). All fixtures are reviewed low-risk
// synthetic records; expectations are pinned exactly (deterministic).
// SPDX-License-Identifier: Apache-2.0
#include <cmath>
#include <string>

#include "core/osp/calibration.hpp"
#include "core/osp/calibration_compare.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

// Deterministic digest of a fixture set: every field that matters, in
// order. Two calls must produce the identical string (reproducibility).
std::string set_digest(const CalibrationSet& s) {
    std::string d = s.name + "|" + s.provenance + "\n";
    for (const auto& r : s.recipes)
        d += "R " + r.signature() + " id=" + r.id + " v=" + r.version + "\n";
    for (const auto& v : s.values) {
        d += "V " + v.value_id + " " + v.recipe_id + " " + v.species_id + " " +
             v.quantity + " ";
        if (v.value.known()) d += std::to_string(*v.value.value);
        else                 d += "unknown";
        d += " " + v.units + " " + v.convergence_state + " ";
        if (v.uncertainty_kj.known()) d += std::to_string(*v.uncertainty_kj.value);
        else                          d += "unc-unknown";
        d += " " + v.failure_detail + "\n";
    }
    return d;
}

std::string result_digest(const ComparisonResult& r) {
    std::string d = r.value_id + " " + std::string(to_string(r.verdict));
    if (r.verdict == CalibrationVerdict::Abstain)
        d += " " + std::string(to_string(r.abstain_reason));
    else
        d += " unc=" + std::string(r.notes.empty() ? "none" : "noted");
    if (r.delta.known()) d += " d=" + std::to_string(*r.delta.value);
    if (r.allowed_band.known()) d += " b=" + std::to_string(*r.allowed_band.value);
    d += " pr=" + r.provenance.computed_recipe_id + "/" +
         r.provenance.computed_recipe_version +
         " ref=" + r.provenance.reference_obs_id + "/" +
         r.provenance.reference_kind;
    return d;
}

RecipeValue make_value(const std::string& id, const std::string& recipe_id,
                       const std::string& species, const std::string& quantity,
                       double v, const std::string& units, double unc) {
    RecipeValue val;
    val.value_id = id;
    val.recipe_id = recipe_id;
    val.species_id = species;
    val.quantity = quantity;
    val.value = TriValue<double>{v, "test:fixture"};
    val.units = units;
    val.convergence_state = "scf-converged";
    val.uncertainty_kj = TriValue<double>{unc, "test:fixture"};
    val.uncertainty_note = "test half-width";
    return val;
}

}  // namespace

// ---------- schema validation ----------

TEST_CASE(recipe_schema_accepts_valid_recipes) {
    const auto set = make_calibration_fixture_set();
    const auto* r1 = set.find_recipe("recipe-xtb-gfn2-v1");
    const auto* r5 = set.find_recipe("recipe-ref-dlpno-v1");
    CHECK(r1 != nullptr);
    CHECK(r5 != nullptr);
    CHECK(validate_recipe(*r1).empty());
    CHECK(validate_recipe(*r5).empty());
}

TEST_CASE(recipe_schema_rejects_broken_recipe) {
    const auto set = make_calibration_fixture_set();
    const auto* r6 = set.find_recipe("recipe-broken-v1");
    CHECK(r6 != nullptr);
    const auto issues = validate_recipe(*r6);
    CHECK(issues.size() == 3);  // version, charge_spin, convergence
    int version = 0, charge = 0, conv = 0;
    for (const auto& i : issues) {
        if (i.field == "version") ++version;
        if (i.field == "charge_spin") ++charge;
        if (i.field == "convergence") ++conv;
    }
    CHECK_EQ(version, 1);
    CHECK_EQ(charge, 1);
    CHECK_EQ(conv, 1);
}

TEST_CASE(recipe_schema_rejects_inconsistent_reference_recipe) {
    CalculationRecipe r;
    r.id = "r"; r.version = "1"; r.engine = "cp2k";  // must be "reference"
    r.family = CalcFamily::NumericalReference;
    r.method = "x"; r.charge_spin = "0 / singlet";
    r.solvent = SolventModel::CpcmWater;      // not bare
    r.dispersion = DispersionModel::GrimmeD4; // not bare
    const auto issues = validate_recipe(r);
    CHECK(issues.size() == 3);
}

TEST_CASE(recipe_boltzmann_requires_standard_state) {
    CalculationRecipe r;
    r.id = "r"; r.version = "1"; r.engine = "xtb"; r.method = "gfn2";
    r.charge_spin = "0 / singlet";
    r.conformers = ConformerTreatment::BoltzmannWeighted;
    r.standard_state = StandardState::UnknownState;
    const auto issues = validate_recipe(r);
    CHECK(issues.size() == 1);
    CHECK(issues[0].field == "standard_state");
}

TEST_CASE(recipe_signature_ignores_identity_and_detects_every_setting) {
    const auto set = make_calibration_fixture_set();
    const auto* r1 = set.find_recipe("recipe-xtb-gfn2-v1");
    const auto* r3 = set.find_recipe("recipe-xtb-gfn2-def2-v1");
    const auto* r4 = set.find_recipe("recipe-xtb-gfn2-1m-v1");
    CHECK(r1 && r3 && r4);
    // Same settings under a different id/version still mismatch here because
    // engine differs (R2); construct an exact twin of R1 to prove identity
    // metadata is excluded.
    auto twin = *r1;
    twin.id = "recipe-other-name";
    twin.version = "9.9.9";
    twin.provenance = "totally different provenance note";
    CHECK(twin.signature() == r1->signature());
    // Basis and standard state are both inside the signature.
    CHECK(r3->signature() != r1->signature());
    CHECK(r4->signature() != r1->signature());
    // Length-prefixing prevents separator collisions: a method containing
    // ';' must not alias a different split of the same characters.
    auto tricky = *r1;
    tricky.method = "gfn2;basis=def2-SVP";
    tricky.basis = "";
    CHECK(tricky.signature() != r3->signature());
}

TEST_CASE(calibration_set_referential_validation) {
    CalibrationSet set = make_calibration_fixture_set();
    // The reviewed fixture set validates except for the deliberately broken
    // recipe R6 (3 issues) - no referential problems elsewhere.
    auto issues = validate_calibration_set(set);
    CHECK(issues.size() == 3);
    for (const auto& i : issues) CHECK(i.recipe_id == "recipe-broken-v1");
    // Dangling recipe reference is caught.
    set.values.push_back(make_value("val-dangling", "recipe-nope", "mol-x",
                                    "q", 1.0, "kJ/mol", 0.5));
    issues = validate_calibration_set(set);
    bool dangling = false;
    for (const auto& i : issues)
        if (i.field == "recipe_id" && i.recipe_id == "val-dangling")
            dangling = true;
    CHECK(dangling);
}

// ---------- fixtures are deterministic and provenance-labelled ----------

TEST_CASE(calibration_fixtures_deterministic_and_labelled) {
    const auto a = make_calibration_fixture_set();
    const auto b = make_calibration_fixture_set();
    CHECK(set_digest(a) == set_digest(b));
    CHECK(a.provenance.find("synthetic") != std::string::npos);
    CHECK(a.provenance.find("never real predictions") != std::string::npos);
    const auto ev1 = make_calibration_evidence_fixture();
    const auto ev2 = make_calibration_evidence_fixture();
    CHECK(ev1.observations.size() == ev2.observations.size());
    for (size_t i = 0; i < ev1.observations.size(); ++i) {
        CHECK(ev1.observations[i].obs_id == ev2.observations[i].obs_id);
        CHECK(ev1.observations[i].value.value == ev2.observations[i].value.value);
    }
    CHECK(ev1.provenance.find("synthetic") != std::string::npos);
    CHECK(validate_evidence_registry(ev1).empty());
}

// ---------- comparison: accuracy path ----------

TEST_CASE(compare_accuracy_agreement_and_marginal_and_disagreement) {
    const auto set = make_calibration_fixture_set();
    const auto ev = make_calibration_evidence_fixture();
    const auto pol = make_fixed_tolerance_policy();

    const auto agree = compare_value(set, ev, pol, "val-agree-v1");
    CHECK(agree.verdict == CalibrationVerdict::Agreement);
    CHECK(agree.delta.known());
    CHECK(std::abs(*agree.delta.value - (-2.0)) < 1e-12);
    CHECK(std::abs(*agree.allowed_band.value - 6.0) < 1e-12);  // 4 + 1.5 + 0.5
    CHECK(agree.provenance.computed_recipe_id == "recipe-xtb-gfn2-v1");
    CHECK(agree.provenance.computed_recipe_version == "1.0.0");
    CHECK(agree.provenance.reference_obs_id == "obs-exp-ester-v1");
    CHECK(agree.provenance.reference_kind == "experimental");

    const auto marg = compare_value(set, ev, pol, "val-marginal-v4");
    CHECK(marg.verdict == CalibrationVerdict::Marginal);
    CHECK(std::abs(*marg.delta.value - 5.6) < 1e-12);
    CHECK(std::abs(*marg.allowed_band.value - 5.0) < 1e-12);

    const auto dis = compare_value(set, ev, pol, "val-disagree-v3");
    CHECK(dis.verdict == CalibrationVerdict::Disagreement);
    CHECK(std::abs(*dis.delta.value - (-45.0)) < 1e-12);
}

// ---------- comparison: missing evidence ----------

TEST_CASE(compare_missing_evidence_abstains_without_numbers) {
    const auto set = make_calibration_fixture_set();
    const auto ev = make_calibration_evidence_fixture();
    const auto pol = make_fixed_tolerance_policy();
    const auto r = compare_value(set, ev, pol, "val-noref-v8");
    CHECK(r.verdict == CalibrationVerdict::Abstain);
    CHECK(r.abstain_reason == AbstainReason::MissingEvidence);
    CHECK(!r.delta.known());       // no fabricated error bar
    CHECK(!r.allowed_band.known());
    CHECK(r.provenance.reference_kind == "missing");
    CHECK(r.provenance.reference_obs_id.empty());
    // The computed side is still fully attributed.
    CHECK(r.provenance.computed_recipe_id == "recipe-xtb-gfn2-v1");
}

TEST_CASE(compare_reference_value_unknown_abstains) {
    const auto set = make_calibration_fixture_set();
    const auto ev = make_calibration_evidence_fixture();
    const auto pol = make_fixed_tolerance_policy();
    const auto r = compare_value(set, ev, pol, "val-unknown-v5");
    CHECK(r.verdict == CalibrationVerdict::Abstain);
    // Reference gate fires before the computed-unknown gate.
    CHECK(r.abstain_reason == AbstainReason::ReferenceValueUnknown);
    CHECK(!r.delta.known());
}

// ---------- comparison: uncertainty ----------

TEST_CASE(compare_unknown_uncertainty_caps_at_marginal) {
    const auto set = make_calibration_fixture_set();
    const auto ev = make_calibration_evidence_fixture();
    const auto pol = make_fixed_tolerance_policy();
    const auto r = compare_value(set, ev, pol, "val-nounc-v6");
    // delta 0.0 would be agreement if uncertainty were ignored; the gap
    // caps it at marginal and the band is tolerance-only.
    CHECK(r.verdict == CalibrationVerdict::Marginal);
    CHECK(std::abs(*r.delta.value) < 1e-12);
    CHECK(std::abs(*r.allowed_band.value - 4.0) < 1e-12);
    bool noted = false;
    for (const auto& n : r.notes)
        if (n.find("uncertainty") != std::string::npos) noted = true;
    CHECK(noted);
}

// ---------- comparison: recipe mismatch / schema / convergence / units ----

TEST_CASE(compare_recipe_mismatch_abstains) {
    const auto set = make_calibration_fixture_set();
    const auto ev = make_calibration_evidence_fixture();
    const auto pol = make_fixed_tolerance_policy();
    // def2-basis value vs numerical reference naming the gfn2 recipe.
    const auto r = compare_value(set, ev, pol, "val-mismatch-v2");
    CHECK(r.verdict == CalibrationVerdict::Abstain);
    CHECK(r.abstain_reason == AbstainReason::RecipeMismatch);
    CHECK(!r.delta.known());
    // tblite-engine value vs the same reference recipe.
    const auto r11 = compare_value(set, ev, pol, "val-refmismatch-v11");
    CHECK(r11.verdict == CalibrationVerdict::Abstain);
    CHECK(r11.abstain_reason == AbstainReason::RecipeMismatch);
    // Exact recipe match on the same reference class DOES agree.
    const auto r12 = compare_value(set, ev, pol, "val-refmatch-v12");
    CHECK(r12.verdict == CalibrationVerdict::Agreement);
    CHECK(r12.provenance.reference_kind == "numerical-reference");
    CHECK(r12.provenance.reference_recipe_id == "recipe-xtb-gfn2-v1");
}

TEST_CASE(compare_schema_invalid_and_nonconverged_and_units_abstain) {
    const auto set = make_calibration_fixture_set();
    const auto ev = make_calibration_evidence_fixture();
    const auto pol = make_fixed_tolerance_policy();
    const auto schema = compare_value(set, ev, pol, "val-schema-v7");
    CHECK(schema.verdict == CalibrationVerdict::Abstain);
    CHECK(schema.abstain_reason == AbstainReason::SchemaInvalid);

    const auto conv = compare_value(set, ev, pol, "val-nonconv-v10");
    CHECK(conv.verdict == CalibrationVerdict::Abstain);
    CHECK(conv.abstain_reason == AbstainReason::NonConverged);

    const auto units = compare_value(set, ev, pol, "val-units-v9");
    CHECK(units.verdict == CalibrationVerdict::Abstain);
    CHECK(units.abstain_reason == AbstainReason::UnitsMismatch);
    CHECK(!units.delta.known());

    // Unknown value id is a loud schema-invalid abstention.
    const auto missing = compare_value(set, ev, pol, "val-does-not-exist");
    CHECK(missing.verdict == CalibrationVerdict::Abstain);
    CHECK(missing.abstain_reason == AbstainReason::SchemaInvalid);
}

// ---------- batch behaviour ----------

TEST_CASE(compare_all_deterministic_and_summary_exact) {
    const auto set = make_calibration_fixture_set();
    const auto ev = make_calibration_evidence_fixture();
    const auto pol = make_fixed_tolerance_policy();
    const auto a = compare_all(set, ev, pol);
    const auto b = compare_all(set, ev, pol);
    CHECK(a.size() == set.values.size());
    for (size_t i = 0; i < a.size(); ++i) CHECK(result_digest(a[i]) == result_digest(b[i]));
    // Order follows set order.
    CHECK(a[0].value_id == "val-agree-v1");

    const auto s = summarize(a);
    CHECK(s.total == 12);
    CHECK(s.agreement == 2);     // v1, v12
    CHECK(s.marginal == 2);      // v4, v6 (uncertainty-capped)
    CHECK(s.disagreement == 1);  // v3
    CHECK(s.abstain == 7);       // v2, v5, v7, v8, v9, v10, v11
    CHECK(s.abstain_missing_evidence == 1);   // v8
    CHECK(s.abstain_recipe_mismatch == 2);    // v2, v11
    CHECK(s.mean_abs_delta.known());
    // mean of |−2|, |5.6|, |45|, |0|, |−0.2| = 52.8/5 = 10.56
    CHECK(std::abs(*s.mean_abs_delta.value - 10.56) < 1e-12);
}

TEST_CASE(compare_evidence_class_preference_is_deterministic) {
    // Build a tiny world where two classes match the same pair; the
    // experimental record must win over the numerical reference.
    CalibrationSet set;
    set.name = "t"; set.provenance = "t";
    CalculationRecipe r = make_calibration_fixture_set().recipes[0];
    set.recipes.push_back(r);
    auto v = make_value("v", r.id, "s", "q", -32.0, "kJ/mol", 1.5);
    set.values.push_back(v);

    EvidenceRegistry ev;
    ev.name = "e"; ev.provenance = "e";
    ReferenceObservation num;
    num.obs_id = "o-num"; num.kind = EvidenceKind::NumericalReference;
    num.species_id = "s"; num.quantity = "q";
    num.value = TriValue<double>{-32.0, "x"}; num.units = "kJ/mol";
    num.uncertainty = TriValue<double>{0.0, "x"};
    num.citation = "c"; num.reference_method = "m";  // no recipe named
    ev.observations.push_back(num);
    ReferenceObservation expb = num;
    expb.obs_id = "o-exp"; expb.kind = EvidenceKind::Experimental;
    expb.value = TriValue<double>{-99.0, "x"};  // far away: wins by class
    ev.observations.push_back(expb);

    const auto res = compare_value(set, ev, make_fixed_tolerance_policy(), "v");
    CHECK(res.provenance.reference_obs_id == "o-exp");
    CHECK(res.verdict == CalibrationVerdict::Disagreement);
}
