// Organic Synthesis Planner - recipe ladder / selector / holdout tests
// (OSP-CALIB-05). All fixtures are synthetic low-risk educational records;
// expectations are pinned exactly (deterministic, offline, no engines run).
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "core/osp/recipe_ladder.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

std::vector<EngineStatus> all_available() {
    std::vector<EngineStatus> out;
    for (EngineKind k : {EngineKind::Rdkit, EngineKind::Tblite, EngineKind::Xtb,
                         EngineKind::Cp2k, EngineKind::Psi4}) {
        EngineStatus st;
        st.kind = k;
        if (k == EngineKind::Xtb || k == EngineKind::Cp2k ||
            k == EngineKind::Psi4) {
            st.availability = EngineAvailability::Available;
            st.version = "test-1.0";
            st.probe_detail = "canned available (test)";
        } else {
            st.availability = EngineAvailability::NotProbed;
            st.probe_detail = "not needed by ladder (test)";
        }
        out.push_back(st);
    }
    return out;
}

std::vector<EngineStatus> xtb_missing() {
    auto v = all_available();
    for (auto& s : v)
        if (s.kind == EngineKind::Xtb) {
            s.availability = EngineAvailability::NotInstalled;
            s.version.clear();
            s.probe_detail = "canned missing (test)";
        }
    return v;
}

std::vector<EngineStatus> none_available() {
    std::vector<EngineStatus> out;
    for (EngineKind k : {EngineKind::Rdkit, EngineKind::Tblite, EngineKind::Xtb,
                         EngineKind::Cp2k, EngineKind::Psi4}) {
        EngineStatus st;
        st.kind = k;
        st.availability = EngineAvailability::NotInstalled;
        st.probe_detail = "canned missing (test)";
        out.push_back(st);
    }
    return out;
}

bool has_recipe_issue(const std::vector<RecipeIssue>& issues,
                      std::string_view field_sub) {
    for (const auto& i : issues)
        if (i.field.find(field_sub) != std::string::npos) return true;
    return false;
}

bool has_eval_issue(const std::vector<EvalIssue>& issues,
                    std::string_view id_sub, std::string_view field_sub,
                    std::string_view msg_sub = "") {
    for (const auto& i : issues) {
        if (i.record_id.find(id_sub) == std::string::npos) continue;
        if (i.field.find(field_sub) == std::string::npos) continue;
        if (!msg_sub.empty() && i.message.find(msg_sub) == std::string::npos)
            continue;
        return true;
    }
    return false;
}

bool has_leak(const std::vector<LeakageIssue>& issues,
              std::string_view detail_sub) {
    for (const auto& i : issues)
        if (i.detail.find(detail_sub) != std::string::npos) return true;
    return false;
}

MoleculeDescriptors desc_for(const LadderBenchmarkSet& set,
                             std::string_view case_id) {
    const auto* c = set.find(case_id);
    return describe_molecule(c->xyz, c->charge, c->multiplicity);
}

}  // namespace

// ---------- fixtures validate and stay deterministic ----------

