// Organic Synthesis Planner - cache-first CAS resolver (OSP-APP-02).
// SPDX-License-Identifier: Apache-2.0
//
// Dependency-free, CPU-only, fully offline. The resolver tries sources in a
// fixed, documented order and reports exactly which source won, whether the
// answer came from the persistent cache, and the full decision trace. It
// never merges candidates across sources silently (source choice stays
// visible) and never auto-picks an ambiguous candidate (callers select
// explicitly via select()).
//
// Source order (all offline unless a transport HttpGet is injected):
//   1. persistent local cache (when use_cache; first when use_cache_first,
//      otherwise after fixtures);
//   2. synthetic fixtures (when use_fixtures);
//   3. DSSTox transport (when use_dsstox; requires HttpGet + API key);
//   4. CAS Common Chemistry (when use_common_chemistry; requires opt-in
//      terms + key, otherwise Unreachable without calling HttpGet).
// PubChem is SMILES-only and intentionally not part of CAS resolution (see
// sources.hpp); it is tested and documented separately.
//
// Provenance always states: the query, whether it parsed as CAS, cache
// hit/miss, every source tried with its SourceStatus, the chosen source,
// from_cache, ambiguity, truncation, and mixture/salt notes (mixtures are
// never flattened).
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/osp/cas.hpp"
#include "core/osp/cas_cache.hpp"
#include "core/osp/sources.hpp"

namespace osp {

// Which sources the resolver may consult. All transports default off, so a
// default-constructed resolver is fixtures + cache only (fully offline).
struct CasResolverPolicy {
    bool use_cache{true};
    bool use_cache_first{true};  // cache before fixtures when true
    bool use_fixtures{true};
    bool use_dsstox{false};
    bool use_common_chemistry{false};  // opt-in, terms + key required
    std::size_t max_candidates{10};    // 0 == no truncation limit
};

// Outcome of one resolution. `merged` holds candidates from the single
// chosen source only (best-first); empty when nothing matched anywhere.
struct CasResolution {
    std::string query;
    LookupResult merged;
    LookupSource chosen_source{LookupSource::SyntheticFixture};
    bool from_cache{false};
    std::string provenance;
    std::vector<std::pair<LookupSource, SourceStatus>> transport_statuses;
    bool needs_selection{false};  // true when ambiguous (>1 candidate)
    bool truncated{false};
};

class CasResolver {
public:
    CasResolver(LookupTable fixtures, CasCache cache,
                CasResolverPolicy policy = CasResolverPolicy{},
                HttpGet dsstox_http = HttpGet{},
                DsstoxTransportConfig dsstox_cfg = DsstoxTransportConfig{},
                HttpGet cc_http = HttpGet{},
                CasCommonChemistryConfig cc_cfg = CasCommonChemistryConfig{});

    [[nodiscard]] CasResolution resolve(std::string_view query) const;

    // Explicit selection of candidate #index. Succeeds only when index is
    // in range; provenance_out narrates the user choice (query, chosen
    // source, index/total, ambiguity, substance summary). Never auto-picks:
    // callers pass an explicit index even for single-candidate resolutions.
    [[nodiscard]] std::optional<LookupRecord> select(
        const CasResolution& res, std::size_t index,
        std::string& provenance_out) const;

    // Returns the single candidate only when exactly one exists; otherwise
    // nullopt with an explicit reason in detail_out (empty vs. ambiguous).
    [[nodiscard]] std::optional<LookupRecord> try_single(
        const CasResolution& res, std::string& detail_out) const;

    [[nodiscard]] const LookupTable& fixtures() const noexcept {
        return fixtures_;
    }
    [[nodiscard]] const CasCache& cache() const noexcept { return cache_; }
    [[nodiscard]] const CasResolverPolicy& policy() const noexcept {
        return policy_;
    }

private:
    LookupTable fixtures_;
    CasCache cache_;
    CasResolverPolicy policy_;
    HttpGet dsstox_http_;
    DsstoxTransportConfig dsstox_cfg_;
    HttpGet cc_http_;
    CasCommonChemistryConfig cc_cfg_;
};

[[nodiscard]] std::string_view cas_resolver_provenance() noexcept;

}  // namespace osp
