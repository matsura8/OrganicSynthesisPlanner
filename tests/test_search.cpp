// Organic Synthesis Planner - bounded route search checks (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cmath>

#include "core/osp/evidence.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/search_fixtures.hpp"
#include "test_framework.hpp"

using namespace osp;

static SearchBounds default_bounds() {
    SearchBounds b;
    b.max_depth = 4;
    b.max_expansions = 50;
    b.max_frontier = 32;
    b.max_routes = 16;
    return b;
}

TEST_CASE(search_finds_distinct_routes_within_scope) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::StepCount;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           default_bounds(), opt);
    CHECK(rep.routes.size() >= 2);  // T1-path and T2-path at minimum
    // All routes complete (leaves resolvable) in the demo world.
    for (const auto& r : rep.routes) {
        CHECK(r.complete);
        CHECK(!r.steps.empty());
        for (const auto& s : r.steps) {
            CHECK(s.scope == "acyl-transfer" || s.scope == "c-c-bond");
            CHECK(!s.review_ref.empty());
        }
    }
    // Distinctness: no two routes share the same template multiset.
    for (size_t i = 0; i < rep.routes.size(); ++i)
        for (size_t j = i + 1; j < rep.routes.size(); ++j) {
            auto ids = [](const SearchRoute& r) {
                std::vector<std::string> v;
                for (const auto& s : r.steps) v.push_back(s.template_id);
                std::sort(v.begin(), v.end());
                return v;
            };
            CHECK(ids(rep.routes[i]) != ids(rep.routes[j]));
        }
    CHECK(rep.empty_reason == NoRouteReason::None);
}

TEST_CASE(search_enforces_supported_chemistry_scope) {
    const Dataset ds = make_synthetic_dataset();
    TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    // Disable c-c-bond: T2 (caution) and T6 must never fire.
    corpus.supported_scopes = {"acyl-transfer"};
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           default_bounds(), opt);
    CHECK(!rep.routes.empty());
    for (const auto& r : rep.routes)
        for (const auto& s : r.steps) {
            CHECK(s.template_id != "tpl-T2");
            CHECK(s.template_id != "tpl-T6");
            CHECK(corpus.scope_supported(s.scope));
        }
    // Out-of-scope top-level template T5 must never fire (asserted above).
    // The OutOfScope stop reason is exercised with the full corpus in
    // baseline_scope_outofscope_stop_reason below.
}

TEST_CASE(baseline_scope_outofscope_stop_reason) {
    // Full demo corpus: photoredox is declared-but-unsupported, so T5
    // (a top-level producer of the target) must be reported out-of-scope
    // and never fired.
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           default_bounds(), opt);
    CHECK(std::find(rep.stop_reasons.begin(), rep.stop_reasons.end(),
                    SearchStop::OutOfScope) != rep.stop_reasons.end());
    for (const auto& r : rep.routes)
        for (const auto& s : r.steps)
            CHECK(s.template_id != "tpl-T5");
}

TEST_CASE(search_respects_expansion_budget) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchBounds b = default_bounds();
    b.max_expansions = 1;  // only the first top-level firing allowed
    SearchOptions opt;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target", b, opt);
    CHECK(rep.expansions_used <= 1);
    CHECK(rep.bounds_hit);
    CHECK(std::find(rep.stop_reasons.begin(), rep.stop_reasons.end(),
                         SearchStop::ExpansionBudget) != rep.stop_reasons.end());
}

TEST_CASE(search_depth_limit_reports_unresolved_leaves) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    Inventory inv = make_demo_inventory();
    // Remove mol-intermediate stock: depth-1 search cannot resolve it.
    inv.items.erase(std::remove_if(inv.items.begin(), inv.items.end(),
                                   [](const InventoryItem& i) {
                                       return i.molecule_id == "mol-intermediate";
                                   }),
                    inv.items.end());
    SearchBounds b = default_bounds();
    b.max_depth = 1;  // cannot reach T3/T4 to make the intermediate
    SearchOptions opt;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target", b, opt);
    bool saw_depth = false;
    for (const auto& r : rep.routes)
        for (const auto& l : r.unresolved)
            if (l.molecule_id == "mol-intermediate" &&
                l.reason == SearchStop::DepthLimit)
                saw_depth = true;
    CHECK(saw_depth);
    CHECK(std::find(rep.stop_reasons.begin(), rep.stop_reasons.end(),
                         SearchStop::DepthLimit) != rep.stop_reasons.end());
}

