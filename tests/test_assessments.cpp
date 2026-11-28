// Organic Synthesis Planner - per-step assessment checks (OSP-BUILD-04).
// SPDX-License-Identifier: Apache-2.0
//
// Benign curated/synthetic examples only. Verifies typed verdicts, scope
// enforcement, unknown-preserving fallbacks and evidence conversion.
#include <string>

#include "core/osp/assessments.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/search_fixtures.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

// One searched route over the demo corpus, deterministic bounds.
SearchReport demo_search(Objective obj = Objective::StepCount) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = obj;
    return search_routes(ds, corpus, inv, "mol-target", SearchBounds{}, opt);
}

}  // namespace

TEST_CASE(assess_board_row_lookup_and_scope) {
    const AssessmentBoard b = make_demo_assessment_board();
    CHECK(b.find_row("tpl-T1") != nullptr);
    CHECK(b.find_row("tpl-T5") == nullptr);
    CHECK(b.scope_covered("acyl-transfer"));
    CHECK(!b.scope_covered("photoredox"));
}

TEST_CASE(assess_route_flags_competing_sites_on_caution_route) {
    const AssessmentBoard b = make_demo_assessment_board();
    const SearchReport rep = demo_search();
    CHECK(!rep.routes.empty());
    // Find the route that fired T2 (mixed sites).
    const SearchRoute* t2route = nullptr;
    for (const auto& r : rep.routes)
        for (const auto& s : r.steps)
            if (s.template_id == "tpl-T2") t2route = &r;
    CHECK(t2route != nullptr);
    if (!t2route) return;
    const RouteAssessments ra = assess_route(*t2route, b);
    bool found_mixed = false;
    for (const auto& c : ra.chemo)
        if (c.step_key.rfind("tpl-T2@", 0) == 0) {
            found_mixed = c.verdict == ChemoVerdict::MixedSites;
            CHECK(c.competing_sites.size() == 1);
        }
    CHECK(found_mixed);
    // Solvent on T2 must be Marginal with a caveat, never silently Suitable.
    for (const auto& s : ra.solvents)
        if (s.step_key.rfind("tpl-T2@", 0) == 0) {
            CHECK(s.verdict == SolventVerdict::Marginal);
            CHECK(!s.caveat.empty());
        }
    // Impurity pathways curated for T2 (diacylated + solvent residue).
    for (const auto& im : ra.impurities)
        if (im.step_key.rfind("tpl-T2@", 0) == 0) {
            CHECK(im.record_present);
            CHECK(im.pathways.size() == 2);
        }
    // Purification: LC limited, distillation infeasible on T2.
    for (const auto& pu : ra.purifications)
        if (pu.step_key.rfind("tpl-T2@", 0) == 0) {
            CHECK(pu.lc == FeasibilityVerdict::Limited);
            CHECK(pu.distillation == FeasibilityVerdict::Infeasible);
        }
    // Completeness means "every step has a curated record", NOT "no caveats":
    // the T2 route's steps all carry records (T2 row + T3/T4 rows), so it is
    // complete even though verdicts are flagged. Unknown verdicts (missing
    // rows / uncovered scope) are what make it incomplete - see other cases.
    CHECK(assessments_complete(ra));
}

TEST_CASE(assess_route_clean_route_is_complete) {
    const AssessmentBoard b = make_demo_assessment_board();
    const SearchReport rep = demo_search();
    // The T1+T3 route should be fully assessed (no unknown verdicts).
    const SearchRoute* clean = nullptr;
    for (const auto& r : rep.routes) {
        bool t1 = false, t3 = false, other = false;
        for (const auto& s : r.steps) {
            if (s.template_id == "tpl-T1") t1 = true;
            else if (s.template_id == "tpl-T3") t3 = true;
            else other = true;
        }
        if (t1 && t3 && !other) clean = &r;
    }
    CHECK(clean != nullptr);
    if (!clean) return;
    const RouteAssessments ra = assess_route(*clean, b);
    CHECK(assessments_complete(ra));
    CHECK(!ra.out_of_scope);
    CHECK(ra.notes.empty());
}

