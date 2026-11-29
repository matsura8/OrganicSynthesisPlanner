// Organic Synthesis Planner - CAS Registry Number validation and source-aware
// lookup contract (OSP-APP-02).
// SPDX-License-Identifier: Apache-2.0
//
// Pure C++20, dependency-free and offline. This file provides:
//   * CAS Registry Number format parsing and checksum validation;
//   * tested normalisation of user input (whitespace, hyphens/dashes,
//     optional leading 'CAS'/'CASRN'/'CAS No.' labels);
//   * source-aware lookup data types: every record carries an explicit
//     source label, source reference and provenance string, and match
//     confidence is a first-class value - never silently defaulted;
//   * explicit substance details: mixture / salt / stereo state travels
//     with every record, mixtures are never flattened, unknown stays
//     unknown (see validate_lookup_record).
//
// Fixture data in this milestone comes from explicitly labeled SYNTHETIC
// records (see cas_fixtures.cpp). DSSTox / PubChem / CAS Common Chemistry
// transports live in sources.hpp behind injected HttpGet doubles and stay
// offline by default; the persistent offline cache lives in cas_cache.hpp
// and the cache-first resolver in cas_resolver.hpp. The CAS *numbers* used
// in the fixtures are real, well-known registry numbers (plus a few
// checksum-valid synthetic keys) so the checksum code is exercised against
// genuine check digits; the substance labels attached to them are synthetic
// educational examples.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/molecule.hpp"

namespace osp {

// ---------------------------------------------------------------------------
// CAS Registry Number format + checksum
// ---------------------------------------------------------------------------

// A syntactically valid CAS Registry Number, e.g. "64-17-5".
// Constructed only through parse_cas_number() / make_cas_number(), which
// enforce the digit-count limits and the modulo-10 check digit.
class CasNumber {
public:
    // Canonical dotted form, e.g. "50-00-0". Always valid.
    [[nodiscard]] const std::string& dotted() const noexcept { return dotted_; }
    // Hyphen-free digits including the check digit, e.g. "50000".
    [[nodiscard]] const std::string& digits() const noexcept { return digits_; }

    // Final check digit (0..9).
    [[nodiscard]] int check_digit() const noexcept { return check_; }

    friend bool operator==(const CasNumber& a, const CasNumber& b) noexcept {
        return a.digits_ == b.digits_;
    }
    friend bool operator<(const CasNumber& a, const CasNumber& b) noexcept {
        return a.digits_ < b.digits_;
    }

public:
    // Default constructs to the valid number 00-00-0 (checksum 0), so
    // records can be built incrementally; real values arrive via the
    // parsing factories below, which enforce the checksum.
    CasNumber() : dotted_("00-00-0"), digits_("00000"), check_(0) {}

    CasNumber(std::string dotted, std::string digits, int check)
        : dotted_(std::move(dotted)), digits_(std::move(digits)), check_(check) {}

    std::string dotted_;
    std::string digits_;
    int check_{0};

    friend std::optional<CasNumber> make_cas_number(std::string_view digits_all);
};

// Why a candidate string was rejected. Each reason is distinct so callers can
// keep the failure visible instead of collapsing everything to "invalid".
enum class CasRejectReason : std::uint8_t {
    None,              // no rejection (input parsed successfully)
    Empty,             // nothing (or only separators/labels) supplied
    NonDigit,          // a character that is not a digit or accepted separator
    TooFewDigits,      // fewer than 3 digits (cannot form XX-X? structure)
    TooManyDigits,     // more than 10 digits total (7-digit key + 2 + check)
    BadSegmentLengths, // digits plausible but search-key segment exceeds 7
    BadCheckDigit,     // format OK, checksum mismatch
};

[[nodiscard]] constexpr std::string_view to_string(CasRejectReason r) noexcept {
    switch (r) {
        case CasRejectReason::None:             return "ok";
        case CasRejectReason::Empty:            return "empty";
        case CasRejectReason::NonDigit:         return "non-digit character";
        case CasRejectReason::TooFewDigits:     return "too few digits";
        case CasRejectReason::TooManyDigits:    return "too many digits";
        case CasRejectReason::BadSegmentLengths:return "bad segment lengths";
        case CasRejectReason::BadCheckDigit:    return "check digit mismatch";
    }
    return "invalid";
}

struct CasParseResult {
    std::optional<CasNumber> number;   // engaged only when the input is valid
    CasRejectReason reason{CasRejectReason::Empty};
    std::string normalized;            // digit-only candidate attempted, e.g. "64175"

