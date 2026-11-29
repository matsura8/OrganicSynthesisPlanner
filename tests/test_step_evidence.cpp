// Organic Synthesis Planner - per-step evidence and separation checks.
// SPDX-License-Identifier: Apache-2.0
//
// OSP-APP-05 through normal entry points: group registry validation,
// competing-group true/false positives, conditions/solvent reporting,
// byproduct kinds and amounts, LC/distillation thresholds including
// unsupported and unknown paths, evidence-kind preservation and the
// approved compare_routes() integration. Offline, CPU-only, synthetic
// low-risk educational fixtures only.
#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "core/osp/fixtures.hpp"
#include "core/osp/route_compare.hpp"
#include "core/osp/search_fixtures.hpp"
#include "core/osp/step_evidence.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

SearchStep make_step(const std::string& tpl, const std::string& scope,
                     const std::vector<std::string>& reactants, int depth) {
    SearchStep s;
    s.template_id = tpl;
    s.template_name = "test " + tpl;
    s.scope = scope;
    s.review_ref = "review:test#" + tpl;
    s.reactant_molecule_ids = reactants;
    s.depth = depth;
    return s;
}

SearchRoute make_route(const std::string& id,
                       const std::vector<SearchStep>& steps) {
    SearchRoute r;
    r.id = id;
    r.target_molecule_id = "mol-target";
    r.steps = steps;
    return r;
}

ChemoAssessment make_chemo(const std::string& key, ChemoVerdict verdict,
                           const std::vector<CompetingSite>& sites) {
    ChemoAssessment c;
    c.step_key = key;
    c.verdict = verdict;
    c.competing_sites = sites;
    c.confidence = Confidence::Medium;
    c.source = "demo-board-v1";
    c.citation = "review:test#chemo";
    return c;
}

SeparationBoard single_row_board(const SeparationRow& row) {
    SeparationBoard b;
    b.name = "test-separation-v1";
    b.provenance = "test synthetic separation board";
    b.covered_scopes = {"acyl-transfer", "c-c-bond"};
    b.rows.push_back(row);
    return b;
}

SeparationRow gap_row(const std::string& tpl, double bp, bool bp_known,
                      double bp_unc, bool unc_known, double rf, bool rf_known,
                      double rf_unc, bool rf_unc_known) {
    SeparationRow r;
    r.template_id = tpl;
    if (bp_known) {
        r.delta_bp_c.value = bp;
        r.delta_bp_c.source = "fixture:test";
    } else {
        r.delta_bp_c.source = "fixture:test";
    }
    if (unc_known) {
        r.delta_bp_uncertainty_c.value = bp_unc;
        r.delta_bp_uncertainty_c.source = "fixture:test";
    } else {
        r.delta_bp_uncertainty_c.source = "fixture:test";
    }
    if (rf_known) {
        r.delta_rf.value = rf;
        r.delta_rf.source = "fixture:test";
    } else {
        r.delta_rf.source = "fixture:test";
    }
    if (rf_unc_known) {
        r.delta_rf_uncertainty.value = rf_unc;
        r.delta_rf_uncertainty.source = "fixture:test";
    } else {
        r.delta_rf_uncertainty.source = "fixture:test";
    }
    r.thermally_labile = false;
    r.silica_sensitive = false;
    r.kind = EvidenceKind::Experimental;
    r.confidence = Confidence::Medium;
    r.source = "test-separation-v1";
    r.citation = "review:test#sep";
    return r;
}

}  // namespace

TEST_CASE(step_evidence_boards_validate_clean) {
    const Dataset ds = make_synthetic_dataset();
    CHECK(validate_group_registry(make_demo_group_registry(), ds).empty());
    CHECK(validate_conditions_board(make_demo_conditions_board()).empty());
    CHECK(validate_byproduct_board(make_demo_byproduct_board()).empty());
    CHECK(validate_separation_board(make_demo_separation_board()).empty());
    CHECK(std::string(demo_group_registry_provenance()).find("synthetic") !=
          std::string::npos);
    CHECK(std::string(demo_conditions_provenance()).find("synthetic") !=
          std::string::npos);
    CHECK(std::string(demo_byproduct_provenance()).find("synthetic") !=
          std::string::npos);
    CHECK(std::string(demo_separation_provenance()).find("synthetic") !=
          std::string::npos);
}

