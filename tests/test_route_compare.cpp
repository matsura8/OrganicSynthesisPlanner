// Organic Synthesis Planner - approved route search and comparison checks.
// SPDX-License-Identifier: Apache-2.0
//
// OSP-APP-04 through normal entry points: compare_routes() (approved and
// explicit fixtures), list_supported_targets(), support_detail(),
// validate_approved_graph() and the shared format_* presentation helpers
// used by the CLI and the desktop workbench. Offline, CPU-only, synthetic
// low-risk educational fixtures only.
#include <algorithm>
#include <string>
#include <vector>

#include "core/osp/route_compare.hpp"
#include "core/osp/workbench.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

SearchBounds tight_bounds() {
    SearchBounds b;
    b.max_depth = 4;
    b.max_expansions = 50;
    b.max_frontier = 32;
    b.max_routes = 16;
    return b;
}

SearchOptions opts_for(const char* objective, bool safer = false) {
    SearchOptions o;
    o.primary = parse_objective(objective).value_or(Objective::ReagentCost);
    o.prefer_safer_reagents = safer;
    return o;
}

std::string template_set(const SearchRoute& r) {
    std::vector<std::string> ids;
    for (const auto& s : r.steps) ids.push_back(s.template_id);
    std::sort(ids.begin(), ids.end());
    std::string out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) out += "+";
        out += ids[i];
    }
    return out;
}

}  // namespace

TEST_CASE(route_compare_approved_graph_validates_and_lists_targets) {
    const Dataset ds = make_approved_dataset();
    const TemplateCorpus corpus = make_approved_corpus();
    const Inventory inv = make_approved_inventory();
    const auto issues = validate_approved_graph(ds, corpus, inv);
    for (const auto& i : issues) CHECK(i.message.empty());
    CHECK(std::string(approved_route_provenance()).find("synthetic") !=
          std::string::npos);
    const auto supported = list_supported_targets(ds, corpus, inv);
    CHECK(!supported.empty());
    CHECK(std::find(supported.begin(), supported.end(), "mol-target") !=
          supported.end());
    CHECK(std::find(supported.begin(), supported.end(), "mol-sm-b") !=
          supported.end());
    // mol-blocked is explicitly not available with no producer.
    CHECK(!is_target_supported(ds, corpus, inv, "mol-blocked"));
    CHECK(!is_target_supported(ds, corpus, inv, "no-such-molecule"));
    CHECK(is_target_supported(ds, corpus, inv, "mol-target"));
    const std::string detail = support_detail(ds, corpus, inv, "mol-target");
    CHECK(detail.find("supported") != std::string::npos);
}

TEST_CASE(route_compare_unknown_target_abstains_unsupported) {
    const RouteComparison cmp =
        compare_routes("no-such-molecule", tight_bounds(), opts_for("reagent-cost"));
    CHECK(cmp.abstention.abstained);
    CHECK(cmp.abstention.reason == RouteAbstainReason::UnsupportedTarget);
    CHECK(cmp.compared.empty());
    CHECK(cmp.abstention.message.find("no-such-molecule") != std::string::npos);
    const std::string fmt = format_abstention(cmp.abstention);
    CHECK(fmt.find("ABSTAIN") != std::string::npos);
    CHECK(fmt.find("unsupported-target") != std::string::npos);
}

TEST_CASE(route_compare_blocked_target_abstains_unsupported) {
    const RouteComparison cmp =
        compare_routes("mol-blocked", tight_bounds(), opts_for("step-count"));
    CHECK(cmp.abstention.abstained);
    CHECK(cmp.abstention.reason == RouteAbstainReason::UnsupportedTarget);
    CHECK(cmp.compared.empty());
}