    [[nodiscard]] bool ok() const noexcept { return number.has_value(); }
};

// Normalises free-form user input toward CAS digits: trims surrounding
// whitespace, drops an optional leading label ("CAS", "CASRN", "CAS No.",
// "CAS #", "CAS:", "RN:") and removes spaces, tabs, hyphens, common Unicode
// dashes and underscores. Returns the digit-only candidate (possibly empty).
// Any other character is dropped from the normalized candidate;
// parse_cas_number() reports such input as NonDigit separately. Does NOT
// validate the checksum.
[[nodiscard]] std::string normalize_cas_input(std::string_view raw);

// Recomputes the CAS check digit from the registry digits WITHOUT the final
// check digit. Canonical rule (CAS/ACS, mirrored by Wikipedia's worked
// example for water 7732-18-5): weight the rightmost body digit by 1, the
// next by 2, and so on leftwards; the check digit is sum % 10. Input must be
// non-empty ASCII digits; empty input or non-digits return -1.
//
// Worked examples (authoritative; the tests pin these against real
// canonical registry numbers):
//   "6417"   -> 5   (7*1 + 1*2 + 4*3 + 6*4 = 45,  45 % 10 = 5)   64-17-5
//   "773218" -> 5   (8*1 + 1*2 + 2*3 + 3*4 + 7*5 + 7*6 = 105,
//                    105 % 10 = 5)                               7732-18-5
//   "5000"   -> 0   (0*1 + 0*2 + 0*3 + 5*4 = 20,  20 % 10 = 0)   50-00-0
[[nodiscard]] int cas_check_digit(std::string_view digits_without_check);

// Full parse + validation. Accepts dotted ("64-17-5"), plain ("64175"),
// spaced, dash-separated and label-prefixed input. Rejects with a specific
// reason.
[[nodiscard]] CasParseResult parse_cas_number(std::string_view raw);

// Builds a CasNumber directly from the full digit string including the check
// digit (e.g. "64175"). Total length 3..10 digits (search key up to 7,
// then the 2-digit segment, then the check digit). Returns nullopt when the
// length, segment layout or checksum is wrong.
[[nodiscard]] std::optional<CasNumber> make_cas_number(std::string_view digits_all);

// Fast path: true only when `raw` parses to a valid CAS number.
[[nodiscard]] bool is_valid_cas_number(std::string_view raw);

// ---------------------------------------------------------------------------
// Source-aware lookup data types
// ---------------------------------------------------------------------------

// Where a lookup record came from. Fixtures and the persistent local cache
// are populated offline; DSSTox / PubChem transports are optional behind
// injected HttpGet doubles (see sources.hpp) and CAS Common Chemistry stays
// opt-in pending API terms + credentials, never called without explicit
// opt-in.
enum class LookupSource : std::uint8_t {
    SyntheticFixture,     // explicitly labeled fixture data (offline)
    CasCommonChemistry,   // opt-in adapter (terms + API key required)
    PubChem,              // optional transport (offline by default)
    Dsstox,               // optional transport (offline by default)
    LocalCache,           // persistent offline cache (see cas_cache.hpp)
    UserEntered,          // curated by the user in this session
};

[[nodiscard]] constexpr std::string_view to_string(LookupSource s) noexcept {
    switch (s) {
        case LookupSource::SyntheticFixture:    return "synthetic-fixture";
        case LookupSource::CasCommonChemistry:  return "cas-common-chemistry";
        case LookupSource::PubChem:             return "pubchem";
        case LookupSource::Dsstox:              return "dsstox";
        case LookupSource::LocalCache:          return "local-cache";
        case LookupSource::UserEntered:         return "user-entered";
    }
    return "invalid";
}

// Match confidence is a first-class value: a record with no recorded
// confidence is Unknown, never assumed exact.
enum class MatchConfidence : std::uint8_t {
    Exact,        // registry key verified
    NameMatch,    // matched via a name/synonym, structure not re-verified
    Ambiguous,    // several plausible records
    Unknown,      // no confidence record available
};

[[nodiscard]] constexpr std::string_view to_string(MatchConfidence c) noexcept {
    switch (c) {
        case MatchConfidence::Exact:     return "exact";
        case MatchConfidence::NameMatch: return "name-match";
        case MatchConfidence::Ambiguous:return "ambiguous";
        case MatchConfidence::Unknown:   return "confidence-unknown";
    }
    return "invalid";
}

// How well a query relates to one candidate record.
enum class LookupMatchKind : std::uint8_t {
    ExactCas,          // query CAS equals candidate CAS
    Synonym,           // query name equals a recorded name/synonym (case-insensitive)
    NamePrefix,        // query is a strict prefix of a recorded name/synonym
    None,              // no match
};

[[nodiscard]] constexpr std::string_view to_string(LookupMatchKind k) noexcept {
    switch (k) {
        case LookupMatchKind::ExactCas:   return "exact-cas";
        case LookupMatchKind::Synonym:    return "synonym";
        case LookupMatchKind::NamePrefix: return "name-prefix";
        case LookupMatchKind::None:       return "none";
    }
    return "invalid";
}

// One substance record in the offline lookup table. Every field is either
// populated from an explicitly labeled source or left unknown. Mixtures and
// salts are never flattened: a mixture keeps its fragment count and (when
// known) component CAS list, a salt keeps its salt flag, and unknown stereo
// stays Unknown (see validate_lookup_record).
struct LookupRecord {
    std::string record_id;              // local id, e.g. "syn-cas-001"
    CasNumber cas;                      // validated registry number
    std::string preferred_name;         // synthetic educational label
    std::vector<std::string> synonyms;  // synthetic labels
    std::string smiles_hint;            // human label only; core never parses

