// Organic Synthesis Planner - licensed evidence retrieval checks (OSP-APP-03).
// SPDX-License-Identifier: Apache-2.0
//
// Offline synthetic fixtures only: approved ORD/Lowe/permitted-literature
// records with versioned provenance and review/attribution, plus deny and
// unknown cases. No external data, no network, no credentials.
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/retrieval.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

bool has_issue(const std::vector<RetrievalImportIssue>& issues,
               const std::string& doc_sub, const std::string& field_sub,
               const std::string& msg_sub = "") {
    for (const auto& i : issues) {
        if (i.doc_id.find(doc_sub) == std::string::npos) continue;
        if (i.field.find(field_sub) == std::string::npos) continue;
        if (!msg_sub.empty() &&
            i.message.find(msg_sub) == std::string::npos)
            continue;
        return true;
    }
    return false;
}

const RetrievalHit* find_hit(const RetrievalResult& res,
                             std::string_view doc_id) {
    for (const auto& h : res.hits)
        if (h.doc_id == doc_id) return &h;
    return nullptr;
}

}  // namespace

TEST_CASE(licensed_index_provenance_declares_synthetic) {
    const RetrievalIndex idx = make_licensed_demo_index();
    CHECK(idx.name == "licensed-retrieval-v1");
    CHECK(idx.provenance.find("synthetic") != std::string::npos);
    CHECK(std::string(licensed_retrieval_provenance()).find("synthetic") !=
          std::string::npos);
    CHECK(idx.provenance.find("review/attribution") != std::string::npos);
    // Approved sources pin versioned provenance; unknown source absent.
    CHECK(idx.permissions_for("ord-snapshot-v1") != nullptr);
    CHECK(idx.permissions_for("lowe-v1") != nullptr);
    CHECK(idx.permissions_for("permitted-lit-v1") != nullptr);
    CHECK(idx.permissions_for("unknown-lit-v1") == nullptr);
    const auto* ord = idx.permissions_for("ord-snapshot-v1");
    CHECK(!ord->source_version.empty());
    CHECK(!ord->license.empty());
    CHECK(!ord->provenance.empty());
    CHECK(ord->requires_review);
    CHECK(ord->requires_attribution);
}

TEST_CASE(licensed_operation_checks_cover_all_operations) {
    const RetrievalIndex idx = make_licensed_demo_index();
    // ORD: quotable + redistributable, training denied.
    CHECK(check_operation(idx, "ord-snapshot-v1", LicensedOperation::Index) ==
          PermissionDecision::Permitted);
    CHECK(check_operation(idx, "ord-snapshot-v1",
                          LicensedOperation::LocalRetrieval) ==
          PermissionDecision::Permitted);
    CHECK(check_operation(idx, "ord-snapshot-v1", LicensedOperation::Quote) ==
          PermissionDecision::Permitted);
    CHECK(check_operation(idx, "ord-snapshot-v1",
                          LicensedOperation::Training) ==
          PermissionDecision::DeniedByPermission);
    CHECK(check_operation(idx, "ord-snapshot-v1",
                          LicensedOperation::Redistribution) ==
          PermissionDecision::Permitted);
    // Lowe: display only (quote/training/redistribution denied).
    CHECK(check_operation(idx, "lowe-v1", LicensedOperation::Quote) ==
          PermissionDecision::DeniedByPermission);
    CHECK(check_operation(idx, "lowe-v1", LicensedOperation::Training) ==
          PermissionDecision::DeniedByPermission);
    CHECK(check_operation(idx, "lowe-v1", LicensedOperation::Redistribution) ==
          PermissionDecision::DeniedByPermission);
    CHECK(check_operation(idx, "lowe-v1",
                          LicensedOperation::LocalRetrieval) ==
          PermissionDecision::Permitted);
    // Permitted lit: training + redistribution permitted.
    CHECK(check_operation(idx, "permitted-lit-v1",
                          LicensedOperation::Training) ==
          PermissionDecision::Permitted);
    CHECK(check_operation(idx, "permitted-lit-v1",
                          LicensedOperation::Redistribution) ==
          PermissionDecision::Permitted);
    // Restricted / unknown: deny, never assume.
    CHECK(check_operation(idx, "restricted-lit-v1",
                          LicensedOperation::Index) ==
          PermissionDecision::DeniedByPermission);
    CHECK(check_operation(idx, "no-retrieval-v1",
                          LicensedOperation::LocalRetrieval) ==
          PermissionDecision::DeniedByPermission);
    CHECK(check_operation(idx, "unknown-lit-v1", LicensedOperation::Quote) ==
          PermissionDecision::UnknownSource);
    CHECK(check_operation(idx, "unknown-lit-v1", LicensedOperation::Index) ==
          PermissionDecision::UnknownSource);
    CHECK(check_operation(idx, "no-such-source",
                          LicensedOperation::Redistribution) ==
          PermissionDecision::UnknownSource);
}