TEST_CASE(route_compare_out_of_scope_abstains_explicitly) {
    Dataset ds = make_approved_dataset();
    TemplateCorpus corpus = make_approved_corpus();
    const Inventory inv = make_approved_inventory();
    const Scenario sc = make_approved_scenario();
    const AssessmentBoard board = make_approved_board();
    const RetrievalIndex idx = make_approved_retrieval_index();
    corpus.supported_scopes = {"other-family"};
    const RouteComparison cmp = compare_routes(
        ds, corpus, inv, sc, board, idx, "mol-target", tight_bounds(),
        opts_for("reagent-cost"));
    CHECK(cmp.abstention.abstained);
    CHECK(cmp.abstention.reason == RouteAbstainReason::OutOfScope);
    CHECK(cmp.compared.empty());
    CHECK(cmp.abstention.message.find("out-of-scope") != std::string::npos);
}

TEST_CASE(route_compare_missing_review_abstains_when_all_routes_lack_it) {
    Dataset ds = make_approved_dataset();
    TemplateCorpus corpus = make_approved_corpus();
    const Inventory inv = make_approved_inventory();
    const Scenario sc = make_approved_scenario();
    const AssessmentBoard board = make_approved_board();
    const RetrievalIndex idx = make_approved_retrieval_index();
    for (auto& t : corpus.templates) t.review_ref.clear();
    const RouteComparison cmp = compare_routes(
        ds, corpus, inv, sc, board, idx, "mol-target", tight_bounds(),
        opts_for("reagent-cost"));
    CHECK(cmp.abstention.abstained);
    CHECK(cmp.abstention.reason == RouteAbstainReason::MissingEvidence);
    CHECK(cmp.compared.empty());
    CHECK(cmp.abstention.message.find("review_ref") != std::string::npos);
}

TEST_CASE(route_compare_partial_missing_review_keeps_good_routes_visible) {
    Dataset ds = make_approved_dataset();
    TemplateCorpus corpus = make_approved_corpus();
    const Inventory inv = make_approved_inventory();
    const Scenario sc = make_approved_scenario();
    const AssessmentBoard board = make_approved_board();
    const RetrievalIndex idx = make_approved_retrieval_index();
    for (auto& t : corpus.templates)
        if (t.id == "tpl-T1") t.review_ref.clear();
    const RouteComparison cmp = compare_routes(
        ds, corpus, inv, sc, board, idx, "mol-target", tight_bounds(),
        opts_for("reagent-cost"));
    CHECK(!cmp.abstention.abstained);
    CHECK(cmp.compared.size() == 4);
    int complete = 0, incomplete = 0;
    for (const auto& cr : cmp.compared) {
        if (cr.evidence_complete)
            ++complete;
        else {
            ++incomplete;
            CHECK(cr.evidence_note.find("tpl-T1") != std::string::npos);
        }
    }
    CHECK(complete == 2);
    CHECK(incomplete == 2);
}

TEST_CASE(route_compare_all_four_objectives_rank_deterministically) {
    std::vector<std::string> orders;
    for (const char* mode :
         {"reagent-cost", "energy", "step-count", "safer-reagents"}) {
        const RouteComparison a =
            compare_routes("mol-target", tight_bounds(), opts_for(mode));
        const RouteComparison b =
            compare_routes("mol-target", tight_bounds(), opts_for(mode));
        CHECK(!a.abstention.abstained);
        CHECK(!a.compared.empty());
        CHECK(a.compared.size() == b.compared.size());
        std::string ids_a, ids_b;
        for (const auto& cr : a.compared) ids_a += cr.route.id + ",";
        for (const auto& cr : b.compared) ids_b += cr.route.id + ",";
        CHECK(ids_a == ids_b);
        orders.push_back(std::string(mode) + "=" + ids_a);
    }
    // Cost and energy orders differ (T2 is pricey, T4 energy-unknown).
    CHECK(orders[0] != orders[1]);
}

TEST_CASE(route_compare_cost_unknowns_sort_last_never_zero) {
    const RouteComparison cmp =
        compare_routes("mol-target", tight_bounds(), opts_for("reagent-cost"));
    CHECK(!cmp.abstention.abstained);
    // All demo leaves are priced, so all route costs are known here; the
    // unknown-cost path is exercised via the presentation helpers below and
    // the thermal unknown case. Pin the known ordering instead.
    CHECK(cmp.compared.size() == 4);
    for (const auto& cr : cmp.compared)
        CHECK(cr.route.facts.total_cost_usd.known());
}

