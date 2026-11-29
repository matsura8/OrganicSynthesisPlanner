// Organic Synthesis Planner - licensed local retrieval implementation
// (OSP-BUILD-03, OSP-APP-03).
// SPDX-License-Identifier: Apache-2.0
//
// Offline deterministic token-overlap retrieval with source-specific
// quote, local-retrieval, training and redistribution permissions,
// versioned provenance preservation, and review/attribution enforcement
// for ORD, Lowe and permitted literature. All records are synthetic.
#include "core/osp/retrieval.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace osp {

namespace {

// Lowercase alphanumeric tokenisation (deterministic, locale-stable).
std::vector<std::string> tokenize(std::string_view text) {
    std::vector<std::string> out;
    std::string cur;
    for (unsigned char c : text) {
        if (std::isalnum(c)) {
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else if (!cur.empty()) {
            out.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

PermissionDecision decide(bool allowed) noexcept {
    return allowed ? PermissionDecision::Permitted
                   : PermissionDecision::DeniedByPermission;
}

}  // namespace

const SourcePermissions* RetrievalIndex::permissions_for(
    std::string_view source) const {
    for (const auto& [k, v] : permissions)
        if (k == source) return &v;
    return nullptr;
}

PermissionDecision check_operation(const RetrievalIndex& index,
                                   std::string_view source,
                                   LicensedOperation op) noexcept {
    const SourcePermissions* perm = index.permissions_for(source);
    if (perm == nullptr) return PermissionDecision::UnknownSource;
    switch (op) {
        case LicensedOperation::Index:          return decide(perm->allow_index);
        case LicensedOperation::Display:        return decide(perm->allow_display);
        case LicensedOperation::Quote:          return decide(perm->allow_quote);
        case LicensedOperation::LocalRetrieval:
            return decide(perm->allow_local_retrieval);
        case LicensedOperation::Training:       return decide(perm->allow_training);
        case LicensedOperation::Redistribution:
            return decide(perm->allow_redistribution);
    }
    return PermissionDecision::DeniedByPermission;
}

std::vector<RetrievalImportIssue> validate_licensed_index(
    const RetrievalIndex& index) {
    std::vector<RetrievalImportIssue> issues;
    if (index.name.empty())
        issues.push_back({"<index>", "name", "index name must be non-empty"});
    if (index.provenance.empty())
        issues.push_back(
            {"<index>", "provenance", "index provenance must be non-empty"});

    std::set<std::string> seen_sources;
    for (const auto& [key, perm] : index.permissions) {
        if (key.empty()) {
            issues.push_back(
                {"<index>", "permissions.key", "permission key must be non-empty"});
            continue;
        }
        if (!seen_sources.insert(key).second)
            issues.push_back({"<index>", "permissions[" + key + "].key",
                              "duplicate permission key '" + key + "'"});
        if (perm.terms_ref.empty())
            issues.push_back({"<index>", "permissions[" + key + "].terms_ref",
                              "terms_ref must be non-empty for '" + key + "'"});
        if (perm.requires_review || perm.requires_attribution) {
            if (perm.source_version.empty())
                issues.push_back({"<index>",
                                  "permissions[" + key + "].source_version",
                                  "licensed source '" + key +
                                      "' must pin source_version"});
            if (perm.license.empty())
                issues.push_back({"<index>", "permissions[" + key + "].license",
                                  "licensed source '" + key +
                                      "' must state license"});
            if (perm.provenance.empty())
                issues.push_back({"<index>",
                                  "permissions[" + key + "].provenance",
                                  "licensed source '" + key +
                                      "' must state versioned provenance"});
        }
    }

    std::set<std::string> seen_ids;
    for (const auto& doc : index.docs) {
        const std::string who = doc.id.empty() ? "<empty-id>" : doc.id;
        if (doc.id.empty())
            issues.push_back(
                {"<index>", "docs.id", "record id must be non-empty"});
        else if (!seen_ids.insert(doc.id).second)
            issues.push_back({doc.id, "id",
                              "duplicate record id '" + doc.id + "'"});
        if (doc.source.empty()) {
            issues.push_back({who, "source", "record source must be non-empty"});
            continue;
        }
        if (doc.title.empty())
            issues.push_back({who, "title", "record title must be non-empty"});
        if (doc.text.empty())
            issues.push_back({who, "text", "record text must be non-empty"});
        const SourcePermissions* perm = index.permissions_for(doc.source);
        if (perm == nullptr) {
            issues.push_back({who, "source",
                              "unknown source '" + doc.source +
                                  "' (no permission record; denied, never assumed)"});
            continue;
        }
        if (!perm->source_version.empty() &&
            doc.source_version != perm->source_version)
            issues.push_back({who, "source_version",
                              "version mismatch for '" + doc.source +
                                  "': record '" + doc.source_version +
                                  "' != registry '" + perm->source_version +
                                  "'"});
        if (perm->requires_attribution && doc.citation.empty())
            issues.push_back({who, "citation",
                              "licensed source '" + doc.source +
                                  "' requires attribution (citation)"});
        if (perm->requires_review && doc.review_ref.empty())
            issues.push_back({who, "review_ref",
                              "licensed source '" + doc.source +
                                  "' requires review_ref"});
        if ((perm->requires_review || perm->requires_attribution) &&
            doc.provenance.empty())
            issues.push_back({who, "provenance",
                              "licensed source '" + doc.source +
                                  "' requires versioned record provenance"});
    }
    return issues;
}

RetrievalImportResult import_licensed_records(
    std::vector<std::pair<std::string, SourcePermissions>> approved_sources,
    std::vector<EvidenceDoc> records, std::string name,
    std::string provenance) {
    RetrievalImportResult out;
    out.index.name = std::move(name);
    out.index.provenance = std::move(provenance);
    out.index.permissions = std::move(approved_sources);
    out.index.docs = std::move(records);
    out.issues = validate_licensed_index(out.index);
    return out;
}

RetrievalResult retrieve(const RetrievalIndex& index, std::string_view query) {
    RetrievalResult res;
    res.query = std::string(query);
    res.provenance = index.provenance;

    const std::vector<std::string> qtok = tokenize(query);
    std::set<std::string> qset(qtok.begin(), qtok.end());

    struct Scored {
        int score{0};
        std::string doc_id;
    };
    std::vector<Scored> scored;

    for (const auto& doc : index.docs) {
        const SourcePermissions* perm = index.permissions_for(doc.source);
        if (perm == nullptr || !perm->allow_index ||
            !perm->allow_local_retrieval) {
            ++res.skipped_unpermitted;
            continue;  // unknown, index-denied or retrieval-denied: never a hit
        }
        ++res.indexed_docs;
        if (qset.empty()) continue;
        std::vector<std::string> dtok = tokenize(doc.title + " " + doc.text);
        std::set<std::string> dset(dtok.begin(), dtok.end());
        int score = 0;
        for (const auto& q : qset)
            if (dset.count(q) > 0) ++score;
        if (score > 0) scored.push_back({score, doc.id});
    }

    std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.doc_id < b.doc_id;
    });

    for (const auto& s : scored) {
        const EvidenceDoc* doc = nullptr;
        for (const auto& d : index.docs)
            if (d.id == s.doc_id) {
                doc = &d;
                break;
            }
        if (doc == nullptr) continue;
        const SourcePermissions* perm = index.permissions_for(doc->source);
        RetrievalHit hit;
        hit.doc_id = doc->id;
        hit.source = doc->source;
        hit.citation = doc->citation;
        hit.score = s.score;
        // Versioned provenance is preserved verbatim from the record and
        // the registry, even when display/quote are denied.
        hit.review_ref = doc->review_ref;
        hit.source_version = doc->source_version;
        hit.provenance = doc->provenance;
        if (perm != nullptr) {
            hit.license = perm->license;
            hit.terms_ref = perm->terms_ref;
        }
        const bool review_ok =
            perm == nullptr || !perm->requires_review || !doc->review_ref.empty();
        const bool attrib_ok = perm == nullptr || !perm->requires_attribution ||
                               !doc->citation.empty();
        const bool gated = review_ok && attrib_ok;
        hit.display = (perm != nullptr && perm->allow_display && gated)
                          ? PermissionDecision::Permitted
                          : PermissionDecision::DeniedByPermission;
        hit.title = hit.display == PermissionDecision::Permitted ? doc->title
                                                                 : std::string();
        hit.quote_permission = (perm != nullptr && perm->allow_quote && gated)
                                   ? PermissionDecision::Permitted
                                   : PermissionDecision::DeniedByPermission;
        hit.local_retrieval = (perm != nullptr && perm->allow_local_retrieval)
                                  ? PermissionDecision::Permitted
                                  : PermissionDecision::DeniedByPermission;
        hit.training = (perm != nullptr && perm->allow_training)
                           ? PermissionDecision::Permitted
                           : PermissionDecision::DeniedByPermission;
        hit.redistribution = (perm != nullptr && perm->allow_redistribution)
                                 ? PermissionDecision::Permitted
                                 : PermissionDecision::DeniedByPermission;
        if (hit.quote_permission == PermissionDecision::Permitted) {
            // Deterministic excerpt: first sentence-ish up to 120 chars.
            const std::string& t = doc->text;
            std::size_t end = std::min(t.size(), static_cast<std::size_t>(120));
            for (std::size_t i = 0; i < end; ++i)
                if (t[i] == '.') {
                    end = i + 1;
                    break;
                }
            hit.quote = t.substr(0, end);
        }
        res.hits.push_back(std::move(hit));
    }
    return res;
}

std::string format_licensed_attribution(const RetrievalHit& hit) {
    std::string out;
    out += hit.citation.empty() ? "(attribution missing: citation required)"
                                : hit.citation;
    out += " [source=" + hit.source;
    out += " version=" + (hit.source_version.empty() ? "(unversioned)"
                                                     : hit.source_version);
    out += " license=" +
           (hit.license.empty() ? "(no license stated)" : hit.license);
    out += " terms=" +
           (hit.terms_ref.empty() ? "(no terms)" : hit.terms_ref);
    out += " review=" + (hit.review_ref.empty() ? "(review missing)"
                                                : hit.review_ref);
    out += " provenance=" + (hit.provenance.empty() ? "(no provenance)"
                                                    : hit.provenance);
    out += "]";
    return out;
}

RetrievalIndex make_licensed_demo_index() {
    RetrievalIndex idx;
    idx.name = "licensed-retrieval-v1";
    idx.provenance = std::string(licensed_retrieval_provenance());

    auto licensed = [](bool allow_index, bool allow_display, bool allow_quote,
                       std::string terms, bool allow_local, bool allow_train,
                       bool allow_redist, std::string version,
                       std::string license, std::string provenance,
                       bool req_review, bool req_attrib) {
        SourcePermissions p;
        p.allow_index = allow_index;
        p.allow_display = allow_display;
        p.allow_quote = allow_quote;
        p.terms_ref = std::move(terms);
        p.allow_local_retrieval = allow_local;
        p.allow_training = allow_train;
        p.allow_redistribution = allow_redist;
        p.source_version = std::move(version);
        p.license = std::move(license);
        p.provenance = std::move(provenance);
        p.requires_review = req_review;
        p.requires_attribution = req_attrib;
        return p;
    };

    idx.permissions.emplace_back(
        "ord-snapshot-v1",
        licensed(true, true, true, "terms:demo-ord-cc-by-sa-4.0", true, false,
                 true, "v1", "CC BY-SA 4.0 (synthetic demo label)",
                 "ord-snapshot-v1@v1: synthetic demo ORD-like records, "
                 "versioned, review + attribution required",
                 true, true));
    idx.permissions.emplace_back(
        "lowe-v1",
        licensed(true, true, false, "terms:demo-lowe-index-display-only", true,
                 false, false, "v1", "Demo-Lowe-Only (synthetic demo label)",
                 "lowe-v1@v1: synthetic demo Lowe-like notes, versioned, "
                 "index/display only, review + attribution required",
                 true, true));
    idx.permissions.emplace_back(
        "permitted-lit-v1",
        licensed(true, true, true, "terms:demo-permitted-lit-cc-by-4.0", true,
                 true, true, "v1", "CC BY 4.0 (synthetic demo label)",
                 "permitted-lit-v1@v1: synthetic permitted-literature records, "
                 "versioned, review + attribution required",
                 true, true));
    idx.permissions.emplace_back(
        "restricted-lit-v1",
        licensed(false, false, false, "terms:demo-restricted-no-index", false,
                 false, false, "v1", "Restricted (synthetic demo label)",
                 "restricted-lit-v1@v1: synthetic restricted records, never "
                 "indexed",
                 false, false));
    idx.permissions.emplace_back(
        "no-retrieval-v1",
        licensed(true, true, true, "terms:demo-no-local-retrieval", false,
                 false, false, "v1", "Demo-No-Retrieval (synthetic)",
                 "no-retrieval-v1@v1: synthetic records with local retrieval "
                 "denied",
                 false, false));
    idx.permissions.emplace_back(
        "no-display-v1",
        licensed(true, false, false, "terms:demo-no-display", true, false,
                 false, "v1", "Demo-No-Display (synthetic)",
                 "no-display-v1@v1: synthetic records with display denied",
                 false, false));
    // "unknown-lit-v1" intentionally has NO permission record.

    auto doc = [](std::string id, std::string source, std::string title,
                  std::string text, std::string citation,
                  std::string review, std::string version,
                  std::string provenance) {
        EvidenceDoc d;
        d.id = std::move(id);
        d.source = std::move(source);
        d.title = std::move(title);
        d.text = std::move(text);
        d.citation = std::move(citation);
        d.review_ref = std::move(review);
        d.source_version = std::move(version);
        d.provenance = std::move(provenance);
        return d;
    };

    idx.docs.push_back(doc(
        "lic-ord-0", "ord-snapshot-v1",
        "Licensed ORD esterification demo record",
        "Synthetic licensed esterification of acetic acid derivative with "
        "methanol under acid catalysis, demo yield 82 percent.",
        "demo-citation: ORD licensed record 0 (synthetic)",
        "review:licensed-board-v1#ord-0", "v1",
        "ord-snapshot-v1@v1#lic-ord-0: synthetic demo ORD-like record"));
    idx.docs.push_back(doc(
        "lic-ord-1", "ord-snapshot-v1", "Licensed ORD coupling demo record",
        "Synthetic licensed coupling reaction forming the target ester, demo "
        "conversion 91 percent.",
        "demo-citation: ORD licensed record 1 (synthetic)",
        "review:licensed-board-v1#ord-1", "v1",
        "ord-snapshot-v1@v1#lic-ord-1: synthetic demo ORD-like record"));
    idx.docs.push_back(doc(
        "lic-lowe-0", "lowe-v1",
        "Licensed Lowe acylation scope note (no quoting permitted)",
        "Licensed demo acylation scope note covering activated esters.",
        "demo-citation: Lowe licensed note 0 (synthetic)",
        "review:licensed-board-v1#lowe-0", "v1",
        "lowe-v1@v1#lic-lowe-0: synthetic demo Lowe-like note"));
    idx.docs.push_back(doc(
        "lic-lit-0", "permitted-lit-v1",
        "Licensed permitted-literature amidation demo record",
        "Licensed permitted literature amidation demo record with synthetic "
        "conditions.",
        "demo-citation: permitted literature record 0 (synthetic)",
        "review:licensed-board-v1#lit-0", "v1",
        "permitted-lit-v1@v1#lic-lit-0: synthetic permitted-lit record"));
    idx.docs.push_back(doc(
        "lic-restricted-0", "restricted-lit-v1",
        "Restricted demo article (indexing denied)",
        "Esterification under coupling conditions in restricted demo "
        "literature.",
        "demo-citation: restricted synthetic article 0", "", "v1",
        "restricted-lit-v1@v1#lic-restricted-0: synthetic restricted record"));
    idx.docs.push_back(doc(
        "lic-no-retrieval-0", "no-retrieval-v1",
        "No-local-retrieval demo record (retrieval denied)",
        "Licensed esterification record from a source that forbids local "
        "retrieval.",
        "demo-citation: no-retrieval synthetic record 0", "", "v1",
        "no-retrieval-v1@v1#lic-no-retrieval-0: synthetic record"));
    idx.docs.push_back(doc(
        "lic-unknown-0", "unknown-lit-v1", "Unknown-permission demo article",
        "Esterification conditions from an unlicensed demo source.",
        "demo-citation: unknown synthetic article 0", "", "",
        "unknown-lit-v1#lic-unknown-0: synthetic record, no registry entry"));
    idx.docs.push_back(doc(
        "lic-ord-missing-review-0", "ord-snapshot-v1",
        "Licensed ORD record missing review (enforcement demo)",
        "Licensed esterification record missing review reference, unique "
        "token missingreviewtoken.",
        "demo-citation: ORD licensed record missing review (synthetic)", "",
        "v1",
        "ord-snapshot-v1@v1#lic-ord-missing-review-0: synthetic record"));
    idx.docs.push_back(doc(
        "lic-lit-missing-citation-0", "permitted-lit-v1",
        "Licensed literature record missing citation (enforcement demo)",
        "Licensed amidation record missing citation, unique token "
        "missingcitationtoken.",
        "", "review:licensed-board-v1#lit-missing-citation", "v1",
        "permitted-lit-v1@v1#lic-lit-missing-citation-0: synthetic record"));
    idx.docs.push_back(doc(
        "lic-ord-version-mismatch-0", "ord-snapshot-v1",
        "Licensed ORD record with version mismatch (enforcement demo)",
        "Licensed esterification record with version mismatch, unique token "
        "versionmismatchtoken.",
        "demo-citation: ORD licensed record version mismatch (synthetic)",
        "review:licensed-board-v1#ord-version-mismatch", "v0",
        "ord-snapshot-v1@v0#lic-ord-version-mismatch-0: synthetic record"));
    idx.docs.push_back(doc(
        "lic-no-display-0", "no-display-v1",
        "No-display demo record (display denied)",
        "Licensed esterification record with display denied, unique token "
        "nodisplaytoken.",
        "demo-citation: no-display synthetic record 0", "", "v1",
        "no-display-v1@v1#lic-no-display-0: synthetic record"));
    return idx;
}

std::string_view demo_retrieval_provenance() noexcept {
    return "demo-retrieval-v1: synthetic demo evidence records, "
           "permission metadata illustrative - not real literature";
}

std::string_view licensed_retrieval_provenance() noexcept {
    return "licensed-retrieval-v1: synthetic licensed ORD/Lowe/"
           "permitted-literature demo records with versioned provenance and "
           "review/attribution enforcement - illustrative, not real data";
}

}  // namespace osp