TEST_CASE(licensed_operation_to_string_is_stable) {
    CHECK(to_string(LicensedOperation::Index) == "index");
    CHECK(to_string(LicensedOperation::Display) == "display");
    CHECK(to_string(LicensedOperation::Quote) == "quote");
    CHECK(to_string(LicensedOperation::LocalRetrieval) == "local-retrieval");
    CHECK(to_string(LicensedOperation::Training) == "training");
    CHECK(to_string(LicensedOperation::Redistribution) == "redistribution");
}

TEST_CASE(licensed_retrieval_skips_denied_and_unknown) {
    const RetrievalIndex idx = make_licensed_demo_index();
    const RetrievalResult res = retrieve(idx, "esterification");
    // Restricted (index denied), no-retrieval (local retrieval denied) and
    // unknown sources never appear even though their texts match.
    for (const auto& h : res.hits) {
        CHECK(h.source != "restricted-lit-v1");
        CHECK(h.source != "no-retrieval-v1");
        CHECK(h.source != "unknown-lit-v1");
        CHECK(h.doc_id != "lic-restricted-0");
        CHECK(h.doc_id != "lic-no-retrieval-0");
        CHECK(h.doc_id != "lic-unknown-0");
    }
    CHECK(res.skipped_unpermitted == 3);
    CHECK(res.indexed_docs == 8);
    CHECK(!res.hits.empty());
    CHECK(find_hit(res, "lic-ord-0") != nullptr);
    // Deterministic: same query, same order.
    const RetrievalResult res2 = retrieve(idx, "esterification");
    CHECK(res.hits.size() == res2.hits.size());
    for (size_t i = 0; i < res.hits.size(); ++i)
        CHECK(res.hits[i].doc_id == res2.hits[i].doc_id);
}

TEST_CASE(licensed_quote_display_training_redistribution_per_hit) {
    const RetrievalIndex idx = make_licensed_demo_index();
    const RetrievalResult res = retrieve(idx, "licensed");
    const RetrievalHit* ord = find_hit(res, "lic-ord-0");
    const RetrievalHit* lowe = find_hit(res, "lic-lowe-0");
    const RetrievalHit* lit = find_hit(res, "lic-lit-0");
    const RetrievalHit* nodisp = find_hit(res, "lic-no-display-0");
    CHECK(ord != nullptr && lowe != nullptr && lit != nullptr);
    CHECK(nodisp != nullptr);
    if (ord == nullptr || lowe == nullptr || lit == nullptr ||
        nodisp == nullptr)
        return;
    // ORD: quotable, training denied, redistribution permitted.
    CHECK(ord->quote_permission == PermissionDecision::Permitted);
    CHECK(!ord->quote.empty());
    CHECK(ord->training == PermissionDecision::DeniedByPermission);
    CHECK(ord->redistribution == PermissionDecision::Permitted);
    // Lowe: display permitted, quote/training/redistribution denied.
    CHECK(lowe->display == PermissionDecision::Permitted);
    CHECK(!lowe->title.empty());
    CHECK(lowe->quote_permission == PermissionDecision::DeniedByPermission);
    CHECK(lowe->quote.empty());
    CHECK(lowe->training == PermissionDecision::DeniedByPermission);
    CHECK(lowe->redistribution == PermissionDecision::DeniedByPermission);
    // Permitted lit: quote/training/redistribution permitted.
    CHECK(lit->quote_permission == PermissionDecision::Permitted);
    CHECK(!lit->quote.empty());
    CHECK(lit->training == PermissionDecision::Permitted);
    CHECK(lit->redistribution == PermissionDecision::Permitted);
    // No-display: title blanked, quote empty, decisions denied.
    CHECK(nodisp->display == PermissionDecision::DeniedByPermission);
    CHECK(nodisp->title.empty());
    CHECK(nodisp->quote_permission == PermissionDecision::DeniedByPermission);
    CHECK(nodisp->quote.empty());
    // Local retrieval is permitted for every returned hit (denied ones are
    // skipped, never returned with a denied flag).
    for (const auto& h : res.hits)
        CHECK(h.local_retrieval == PermissionDecision::Permitted);
}

