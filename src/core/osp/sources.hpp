// Organic Synthesis Planner - structure/cas data sources (OSP-APP-02).
// SPDX-License-Identifier: Apache-2.0
//
// Injectable hooks for pulling candidate records from external data sources
// (PubChem, EPA DSSTox, CAS Common Chemistry). The core NEVER performs
// network I/O itself: every source takes an injected HttpGet function, so
// the default offline build and the tests run with zero network access
// (all transport tests use canned doubles, never live requests).
//
// Two layers ship side by side:
//  * fixture-backed offline lookups (pubchem_smiles_lookup,
//    dsstox_cas_lookup): synthetic tables, kept for backward compatibility
//    and offline demos; they only need HttpGet to be non-null and ignore
//    payload content;
//  * optional transports (pubchem_transport_lookup,
//    dsstox_transport_lookup, cas_common_chemistry_lookup): URL builders +
//    minimal JSON parsers over HttpGet. Disabled/offline by default,
//    enabled explicitly with configs. CAS Common Chemistry additionally
//    requires API-terms acceptance + an API key and is never called
//    without explicit opt-in.
//
// Unknown stays unknown: a source that returns no record yields NotFound,
// never an empty guess; a payload that cannot be interpreted yields
// MalformedPayload, never a silent pick.
#pragma once

#include <cstddef>
#include <cstdint>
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
// Mixture/salt/stereo travel with every hit (unknown by default, never
// guessed) so multi-component records stay visible and are never flattened.
struct SourceHit {
    std::string display_name;
    std::string value;      // SMILES for structure hits, CAS dotted for CAS hits
    std::string source;     // e.g. "fixture:pubchem-offline-v1"
    std::string source_ref; // record locator inside that source

    // OSP-APP-02 substance details (defaults keep pre-existing fixture hits
    // compiling unchanged; transports populate them from the payload).
    bool mixture_known{true};
    bool is_mixture{false};
    std::size_t fragment_count{1};
    std::vector<std::string> component_cas;
    bool salt_known{true};
    bool is_salt{false};
    std::string stereo{"unknown"};  // absent|specified|unspecified|unknown
    std::string substance_note;     // e.g. "single-component", may be empty
    std::string smiles_hint;        // DSSTox/CC structure hint, may be empty
    MatchConfidence confidence{MatchConfidence::Unknown};
    LookupSource source_kind{LookupSource::SyntheticFixture};
};