TEST_CASE(step_evidence_group_registry_lookup_and_unknown) {
    const GroupRegistry g = make_demo_group_registry();
    CHECK(!demo_group_vocabulary().empty());
    const MoleculeGroupRecord* smb = g.find("mol-sm-b");
    CHECK(smb != nullptr);
    if (!smb) return;
    CHECK(std::find(smb->group_ids.begin(), smb->group_ids.end(), "amine") !=
          smb->group_ids.end());
    CHECK(std::find(smb->group_ids.begin(), smb->group_ids.end(), "alcohol") !=
          smb->group_ids.end());
    CHECK(g.find("mol-sm-a") != nullptr);
    CHECK(g.find("mol-blocked") == nullptr);  // deliberate unknown
    CHECK(g.find("no-such-molecule") == nullptr);
}

TEST_CASE(step_evidence_group_validation_catches_bad_rows) {
    const Dataset ds = make_synthetic_dataset();
    GroupRegistry bad = make_demo_group_registry();
    bad.records.push_back({"no-such-molecule",
                           {"amine"},
                           "demo-groups-v1",
                           EvidenceKind::ReviewedTemplate,
                           Confidence::Medium,
                           "review:test#bad",
                           ""});
    CHECK(!validate_group_registry(bad, ds).empty());
    GroupRegistry dup = make_demo_group_registry();
    dup.records.push_back(*dup.find("mol-sm-a"));
    CHECK(!validate_group_registry(dup, ds).empty());
    GroupRegistry unk = make_demo_group_registry();
    unk.records.push_back({"mol-sm-a",
                           {"unobtainium-group"},
                           "demo-groups-v1",
                           EvidenceKind::ReviewedTemplate,
                           Confidence::Medium,
                           "review:test#bad",
                           ""});
    CHECK(!validate_group_registry(unk, ds).empty());
}

TEST_CASE(step_evidence_competing_true_positive_T2) {
    const GroupRegistry g = make_demo_group_registry();
    const AssessmentBoard board = make_demo_assessment_board();
    SearchRoute r = make_route(
        "t2-route", {make_step("tpl-T2", "c-c-bond",
                               {"mol-intermediate", "mol-sm-b"}, 0)});
    const RouteAssessments ra = assess_route(r, board);
    CHECK(ra.chemo.size() == 1);
    CHECK(ra.chemo[0].verdict == ChemoVerdict::MixedSites);
    const GroupCheck gc = check_competing_groups(r.steps[0], ra.chemo[0], g);
    CHECK(gc.flag_upheld);
    CHECK(!gc.false_positive);
    CHECK(!gc.registry_unknown);
    CHECK(!gc.unmapped_label);
    CHECK(!gc.matched_groups.empty());
    CHECK(gc.spurious_groups.empty());
    CHECK(gc.note.find("upheld") != std::string::npos);
}

TEST_CASE(step_evidence_competing_false_positive_detected) {
    const GroupRegistry g = make_demo_group_registry();
    // mol-sm-a carries only carboxylic-acid; flagging amine is spurious.
    SearchStep s =
        make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0);
    ChemoAssessment c = make_chemo(
        "tpl-T1@0", ChemoVerdict::MixedSites,
        {{"mol-sm-a", "amine site", "test: spurious flag"}});
    const GroupCheck gc = check_competing_groups(s, c, g);
    CHECK(!gc.flag_upheld);
    CHECK(gc.false_positive);
    CHECK(!gc.registry_unknown);
    CHECK(gc.matched_groups.empty());
    CHECK(!gc.spurious_groups.empty());
    CHECK(gc.note.find("FALSE POSITIVE") != std::string::npos);
    CHECK(format_group_check(gc).find("FALSE-POSITIVE") != std::string::npos);
}

