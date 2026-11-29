// Organic Synthesis Planner - persistent offline CAS cache (OSP-APP-02).
// SPDX-License-Identifier: Apache-2.0
//
// Dependency-free, CPU-only, fully offline. The cache persists LookupRecords
// to a versioned TSV file so DSSTox / PubChem / fixture answers survive
// restarts without re-querying. No network, no credentials in the file.
//
// File format (UTF-8, LF, versioned):
//   # osp-cas-cache-v1\tprovenance=<escaped provenance>
//   # columns: record_id\tcas_dotted\tpreferred_name\tsynonyms\t...
//   <17 tab-separated escaped fields per record>
//
// Escaping: backslash escapes tab (\\t), newline (\\n), carriage return
// (\\r), semicolon (\\;) and backslash itself (\\\\). List fields
// (synonyms, component_cas) join escaped items with ';'. Bools are "1"/"0".
// Enums use the same tokens as to_string() (confidence, source, stereo).
// Blank lines and '#' comment lines are ignored; a missing version header
// yields an explicit issue but data lines are still attempted, while an
// unsupported version yields an empty cache with an issue.
//
// Cache files, credentials and generated artifacts stay outside Git (see
// .gitignore). The default path is "osp-cas-cache.tsv" in the working
// directory (run from build/ so it stays ignored) or $OSP_CAS_CACHE_PATH
// when set. Callers must never commit cache files or API keys.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/cas.hpp"

namespace osp {

// One problem found while loading or parsing a cache file. `line` is the
// 1-based text line (0 when the issue is not line-specific, e.g. I/O).
struct CasCacheIssue {
    std::string field;
    std::string message;
    std::size_t line{0};
};

// Aggregate counts over cached records.
struct CasCacheStats {
    std::size_t records{0};
    std::size_t mixtures{0};
    std::size_t salts{0};
    std::size_t unknown_stereo{0};
};

// Provenance label for the cache itself (not per-record data).
// Declared here (before CasCache) because the constructor default argument
// and the default member initializer below call it.
[[nodiscard]] std::string_view cas_cache_provenance() noexcept;

// Persistent offline cache: an ordered collection of source-labeled
// records with deterministic TSV persistence. Lookup semantics match
// LookupTable (exact-CAS, then synonym, then prefix; deterministic
// tie-breaks). All methods are offline and deterministic.
class CasCache {
public:
    CasCache() = default;
    explicit CasCache(std::vector<LookupRecord> records,
                      std::string provenance =
                          std::string(cas_cache_provenance()));

    [[nodiscard]] const std::vector<LookupRecord>& records() const noexcept {
        return records_;
    }
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }
    [[nodiscard]] const std::string& provenance() const noexcept {
        return provenance_;
    }
    [[nodiscard]] CasCacheStats stats() const;

    // Inserts or replaces by record_id. Records from other sources are
    // rewritten to LookupSource::LocalCache with a provenance chain
    // ("local-cache: cached from <orig source> (<orig ref>); <orig
    // provenance>") so cached/source choice stays visible. Records already
    // from LocalCache are stored as-is (replaced by record_id).
    void upsert(LookupRecord rec);

    // Offline lookup over cached records (same tier order as LookupTable).
    [[nodiscard]] LookupResult lookup(std::string_view query) const;
    [[nodiscard]] LookupResult lookup(const CasNumber& cas) const;

    // Deterministic TSV serialization (same bytes save_file writes).
    [[nodiscard]] std::string serialize() const;

    // Pure offline parse (no file I/O). `source_label` only names the
    // origin in issues. Corrupt lines are skipped with explicit issues;
    // valid lines are always kept.
    [[nodiscard]] static CasCache parse(std::string_view text,
                                       std::string_view source_label,
                                       std::vector<CasCacheIssue>& issues_out);

    // Thin file helpers (offline; no network). Load failures yield one
    // explicit issue and an empty cache. Save returns false with an error
    // string when the file cannot be opened or written; on success the
    // file holds serialize() bytes.
    [[nodiscard]] static CasCache load_file(
        const std::string& path, std::vector<CasCacheIssue>& issues_out);
    [[nodiscard]] bool save_file(const std::string& path,
                                std::string& error_out) const;

private:
    std::vector<LookupRecord> records_;
    std::string provenance_ = std::string(cas_cache_provenance());
};

// Default cache path: $OSP_CAS_CACHE_PATH when set and non-empty, else
// "osp-cas-cache.tsv" in the working directory. Callers run from build/
// (ignored) so the file stays outside Git.
[[nodiscard]] std::string cas_cache_default_path();

// Version header line for a cache file with the given provenance.
[[nodiscard]] std::string cas_cache_file_header(const std::string& provenance);

}  // namespace osp