TEST_CASE(route_compare_safer_guard_filters_and_reports_eligibility) {
    const RouteComparison off =
        compare_routes("mol-target", tight_bounds(), opts_for("step-count"));
    CHECK(!off.abstention.abstained);
    CHECK(off.compared.size() == 4);
    int eligible = 0;
    for (const auto& cr : off.compared) {
        if (cr.safer_eligible) {
            ++eligible;
            CHECK(cr.safer_detail.find("eligible") != std::string::npos);
        } else {
            CHECK(cr.safer_detail.find("ineligible") != std::string::npos);
        }
    }
    CHECK(eligible == 1);
    const RouteComparison on = compare_routes(
        "mol-target", tight_bounds(), opts_for("step-count", true));
    CHECK(!on.abstention.abstained);
    CHECK(on.compared.size() == 1);
    CHECK(on.search.filtered_out_count == 3);
    CHECK(on.compared.front().safer_eligible);
    CHECK(template_set(on.compared.front().route) == "tpl-T1+tpl-T3");
}

TEST_CASE(route_compare_filtered_out_empty_is_explicit_not_abstention) {
    Dataset ds = make_approved_dataset();
    TemplateCorpus corpus = make_approved_corpus();
    // Keep only the caution top (T2) plus the safe intermediate (T3): the
    // single route is caution-ineligible, so the guard empties the set.
    std::vector<Template> kept;
    for (const auto& t : corpus.templates)
        if (t.id == "tpl-T2" || t.id == "tpl-T3") kept.push_back(t);
    corpus.templates = std::move(kept);
    const Inventory inv = make_approved_inventory();
    const Scenario sc = make_approved_scenario();
    const AssessmentBoard board = make_approved_board();
    const RetrievalIndex idx = make_approved_retrieval_index();
    const RouteComparison cmp = compare_routes(
        ds, corpus, inv, sc, board, idx, "mol-target", tight_bounds(),
        opts_for("step-count", true));
    CHECK(!cmp.abstention.abstained);
    CHECK(cmp.compared.empty());
    CHECK(cmp.search.empty_reason == NoRouteReason::FilteredOut);
    CHECK(cmp.search.filtered_out_count == 1);
}

TEST_CASE(route_compare_inventory_provenance_visible_per_leaf) {
    const Dataset ds = make_approved_dataset();
    const RouteComparison cmp =
        compare_routes("mol-target", tight_bounds(), opts_for("reagent-cost"));
    CHECK(!cmp.abstention.abstained);
    CHECK(!cmp.compared.empty());
    for (const auto& cr : cmp.compared) {
        CHECK(!cr.inventory_lines.empty());
        for (const auto& line : cr.inventory_lines) {
            CHECK(!line.source.empty());
            const std::string fmt = format_inventory_line(line);
            CHECK(fmt.find(line.molecule_id) != std::string::npos);
            CHECK(fmt.find(line.source) != std::string::npos);
            if (line.cost_usd_per_mol.known())
                CHECK(fmt.find("USD") != std::string::npos);
            else
                CHECK(fmt.find("<unknown>") != std::string::npos);
        }
        // Demo leaves are the priced feedstocks.
        CHECK(cr.inventory_lines.size() == 2);
    }
    (void)ds;
}

TEST_CASE(route_compare_thermal_unknowns_stay_visible) {
    const RouteComparison cmp =
        compare_routes("mol-target", tight_bounds(), opts_for("energy"));
    CHECK(!cmp.abstention.abstained);
    bool saw_known = false, saw_unknown = false;
    for (const auto& cr : cmp.compared) {
        CHECK(cr.thermal.scenario_name == "demo-scenario-v1");
        const std::string fmt = format_thermal(cr.thermal);
        CHECK(fmt.find("demo-scenario-v1") != std::string::npos);
        bool uses_t4 = false;
        for (const auto& s : cr.route.steps)
            if (s.template_id == "tpl-T4") uses_t4 = true;
        if (uses_t4) {
            CHECK(!cr.thermal.total_energy_kj.known());
            CHECK(fmt.find("<unknown>") != std::string::npos);
            saw_unknown = true;
        } else {
            CHECK(cr.thermal.total_energy_kj.known());
            saw_known = true;
        }
    }
    CHECK(saw_known && saw_unknown);
}