TEST_CASE(step_evidence_competing_site_selective_no_flag) {
    const GroupRegistry g = make_demo_group_registry();
    SearchStep s = make_step("tpl-T1", "acyl-transfer",
                             {"mol-intermediate", "mol-sm-b"}, 0);
    ChemoAssessment c =
        make_chemo("tpl-T1@0", ChemoVerdict::SiteSelective, {});
    const GroupCheck gc = check_competing_groups(s, c, g);
    CHECK(!gc.flag_upheld);
    CHECK(!gc.false_positive);
    CHECK(!gc.registry_unknown);
    CHECK(gc.flagged_groups.empty());
    CHECK(gc.note.find("no competing flag") != std::string::npos);
}

TEST_CASE(step_evidence_competing_unknown_registry_stays_unknown) {
    const GroupRegistry g = make_demo_group_registry();
    SearchStep s =
        make_step("tpl-T6", "c-c-bond", {"mol-blocked"}, 0);
    ChemoAssessment c = make_chemo(
        "tpl-T6@0", ChemoVerdict::MixedSites,
        {{"mol-blocked", "amine site", "test: unknown registry"}});
    const GroupCheck gc = check_competing_groups(s, c, g);
    CHECK(gc.registry_unknown);
    CHECK(!gc.false_positive);  // cannot rule in without a record
    CHECK(!gc.flag_upheld);
    CHECK(gc.confidence == Confidence::Unknown);
    CHECK(gc.note.find("registry unknown") != std::string::npos);
}

TEST_CASE(step_evidence_competing_unmapped_label_unknown) {
    const GroupRegistry g = make_demo_group_registry();
    SearchStep s = make_step("tpl-T2", "c-c-bond",
                             {"mol-intermediate", "mol-sm-b"}, 0);
    ChemoAssessment c = make_chemo(
        "tpl-T2@0", ChemoVerdict::MixedSites,
        {{"mol-sm-b", "mystery site xyz", "test: unmapped"}});
    const GroupCheck gc = check_competing_groups(s, c, g);
    CHECK(gc.unmapped_label);
    CHECK(!gc.false_positive);
    CHECK(!gc.flag_upheld);
    CHECK(gc.confidence == Confidence::Unknown);
}

TEST_CASE(step_evidence_conditions_known_partial_missing) {
    const ConditionsBoard b = make_demo_conditions_board();
    SearchRoute r = make_route(
        "cond-route",
        {make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0),
         make_step("tpl-T4", "acyl-transfer", {"mol-sm-a"}, 1),
         make_step("tpl-T6", "c-c-bond", {"mol-blocked"}, 0)});
    const auto conds = assess_conditions(r, b);
    CHECK(conds.size() == 3);
    CHECK(conds[0].record_present);
    CHECK(conds[0].solvent_name == "demo-ethanol");
    CHECK(conds[0].temp_c.known());
    CHECK(conds[0].kind == EvidenceKind::Experimental);
    // T4 partial: solvent + time known, temp/conc unknown (never zero).
    CHECK(conds[1].record_present);
    CHECK(conds[1].solvent_name == "demo-ethanol");
    CHECK(!conds[1].temp_c.known());
    CHECK(conds[1].time_h.known());
    CHECK(!conds[1].conc_M.known());
    CHECK(conds[1].note.find("partial") != std::string::npos);
    // T6: in scope but no row -> unknown.
    CHECK(!conds[2].record_present);
    CHECK(conds[2].solvent_name == "unknown");
    CHECK(!conds[2].temp_c.known());
    CHECK(format_conditions(conds[2]).find("NO-RECORD") != std::string::npos);
}

TEST_CASE(step_evidence_conditions_out_of_scope_unknown) {
    const ConditionsBoard b = make_demo_conditions_board();
    SearchRoute r = make_route(
        "oos-route", {make_step("tpl-T5", "photoredox", {"mol-sm-a"}, 0)});
    const auto conds = assess_conditions(r, b);
    CHECK(conds.size() == 1);
    CHECK(conds[0].out_of_scope);
    CHECK(!conds[0].record_present);
    CHECK(conds[0].solvent_name == "unknown");
    CHECK(conds[0].confidence == Confidence::Unknown);
}