TEST_CASE(licensed_review_attribution_enforced_at_query) {
    const RetrievalIndex idx = make_licensed_demo_index();
    const RetrievalResult missing_review = retrieve(idx, "missingreviewtoken");
    CHECK(missing_review.hits.size() == 1);
    CHECK(missing_review.hits[0].doc_id == "lic-ord-missing-review-0");
    // Review required but absent: display + quote forced to denied even
    // though ORD permits both.
    CHECK(missing_review.hits[0].display ==
          PermissionDecision::DeniedByPermission);
    CHECK(missing_review.hits[0].title.empty());
    CHECK(missing_review.hits[0].quote_permission ==
          PermissionDecision::DeniedByPermission);
    CHECK(missing_review.hits[0].quote.empty());
    // Provenance and version are still preserved for review.
    CHECK(missing_review.hits[0].source_version == "v1");
    CHECK(!missing_review.hits[0].provenance.empty());

    const RetrievalResult missing_cite =
        retrieve(idx, "missingcitationtoken");
    CHECK(missing_cite.hits.size() == 1);
    CHECK(missing_cite.hits[0].doc_id == "lic-lit-missing-citation-0");
    CHECK(missing_cite.hits[0].display ==
          PermissionDecision::DeniedByPermission);
    CHECK(missing_cite.hits[0].quote_permission ==
          PermissionDecision::DeniedByPermission);
    CHECK(missing_cite.hits[0].citation.empty());
}

TEST_CASE(licensed_versioned_provenance_preserved) {
    const RetrievalIndex idx = make_licensed_demo_index();
    const RetrievalResult res = retrieve(idx, "lic-ord-0");
    // Query by a non-token id yields no hits (token overlap only), but the
    // broad licensed query preserves per-hit provenance.
    (void)res;
    const RetrievalResult broad = retrieve(idx, "licensed");
    for (const auto& h : broad.hits) {
        CHECK(!h.provenance.empty());
        CHECK(!h.terms_ref.empty());
        // Licensed ORD/Lowe/lit hits carry license + version.
        if (h.source == "ord-snapshot-v1" || h.source == "lowe-v1" ||
            h.source == "permitted-lit-v1") {
            CHECK(!h.license.empty());
            CHECK(!h.source_version.empty());
            CHECK(!h.review_ref.empty() ||
                  h.doc_id == "lic-ord-missing-review-0");
            CHECK(!h.citation.empty() ||
                  h.doc_id == "lic-lit-missing-citation-0");
        }
        const std::string attrib = format_licensed_attribution(h);
        CHECK(attrib.find(h.source) != std::string::npos);
        CHECK(attrib.find(h.provenance) != std::string::npos);
    }
    // Version-mismatch record keeps its own stated version verbatim.
    const RetrievalResult mismatch = retrieve(idx, "versionmismatchtoken");
    CHECK(mismatch.hits.size() == 1);
    CHECK(mismatch.hits[0].source_version == "v0");
    CHECK(mismatch.hits[0].provenance.find("@v0#") != std::string::npos);
}

