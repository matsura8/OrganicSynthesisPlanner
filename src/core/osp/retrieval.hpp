// Organic Synthesis Planner - local retrieval index with licensed source
// permission metadata (OSP-BUILD-03, OSP-APP-03).
// SPDX-License-Identifier: Apache-2.0
//
// A tiny deterministic local text index over curated evidence documents
// (the offline stand-in for the roadmap's ORD/Lowe/permitted-literature
// RAG). Every record carries source-level permission metadata: which
// operations (index / display / quote / local retrieval / training /
// redistribution) are permitted for that source. The index enforces the
// permissions at query time: a source that forbids quoting never returns
// quote text, and a source that forbids indexing or local retrieval never
// even appears as a hit. Unknown sources are denied, never assumed.
// Versioned provenance (source version, license, provenance label) is
// preserved from import through query, and ORD/Lowe/permitted-literature
// sources enforce review/attribution (citation + review reference).
// No network, no embeddings - token overlap only, so results are
// deterministic and testable offline. All records here are synthetic
// low-risk educational fixtures; no external data is staged.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace osp {

// Permission flags for one evidence source. Operation-specific, per the
// roadmap: being allowed to index a corpus does not imply being allowed
// to quote, retrieve, train on, or redistribute it. New fields are
// appended after `terms_ref` so existing aggregates keep compiling.
struct SourcePermissions {
    bool allow_index{false};    // may the text be tokenised and searched?
    bool allow_display{false};  // may metadata/title be shown in results?
    bool allow_quote{false};    // may a text excerpt be returned?
    std::string terms_ref;      // e.g. "terms:ord-cc-by-4.0" (synthetic demo)
    // OSP-APP-03 licensed operations (default deny).
    bool allow_local_retrieval{false};  // may the record be returned as a local RAG hit?
    bool allow_training{false};         // may the text be used for training?
    bool allow_redistribution{false};   // may the text/metadata be redistributed?
    // Versioned provenance for the source (required for licensed
    // ORD/Lowe/permitted-literature entries; empty == unversioned legacy).
    std::string source_version;  // e.g. "v1"
    std::string license;         // e.g. "CC BY-SA 4.0 (synthetic demo label)"
    std::string provenance;      // versioned provenance label for the source
    // Review/attribution enforcement (true for ORD, Lowe, permitted lit).
    bool requires_review{false};       // review_ref required on every record
    bool requires_attribution{false};  // citation required on every record
};

enum class PermissionDecision : std::uint8_t {
    Permitted,
    DeniedByPermission,  // source exists but forbids this operation
    UnknownSource,       // no permission record: deny, never assume
};

[[nodiscard]] constexpr std::string_view to_string(PermissionDecision d) noexcept {
    switch (d) {
        case PermissionDecision::Permitted:        return "permitted";
        case PermissionDecision::DeniedByPermission: return "denied-by-permission";
        case PermissionDecision::UnknownSource:    return "unknown-source";
    }
    return "invalid";
}

// One evidence document in the local corpus. New fields are appended
// after `citation` so existing aggregates keep compiling.
struct EvidenceDoc {
    std::string id;          // e.g. "doc-ord-0"
    std::string source;      // e.g. "ord-snapshot-v1" (permission key)
    std::string title;
    std::string text;        // synthetic demo text
    std::string citation;    // synthetic citation label (attribution)
    std::string review_ref;     // e.g. "review:licensed-board-v1#ord-0"
    std::string source_version;  // must match the registry when it pins one
    std::string provenance;      // versioned provenance, preserved end to end
};

// Licensed operation vocabulary for per-source permission checks.
enum class LicensedOperation : std::uint8_t {
    Index,
    Display,
    Quote,
    LocalRetrieval,
    Training,
    Redistribution,
};

[[nodiscard]] constexpr std::string_view to_string(LicensedOperation op) noexcept {
    switch (op) {
        case LicensedOperation::Index:          return "index";
        case LicensedOperation::Display:        return "display";
        case LicensedOperation::Quote:          return "quote";
        case LicensedOperation::LocalRetrieval: return "local-retrieval";
        case LicensedOperation::Training:       return "training";
        case LicensedOperation::Redistribution: return "redistribution";
    }
    return "invalid";
}

struct RetrievalIndex {
    std::string name;        // e.g. "demo-retrieval-v1"
    std::string provenance;  // always states: synthetic demo records
    std::vector<EvidenceDoc> docs;
    // Permission table keyed by doc.source. A source with NO record is
    // treated as unknown and denied (never assumed permitted).
    std::vector<std::pair<std::string, SourcePermissions>> permissions;