TEST_CASE(step_evidence_byproduct_kinds_distinct_and_amounts) {
    const ByproductBoard b = make_demo_byproduct_board();
    SearchRoute r = make_route(
        "by-route",
        {make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0),
         make_step("tpl-T2", "c-c-bond", {"mol-sm-b"}, 0)});
    const auto bys = assess_byproducts(r, b);
    CHECK(bys.size() == 2);
    CHECK(bys[0].record_present);
    CHECK(bys[0].byproducts.size() == 1);
    CHECK(bys[0].byproducts[0].kind == EvidenceKind::Experimental);
    CHECK(bys[0].byproducts[0].amount_mol_per_mol.known());
    CHECK(bys[1].record_present);
    CHECK(bys[1].byproducts.size() == 2);
    // Computed vs predicted stay distinct (never collapsed).
    CHECK(bys[1].byproducts[0].kind == EvidenceKind::Computed);
    CHECK(bys[1].byproducts[1].kind == EvidenceKind::Predicted);
    CHECK(bys[1].byproducts[0].amount_mol_per_mol.known());
    CHECK(!bys[1].byproducts[1].amount_mol_per_mol.known());
    CHECK(format_byproducts(bys[1]).find("computed") != std::string::npos ||
          format_byproducts(bys[1]).find("diacylated") != std::string::npos);
}

TEST_CASE(step_evidence_byproduct_none_expected_vs_missing) {
    const ByproductBoard b = make_demo_byproduct_board();
    SearchRoute r = make_route(
        "by-miss",
        {make_step("tpl-T3", "acyl-transfer", {"mol-sm-a"}, 0),
         make_step("tpl-T4", "acyl-transfer", {"mol-sm-a"}, 1),
         make_step("tpl-T6", "c-c-bond", {"mol-blocked"}, 0)});
    const auto bys = assess_byproducts(r, b);
    CHECK(bys[0].record_present);
    CHECK(bys[0].byproducts.empty());  // curated none expected
    CHECK(bys[0].note.find("none expected") != std::string::npos);
    CHECK(!bys[1].record_present);  // row present but record absent
    CHECK(!bys[2].record_present);  // no row at all
    CHECK(format_byproducts(bys[2]).find("<unknown>") != std::string::npos);
}

TEST_CASE(step_evidence_separation_verdicts_match_demo) {
    const SeparationBoard b = make_demo_separation_board();
    SearchRoute r = make_route(
        "sep-route",
        {make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0),
         make_step("tpl-T2", "c-c-bond", {"mol-sm-b"}, 0),
         make_step("tpl-T3", "acyl-transfer", {"mol-sm-a"}, 0)});
    const auto seps = assess_separation(r, b);
    CHECK(seps.size() == 3);
    CHECK(seps[0].record_present);
    CHECK(seps[0].lc == SeparationVerdict::Feasible);
    CHECK(seps[0].distillation == SeparationVerdict::Limited);
    CHECK(seps[0].kind == EvidenceKind::Experimental);
    CHECK(seps[1].lc == SeparationVerdict::Limited);
    CHECK(seps[1].distillation == SeparationVerdict::Infeasible);
    CHECK(seps[2].lc == SeparationVerdict::Feasible);
    CHECK(seps[2].distillation == SeparationVerdict::Feasible);
    CHECK(seps[2].kind == EvidenceKind::Computed);  // distinct class
    CHECK(!seps[0].lc_reason.empty());
    CHECK(!seps[0].distillation_reason.empty());
}