template <typename T>
struct SourceResult {
    SourceStatus status{SourceStatus::Unreachable};
    std::string query;
    // Sorted, deduplicated; empty unless Found or Ambiguous (Ambiguous keeps
    // every equally-good hit so callers never silently take the first).
    std::vector<SourceHit> hits;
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

// ---------------------------------------------------------------------------
// Optional transports (OSP-APP-02, offline by default, doubles in tests)
// ---------------------------------------------------------------------------

// PubChem PUG transport config. PubChem is public (no API key), but the
// transport still stays optional: enabled=false yields Unreachable without
// calling HttpGet. The production HttpGet injects no credentials.
struct PubChemTransportConfig {
    std::string base_url = "https://pubchem.ncbi.nlm.nih.gov/rest/pug";
    bool enabled{true};
    std::string terms_ref = "terms:pubchem-terms-of-use";
};

// EPA DSSTox/CCTE transport config. The CCTE API requires an API key; the
// core never reads it from disk itself - the caller loads it from
// $OSP_DSSTOX_API_KEY (or a private file) into api_key and passes it here.
// Empty api_key with enabled=true yields Unreachable without calling
// HttpGet. The key never appears in URLs (the production HttpGet sends it
// as an Authorization header outside the core) and must never be committed.
struct DsstoxTransportConfig {
    std::string base_url = "https://api-ccte.epa.gov/chemical";
    std::string api_key;  // from env/file, never committed; empty == missing
    std::string api_key_env = "OSP_DSSTOX_API_KEY";
    bool enabled{true};
    std::string terms_ref = "terms:epa-ccte-api-terms";
};

// CAS Common Chemistry opt-in config. Default is fully disabled: enabled
// must be set true AND terms_accepted must be set true after reviewing the
// CAS Common Chemistry API terms AND api_key must be non-empty (loaded by
// the caller from $OSP_CAS_CC_API_KEY or a private file, never committed).
// Any missing piece yields Unreachable with an explicit opt-in note and
// HttpGet is never called. The key never appears in URLs.
struct CasCommonChemistryConfig {
    bool enabled{false};
    bool terms_accepted{false};
    std::string api_key;
    std::string api_key_env = "OSP_CAS_CC_API_KEY";
    std::string base_url = "https://commonchemistry.cas.org/api";
    std::string terms_ref = "terms:cas-common-chemistry-api-terms";
};

// Percent-encodes a query for a URL path/query component: ASCII alnum plus
// "-_.~" pass through, space becomes %20, everything else becomes %HH
// (uppercase hex). Deterministic and dependency-free.
[[nodiscard]] std::string url_encode(std::string_view raw);

// Deterministic request URLs (no network). Shapes:
//  * PubChem:  <base>/compound/name/<enc>/property/Title,IsomericSMILES/JSON
//  * DSSTox:   <base>/search/by-name/<enc> (key via header, never in URL)
//  * CAS CC:   <base>/search?q=<enc> (key via header, never in URL)
[[nodiscard]] std::string pubchem_request_url(
    std::string_view query, const PubChemTransportConfig& cfg);
[[nodiscard]] std::string dsstox_request_url(
    std::string_view query, const DsstoxTransportConfig& cfg);
[[nodiscard]] std::string cas_common_chemistry_request_url(
    std::string_view query, const CasCommonChemistryConfig& cfg);

// Canned payload shapes the transports parse (synthetic data in tests,
// shaped like the real APIs; live field mapping stays future work):
//  * PubChem: {"PropertyTable":{"Properties":[
//      {"CID":1,"Title":"<name>","IsomericSMILES":"<smiles>"}, ...]}}
//  * DSSTox:  {"results":[
//      {"casrn":"64-17-5","preferredName":"<name>","smiles":"<smiles>",
//       "mixture":false,"salt":false,"stereo":"absent",
//       "components":["64-17-5", ...]}, ...]}
//    Required: casrn (checksum-valid), preferredName. Optional: smiles,
//    mixture/salt (bool; missing == unknown), stereo
//    (absent|specified|unspecified|unknown; missing == unknown),
//    components (array of CAS strings; missing == unknown components).
//  * CAS CC:  {"results":[
//      {"rn":"64-17-5","name":"<name>","smiles":"<smiles>",
//       "mixture":false,"salt":false,"stereo":"absent"}, ...]}
//    Required: rn (checksum-valid), name. Optional fields as for DSSTox.
//
// Transport semantics (all three):
//  * disabled config (or, for CC, terms/key missing) ==> Unreachable with
//    an explicit provenance note, HttpGet never called;
//  * null HttpGet or nullopt payload ==> Unreachable (offline/transport
//    error), hits empty;
//  * empty/unparsable payload, missing result array, or a CAS field that
//    fails checksum validation ==> MalformedPayload, hits empty;
//  * result array present but empty ==> NotFound, hits empty;
//  * one hit ==> Found; several hits ==> Ambiguous (all kept, sorted by
//    source_ref, never silently picked).
//  * CAS queries (query parses as a CAS number): only hits with a matching
//    CAS are kept for DSSTox/CC; PubChem keeps SMILES hits as returned
//    (SMILES carries no CAS to match on).
[[nodiscard]] SourceResult<std::string> pubchem_transport_lookup(
    std::string_view query, const HttpGet& http,
    const PubChemTransportConfig& cfg = PubChemTransportConfig{});
[[nodiscard]] SourceResult<LookupRecord> dsstox_transport_lookup(
    std::string_view query, const HttpGet& http,
    const DsstoxTransportConfig& cfg = DsstoxTransportConfig{});
[[nodiscard]] SourceResult<LookupRecord> cas_common_chemistry_lookup(
    std::string_view query, const HttpGet& http,
    const CasCommonChemistryConfig& cfg);

// Deterministic test double (mirrors inference make_test_double): returns
// an HttpGet that records the requested URL into *last_url_out (when
// non-null), sets *called_out (when non-null) and returns `canned`
// verbatim. nullopt models an offline/failed fetch, "" models an empty
// payload. No clock, no RNG, no I/O.
[[nodiscard]] HttpGet make_canned_http_double(
    std::optional<std::string> canned, std::string* last_url_out = nullptr,
    bool* called_out = nullptr);

// Provenance labels for the transports.
[[nodiscard]] std::string_view pubchem_transport_provenance() noexcept;
[[nodiscard]] std::string_view dsstox_transport_provenance() noexcept;
[[nodiscard]] std::string_view cas_common_chemistry_provenance() noexcept;
[[nodiscard]] std::string_view cas_common_chemistry_optin_note() noexcept;

}  // namespace osp