TEST_CASE(ladder_fixtures_validate_cleanly_and_stay_deterministic) {
    const auto ladder = make_recipe_ladder_v1();
    CHECK(validate_ladder(ladder).empty());
    CHECK(ladder.rungs.size() == 3u);
    CHECK(ladder.find_by_kind(LadderRungKind::Semiempirical) != nullptr);
    CHECK(ladder.find_by_kind(LadderRungKind::Dft) != nullptr);
    CHECK(ladder.find_by_kind(LadderRungKind::Wavefunction) != nullptr);
    // Cost ranks strictly increasing, cheapest first.
    CHECK(ladder.rungs[0].cost_rank == 0);
    CHECK(ladder.rungs[1].cost_rank == 1);
    CHECK(ladder.rungs[2].cost_rank == 2);
    CHECK(ladder.rungs[0].engine == EngineKind::Xtb);
    CHECK(ladder.rungs[1].engine == EngineKind::Cp2k);
    CHECK(ladder.rungs[2].engine == EngineKind::Psi4);
    // Every rung recipe is schema-valid (derived from typed configs).
    for (const auto& r : ladder.rungs) CHECK(validate_recipe(r.recipe).empty());

    const auto set = make_ladder_benchmark_set_v1();
    CHECK(validate_ladder_benchmark_set(set).empty());
    CHECK(set.cases.size() == 6u);
    CHECK(set.find("ladder-h2o-a") != nullptr);
    CHECK(set.find("ladder-h2o-triplet") != nullptr);
    CHECK(set.find("no-such-case") == nullptr);

    // Deterministic: identical digests on repeat.
    const auto set2 = make_ladder_benchmark_set_v1();
    CHECK(ladder_benchmark_digest(set) == ladder_benchmark_digest(set2));
    const auto ladder2 = make_recipe_ladder_v1();
    CHECK(ladder2.rungs[0].recipe.signature() ==
          ladder.rungs[0].recipe.signature());

    // Provenance declares synthetic.
    CHECK(std::string(ladder_provenance()).find("SYNTHETIC") !=
          std::string::npos);
    CHECK(std::string(ladder_benchmark_provenance()).find("SYNTHETIC") !=
          std::string::npos);
    CHECK(std::string(selector_provenance()).find("no fitting") !=
          std::string::npos);
}

TEST_CASE(ladder_validation_rejects_broken_ladders) {
    auto ladder = make_recipe_ladder_v1();
    // Duplicate rung id.
    ladder.rungs[1].rung_id = ladder.rungs[0].rung_id;
    CHECK(has_recipe_issue(validate_ladder(ladder), "rung_id"));

    // Broken recipe (empty method).
    ladder = make_recipe_ladder_v1();
    ladder.rungs[0].recipe.method.clear();
    CHECK(has_recipe_issue(validate_ladder(ladder), "recipe.method"));

    // Negative uncertainty / cost.
    ladder = make_recipe_ladder_v1();
    ladder.rungs[2].uncertainty_kj = -1.0;
    CHECK(has_recipe_issue(validate_ladder(ladder), "uncertainty_kj"));
    ladder.rungs[2].uncertainty_kj = 2.0;
    ladder.rungs[2].cost_weight = -5.0;
    CHECK(has_recipe_issue(validate_ladder(ladder), "cost_weight"));

    // Cost ranks must strictly increase.
    ladder = make_recipe_ladder_v1();
    ladder.rungs[1].cost_rank = 0;
    CHECK(has_recipe_issue(validate_ladder(ladder), "cost_rank"));

    // Missing kind.
    ladder = make_recipe_ladder_v1();
    ladder.rungs.pop_back();
    CHECK(has_recipe_issue(validate_ladder(ladder), "rungs"));

    // Bad applicability (charge range inverted, non-allowlisted element).
    ladder = make_recipe_ladder_v1();
    ladder.rungs[0].applicability.min_charge = 2;
    ladder.rungs[0].applicability.max_charge = -2;
    CHECK(has_recipe_issue(validate_ladder(ladder), "charge"));
    ladder = make_recipe_ladder_v1();
    ladder.rungs[0].applicability.allowed_elements = {"Fe"};
    CHECK(has_recipe_issue(validate_ladder(ladder), "allowed_elements"));
}

