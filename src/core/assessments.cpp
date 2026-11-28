// Organic Synthesis Planner - per-step evidence assessments implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/assessments.hpp"

namespace osp {

const StepAssessmentRow* AssessmentBoard::find_row(std::string_view template_id) const {
    for (const auto& r : rows)
        if (r.template_id == template_id) return &r;
    return nullptr;
}

bool AssessmentBoard::scope_covered(std::string_view scope) const noexcept {
    for (const auto& s : covered_scopes)
        if (s == scope) return true;
    return false;
}

std::string_view demo_assessment_provenance() noexcept {
    return "demo-assess-board-v1: synthetic per-step chemoselectivity/solvent/"
           "impurity/purification assessments - illustrative demo review, "
           "not real chemistry predictions";
}

AssessmentBoard make_demo_assessment_board() {
    AssessmentBoard b;
    b.name = "demo-assess-board-v1";
    b.provenance = std::string(demo_assessment_provenance());
    // Board covers the demo corpus's supported families only.
    b.covered_scopes = {"acyl-transfer", "c-c-bond"};

    auto tri_conf = Confidence::Medium;  // demo review board confidence

    // T1 acylation to target: site-selective, suitable solvent, one curated
    // side-product pathway, LC feasible / distillation limited.
    b.rows.push_back({
        "tpl-T1",
        ChemoVerdict::SiteSelective, {},
        SolventVerdict::Suitable, "",
        /*impurity_record*/ true,
        {{"unreacted SM B carry-over", "SM carry-over",
          "demo note: excess acyl donor assumed, SM B may carry over"}},
        FeasibilityVerdict::Feasible, FeasibilityVerdict::Limited,
        "", "demo caveat: target/SM B close boiling range in demo data",
        tri_conf, "demo-board-v1", "review:demo-assess-board-v1#T1"});

    // T2 coupling to target (caution solvent): mixed sites flagged,
    // solvent marginal with caveat, two pathways, LC limited,
    // distillation infeasible per demo record.
    b.rows.push_back({
        "tpl-T2",
        ChemoVerdict::MixedSites,
        {{"mol-sm-b", "amine site vs alcohol site",
          "demo note: both nucleophilic sites can acylate under demo conditions"}},
        SolventVerdict::Marginal,
        "demo caveat: caution solvent usable only with recovery in demo review",
        /*impurity_record*/ true,
        {{"diacylated by-product", "side-reaction",
          "demo note: second acylation at the amine site"},
         {"caution solvent residue", "solvent residue",
          "demo note: high-boiling solvent may persist after demo workup"}},
        FeasibilityVerdict::Limited, FeasibilityVerdict::Infeasible,
        "demo caveat: diacylated by-product close-retention on demo LC method",
        "demo caveat: demo azeotrope blocks simple distillation",
        tri_conf, "demo-board-v1", "review:demo-assess-board-v1#T2"});

    // T3 esterification to intermediate: site-selective, suitable, curated
    // "no pathways expected", both techniques feasible.
    b.rows.push_back({
        "tpl-T3",
        ChemoVerdict::SiteSelective, {},
        SolventVerdict::Suitable, "",
        /*impurity_record*/ true, {},
        FeasibilityVerdict::Feasible, FeasibilityVerdict::Feasible,
        "", "",
        tri_conf, "demo-board-v1", "review:demo-assess-board-v1#T3"});

    // T4 alternative esterification: deliberately NO curated row below
    // (unknown chemo/solvent/impurity/feasibility) - see T5/T6 note.
    // We include a partial row: chemo unknown, solvent unknown, impurity
    // record absent, purification unknown. This exercises partial records.
    b.rows.push_back({
        "tpl-T4",
        ChemoVerdict::UnknownChemo, {},
        SolventVerdict::UnknownSolvent, "",
        /*impurity_record*/ false, {},
        FeasibilityVerdict::UnknownFeasibility, FeasibilityVerdict::UnknownFeasibility,
        "", "",
        Confidence::Unknown, "demo-board-v1", "review:demo-assess-board-v1#T4"});

    // tpl-T5 (photoredox) and tpl-T6 deliberately have NO row: T5's scope is
    // outside the board's covered scopes (out-of-scope path), T6 exercises
    // "template fired but no curated row" -> all-unknown with a note.
    return b;
}

RouteAssessments assess_route(const SearchRoute& route, const AssessmentBoard& board) {
    RouteAssessments ra;
    ra.route_id = route.id;
    for (const auto& step : route.steps) {
        const std::string key = step.template_id + "@" + std::to_string(step.depth);

        // Scope enforcement: a step outside the board's covered scopes is
        // flagged and assessed as unknown, never guessed.
        const bool covered = board.scope_covered(step.scope);
        if (!covered) ra.out_of_scope = true;

        const StepAssessmentRow* row = board.find_row(step.template_id);

        ChemoAssessment ch;
        ch.step_key = key;
        ch.source = row ? row->source : std::string("demo-board-v1");
        ch.citation = row ? row->citation : std::string("(no curated row)");
        SolventAssessment sv;
        sv.step_key = key;
        sv.source = ch.source;
        sv.citation = ch.citation;
        ImpurityAssessment im;
        im.step_key = key;
        im.source = ch.source;
        im.citation = ch.citation;
        PurificationAssessment pu;
        pu.step_key = key;
        pu.source = ch.source;
        pu.citation = ch.citation;

        if (!covered) {
            ch.verdict = ChemoVerdict::UnknownChemo;
            ch.confidence = Confidence::Unknown;
            sv.verdict = SolventVerdict::UnknownSolvent;
            sv.confidence = Confidence::Unknown;
            im.record_present = false;
            im.confidence = Confidence::Unknown;
            pu.confidence = Confidence::Unknown;
            ra.notes.push_back(key + ": scope " + step.scope +
                               " not covered by assessment board - unknown, not guessed");
        } else if (!row) {
            ch.verdict = ChemoVerdict::UnknownChemo;
            ch.confidence = Confidence::Unknown;
            sv.verdict = SolventVerdict::UnknownSolvent;
            sv.confidence = Confidence::Unknown;
            im.record_present = false;
            im.confidence = Confidence::Unknown;
            pu.confidence = Confidence::Unknown;
            ra.notes.push_back(key + ": no curated assessment row for " +
                               step.template_id + " - all verdicts unknown");
        } else {
            ch.verdict = row->chemo;
            ch.competing_sites = row->competing_sites;
            ch.confidence = row->confidence;
            sv.verdict = row->solvent;
            sv.caveat = row->solvent_caveat;
            sv.confidence = row->confidence;
            im.record_present = row->impurity_record;
            im.pathways = row->impurity_pathways;
            im.confidence = row->impurity_record ? row->confidence
                                                 : Confidence::Unknown;
            pu.lc = row->lc;
            pu.distillation = row->distillation;
            pu.lc_caveat = row->lc_caveat;
            pu.distillation_caveat = row->distillation_caveat;
            pu.confidence = row->confidence;
            if (row->chemo == ChemoVerdict::MixedSites)
                ra.notes.push_back(key + ": competing sites flagged - " +
                                   std::to_string(row->competing_sites.size()) +
                                   " site(s) noted");
            if (row->solvent == SolventVerdict::Marginal ||
                row->solvent == SolventVerdict::Unsuitable)
                ra.notes.push_back(key + ": solvent " +
                                   std::string(to_string(row->solvent)) +
                                   (row->solvent_caveat.empty()
                                        ? "" : " (" + row->solvent_caveat + ")"));
        }
        ra.chemo.push_back(std::move(ch));
        ra.solvents.push_back(std::move(sv));
        ra.impurities.push_back(std::move(im));
        ra.purifications.push_back(std::move(pu));
    }
    return ra;
}

bool assessments_complete(const RouteAssessments& ra) noexcept {
    if (ra.chemo.size() != ra.solvents.size() ||
        ra.chemo.size() != ra.impurities.size() ||
        ra.chemo.size() != ra.purifications.size())
        return false;
    for (std::size_t i = 0; i < ra.chemo.size(); ++i) {
        if (ra.chemo[i].verdict == ChemoVerdict::UnknownChemo) return false;
        if (ra.solvents[i].verdict == SolventVerdict::UnknownSolvent) return false;
        if (!ra.impurities[i].record_present) return false;
        if (ra.purifications[i].lc == FeasibilityVerdict::UnknownFeasibility ||
            ra.purifications[i].distillation == FeasibilityVerdict::UnknownFeasibility)
            return false;
    }
    return true;
}

std::vector<EvidenceRecord> assessment_evidence(const RouteAssessments& ra,
                                                const AssessmentBoard& board,
                                                const RetrievalIndex& index) {
    std::vector<EvidenceRecord> out;
    int n = 0;
    auto push = [&](const std::string& subject_id, const std::string& note,
                    const std::string& source, const std::string& citation,
                    Confidence conf) {
        EvidenceRecord ev;
        ev.id = "assev-" + std::to_string(n++);
        ev.kind = EvidenceKind::ReviewedTemplate;  // the board is a review artifact
        ev.confidence = conf;
        ev.subject_type = "step";
        ev.subject_id = subject_id;
        ev.source = source;
        ev.citation = citation;
        ev.note = note;
        const SourcePermissions* perm = index.permissions_for(source);
        ev.display = (perm && perm->allow_display)
                         ? PermissionDecision::Permitted
                         : PermissionDecision::DeniedByPermission;
        out.push_back(std::move(ev));
    };
    (void)board;
    for (std::size_t i = 0; i < ra.chemo.size(); ++i) {
        const auto& ch = ra.chemo[i];
        push(ch.step_key,
             "chemoselectivity: " + std::string(to_string(ch.verdict)) +
                 (ch.competing_sites.empty()
                      ? ""
                      : "; " + std::to_string(ch.competing_sites.size()) +
                            " competing site(s) flagged"),
             ch.source, ch.citation, ch.confidence);
        const auto& sv = ra.solvents[i];
        push(sv.step_key,
             "solvent suitability: " + std::string(to_string(sv.verdict)) +
                 (sv.caveat.empty() ? "" : "; " + sv.caveat),
             sv.source, sv.citation, sv.confidence);
        const auto& im = ra.impurities[i];
        push(im.step_key,
             im.record_present
                 ? "possible impurities: " + std::to_string(im.pathways.size()) +
                       " curated pathway(s)"
                 : "possible impurities: no curated record (unknown)",
             im.source, im.citation, im.confidence);
        const auto& pu = ra.purifications[i];
        push(pu.step_key,
             "purification feasibility: LC " + std::string(to_string(pu.lc)) +
                 ", distillation " + std::string(to_string(pu.distillation)),
             pu.source, pu.citation, pu.confidence);
    }
    return out;
}

}  // namespace osp