TEST_CASE(step_evidence_separation_unknown_on_missing) {
    const SeparationBoard b = make_demo_separation_board();
    SearchRoute r = make_route(
        "sep-miss",
        {make_step("tpl-T4", "acyl-transfer", {"mol-sm-a"}, 1),
         make_step("tpl-T6", "c-c-bond", {"mol-blocked"}, 0),
         make_step("tpl-T5", "photoredox", {"mol-sm-a"}, 0)});
    const auto seps = assess_separation(r, b);
    // T4: record present but gaps unknown -> Unknown (not guessed).
    CHECK(seps[0].record_present);
    CHECK(seps[0].lc == SeparationVerdict::Unknown);
    CHECK(seps[0].distillation == SeparationVerdict::Unknown);
    // T6: no row -> Unknown + no record.
    CHECK(!seps[1].record_present);
    CHECK(seps[1].lc == SeparationVerdict::Unknown);
    // T5: out of scope -> Unknown + flag.
    CHECK(seps[2].out_of_scope);
    CHECK(seps[2].lc == SeparationVerdict::Unknown);
    CHECK(format_separation(seps[2]).find("OUT-OF-SCOPE") != std::string::npos);
}

TEST_CASE(step_evidence_separation_unsupported_labile_and_silica) {
    SeparationRow labile =
        gap_row("tpl-T1", 60.0, true, 2.0, true, 0.40, true, 0.02, true);
    labile.thermally_labile = true;
    SeparationBoard bl = single_row_board(labile);
    SearchRoute r = make_route(
        "lab-route", {make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0)});
    const auto seps = assess_separation(r, bl);
    CHECK(seps[0].distillation == SeparationVerdict::Unsupported);
    CHECK(seps[0].lc == SeparationVerdict::Feasible);
    CHECK(seps[0].distillation_reason.find("unsupported") != std::string::npos);

    SeparationRow silica =
        gap_row("tpl-T1", 60.0, true, 2.0, true, 0.40, true, 0.02, true);
    silica.silica_sensitive = true;
    SeparationBoard bs = single_row_board(silica);
    const auto seps2 = assess_separation(r, bs);
    CHECK(seps2[0].lc == SeparationVerdict::Unsupported);
    CHECK(seps2[0].distillation == SeparationVerdict::Feasible);
}

TEST_CASE(step_evidence_separation_false_positive_guard) {
    // Narrow gaps must never report Feasible.
    SeparationBoard b = single_row_board(
        gap_row("tpl-T1", 5.0, true, 1.0, true, 0.02, true, 0.005, true));
    SearchRoute r = make_route(
        "narrow", {make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0)});
    const auto seps = assess_separation(r, b);
    CHECK(seps[0].distillation == SeparationVerdict::Infeasible);
    CHECK(seps[0].lc == SeparationVerdict::Infeasible);
}

TEST_CASE(step_evidence_separation_threshold_boundaries) {
    // Inclusive >= boundaries with zero uncertainty (effective == value).
    SeparationBoard b;
    b.name = "test-separation-v1";
    b.provenance = "test synthetic thresholds";
    b.covered_scopes = {"acyl-transfer"};
    b.rows.push_back(
        gap_row("tpl-T1", 30.0, true, 0.0, true, 0.15, true, 0.0, true));
    b.rows.push_back(
        gap_row("tpl-T2", 15.0, true, 0.0, true, 0.08, true, 0.0, true));
    b.rows.push_back(
        gap_row("tpl-T3", 14.9, true, 0.0, true, 0.079, true, 0.0, true));
    SearchRoute r = make_route(
        "bounds",
        {make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0),
         make_step("tpl-T2", "acyl-transfer", {"mol-sm-a"}, 0),
         make_step("tpl-T3", "acyl-transfer", {"mol-sm-a"}, 0)});
    const auto seps = assess_separation(r, b);
    CHECK(seps[0].distillation == SeparationVerdict::Feasible);
    CHECK(seps[0].lc == SeparationVerdict::Feasible);
    CHECK(seps[1].distillation == SeparationVerdict::Limited);
    CHECK(seps[1].lc == SeparationVerdict::Limited);
    CHECK(seps[2].distillation == SeparationVerdict::Infeasible);
    CHECK(seps[2].lc == SeparationVerdict::Infeasible);
}