TEST_CASE(ladder_benchmark_validation_rejects_bad_cases) {
    // Bad XYZ (non-allowlisted element).
    auto set = make_ladder_benchmark_set_v1();
    set.cases[0].xyz = "1\nc\nFe 0 0 0\n";
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set), "ladder-h2o-a",
                         "xyz"));

    // Missing scaffold.
    set = make_ladder_benchmark_set_v1();
    set.cases[0].groups.scaffold_id.clear();
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set), "ladder-h2o-a",
                         "scaffold", "non-empty"));

    // Yield-derived energy method rejected.
    set = make_ladder_benchmark_set_v1();
    set.cases[0].reference_method = "yield-derived estimate";
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set), "ladder-h2o-a",
                         "reference_method", "yield"));

    // Outcome with energy units rejected.
    set = make_ladder_benchmark_set_v1();
    set.cases[0].outcome.units = "kJ/mol";
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set), "ladder-h2o-a",
                         "outcome.units", "percent"));

    // Product outcome must not carry a numeric value.
    set = make_ladder_benchmark_set_v1();
    set.cases[5].outcome.value = TriValue<double>{1.0, "x"};
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set),
                         "ladder-ch4-cation", "outcome.value",
                         "must not carry"));

    // Unknown computed energy needs a failure detail.
    set = make_ladder_benchmark_set_v1();
    set.cases[0].computed[0].energy_kj = TriValue<double>{};
    set.cases[0].computed[0].failure_detail.clear();
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set), "ladder-h2o-a",
                         "failure_detail"));

    // Duplicate case id.
    set = make_ladder_benchmark_set_v1();
    set.cases[1].case_id = set.cases[0].case_id;
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set), "ladder-h2o-a",
                         "case_id", "duplicate"));

    // charge_spin must match charge/multiplicity.
    set = make_ladder_benchmark_set_v1();
    set.cases[0].charge_spin = "1 / doublet";
    CHECK(has_eval_issue(validate_ladder_benchmark_set(set), "ladder-h2o-a",
                         "charge_spin"));
}

// ---------- descriptors and applicability ----------

TEST_CASE(ladder_descriptors_parse_allowlisted_xyz) {
    const auto h2o =
        describe_molecule(benchmark_xyz_h2o(), 0, 1);
    CHECK(h2o.xyz_valid);
    CHECK(h2o.num_atoms == 3);
    CHECK(h2o.heavy_atom_count == 1);
    CHECK(h2o.has_heteroatom);
    CHECK(h2o.elements.size() == 3u);
    CHECK(h2o.elements[0] == "O");

    const auto h2 = describe_molecule(benchmark_xyz_h2(), 0, 1);
    CHECK(h2.xyz_valid);
    CHECK(h2.num_atoms == 2);
    CHECK(h2o.xyz_detail == "ok");

    const auto ch4 = describe_molecule(benchmark_xyz_ch4(), 0, 1);
    CHECK(ch4.xyz_valid);
    CHECK(ch4.num_atoms == 5);
    CHECK(ch4.heavy_atom_count == 1);

    const auto bad = describe_molecule("1\nc\nFe 0 0 0\n", 0, 1);
    CHECK(!bad.xyz_valid);
    CHECK(!bad.xyz_detail.empty());
}

TEST_CASE(ladder_applicability_gates_domains) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto* semi = ladder.find_by_kind(LadderRungKind::Semiempirical);
    const auto* dft = ladder.find_by_kind(LadderRungKind::Dft);
    const auto* wf = ladder.find_by_kind(LadderRungKind::Wavefunction);
    std::string why;

    // Triplet: semi and wf cap at doublet, DFT covers it.
    const auto trip = desc_for(set, "ladder-h2o-triplet");
    CHECK(!rung_applicable(*semi, trip, why));
    CHECK(!why.empty());
    CHECK(!rung_applicable(*wf, trip, why));
    CHECK(rung_applicable(*dft, trip, why));

    // Cation doublet: all rungs cover it.
    const auto cat = desc_for(set, "ladder-ch4-cation");
    CHECK(rung_applicable(*semi, cat, why));
    CHECK(rung_applicable(*dft, cat, why));
    CHECK(rung_applicable(*wf, cat, why));

    // Invalid XYZ never applicable.
    MoleculeDescriptors bad;
    bad.xyz_valid = false;
    bad.xyz_detail = "xyz: empty";
    CHECK(!rung_applicable(*semi, bad, why));
}

// ---------- selector ----------