    [[nodiscard]] const SourcePermissions* permissions_for(std::string_view source) const;
};

// One ranked hit. `quote` is empty unless quoting was permitted; `title`
// is empty unless display was permitted (and required review/attribution
// was present). Versioned provenance, license, terms and review refs are
// always preserved from the record and the source registry.
struct RetrievalHit {
    std::string doc_id;
    std::string title;
    std::string source;
    std::string citation;
    std::string quote;
    PermissionDecision display{PermissionDecision::UnknownSource};
    PermissionDecision quote_permission{PermissionDecision::UnknownSource};
    PermissionDecision local_retrieval{PermissionDecision::UnknownSource};
    PermissionDecision training{PermissionDecision::UnknownSource};
    PermissionDecision redistribution{PermissionDecision::UnknownSource};
    std::string review_ref;
    std::string source_version;
    std::string provenance;
    std::string license;
    std::string terms_ref;
    int score{0};  // deterministic token-overlap score
};

struct RetrievalResult {
    std::string query;
    std::vector<RetrievalHit> hits;  // score desc, then doc id asc
    int indexed_docs{0};             // docs passing index + local-retrieval gates
    int skipped_unpermitted{0};      // docs skipped (index/local-retrieval/unknown)
    std::string provenance;
};

// One import/validation problem. `doc_id` names the record ("<index>" for
// index-level problems); `field` names the JSON-like field path.
struct RetrievalImportIssue {
    std::string doc_id;
    std::string field;
    std::string message;
};

struct RetrievalImportResult {
    RetrievalIndex index;
    std::vector<RetrievalImportIssue> issues;  // empty == clean import
    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
};

// Deterministic token-overlap retrieval. Indexing honours allow_index AND
// allow_local_retrieval (either denied, or an unknown source, skips the
// doc entirely); display honours allow_display (title blanked when denied);
// quoting honours allow_quote; training/redistribution are reported per
// hit but never gate retrieval. When the source requires review or
// attribution and the record lacks review_ref/citation, display and quote
// are forced to denied even if the flags permit them. Unknown sources are
// skipped entirely.
[[nodiscard]] RetrievalResult retrieve(const RetrievalIndex& index,
                                       std::string_view query);

// Per-source operation check: Permitted when the source exists and allows
// the operation, DeniedByPermission when it exists but forbids it,
// UnknownSource when no permission record exists. Never assumes.
[[nodiscard]] PermissionDecision check_operation(const RetrievalIndex& index,
                                                 std::string_view source,
                                                 LicensedOperation op) noexcept;

// Validates a licensed index: non-empty name/provenance, unique
// non-empty permission keys with non-empty terms_ref, licensed sources
// (requires_review/attribution) pinning source_version/license/provenance,
// unique non-empty doc ids, unknown sources, version mismatches, and
// missing review_ref/citation/provenance where required. Each problem
// yields exactly one issue; empty == valid.
[[nodiscard]] std::vector<RetrievalImportIssue> validate_licensed_index(
    const RetrievalIndex& index);

// Import entry point: builds an index from an approved-source registry and
// candidate records, preserving versioned provenance verbatim. All records
// are kept (even denied/unknown) so query-time enforcement stays testable;
// `issues` describes every validation problem. No I/O, no network.
[[nodiscard]] RetrievalImportResult import_licensed_records(
    std::vector<std::pair<std::string, SourcePermissions>> approved_sources,
    std::vector<EvidenceDoc> records, std::string name, std::string provenance);

// Licensed demo index (OSP-APP-03): synthetic ORD/Lowe/permitted-lit
// records with versioned provenance and review/attribution, plus deny
// cases (restricted indexing, local-retrieval denied, display denied,
// quote denied, training/redistribution denied) and unknown-source,
// missing-review, missing-attribution and version-mismatch records.
[[nodiscard]] RetrievalIndex make_licensed_demo_index();

// Attribution formatter: always includes citation (or an explicit missing
// marker), source, version, license, terms, review and provenance so
// attribution survives display/quote denials.
[[nodiscard]] std::string format_licensed_attribution(const RetrievalHit& hit);

// Demo provenance labels.
[[nodiscard]] std::string_view demo_retrieval_provenance() noexcept;
[[nodiscard]] std::string_view licensed_retrieval_provenance() noexcept;

}  // namespace osp