TEST_CASE(assess_missing_row_yields_unknown_not_guess) {
    // tpl-T6 fires (in scope) but has NO board row -> all-unknown + note.
    AssessmentBoard b = make_demo_assessment_board();
    SearchRoute r;
    r.id = "synthetic-route";
    r.target_molecule_id = "mol-sm-b";
    SearchStep s;
    s.template_id = "tpl-T6";
    s.template_name = "Demo homologation";
    s.scope = "c-c-bond";
    s.product_molecule_id = "mol-sm-b";
    s.depth = 0;
    r.steps.push_back(s);
    const RouteAssessments ra = assess_route(r, b);
    CHECK(ra.chemo[0].verdict == ChemoVerdict::UnknownChemo);
    CHECK(ra.solvents[0].verdict == SolventVerdict::UnknownSolvent);
    CHECK(!ra.impurities[0].record_present);
    CHECK(ra.purifications[0].lc == FeasibilityVerdict::UnknownFeasibility);
    CHECK(!assessments_complete(ra));
    CHECK(!ra.notes.empty());
    CHECK(!ra.out_of_scope);  // in scope, just no row
}

TEST_CASE(assess_out_of_scope_step_flagged_and_unknown) {
    const AssessmentBoard b = make_demo_assessment_board();
    SearchRoute r;
    r.id = "synthetic-oos";
    SearchStep s;
    s.template_id = "tpl-T5";
    s.scope = "photoredox";  // board does not cover this scope
    s.depth = 0;
    r.steps.push_back(s);
    const RouteAssessments ra = assess_route(r, b);
    CHECK(ra.out_of_scope);
    CHECK(ra.chemo[0].verdict == ChemoVerdict::UnknownChemo);
    CHECK(ra.chemo[0].confidence == Confidence::Unknown);
    CHECK(!ra.notes.empty());
}

TEST_CASE(assessment_evidence_records_keep_permissions) {
    const AssessmentBoard b = make_demo_assessment_board();
    const RetrievalIndex idx = make_demo_retrieval_index();
    // demo-board-v1 has NO permission record in the demo index -> display
    // must be UnknownSource-denied, never assumed permitted.
    SearchRoute r;
    r.id = "ev-route";
    SearchStep s;
    s.template_id = "tpl-T1";
    s.scope = "acyl-transfer";
    s.depth = 0;
    r.steps.push_back(s);
    const RouteAssessments ra = assess_route(r, b);
    const auto ev = assessment_evidence(ra, b, idx);
    CHECK(ev.size() == 4);  // chemo, solvent, impurity, purification
    for (const auto& e : ev) {
        CHECK(e.kind == EvidenceKind::ReviewedTemplate);
        CHECK(e.display == PermissionDecision::DeniedByPermission);
        CHECK(e.subject_type == "step");
        CHECK(e.subject_id == "tpl-T1@0");
    }
}

TEST_CASE(assessment_partial_row_T4_all_unknown) {
    const AssessmentBoard b = make_demo_assessment_board();
    SearchRoute r;
    r.id = "t4-route";
    SearchStep s;
    s.template_id = "tpl-T4";
    s.scope = "acyl-transfer";
    s.depth = 1;
    r.steps.push_back(s);
    const RouteAssessments ra = assess_route(r, b);
    CHECK(ra.chemo[0].verdict == ChemoVerdict::UnknownChemo);
    CHECK(ra.solvents[0].verdict == SolventVerdict::UnknownSolvent);
    CHECK(!ra.impurities[0].record_present);
    CHECK(ra.purifications[0].distillation == FeasibilityVerdict::UnknownFeasibility);
    CHECK(!assessments_complete(ra));
}