TEST_CASE(licensed_attribution_formatter_marks_gaps) {
    const RetrievalIndex idx = make_licensed_demo_index();
    const RetrievalResult res = retrieve(idx, "missingcitationtoken");
    CHECK(res.hits.size() == 1);
    const std::string attrib = format_licensed_attribution(res.hits[0]);
    CHECK(attrib.find("attribution missing") != std::string::npos);
    CHECK(attrib.find("permitted-lit-v1") != std::string::npos);
    CHECK(attrib.find("review:licensed-board-v1#lit-missing-citation") !=
          std::string::npos);

    const RetrievalResult ok = retrieve(idx, "acylation");
    const RetrievalHit* lowe = find_hit(ok, "lic-lowe-0");
    CHECK(lowe != nullptr);
    if (lowe == nullptr) return;
    const std::string good = format_licensed_attribution(*lowe);
    CHECK(good.find("demo-citation: Lowe licensed note 0") !=
          std::string::npos);
    CHECK(good.find("lowe-v1") != std::string::npos);
    CHECK(good.find("v1") != std::string::npos);
}

TEST_CASE(licensed_import_validates_unknown_review_version) {
    const RetrievalIndex idx = make_licensed_demo_index();
    const auto issues = validate_licensed_index(idx);
    // The demo index deliberately carries four problems: unknown source,
    // missing review, missing citation, version mismatch.
    CHECK(has_issue(issues, "lic-unknown-0", "source", "unknown source"));
    CHECK(has_issue(issues, "lic-ord-missing-review-0", "review_ref",
                    "requires review"));
    CHECK(has_issue(issues, "lic-lit-missing-citation-0", "citation",
                    "requires attribution"));
    CHECK(has_issue(issues, "lic-ord-version-mismatch-0", "source_version",
                    "mismatch"));
    CHECK(issues.size() == 4);
}

TEST_CASE(licensed_import_entry_point_keeps_records_and_reports) {
    const RetrievalIndex demo = make_licensed_demo_index();
    const auto imported = import_licensed_records(
        demo.permissions, demo.docs, "imported-licensed-v1",
        "imported-licensed-v1: synthetic import test");
    CHECK(imported.index.name == "imported-licensed-v1");
    CHECK(imported.index.docs.size() == demo.docs.size());
    // Denied/unknown records are kept so query-time enforcement is testable.
    CHECK(imported.index.permissions_for("unknown-lit-v1") == nullptr);
    CHECK(!imported.ok());
    CHECK(imported.issues.size() == 4);
    const RetrievalResult res = retrieve(imported.index, "esterification");
    CHECK(find_hit(res, "lic-unknown-0") == nullptr);
    CHECK(find_hit(res, "lic-restricted-0") == nullptr);
    CHECK(find_hit(res, "lic-ord-0") != nullptr);
}

TEST_CASE(licensed_import_rejects_duplicates_and_empty_keys) {
    const RetrievalIndex demo = make_licensed_demo_index();
    std::vector<EvidenceDoc> records = demo.docs;
    records.push_back(records.front());  // duplicate id lic-ord-0
    auto sources = demo.permissions;
    sources.emplace_back("", SourcePermissions{});
    auto imported = import_licensed_records(
        sources, records, "", "imported: synthetic duplicate/empty test");
    CHECK(!imported.ok());
    CHECK(has_issue(imported.issues, "lic-ord-0", "id", "duplicate"));
    CHECK(has_issue(imported.issues, "<index>", "name", "non-empty"));
    CHECK(has_issue(imported.issues, "<index>", "permissions.key",
                    "non-empty"));

    // Licensed sources must pin version/license/provenance.
    auto bad_sources = demo.permissions;
    for (auto& [key, perm] : bad_sources) {
        if (key == "ord-snapshot-v1") {
            perm.source_version.clear();
            perm.license.clear();
            perm.provenance.clear();
        }
    }
    const auto bad = import_licensed_records(
        bad_sources, demo.docs, "bad-licensed-v1",
        "bad-licensed-v1: synthetic missing-version test");
    CHECK(!bad.ok());
    CHECK(has_issue(bad.issues, "<index>", "source_version", "must pin"));
    CHECK(has_issue(bad.issues, "<index>", "license", "must state"));
}

TEST_CASE(licensed_empty_query_returns_no_hits_but_counts) {
    const RetrievalIndex idx = make_licensed_demo_index();
    const RetrievalResult res = retrieve(idx, "");
    CHECK(res.hits.empty());
    CHECK(res.indexed_docs == 8);
    CHECK(res.skipped_unpermitted == 3);
    CHECK(res.provenance.find("licensed-retrieval-v1") != std::string::npos);
}
