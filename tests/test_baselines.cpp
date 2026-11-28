// Organic Synthesis Planner - deterministic fixture baseline benchmarks
// (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
//
// Pins the exact expected search/retrieval outcomes over the demo corpus
// so regressions in ranking, deduplication, scope enforcement or permission
// handling fail loudly. Values are synthetic fixture baselines, not
// performance tuning targets.
#include <algorithm>

#include "core/osp/evidence.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/search_fixtures.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

SearchBounds base_bounds() {
    SearchBounds b;
    b.max_depth = 4;
    b.max_expansions = 50;
    b.max_frontier = 32;
    b.max_routes = 16;
    return b;
}

std::string route_template_ids(const SearchReport& rep) {
    std::string out;
    for (const auto& r : rep.routes) {
        std::vector<std::string> ids;
        for (const auto& s : r.steps) ids.push_back(s.template_id);
        std::sort(ids.begin(), ids.end());
        for (size_t i = 0; i < ids.size(); ++i) {
            if (i != 0) out += '+';
            out += ids[i];
        }
        out += '|';
    }
    return out;
}

}  // namespace

// Baseline B1: step-count objective, guard off.
// Expected distinct route template-sets (deterministic):
//   T1+T3, T1+T4, T2+T3, T2+T4  (each via one top template + one intermediate
//   producer), ordered by step count then deterministic tie-break.
TEST_CASE(baseline_step_count_route_set) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::StepCount;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           base_bounds(), opt);
    const std::string got = route_template_ids(rep);
    const std::string want =
        "tpl-T2+tpl-T4|tpl-T2+tpl-T3|tpl-T1+tpl-T4|tpl-T1+tpl-T3|";
    CHECK(got == want);
    // Budget accounting is bounded and deterministic; pin only that it
    // stays within the declared bounds (exact counts are an
    // implementation detail of the traversal order).
    CHECK(rep.expansions_used >= 4);
    CHECK(rep.expansions_used <= base_bounds().max_expansions);
    CHECK(rep.templates_considered >= 3);  // T1,T2,T5 produce the target
}

// Baseline B2: reagent-cost objective, guard off. All four routes have
// known totals (leaf procurement 1.20 + 3.75 plus catalyst):
//   T2+T4 = 19.19 < T2+T3 = 21.70 < T1+T4 = 27.44 < T1+T3 = 29.95.
TEST_CASE(baseline_cost_known_ordering) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::ReagentCost;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           base_bounds(), opt);
    CHECK(rep.routes.size() == 4);
    for (const auto& r : rep.routes)
        CHECK(r.facts.total_cost_usd.known());
    const std::string got = route_template_ids(rep);
    const std::string want =
        "tpl-T2+tpl-T4|tpl-T2+tpl-T3|tpl-T1+tpl-T4|tpl-T1+tpl-T3|";
    CHECK(got == want);
    CHECK(std::abs(*rep.routes[0].facts.total_cost_usd.value - 19.19) < 1e-9);
    CHECK(!rep.ties_present);
}

// Baseline B3: energy objective. T1(42)+T3(15.5)=57.5 cheapest known;
// T2(88)+T3(15.5)=103.5 next; the T4 routes have unknown energy and sort
// last in deterministic id order.
TEST_CASE(baseline_energy_known_first) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::Energy;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           base_bounds(), opt);
    CHECK(rep.routes.size() == 4);
    CHECK(rep.routes[0].facts.total_energy_kj.known());
    CHECK(std::abs(*rep.routes[0].facts.total_energy_kj.value - 57.5) < 1e-9);
    CHECK(rep.routes[1].facts.total_energy_kj.known());
    CHECK(std::abs(*rep.routes[1].facts.total_energy_kj.value - 103.5) < 1e-9);
    for (size_t i = 2; i < rep.routes.size(); ++i)
        CHECK(!rep.routes[i].facts.total_energy_kj.known());
}

// Baseline B4: safer-reagents guard on (first-draft semantics: caution OR
// unknown hazard excluded): T2 routes carry the caution solvent and T4
// routes the unknown-hazard base, so only T1+T3 survives; 3 exclusions.
TEST_CASE(baseline_safer_guard_exclusion_counts) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::StepCount;
    opt.prefer_safer_reagents = true;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           base_bounds(), opt);
    const std::string got = route_template_ids(rep);
    const std::string want = "tpl-T1+tpl-T3|";
    CHECK(got == want);
    CHECK(rep.filtered_out_count == 3);
}

// Baseline B5: retrieval over the demo index for "esterification".
// Expected: doc-ord-0 and doc-lowe-0? No: lowe doc lacks the term.
// Deterministic expectation: doc-ord-0 (score 2: esterification+demo... )
// pinned by doc-id set and permission states instead of raw scores.
TEST_CASE(baseline_retrieval_esterification) {
    const RetrievalIndex idx = make_demo_retrieval_index();
    const RetrievalResult res = retrieve(idx, "esterification");
    CHECK(res.hits.size() == 1);
    CHECK(res.hits[0].doc_id == "doc-ord-0");
    CHECK(res.hits[0].display == PermissionDecision::Permitted);
    CHECK(res.hits[0].quote_permission == PermissionDecision::Permitted);
    CHECK(!res.hits[0].quote.empty());
}

// Baseline B6: retrieval for "demo" hits all three indexable docs, and the
// lowe hit has an empty quote (permission) while ord hits quote.
TEST_CASE(baseline_retrieval_broad_demo_query) {
    const RetrievalIndex idx = make_demo_retrieval_index();
    const RetrievalResult res = retrieve(idx, "demo");
    CHECK(res.hits.size() == 3);
    int quoted = 0, denied = 0;
    for (const auto& h : res.hits) {
        if (h.quote_permission == PermissionDecision::Permitted) ++quoted;
        else ++denied;
    }
    CHECK(quoted == 2);  // both ord docs
    CHECK(denied == 1);  // the lowe doc
}