    MatchConfidence confidence{MatchConfidence::Unknown};
    LookupSource source{LookupSource::SyntheticFixture};
    std::string source_ref;             // e.g. "fixture:synthetic-cas-v1#syn-cas-001"
    std::string provenance;             // always names the source + data status

    // Mixture / multi-component state. Mirrors the molecule contract:
    // mixture_known == false means the fragment count could not be
    // determined (fragment_count is 0 and is_mixture is false in that
    // case). Otherwise fragment_count >= 1 and
    // is_mixture == (fragment_count > 1). component_cas holds dotted CAS
    // numbers of known components (empty when not a mixture, or when the
    // components are unknown, e.g. salt ions without separate CAS).
    bool mixture_known{true};
    bool is_mixture{false};
    std::size_t fragment_count{1};
    std::vector<std::string> component_cas;

    // Salt state. salt_known == false means the record cannot say whether
    // the substance is a salt (is_salt is false in that case).
    bool salt_known{true};
    bool is_salt{false};

    // Stereo summary for the substance as recorded by the source. Unknown
    // is a first-class value: it is never coerced to Absent.
    StereoStatus stereo{StereoStatus::Unknown};

    // Human-readable substance-kind note, e.g. "single-component",
    // "salt: cation/anion fragments, no separate CAS",
    // "mixture: 2 components (not flattened)" or "substance kind unknown".
    // May be empty on records built before OSP-APP-02; new records should
    // always set it via substance_summary().
    std::string substance_note;
};

// Short human-readable substance summary, e.g.
// "single-component, salt no, stereo absent" or
// "mixture with 2 fragments (components 64-17-5, 67-56-1; not flattened), salt no, stereo unknown".
[[nodiscard]] std::string substance_summary(const LookupRecord& rec);

// Mixture/salt contract check (no string allocation):
//  * mixture_known == false  ==>  !is_mixture && fragment_count == 0;
//  * mixture_known == true   ==>  fragment_count >= 1 and
//    is_mixture == (fragment_count > 1);
//  * component_cas must be empty unless is_mixture (mixtures may still
//    have an empty list when components are unknown);
//  * salt_known == false  ==>  !is_salt.
[[nodiscard]] bool lookup_record_mixture_contract_ok(const LookupRecord& rec) noexcept;

// Full structural validation for one record. Returns one message per
// problem (empty == valid). Rules:
//  * record_id, source_ref and provenance must be non-empty;
//  * cas.dotted() must itself parse (CasNumber is always valid by
//    construction, but cache/transport records are re-checked);
//  * mixture/salt contract must hold (see above);
//  * every component_cas entry must be a valid CAS number;
//  * stereo is always allowed (Unknown is valid, never an error).
[[nodiscard]] std::vector<std::string> validate_lookup_record(const LookupRecord& rec);

// Forward declaration: the full table is defined below.
class LookupTable;

// One structural problem in a lookup table.
struct LookupTableIssue {
    std::string record_id;
    std::string field;
    std::string message;
};

// Validates every record plus table-level rules (record ids non-empty and
// unique). Ambiguity (shared synonyms, prefix overlaps) is expected lookup
// behaviour, never a validation issue. Empty result == valid.
[[nodiscard]] std::vector<LookupTableIssue> validate_lookup_table(const LookupTable& table);

// One result row: the record plus how it matched the query.
struct LookupHit {
    LookupRecord record;
    LookupMatchKind kind{LookupMatchKind::None};
};

// Outcome of an offline lookup. `candidates` is empty when nothing matched;
// `ambiguous` is set when several equally-good candidates exist, so callers
// must not silently take the first one.
struct LookupResult {
    std::string query;             // as supplied
    std::string normalized_query;  // digit-only form if the query looked CAS-like
    std::vector<LookupHit> candidates;  // best matches first
    bool ambiguous{false};         // >1 top-tier candidate for a name query
    bool query_was_cas{false};     // query parsed as a valid CAS number
    bool query_looked_cas{false};  // query normalized to >=3 digits
    CasRejectReason cas_reject{CasRejectReason::None}; // reason when looked_cas but invalid
};

// The offline lookup table: an ordered collection of source-labeled records.
// Lookup is pure and deterministic (fixed tier order, fixed tie-breaks).
// Mixture/salt/stereo details travel with each candidate and are never
// flattened: callers display substance_summary() alongside the CAS number.
class LookupTable {
public:
    LookupTable() = default;
    explicit LookupTable(std::vector<LookupRecord> records)
        : records_(std::move(records)) {}

    [[nodiscard]] const std::vector<LookupRecord>& records() const noexcept {
        return records_;
    }
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }

    // Offline lookup by CAS number or free-text name/synonym/prefix.
    // Deterministic order: exact-CAS hits first, then synonyms, then name
    // prefixes; within a tier, by CAS digits then record id.
    [[nodiscard]] LookupResult lookup(std::string_view query) const;

    // Direct CAS-number lookup (no text matching).
    [[nodiscard]] LookupResult lookup(const CasNumber& cas) const;

private:
    std::vector<LookupRecord> records_;
};

}  // namespace osp