TEST_CASE(ladder_selector_picks_cheapest_when_all_available) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto settings = make_selector_settings_v1();
    const auto engines = all_available();
    const auto desc = desc_for(set, "ladder-h2o-a");
    const auto dec =
        decide_rung(ladder, "ladder-h2o-a", desc, LadderObservation{}, engines,
                    settings);
    CHECK(!dec.abstained);
    CHECK(dec.selected_rung_id == "ladder-xtb-gfn2-v1");
    CHECK(!dec.reasons.empty());
    // Deterministic on repeat.
    const auto dec2 =
        decide_rung(ladder, "ladder-h2o-a", desc, LadderObservation{}, engines,
                    settings);
    CHECK(dec2.selected_rung_id == dec.selected_rung_id);
}

TEST_CASE(ladder_selector_escalates_on_triplet_and_flags) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto settings = make_selector_settings_v1();
    const auto engines = all_available();

    // Triplet skips semi (multiplicity cap + domain) and wf (domain).
    const auto trip = desc_for(set, "ladder-h2o-triplet");
    const auto dec =
        decide_rung(ladder, "ladder-h2o-triplet", trip, LadderObservation{},
                    engines, settings);
    CHECK(!dec.abstained);
    CHECK(dec.selected_rung_id == "ladder-cp2k-b3lyp-v1");

    // Spin contamination escalates away from semi on a singlet.
    LadderObservation spin;
    spin.spin_contaminated = true;
    const auto desc = desc_for(set, "ladder-h2o-a");
    const auto dec2 = decide_rung(ladder, "ladder-h2o-a", desc, spin, engines,
                                  settings);
    CHECK(!dec2.abstained);
    CHECK(dec2.selected_rung_id == "ladder-cp2k-b3lyp-v1");

    // SCF failure flag escalates the same way.
    LadderObservation scf;
    scf.scf_converged = false;
    const auto dec3 = decide_rung(ladder, "ladder-h2o-a", desc, scf, engines,
                                  settings);
    CHECK(dec3.selected_rung_id == "ladder-cp2k-b3lyp-v1");
}

TEST_CASE(ladder_selector_respects_availability_and_uncertainty) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    auto settings = make_selector_settings_v1();
    const auto desc = desc_for(set, "ladder-h2o-a");

    // xTB missing -> DFT (next cheapest available).
    const auto dec = decide_rung(ladder, "ladder-h2o-a", desc,
                                 LadderObservation{}, xtb_missing(), settings);
    CHECK(!dec.abstained);
    CHECK(dec.selected_rung_id == "ladder-cp2k-b3lyp-v1");

    // Nothing available -> EngineUnavailable abstention.
    const auto dec2 = decide_rung(ladder, "ladder-h2o-a", desc,
                                  LadderObservation{}, none_available(),
                                  settings);
    CHECK(dec2.abstained);
    CHECK(dec2.abstain_reason == LadderAbstainReason::EngineUnavailable);

    // Uncertainty cap below every rung -> UncertaintyTooHigh.
    settings.max_uncertainty_kj = 1.0;
    const auto dec3 = decide_rung(ladder, "ladder-h2o-a", desc,
                                  LadderObservation{}, all_available(),
                                  settings);
    CHECK(dec3.abstained);
    CHECK(dec3.abstain_reason == LadderAbstainReason::UncertaintyTooHigh);

    // Escalation disabled: cheapest rung only.
    settings = make_selector_settings_v1();
    settings.allow_escalation = false;
    const auto trip = desc_for(set, "ladder-h2o-triplet");
    const auto dec4 =
        decide_rung(ladder, "ladder-h2o-triplet", trip, LadderObservation{},
                    all_available(), settings);
    CHECK(dec4.abstained);
    CHECK(dec4.abstain_reason == LadderAbstainReason::NoApplicableRung);
}