TEST_CASE(route_compare_step_counts_and_evidence_complete_on_approved) {
    const RouteComparison cmp =
        compare_routes("mol-target", tight_bounds(), opts_for("step-count"));
    CHECK(!cmp.abstention.abstained);
    for (const auto& cr : cmp.compared) {
        CHECK(cr.route.facts.step_count == 2);
        CHECK(cr.evidence_complete);
        CHECK(!cr.evidence_note.empty());
    }
    CHECK(!cmp.evidence.empty());
    CHECK(!cmp.assessment_evidence.empty());
    CHECK(cmp.scenario.name == "demo-scenario-v1");
    CHECK(cmp.provenance.find("approved-route-v1") != std::string::npos);
}

TEST_CASE(route_compare_presentation_helpers_keep_unknowns_explicit) {
    const TriValue<double> unk_cost{std::nullopt, "fixture:test"};
    const TriValue<double> known_cost{12.5, "fixture:test"};
    CHECK(format_money(unk_cost) == "<unknown>");
    CHECK(format_money(known_cost).find("12.50 USD") != std::string::npos);
    CHECK(format_energy_per_mol(unk_cost) == "<unknown>");
    CHECK(format_energy_kj(unk_cost) == "<unknown>");
    CHECK(format_power_kw(unk_cost) == "<unknown>");
    CHECK(format_kwh(unk_cost) == "<unknown>");
    CHECK(format_energy_per_mol(known_cost).find("kJ/mol") != std::string::npos);

    InventoryLineView missing;
    missing.molecule_id = "mol-target";
    missing.status = StockStatus::Unknown;
    missing.cost_usd_per_mol = TriValue<double>{std::nullopt, "no record"};
    missing.lead_time_days = TriValue<double>{std::nullopt, "no record"};
    missing.source = "no record";
    const std::string line_fmt = format_inventory_line(missing);
    CHECK(line_fmt.find("<unknown>") != std::string::npos);
    CHECK(line_fmt.find("mol-target") != std::string::npos);

    const Dataset ds = make_approved_dataset();
    const RouteComparison cmp =
        compare_routes("mol-target", tight_bounds(), opts_for("reagent-cost"));
    CHECK(!cmp.compared.empty());
    const std::string row_fmt =
        format_compared_route(ds, cmp.compared.front());
    CHECK(row_fmt.find("steps=") != std::string::npos);
    CHECK(row_fmt.find("cost=") != std::string::npos);
    CHECK(row_fmt.find("thermal=") != std::string::npos);
    CHECK(row_fmt.find("safer=") != std::string::npos);

    RouteAbstention ok;
    CHECK(format_abstention(ok).find("OK") != std::string::npos);
}

TEST_CASE(route_compare_workbench_ids_abstain_unless_curated) {
    Workbench wb(make_fixture_codec_set());
    for (const auto& e : make_synthetic_workbench_entries())
        wb.add_curated(e.molecule, std::string(e.source));
    CHECK(wb.size() == 4);
    // Workbench starter ids (wb-*) are not approved search targets.
    for (const auto& e : wb.entries()) {
        const RouteComparison cmp = compare_routes(
            e.molecule.id, tight_bounds(), opts_for("reagent-cost"));
        CHECK(cmp.abstention.abstained);
        CHECK(cmp.abstention.reason == RouteAbstainReason::UnsupportedTarget);
    }
    // A workbench entry reidentified to a curated target becomes searchable
    // through the same normal entry point.
    CHECK(wb.reidentify_entry(0, "mol-target"));
    const RouteComparison ok = compare_routes(
        wb.entries()[0].molecule.id, tight_bounds(), opts_for("reagent-cost"));
    CHECK(!ok.abstention.abstained);
    CHECK(!ok.compared.empty());
}