TEST_CASE(search_safer_reagents_guard_filters_caution_routes) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions off;  // guard off: caution route visible
    const SearchReport rep_off = search_routes(ds, corpus, inv, "mol-target",
                                               default_bounds(), off);
    SearchOptions on;
    on.prefer_safer_reagents = true;
    const SearchReport rep_on = search_routes(ds, corpus, inv, "mol-target",
                                              default_bounds(), on);
    // Guard on must strictly reduce the set and count exclusions (core
    // semantics exclude caution AND unknown-hazard routes).
    CHECK(rep_on.routes.size() < rep_off.routes.size());
    CHECK(rep_on.filtered_out_count == 3);
    // No surviving route touches the caution solvent or the unknown-hazard
    // base.
    for (const auto& r : rep_on.routes)
        for (const auto& s : r.steps)
            for (const auto& rid : s.reagent_ids) {
                CHECK(rid != "rg-solvent-caution");
                CHECK(rid != "rg-base-unknown-hazard");
            }
}

TEST_CASE(search_all_four_ranking_modes_differ_deterministically) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    std::vector<std::string> order_by_mode;
    for (const char* mode : {"reagent-cost", "energy", "step-count",
                             "safer-reagents"}) {
        const auto obj = parse_objective(mode);
        CHECK(obj.has_value());
        SearchOptions opt;
        opt.primary = *obj;
        const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                               default_bounds(), opt);
        CHECK(!rep.routes.empty());
        std::string ids;
        for (const auto& r : rep.routes) { ids += r.id; ids += ","; }
        order_by_mode.push_back(mode + std::string("=") + ids);
        // Re-running the same mode must reproduce the exact order.
        const SearchReport rep2 = search_routes(ds, corpus, inv, "mol-target",
                                                default_bounds(), opt);
        std::string ids2;
        for (const auto& r : rep2.routes) { ids2 += r.id; ids2 += ","; }
        CHECK(ids == ids2);
    }
    // At least one pair of modes must produce a different first route
    // (cost vs energy differ because T2 is pricey and T4 energy-unknown).
    CHECK(order_by_mode[0] != order_by_mode[1]);
}

TEST_CASE(search_unknown_values_stay_unknown) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::ReagentCost;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           default_bounds(), opt);
    // The T4 branch has unknown template energy: any route using it must
    // keep the energy total unknown (never zero-filled). mol-intermediate
    // is always produced (buyable molecules are terminal leaves, and it is
    // never a leaf here), so its unknown stock cost stays out of scope.
    bool checked = false;
    for (const auto& r : rep.routes) {
        bool uses_t4 = false;
        for (const auto& s : r.steps)
            if (s.template_id == "tpl-T4") uses_t4 = true;
        if (uses_t4) {
            CHECK(!r.facts.total_energy_kj.known());
            CHECK(r.facts.unknown_energy_fields > 0);
            checked = true;
        }
    }
    CHECK(checked);
}

TEST_CASE(search_buyable_target_short_circuits_to_procurement) {
    // mol-sm-b is Orderable, so the search terminates on procurement and
    // never fires T6 into the NotAvailable mol-blocked feedstock.
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-sm-b",
                                           default_bounds(), opt);
    CHECK(rep.routes.size() == 1);
    CHECK(rep.routes[0].complete);
    CHECK(rep.routes[0].steps.empty());
    CHECK(rep.routes[0].leaf_molecule_ids ==
          std::vector<std::string>{"mol-sm-b"});
}

TEST_CASE(search_not_available_leaf_is_dead_branch) {
    // A target that is neither buyable nor producible in scope yields no
    // routes; mol-blocked is NotAvailable and has no in-scope producer.
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-blocked",
                                           default_bounds(), opt);
    CHECK(rep.routes.empty());
    CHECK(rep.empty_reason == NoRouteReason::NoCandidateRoutes);
}

TEST_CASE(search_dataset_conversion_validates) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           default_bounds(), opt);
    CHECK(!rep.routes.empty());
    const Dataset conv = dataset_for_search_route(ds, corpus, rep.routes[0]);
    // Route/step/reagent referential integrity must be clean.
    const auto issues = validate_dataset(conv);
    for (const auto& i : issues) CHECK(i.message.empty());
    // Molecule-level validation may only report the documented benign
    // placeholder note for inventory-only leaves (stereo kept Unknown).
    for (const auto& i : validate_molecules(conv.molecules))
        CHECK(i.message.find("stereo") != std::string::npos);
    CHECK(!conv.routes.empty());
    CHECK(conv.routes[0].target_molecule_id == "mol-target");
}

TEST_CASE(demo_corpus_validates_against_fixture_dataset) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    const auto issues = validate_corpus(corpus, ds, &inv);
    for (const auto& i : issues) CHECK(i.message.empty());
}