TEST_CASE(ladder_fixed_baselines_pin_without_escalation) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto settings = make_selector_settings_v1();
    const auto engines = all_available();

    const auto desc = desc_for(set, "ladder-h2o-a");
    const auto semi = decide_fixed_rung(ladder, LadderStrategy::FixedDft,
                                        "ladder-h2o-a", desc, engines,
                                        settings);
    CHECK(!semi.abstained);
    CHECK(semi.selected_rung_id == "ladder-cp2k-b3lyp-v1");

    // Triplet: fixed semi and fixed wf abstain as inapplicable (no rescue).
    const auto trip = desc_for(set, "ladder-h2o-triplet");
    const auto fsemi = decide_fixed_rung(ladder,
                                         LadderStrategy::FixedSemiempirical,
                                         "ladder-h2o-triplet", trip, engines,
                                         settings);
    CHECK(fsemi.abstained);
    CHECK(fsemi.abstain_reason == LadderAbstainReason::NoApplicableRung);
    const auto fwf = decide_fixed_rung(ladder,
                                       LadderStrategy::FixedWavefunction,
                                       "ladder-h2o-triplet", trip, engines,
                                       settings);
    CHECK(fwf.abstained);
    CHECK(fwf.abstain_reason == LadderAbstainReason::NoApplicableRung);

    // xTB missing: fixed semi abstains EngineUnavailable, fixed DFT proceeds.
    const auto fsemi2 = decide_fixed_rung(
        ladder, LadderStrategy::FixedSemiempirical, "ladder-h2o-a", desc,
        xtb_missing(), settings);
    CHECK(fsemi2.abstained);
    CHECK(fsemi2.abstain_reason == LadderAbstainReason::EngineUnavailable);
}

// ---------- scoring reuses the verified comparator ----------

TEST_CASE(ladder_score_case_agreement_marginal_and_nonconverged) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto engines = all_available();
    const auto selector = make_selector_settings_v1();
    const auto tol = make_fixed_tolerance_policy();

    // H2O-a semi: delta 2.0, band 4+2.5=6.5 -> Agreement.
    const auto s1 = score_case(ladder, set, "ladder-h2o-a",
                               LadderStrategy::FixedSemiempirical, engines,
                               selector, tol);
    CHECK(s1.scored);
    CHECK(s1.comparison.verdict == CalibrationVerdict::Agreement);
    CHECK(std::abs(*s1.abs_error_kj.value - 2.0) < 1e-12);
    CHECK(std::abs(*s1.comparison.allowed_band.value - 6.5) < 1e-12);
    CHECK(std::abs(s1.cost_weight - 1.0) < 1e-12);

    // CH4-a semi: delta 7.0, band 4+2.7=6.7 -> Marginal (within 2x).
    const auto s4 = score_case(ladder, set, "ladder-ch4-a",
                               LadderStrategy::FixedSemiempirical, engines,
                               selector, tol);
    CHECK(s4.scored);
    CHECK(s4.comparison.verdict == CalibrationVerdict::Marginal);
    CHECK(std::abs(*s4.abs_error_kj.value - 7.0) < 1e-12);

    // H2O-b semi SCF failure: fixed semi abstains NonConverged.
    const auto s2 = score_case(ladder, set, "ladder-h2o-b",
                               LadderStrategy::FixedSemiempirical, engines,
                               selector, tol);
    CHECK(!s2.scored);
    CHECK(s2.decision.abstain_reason == LadderAbstainReason::NonConverged);
    CHECK(!s2.abs_error_kj.known());

    // Selector rescues H2O-b via DFT escalation and scores Agreement.
    const auto s2sel = score_case(ladder, set, "ladder-h2o-b",
                                  LadderStrategy::Selector, engines, selector,
                                  tol);
    CHECK(s2sel.scored);
    CHECK(s2sel.decision.selected_rung_id == "ladder-cp2k-b3lyp-v1");
    CHECK(s2sel.comparison.verdict == CalibrationVerdict::Agreement);
    CHECK(std::abs(*s2sel.abs_error_kj.value - 1.5) < 1e-12);
    bool escalated = false;
    for (const auto& r : s2sel.decision.reasons)
        if (r.find("escalated") != std::string::npos) escalated = true;
    CHECK(escalated);
}

