// Organic Synthesis Planner - CAS validation + offline lookup checks.
// SPDX-License-Identifier: Apache-2.0
//
// The CAS numbers used here are well-known registry keys (plus a few
// made-up, checksum-valid keys for the longer digit lengths), so the assertions
// below pin the implementation against genuine check digits. The canonical
// rule (CAS/ACS, mirrored by Wikipedia's worked example for water
// 7732-18-5): weight the rightmost body digit by 1, the next by 2, and so
// on leftwards; the check digit is sum % 10.
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/cas.hpp"
#include "core/osp/cas_fixtures.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {
// UTF-8 bytes for U+2013 EN DASH, spelled in ASCII so this file stays
// encoding-independent on MSVC (/utf-8 or not).
std::string en_dash() {
    return std::string(1, static_cast<char>(0xE2)) +
           std::string(1, static_cast<char>(0x80)) +
           std::string(1, static_cast<char>(0x93));
}
}  // namespace

// ---------------------------------------------------------------------------
// Checksum + format
// ---------------------------------------------------------------------------

TEST_CASE(cas_check_digit_matches_real_registry_numbers) {
    CHECK_EQ(cas_check_digit("6417"), 5);      // 64-17-5
    CHECK_EQ(cas_check_digit("773218"), 5);    // 7732-18-5 (Wikipedia example)
    CHECK_EQ(cas_check_digit("5000"), 0);      // 50-00-0
    CHECK_EQ(cas_check_digit("6756"), 1);      // 67-56-1
    CHECK_EQ(cas_check_digit("12345678"), 0);  // 123456-78-0 (8-digit body)
    CHECK_EQ(cas_check_digit("1234567"), 4);   // 12345-67-4 (7-digit body)
    CHECK_EQ(cas_check_digit(""), -1);         // empty input
    CHECK_EQ(cas_check_digit("64x7"), -1);     // non-digit
}

TEST_CASE(cas_parse_accepts_dotted_plain_spaced_and_prefixed_forms) {
    const std::string forms[] = {
        "64-17-5", "64175", " 64-17-5 ", "64 17 5", "CAS 64-17-5",
        "CASRN 64-17-5", "CAS No. 64-17-5", "cas:64175", "RN: 64-17-5",
        "64" + en_dash() + "17-5"
    };
    for (const std::string& f : forms) {
        const CasParseResult r = parse_cas_number(f);
        if (!r.ok())
            throw ::testfw::Failure("form rejected: " + f +
                                    " reason=" + std::string(to_string(r.reason)));
        CHECK_EQ(r.number->dotted(), "64-17-5");
        CHECK_EQ(r.number->digits(), "64175");
        CHECK_EQ(r.number->check_digit(), 5);
        CHECK_EQ(static_cast<int>(r.reason),
                 static_cast<int>(CasRejectReason::None));
    }
    CHECK(is_valid_cas_number("7732-18-5"));  // sanity
    CHECK(is_valid_cas_number("50-00-0"));
    CHECK(is_valid_cas_number("123456-78-0"));  // 9-digit total, check 0
}

TEST_CASE(cas_parse_rejects_with_specific_reasons) {
    struct Row { const char* input; CasRejectReason reason; };
    const Row rows[] = {
        {"", CasRejectReason::Empty},
        {"   ", CasRejectReason::Empty},
        {"64-17-4", CasRejectReason::BadCheckDigit},   // wrong check digit
        {"64-17-x", CasRejectReason::NonDigit},
        {"methanol", CasRejectReason::NonDigit},
        {"12", CasRejectReason::TooFewDigits},
        {"12345678901", CasRejectReason::TooManyDigits},
    };
    for (const auto& c : rows) {
        const CasParseResult r = parse_cas_number(c.input);
        CHECK(!r.ok());
        if (static_cast<int>(r.reason) != static_cast<int>(c.reason))
            throw ::testfw::Failure(std::string("wrong reject reason for '") +
                                    c.input + "': got " +
                                    std::string(to_string(r.reason)) + ", want " +
                                    std::string(to_string(c.reason)));
    }
}

TEST_CASE(cas_normalize_strips_labels_separators_and_keeps_digits) {
    CHECK_EQ(normalize_cas_input("64-17-5"), "64175");
    CHECK_EQ(normalize_cas_input("CAS 64-17-5"), "64175");
    CHECK_EQ(normalize_cas_input("cas no. 7732-18-5"), "7732185");
    CHECK_EQ(normalize_cas_input("  50_00_0  "), "50000");
    CHECK_EQ(normalize_cas_input("methanol"), "");
    CHECK_EQ(normalize_cas_input(""), "");
}

TEST_CASE(cas_make_number_enforces_length_and_checksum) {
    CHECK(make_cas_number("64175").has_value());
    CHECK(!make_cas_number("64174").has_value());      // bad check digit
    CHECK(!make_cas_number("42").has_value());         // too short
    CHECK(!make_cas_number("12345678901").has_value()); // too long
    CHECK(!make_cas_number("1234567890").has_value());  // 10 digits: over the 9-digit cap
    CHECK(!make_cas_number("6417a").has_value());
    // Canonical dotted form for a 9-digit total (8-digit search key):
    const auto cn = make_cas_number("123456780");
    CHECK(cn.has_value());
    if (cn) CHECK_EQ(cn->dotted(), "123456-78-0");
}