TEST_CASE(step_evidence_separation_provisional_on_unknown_uncertainty) {
    SeparationBoard b = single_row_board(
        gap_row("tpl-T1", 40.0, true, 0.0, false, 0.30, true, 0.0, false));
    SearchRoute r = make_route(
        "prov", {make_step("tpl-T1", "acyl-transfer", {"mol-sm-a"}, 0)});
    const auto seps = assess_separation(r, b);
    CHECK(seps[0].distillation == SeparationVerdict::Feasible);
    CHECK(seps[0].lc == SeparationVerdict::Feasible);
    CHECK(seps[0].confidence == Confidence::Low);  // capped from Medium
    CHECK(seps[0].distillation_reason.find("provisional") !=
          std::string::npos);
    CHECK(seps[0].note.find("provisional") != std::string::npos);
}

TEST_CASE(step_evidence_route_aggregate_complete_and_notes) {
    const GroupRegistry g = make_demo_group_registry();
    const ConditionsBoard cb = make_demo_conditions_board();
    const ByproductBoard bb = make_demo_byproduct_board();
    const SeparationBoard sb = make_demo_separation_board();
    const AssessmentBoard ab = make_demo_assessment_board();
    // Clean T1+T3 route: every facet present and known.
    SearchRoute clean = make_route(
        "clean",
        {make_step("tpl-T3", "acyl-transfer", {"mol-sm-a"}, 1),
         make_step("tpl-T1", "acyl-transfer",
                   {"mol-intermediate", "mol-sm-b"}, 0)});
    const RouteAssessments ra_clean = assess_route(clean, ab);
    const RouteStepEvidence ev_clean =
        assess_route_evidence(clean, ra_clean, g, cb, bb, sb);
    CHECK(step_evidence_complete(ev_clean));
    CHECK(ev_clean.unknown_fields == 0);
    CHECK(ev_clean.false_positive_count == 0);
    CHECK(!ev_clean.out_of_scope);
    // T4 route: partial conditions, missing byproducts/separation.
    SearchRoute partial = make_route(
        "partial",
        {make_step("tpl-T4", "acyl-transfer", {"mol-sm-a"}, 1),
         make_step("tpl-T1", "acyl-transfer",
                   {"mol-intermediate", "mol-sm-b"}, 0)});
    const RouteAssessments ra_part = assess_route(partial, ab);
    const RouteStepEvidence ev_part =
        assess_route_evidence(partial, ra_part, g, cb, bb, sb);
    CHECK(!step_evidence_complete(ev_part));
    CHECK(ev_part.unknown_fields > 0);
    CHECK(!ev_part.notes.empty());
    // Out-of-scope route.
    SearchRoute oos = make_route(
        "oos", {make_step("tpl-T5", "photoredox", {"mol-sm-a"}, 0)});
    const RouteAssessments ra_oos = assess_route(oos, ab);
    const RouteStepEvidence ev_oos =
        assess_route_evidence(oos, ra_oos, g, cb, bb, sb);
    CHECK(ev_oos.out_of_scope);
    CHECK(!step_evidence_complete(ev_oos));
}

TEST_CASE(step_evidence_records_preserve_kinds_and_permissions) {
    const GroupRegistry g = make_demo_group_registry();
    const ConditionsBoard cb = make_demo_conditions_board();
    const ByproductBoard bb = make_demo_byproduct_board();
    const SeparationBoard sb = make_demo_separation_board();
    const AssessmentBoard ab = make_demo_assessment_board();
    SearchRoute r = make_route(
        "rec",
        {make_step("tpl-T2", "c-c-bond",
                   {"mol-intermediate", "mol-sm-b"}, 0)});
    const RouteAssessments ra = assess_route(r, ab);
    const RouteStepEvidence ev =
        assess_route_evidence(r, ra, g, cb, bb, sb);
    const RetrievalIndex idx = make_demo_retrieval_index();
    const auto recs = step_evidence_records(ev, idx);
    CHECK(!recs.empty());
    bool saw_experimental = false, saw_computed = false,
         saw_predicted = false, saw_reviewed = false;
    for (const auto& e : recs) {
        if (e.kind == EvidenceKind::Experimental) saw_experimental = true;
        if (e.kind == EvidenceKind::Computed) saw_computed = true;
        if (e.kind == EvidenceKind::Predicted) saw_predicted = true;
        if (e.kind == EvidenceKind::ReviewedTemplate) saw_reviewed = true;
        // Demo board sources have no permission record -> denied, never
        // assumed permitted.
        CHECK(e.display == PermissionDecision::DeniedByPermission);
        CHECK(e.subject_type == "step");
    }
    CHECK(saw_experimental && saw_computed && saw_predicted && saw_reviewed);
}