TEST_CASE(ladder_selector_beats_fixed_on_triplet) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto engines = all_available();
    const auto selector = make_selector_settings_v1();
    const auto tol = make_fixed_tolerance_policy();

    const auto sel = score_case(ladder, set, "ladder-h2o-triplet",
                                LadderStrategy::Selector, engines, selector,
                                tol);
    CHECK(sel.scored);
    CHECK(sel.decision.selected_rung_id == "ladder-cp2k-b3lyp-v1");
    CHECK(sel.comparison.verdict == CalibrationVerdict::Agreement);

    const auto fsemi = score_case(ladder, set, "ladder-h2o-triplet",
                                  LadderStrategy::FixedSemiempirical, engines,
                                  selector, tol);
    CHECK(!fsemi.scored);
    CHECK(fsemi.decision.abstain_reason ==
          LadderAbstainReason::NoApplicableRung);
    const auto fwf = score_case(ladder, set, "ladder-h2o-triplet",
                                LadderStrategy::FixedWavefunction, engines,
                                selector, tol);
    CHECK(!fwf.scored);
}

TEST_CASE(ladder_unknown_uncertainty_caps_at_marginal) {
    auto ladder = make_recipe_ladder_v1();
    auto set = make_ladder_benchmark_set_v1();
    // Drop the computed uncertainty on H2O-a semi: delta 2.0 would agree,
    // the gap caps it at marginal with a tolerance-only band.
    for (auto& c : set.cases)
        if (c.case_id == "ladder-h2o-a")
            for (auto& v : c.computed)
                if (v.rung_id == "ladder-xtb-gfn2-v1")
                    v.uncertainty_kj = TriValue<double>{};
    const auto s = score_case(ladder, set, "ladder-h2o-a",
                              LadderStrategy::FixedSemiempirical,
                              all_available(), make_selector_settings_v1(),
                              make_fixed_tolerance_policy());
    CHECK(s.scored);
    CHECK(s.comparison.verdict == CalibrationVerdict::Marginal);
    CHECK(std::abs(*s.comparison.allowed_band.value - 4.0) < 1e-12);
}

TEST_CASE(ladder_outcome_labels_never_change_energy_metrics) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto engines = all_available();
    const auto selector = make_selector_settings_v1();
    const auto tol = make_fixed_tolerance_policy();

    const auto base = score_case(ladder, set, "ladder-h2o-a",
                                 LadderStrategy::Selector, engines, selector,
                                 tol);
    auto mutated = set;
    for (auto& c : mutated.cases)
        if (c.case_id == "ladder-h2o-a") {
            c.outcome.label = "low-yield";
            c.outcome.value = TriValue<double>{3.0, "x"};
            c.outcome.units = "percent";
        }
    const auto alt = score_case(ladder, mutated, "ladder-h2o-a",
                                LadderStrategy::Selector, engines, selector,
                                tol);
    CHECK(base.scored && alt.scored);
    CHECK(std::abs(*base.abs_error_kj.value - *alt.abs_error_kj.value) <
          1e-12);
    CHECK(base.comparison.verdict == alt.comparison.verdict);
    CHECK(std::abs(base.cost_weight - alt.cost_weight) < 1e-12);

    // Outcome-only case: unknown energy ref + outcome label -> OutcomeOnly.
    auto outcome_only = set;
    for (auto& c : outcome_only.cases)
        if (c.case_id == "ladder-h2o-a") {
            c.reference_energy_kj = TriValue<double>{};
            // Outcome label already present ("high-yield").
        }
    const auto oo = score_case(ladder, outcome_only, "ladder-h2o-a",
                               LadderStrategy::Selector, engines, selector,
                               tol);
    CHECK(!oo.scored);
    CHECK(oo.decision.abstain_reason == LadderAbstainReason::OutcomeOnly);
}

// ---------- grouped holdout splits ----------

