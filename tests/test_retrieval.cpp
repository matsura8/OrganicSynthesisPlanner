// Organic Synthesis Planner - retrieval index + evidence/uncertainty checks
// (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>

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

TEST_CASE(retrieval_honours_index_permissions) {
    const RetrievalIndex idx = make_demo_retrieval_index();
    const RetrievalResult res = retrieve(idx, "esterification demo record");
    // Restricted (index denied) and unknown-permission docs never appear.
    for (const auto& h : res.hits) {
        CHECK(h.source != "restricted-lit-v1");
        CHECK(h.source != "unknown-lit-v1");
    }
    CHECK(res.skipped_unpermitted >= 2);
    CHECK(res.indexed_docs == 3);  // 3 indexable docs (2 ord + 1 lowe)
    CHECK(!res.hits.empty());
    // Deterministic: same query, same order.
    const RetrievalResult res2 = retrieve(idx, "esterification demo record");
    CHECK(res.hits.size() == res2.hits.size());
    for (size_t i = 0; i < res.hits.size(); ++i)
        CHECK(res.hits[i].doc_id == res2.hits[i].doc_id);
}

TEST_CASE(retrieval_quote_permission_enforced_per_source) {
    const RetrievalIndex idx = make_demo_retrieval_index();
    const RetrievalResult res = retrieve(idx, "demo acylation scope note");
    bool saw_lowe = false;
    for (const auto& h : res.hits) {
        if (h.source == "lowe-v1") {
            saw_lowe = true;
            // Display permitted, quote denied.
            CHECK(h.display == PermissionDecision::Permitted);
            CHECK(!h.title.empty());
            CHECK(h.quote_permission == PermissionDecision::DeniedByPermission);
            CHECK(h.quote.empty());
        }
        if (h.source == "ord-snapshot-v1") {
            CHECK(h.quote_permission == PermissionDecision::Permitted);
            CHECK(!h.quote.empty());
        }
    }
    CHECK(saw_lowe);
}

TEST_CASE(retrieval_empty_query_returns_no_hits) {
    const RetrievalIndex idx = make_demo_retrieval_index();
    const RetrievalResult res = retrieve(idx, "");
    CHECK(res.hits.empty());
    CHECK(res.indexed_docs == 3);
}

TEST_CASE(evidence_records_built_for_searched_routes) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    const RetrievalIndex idx = make_demo_retrieval_index();
    SearchOptions opt;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           default_bounds(), opt);
    const auto ev = build_evidence(rep, corpus, idx);
    CHECK(!ev.empty());
    int reviewed = 0;
    for (const auto& e : ev) {
        CHECK(!e.citation.empty());
        CHECK(!e.subject_id.empty());
        if (e.kind == EvidenceKind::ReviewedTemplate) {
            ++reviewed;
            CHECK(e.citation.rfind("review:demo-template-board-v1", 0) == 0);
        }
        // Kind vocabulary must never collapse fixture data into experimental.
        CHECK(e.kind != EvidenceKind::Experimental);
    }
    CHECK(reviewed >= 2);  // at least the fired steps of the top routes
}

TEST_CASE(uncertainty_report_keeps_unknowns_explicit) {
    const Dataset ds = make_synthetic_dataset();
    const TemplateCorpus corpus = make_demo_corpus();
    const Inventory inv = make_demo_inventory();
    SearchOptions opt;
    opt.primary = Objective::Energy;
    const SearchReport rep = search_routes(ds, corpus, inv, "mol-target",
                                           default_bounds(), opt);
    CHECK(!rep.routes.empty());
    bool saw_unknown_note = false;
    for (const auto& r : rep.routes) {
        const UncertaintyReport u = build_uncertainty(rep, r);
        CHECK(!u.notes.empty());
        CHECK(u.overall == route_confidence(r, rep.bounds_hit));
        if (!r.facts.total_energy_kj.known()) {
            CHECK(u.unknown_energy_fields > 0);
            saw_unknown_note = true;
        }
    }
    CHECK(saw_unknown_note);
}

TEST_CASE(route_confidence_rule_is_deterministic) {
    SearchRoute complete;
    complete.complete = true;
    complete.facts.total_cost_usd.value = 1.0;
    complete.facts.total_energy_kj.value = 2.0;
    CHECK(route_confidence(complete, false) == Confidence::High);
    SearchRoute partial = complete;
    partial.complete = false;
    CHECK(route_confidence(partial, false) == Confidence::Low);
    CHECK(route_confidence(complete, true) == Confidence::Low);
    SearchRoute medium = complete;
    medium.facts.unknown_cost_fields = 1;
    CHECK(route_confidence(medium, false) == Confidence::Medium);
}
