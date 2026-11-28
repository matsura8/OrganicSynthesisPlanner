// Organic Synthesis Planner - evidence and uncertainty implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/evidence.hpp"

#include <set>

namespace osp {

Confidence route_confidence(const SearchRoute& route, bool bounds_hit) noexcept {
    if (!route.complete || bounds_hit) return Confidence::Low;
    const bool any_unknown =
        !route.facts.total_cost_usd.known() ||
        !route.facts.total_energy_kj.known() ||
        route.facts.unknown_cost_fields > 0 ||
        route.facts.unknown_energy_fields > 0 ||
        route.facts.unknown_hazard_reagents > 0;
    return any_unknown ? Confidence::Medium : Confidence::High;
}

std::vector<EvidenceRecord> build_evidence(const SearchReport& report,
                                           const TemplateCorpus& /*corpus*/,
                                           const RetrievalIndex& index) {
    std::vector<EvidenceRecord> out;
    int n = 0;
    std::set<std::string> seen_templates;
    for (const auto& route : report.routes) {
        for (const auto& step : route.steps) {
            // One reviewed-template record per (route, template) firing.
            EvidenceRecord ev;
            ev.id = "ev-" + std::to_string(n++);
            ev.kind = EvidenceKind::ReviewedTemplate;
            ev.confidence = Confidence::Medium;  // demo review board, not literature
            ev.subject_type = "step";
            ev.subject_id = step.template_id + "@" + std::to_string(step.depth);
            ev.source = "demo-template-board-v1";
            ev.citation = step.review_ref;
            ev.note = "Reviewed demo template " + step.template_name +
                      " (scope " + step.scope + "); synthetic demo review.";
            const SourcePermissions* perm = index.permissions_for(ev.source);
            ev.display = (perm && perm->allow_display)
                             ? PermissionDecision::Permitted
                             : PermissionDecision::DeniedByPermission;
            out.push_back(std::move(ev));
            seen_templates.insert(step.template_id);
        }
    }

    // Retrieval evidence for the target: query the index with the target
    // molecule id; hits keep their permission-resolved display/quote state.
    const RetrievalResult rr = retrieve(index, report.target_molecule_id);
    for (const auto& hit : rr.hits) {
        EvidenceRecord ev;
        ev.id = "ev-" + std::to_string(n++);
        ev.kind = EvidenceKind::SyntheticFixture;  // demo records are fixtures
        ev.confidence = Confidence::Unknown;       // demo evidence, not graded
        ev.subject_type = "route";
        ev.subject_id = report.target_molecule_id;
        ev.source = hit.source;
        ev.citation = hit.citation;
        ev.note = hit.quote.empty()
                      ? "Retrieved demo record (quote not permitted)."
                      : "Retrieved demo record: " + hit.quote;
        ev.display = hit.display;
        out.push_back(std::move(ev));
    }
    return out;
}

UncertaintyReport build_uncertainty(const SearchReport& report,
                                    const SearchRoute& route) {
    UncertaintyReport u;
    u.route_id = route.id;
    u.unknown_cost_fields = route.facts.unknown_cost_fields;
    u.unknown_energy_fields = route.facts.unknown_energy_fields;
    u.unknown_hazard_reagents = route.facts.unknown_hazard_reagents;
    u.unresolved_leaves = static_cast<int>(route.unresolved.size());
    u.stop_reasons = report.stop_reasons;
    u.bounds_hit = report.bounds_hit;
    u.overall = route_confidence(route, report.bounds_hit);

    if (!route.complete)
        u.notes.push_back("route incomplete: " +
                          std::to_string(route.unresolved.size()) +
                          " unresolved leaf/leaves (reasons listed per leaf)");
    if (u.unknown_cost_fields > 0)
        u.notes.push_back("cost unknown for " +
                          std::to_string(u.unknown_cost_fields) +
                          " field(s) - kept explicit, not zero-filled");
    if (u.unknown_energy_fields > 0)
        u.notes.push_back("energy unknown for " +
                          std::to_string(u.unknown_energy_fields) +
                          " field(s) - kept explicit, not zero-filled");
    if (u.unknown_hazard_reagents > 0)
        u.notes.push_back(std::to_string(u.unknown_hazard_reagents) +
                          " reagent(s) without hazard records - not assumed safe");
    if (report.bounds_hit)
        u.notes.push_back("search bounds stopped exploration - the route set "
                          "may be incomplete (see stop_reasons)");
    if (u.notes.empty())
        u.notes.push_back("all leaves resolved, all values known");
    return u;
}

}  // namespace osp