TEST_CASE(ladder_splits_are_deterministic_disjoint_and_cover_all) {
    const auto set = make_ladder_benchmark_set_v1();
    for (HoldoutDimension dim :
         {HoldoutDimension::Paper, HoldoutDimension::PatentFamily,
          HoldoutDimension::Scaffold}) {
        SplitPolicy policy;
        policy.dimension = dim;
        policy.holdout_fraction = 0.25;
        const auto a = make_ladder_holdout_split(set, policy);
        const auto b = make_ladder_holdout_split(set, policy);
        CHECK(a.train_ids == b.train_ids);
        CHECK(a.heldout_ids == b.heldout_ids);
        CHECK(a.heldout_groups == b.heldout_groups);
        CHECK(a.heldout_groups.size() == 1u);  // 3 groups -> 1 held out
        CHECK(!a.heldout_ids.empty());
        CHECK(!a.train_ids.empty());
        CHECK(a.train_ids.size() + a.heldout_ids.size() == set.cases.size());
        for (const auto& id : a.train_ids)
            CHECK(std::find(a.heldout_ids.begin(), a.heldout_ids.end(), id) ==
                  a.heldout_ids.end());
        CHECK(std::is_sorted(a.train_ids.begin(), a.train_ids.end()));
        CHECK(std::is_sorted(a.heldout_ids.begin(), a.heldout_ids.end()));
        CHECK(check_ladder_split_leakage(set, a).empty());
    }
}

TEST_CASE(ladder_leakage_check_detects_overlap_and_partition_faults) {
    const auto set = make_ladder_benchmark_set_v1();
    SplitPolicy policy;
    policy.dimension = HoldoutDimension::Scaffold;
    const auto clean = make_ladder_holdout_split(set, policy);
    CHECK(check_ladder_split_leakage(set, clean).empty());

    auto both = clean;
    both.train_ids.push_back(both.heldout_ids.front());
    CHECK(has_leak(check_ladder_split_leakage(set, both), "both sides"));

    auto missing = clean;
    missing.train_ids.pop_back();
    CHECK(has_leak(check_ladder_split_leakage(set, missing), "neither side"));

    auto tampered = clean;
    tampered.heldout_groups = {"SCAF-NO-SUCH-GROUP"};
    CHECK(has_leak(check_ladder_split_leakage(set, tampered), "do not match"));
}

// ---------- grouped holdout metrics ----------

TEST_CASE(ladder_holdout_metrics_report_energy_cost_and_availability) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto engines = all_available();
    const auto selector = make_selector_settings_v1();
    const auto tol = make_fixed_tolerance_policy();
    SplitPolicy policy;
    policy.dimension = HoldoutDimension::Scaffold;
    policy.holdout_fraction = 0.25;
    const auto split = make_ladder_holdout_split(set, policy);

    const auto m = score_holdout(ladder, set, split, LadderStrategy::Selector,
                                 engines, selector, tol);
    CHECK(m.strategy == "selector");
    CHECK(m.split_name == "scaffold-holdout-v1");
    CHECK(m.n_total == static_cast<int>(split.heldout_ids.size()));
    CHECK(m.n_scored + m.n_abstained == m.n_total);
    CHECK(m.n_agreement + m.n_marginal + m.n_disagreement == m.n_scored);
    // Selector scores every held-out fixture case (H2O-b rescued, triplet DFT).
    CHECK(m.n_scored == m.n_total);
    CHECK(m.mae_kj.known());
    CHECK(m.max_abs_error_kj.known());
    CHECK(m.mean_cost.known());
    CHECK(m.mean_uncertainty_kj.known());
    // Actual availability snapshot travels with the report.
    CHECK(m.engine_availability.size() == engines.size());
    CHECK(m.provenance.find("SYNTHETIC") != std::string::npos);
    CHECK(m.provenance.find("available:") != std::string::npos);
    // Outcome reporting is present but disjoint from MAE.
    CHECK(m.n_outcome_labelled >= 0);
    CHECK(m.n_outcome_labelled <= m.n_total);
}

