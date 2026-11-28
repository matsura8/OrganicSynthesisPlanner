// Organic Synthesis Planner - structure/cas data sources (OSP-BUILD-02).
// SPDX-License-Identifier: Apache-2.0
//
// Injectable hooks for pulling candidate records from external data sources
// (PubChem, EPA DSSTox, ...). The core NEVER performs network I/O itself:
// every source takes an injected HttpGet function, so the default offline
// build and the tests run with zero network access. A live adapter is a
// later milestone; until then the shipped sources are fixture-backed and
// every record carries an explicit source label. Unknown stays unknown:
// a source that returns no record yields NotFound, never an empty guess.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/cas.hpp"
#include "core/osp/molecule.hpp"

namespace osp {

// Minimal injectable HTTP GET hook: takes a URL, returns the response body,
// or nullopt when the fetch failed (offline, timeout, non-2xx). Implementing
// this with a real client is out of scope for this milestone; tests inject a
// canned-response lambda.
using HttpGet =
    std::function<std::optional<std::string>(std::string_view url)>;

// Outcome of a source lookup. Explicit failure states keep "no data"
// distinguishable from "bad data".
enum class SourceStatus : std::uint8_t {
    Found,
    NotFound,          // source reachable, no record for this query
    Unreachable,       // no HttpGet injected, or the fetch failed
    Ambiguous,         // several equally-good records; none picked silently
    MalformedPayload,  // payload arrived but could not be interpreted
};

[[nodiscard]] constexpr std::string_view to_string(SourceStatus s) noexcept {
    switch (s) {
        case SourceStatus::Found:           return "found";
        case SourceStatus::NotFound:        return "not-found";
        case SourceStatus::Unreachable:     return "unreachable";
        case SourceStatus::Ambiguous:       return "ambiguous";
        case SourceStatus::MalformedPayload: return "malformed-payload";
    }
    return "invalid";
}

// One candidate record returned by a source, with its provenance.
struct SourceHit {
    std::string display_name;
    std::string value;      // SMILES for structure hits, CAS dotted for CAS hits
    std::string source;     // e.g. "fixture:pubchem-offline-v1"
    std::string source_ref; // record locator inside that source
};

template <typename T>
struct SourceResult {
    SourceStatus status{SourceStatus::Unreachable};
    std::string query;
    std::vector<SourceHit> hits;  // sorted, deduplicated; empty unless Found
    std::string provenance;       // what the fixture/adapter actually is
};

// Fixture-backed PubChem SMILES lookup (offline). `http` is accepted for
// interface compatibility with a future live adapter; when it is null the
// result is Unreachable. The fixture table is synthetic and labelled.
[[nodiscard]] SourceResult<std::string> pubchem_smiles_lookup(
    std::string_view name, const HttpGet& http);

// Fixture-backed DSSTox CAS/name lookup (offline), same contract as above.
// Returns candidate CAS records (synthetic labels), never a silent pick.
[[nodiscard]] SourceResult<LookupRecord> dsstox_cas_lookup(
    std::string_view name, const HttpGet& http);

// Provenance labels for the offline fixture sources.
[[nodiscard]] std::string_view pubchem_offline_provenance() noexcept;
[[nodiscard]] std::string_view dsstox_offline_provenance() noexcept;

}  // namespace osp
