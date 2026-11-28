// Organic Synthesis Planner - local retrieval index with source permission
// metadata (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
//
// A tiny deterministic local text index over curated evidence documents
// (the demo stand-in for the roadmap's ORD/Lowe/permitted-literature RAG).
// Every record carries source-level permission metadata: which operations
// (index / display / quote) are permitted for that source. The index
// enforces the permissions at query time: a source that forbids quoting
// never returns quote text, and a source that forbids indexing never even
// appears as a hit. No network, no embeddings - token overlap only, so
// results are deterministic and testable offline.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace osp {

// Permission flags for one evidence source. Operation-specific, per the
// roadmap: being allowed to index a corpus does not imply being allowed
// to quote it.
struct SourcePermissions {
    bool allow_index{false};    // may the text be tokenised and searched?
    bool allow_display{false};  // may metadata/title be shown in results?
    bool allow_quote{false};    // may a text excerpt be returned?
    std::string terms_ref;      // e.g. "terms:ord-cc-by-4.0" (synthetic demo)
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

// One evidence document in the local corpus.
struct EvidenceDoc {
    std::string id;          // e.g. "doc-ord-0"
    std::string source;      // e.g. "ord-snapshot-v1" (permission key)
    std::string title;
    std::string text;        // synthetic demo text
    std::string citation;    // synthetic citation label
};

struct RetrievalIndex {
    std::string name;        // e.g. "demo-retrieval-v1"
    std::string provenance;  // always states: synthetic demo records
    std::vector<EvidenceDoc> docs;
    // Permission table keyed by doc.source. A source with NO record is
    // treated as unknown and denied (never assumed permitted).
    std::vector<std::pair<std::string, SourcePermissions>> permissions;

    [[nodiscard]] const SourcePermissions* permissions_for(std::string_view source) const;
};

// One ranked hit. `quote` is empty unless quoting was permitted.
struct RetrievalHit {
    std::string doc_id;
    std::string title;
    std::string source;
    std::string citation;
    std::string quote;
    PermissionDecision display{PermissionDecision::UnknownSource};
    PermissionDecision quote_permission{PermissionDecision::UnknownSource};
    int score{0};  // deterministic token-overlap score
};

struct RetrievalResult {
    std::string query;
    std::vector<RetrievalHit> hits;  // score desc, then doc id asc
    int indexed_docs{0};
    int skipped_unpermitted{0};      // docs not indexed (permission or unknown)
    std::string provenance;
};

// Deterministic token-overlap retrieval. Indexing honours allow_index;
// display honours allow_display (title blanked when denied); quoting
// honours allow_quote. Unknown sources are skipped entirely.
[[nodiscard]] RetrievalResult retrieve(const RetrievalIndex& index,
                                       std::string_view query);

// Demo provenance label.
[[nodiscard]] std::string_view demo_retrieval_provenance() noexcept;

}  // namespace osp