TEST_CASE(ladder_compare_strategies_orders_and_separates_outcomes) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto engines = all_available();
    const auto selector = make_selector_settings_v1();
    const auto tol = make_fixed_tolerance_policy();
    SplitPolicy policy;
    policy.dimension = HoldoutDimension::Scaffold;
    const auto split = make_ladder_holdout_split(set, policy);
    const auto all =
        compare_strategies(ladder, set, split, engines, selector, tol);
    CHECK(all.size() == 4u);
    CHECK(all[0].strategy == "fixed-semiempirical");
    CHECK(all[1].strategy == "fixed-dft");
    CHECK(all[2].strategy == "fixed-wavefunction");
    CHECK(all[3].strategy == "selector");
    for (const auto& m : all) {
        CHECK(m.split_name == split.name);
        CHECK(m.heldout_groups == split.heldout_groups);
        CHECK(m.n_total == static_cast<int>(split.heldout_ids.size()));
    }
    // Fixed costs are pinned per rung when scored.
    if (all[0].mean_cost.known())
        CHECK(std::abs(*all[0].mean_cost.value - 1.0) < 1e-12);
    if (all[1].mean_cost.known())
        CHECK(std::abs(*all[1].mean_cost.value - 10.0) < 1e-12);
    if (all[2].mean_cost.known())
        CHECK(std::abs(*all[2].mean_cost.value - 100.0) < 1e-12);
    // Selector scores at least as many as fixed semi (SCF rescue).
    CHECK(all[3].n_scored >= all[0].n_scored);

    // Relabelling outcomes cannot move MAE or verdict counts.
    auto relabelled = set;
    for (auto& c : relabelled.cases)
        if (!c.outcome.label.empty()) c.outcome.label += "-relabeled";
    const auto alt =
        compare_strategies(ladder, relabelled, split, engines, selector, tol);
    for (std::size_t i = 0; i < all.size(); ++i) {
        CHECK(alt[i].n_scored == all[i].n_scored);
        CHECK(alt[i].n_agreement == all[i].n_agreement);
        if (all[i].mae_kj.known()) {
            CHECK(alt[i].mae_kj.known());
            CHECK(std::abs(*alt[i].mae_kj.value - *all[i].mae_kj.value) <
                  1e-12);
        } else {
            CHECK(!alt[i].mae_kj.known());
        }
    }
}

TEST_CASE(ladder_holdout_reports_engine_gaps_explicitly) {
    const auto ladder = make_recipe_ladder_v1();
    const auto set = make_ladder_benchmark_set_v1();
    const auto selector = make_selector_settings_v1();
    const auto tol = make_fixed_tolerance_policy();
    SplitPolicy policy;
    policy.dimension = HoldoutDimension::Scaffold;
    const auto split = make_ladder_holdout_split(set, policy);

    // No engines available: every strategy abstains on availability.
    const auto m = score_holdout(ladder, set, split, LadderStrategy::Selector,
                                 none_available(), selector, tol);
    CHECK(m.n_scored == 0);
    CHECK(m.n_abstained == m.n_total);
    CHECK(!m.mae_kj.known());
    CHECK(!m.mean_cost.known());
    CHECK(m.n_abstain_engine_unavailable == m.n_total);
    CHECK(ladder_engine_summary(none_available()).find("available:") ==
          std::string::npos);
    CHECK(ladder_engine_summary(all_available()).find("xtb@test-1.0") !=
          std::string::npos);
}

TEST_CASE(ladder_digest_is_order_stable_and_change_sensitive) {
    const auto set = make_ladder_benchmark_set_v1();
    const std::string base = ladder_benchmark_digest(set);
    auto reversed = set;
    std::reverse(reversed.cases.begin(), reversed.cases.end());
    CHECK(ladder_benchmark_digest(reversed) == base);

    auto mutated = set;
    mutated.cases[0].reference_energy_kj = TriValue<double>{0.0, "x"};
    CHECK(ladder_benchmark_digest(mutated) != base);
    mutated = set;
    mutated.cases[0].outcome.label = "relabeled";
    CHECK(ladder_benchmark_digest(mutated) != base);
    mutated = set;
    mutated.cases[0].computed[0].energy_kj = TriValue<double>{0.0, "x"};
    CHECK(ladder_benchmark_digest(mutated) != base);
}