// ---------------------------------------------------------------------------
// Offline lookup over explicitly labeled synthetic fixtures
// ---------------------------------------------------------------------------

TEST_CASE(cas_fixture_table_declares_synthetic_provenance) {
    const LookupTable table = make_synthetic_cas_lookup_table();
    CHECK(table.size() >= 5u);
    for (const auto& rec : table.records()) {
        CHECK(rec.source == LookupSource::SyntheticFixture);
        CHECK(rec.source_ref.find("synthetic") != std::string::npos);
        CHECK(rec.provenance.find("synthetic") != std::string::npos);
        CHECK(rec.provenance.find("not registry results") != std::string::npos);
        // Every fixture CAS must itself pass the checksum validation.
        CHECK(is_valid_cas_number(rec.cas.dotted()));
    }
}

TEST_CASE(cas_fixture_table_covers_confidence_states_and_digit_lengths) {
    const LookupTable table = make_synthetic_cas_lookup_table();
    bool exact = false, name_match = false, unknown = false;
    bool len5 = false, len6 = false, len7 = false, len8 = false,
         len9 = false;
    for (const auto& rec : table.records()) {
        if (rec.confidence == MatchConfidence::Exact) exact = true;
        if (rec.confidence == MatchConfidence::NameMatch) name_match = true;
        if (rec.confidence == MatchConfidence::Unknown) unknown = true;
        switch (rec.cas.digits().size()) {
            case 5: len5 = true; break;
            case 6: len6 = true; break;
            case 7: len7 = true; break;
            case 8: len8 = true; break;
            case 9: len9 = true; break;
            default: break;
        }
    }
    CHECK(exact && name_match && unknown);
    CHECK(len5 && len6 && len7 && len8 && len9);
}

TEST_CASE(cas_lookup_by_exact_cas_returns_source_labeled_record) {
    const LookupTable table = make_synthetic_cas_lookup_table();
    const LookupResult res = table.lookup("64-17-5");
    CHECK(res.query_was_cas);
    CHECK(!res.ambiguous);
    CHECK_EQ(res.candidates.size(), 1u);
    if (!res.candidates.empty()) {
        CHECK(res.candidates.front().kind == LookupMatchKind::ExactCas);
        CHECK_EQ(res.candidates.front().record.record_id, "syn-cas-001");
        CHECK_EQ(res.candidates.front().record.source_ref,
                 "fixture:synthetic-cas-v1#syn-cas-001");
    }
}

TEST_CASE(cas_lookup_reports_ambiguity_never_silently_takes_first) {
    const LookupTable table = make_synthetic_cas_lookup_table();
    // Shared synonym -> ambiguous name lookup, both candidates returned.
    const LookupResult res = table.lookup("synthetic solvent isomer mix");
    CHECK(!res.query_was_cas);
    CHECK(res.ambiguous);
    CHECK_EQ(res.candidates.size(), 2u);
    // Deterministic order within the tier: CAS digits ascending.
    if (res.candidates.size() == 2)
        CHECK(res.candidates[0].record.cas.digits() <
              res.candidates[1].record.cas.digits());
    for (const auto& hit : res.candidates)
        CHECK(hit.kind == LookupMatchKind::Synonym);
}

TEST_CASE(cas_lookup_prefers_exact_name_over_prefix_and_flags_prefix_ambiguity) {
    const LookupTable table = make_synthetic_cas_lookup_table();
    // "Synthetic Solvent Alpha" is an exact name; "Synthetic Solvent" is a
    // strict prefix of two records.
    const LookupResult exact = table.lookup("Synthetic Solvent Alpha");
    CHECK_EQ(exact.candidates.size(), 1u);
    CHECK(!exact.ambiguous);

    const LookupResult prefix = table.lookup("Synthetic Solvent");
    CHECK(prefix.candidates.size() >= 2u);
    CHECK(prefix.ambiguous);
    for (const auto& hit : prefix.candidates)
        CHECK(hit.kind == LookupMatchKind::NamePrefix);

    // Case-insensitive synonym hit still beats prefix hits.
    const LookupResult ci = table.lookup("SYNTHETIC SOLVENT ALPHA");
    CHECK_EQ(ci.candidates.size(), 1u);
    CHECK(ci.candidates.front().kind == LookupMatchKind::Synonym);
}

TEST_CASE(cas_lookup_miss_and_invalid_cas_like_query_are_explicit) {
    const LookupTable table = make_synthetic_cas_lookup_table();

    const LookupResult miss = table.lookup("definitely-not-a-molecule");
    CHECK(miss.candidates.empty());
    CHECK(!miss.ambiguous);
    CHECK(!miss.query_was_cas);

    // Looks like digits (>=3) but fails the checksum: reason must be kept.
    const LookupResult bad = table.lookup("64-17-4");
    CHECK(bad.candidates.empty());
    CHECK(bad.query_looked_cas);
    CHECK(!bad.query_was_cas);
    CHECK_EQ(static_cast<int>(bad.cas_reject),
             static_cast<int>(CasRejectReason::BadCheckDigit));

    // Direct CasNumber overload works too.
    const auto cn = make_cas_number("7732185");
    CHECK(cn.has_value());
    if (cn) {
        const LookupResult res = table.lookup(*cn);
        CHECK_EQ(res.candidates.size(), 1u);
        if (!res.candidates.empty())
            CHECK_EQ(res.candidates.front().record.record_id, "syn-cas-003");
    }
}