TEST_CASE(step_evidence_determinism) {
    const GroupRegistry g = make_demo_group_registry();
    const ConditionsBoard cb = make_demo_conditions_board();
    const ByproductBoard bb = make_demo_byproduct_board();
    const SeparationBoard sb = make_demo_separation_board();
    const AssessmentBoard ab = make_demo_assessment_board();
    SearchRoute r = make_route(
        "det",
        {make_step("tpl-T3", "acyl-transfer", {"mol-sm-a"}, 1),
         make_step("tpl-T2", "c-c-bond",
                   {"mol-intermediate", "mol-sm-b"}, 0)});
    const RouteAssessments ra = assess_route(r, ab);
    const RouteStepEvidence a =
        assess_route_evidence(r, ra, g, cb, bb, sb);
    const RouteStepEvidence b =
        assess_route_evidence(r, ra, g, cb, bb, sb);
    CHECK(format_route_step_evidence(a) == format_route_step_evidence(b));
    CHECK(a.unknown_fields == b.unknown_fields);
    CHECK(a.notes == b.notes);
}

TEST_CASE(step_evidence_approved_integration_via_compare_routes) {
    SearchBounds bounds;
    SearchOptions opt;
    const RouteComparison cmp =
        compare_routes("mol-target", bounds, opt);
    CHECK(!cmp.abstention.abstained);
    CHECK(!cmp.compared.empty());
    CHECK(!cmp.step_evidence_records.empty());
    CHECK(cmp.provenance.find("demo-groups-v1") != std::string::npos);
    CHECK(cmp.provenance.find("demo-conditions-v1") != std::string::npos);
    CHECK(cmp.provenance.find("demo-byproducts-v1") != std::string::npos);
    CHECK(cmp.provenance.find("demo-separation-v1") != std::string::npos);
    bool saw_upheld = false;
    for (const auto& cr : cmp.compared) {
        CHECK(cr.step_evidence.steps.size() == cr.route.steps.size());
        CHECK(cr.step_evidence.false_positive_count == 0);
        for (const auto& p : cr.step_evidence.steps)
            if (p.template_id == "tpl-T2" && p.groups.flag_upheld)
                saw_upheld = true;
        const std::string fmt = format_route_step_evidence(cr.step_evidence);
        CHECK(fmt.find("complete=") != std::string::npos);
    }
    CHECK(saw_upheld);
    // Global step-record ids are deterministic stepev-N.
    for (std::size_t i = 0; i < cmp.step_evidence_records.size(); ++i)
        CHECK(cmp.step_evidence_records[i].id ==
              "stepev-" + std::to_string(i));
}

TEST_CASE(step_evidence_format_helpers_explicit) {
    const GroupRegistry g = make_demo_group_registry();
    SearchStep s =
        make_step("tpl-T6", "c-c-bond", {"mol-blocked"}, 0);
    ChemoAssessment c = make_chemo(
        "tpl-T6@0", ChemoVerdict::MixedSites,
        {{"mol-blocked", "amine site", "test"}});
    const GroupCheck gc = check_competing_groups(s, c, g);
    CHECK(format_group_check(gc).find("tpl-T6@0") != std::string::npos);
    SearchRoute r = make_route("fmt", {s});
    const auto conds =
        assess_conditions(r, make_demo_conditions_board());
    CHECK(format_conditions(conds[0]).find("solvent=") != std::string::npos);
    const auto bys = assess_byproducts(r, make_demo_byproduct_board());
    CHECK(format_byproducts(bys[0]).find("<unknown>") != std::string::npos);
    const auto seps = assess_separation(r, make_demo_separation_board());
    CHECK(format_separation(seps[0]).find("separation-unknown") !=
          std::string::npos);
}
