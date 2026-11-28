// Organic Synthesis Planner - synthetic CAS lookup fixtures implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/cas_fixtures.hpp"

#include <optional>
#include <string>
#include <utility>

namespace osp {
namespace {

const std::optional<CasNumber>& fixture_cas(std::string_view dotted) {
    // Every fixture CAS below is checksum-valid, so parsing must
    // succeed; if it does not, the fixture table is built empty and the
    // tests fail loudly rather than silently carrying an invalid number.
    static std::optional<CasNumber> cached;
    static std::string cached_key;
    if (cached_key != std::string(dotted)) {
        cached = parse_cas_number(dotted).number;
        cached_key = std::string(dotted);
    }
    return cached;
}

LookupRecord rec(std::string record_id, std::string_view dotted_cas,
                 std::string preferred, std::vector<std::string> synonyms,
                 std::string smiles, MatchConfidence confidence) {
    LookupRecord r;
    r.record_id = std::move(record_id);
    const std::optional<CasNumber>& cn = fixture_cas(dotted_cas);
    if (cn) r.cas = *cn;
    r.preferred_name = std::move(preferred);
    r.synonyms = std::move(synonyms);
    r.smiles_hint = std::move(smiles);
    r.confidence = confidence;
    r.source = LookupSource::SyntheticFixture;
    r.source_ref = "fixture:synthetic-cas-v1#" + r.record_id;
    r.provenance = synthetic_cas_provenance();
    return r;
}

}  // namespace

std::string synthetic_cas_provenance() {
    return "synthetic-cas-v1: substance labels, synonyms and SMILES hints "
           "are illustrative scaffolding data, not registry results or "
           "chemistry predictions (CAS numbers are checksum-valid keys, some "
           "well-known and some made up, used to exercise validation)";
}

LookupTable make_synthetic_cas_lookup_table() {
    std::vector<LookupRecord> records;

    // 5-digit total (64-17-5): real CAS, synthetic educational label.
    records.push_back(rec("syn-cas-001", "64-17-5",
                          "Synthetic Solvent Alpha",
                          {"SA-1", "solvent fixture one"},
                          "CO", MatchConfidence::Exact));

    // 5-digit total (50-00-0): exercises a check digit of 0.
    records.push_back(rec("syn-cas-002", "50-00-0",
                          "Synthetic Solvent Beta",
                          {"SB-1", "synthetic solvent isomer mix"},
                          "C=O", MatchConfidence::NameMatch));

    // 7-digit total (7732-18-5): the Wikipedia worked-example checksum.
    records.push_back(rec("syn-cas-003", "7732-18-5",
                          "Synthetic Carrier Gamma",
                          {"CG-1", "synthetic solvent isomer mix"},
                          "O", MatchConfidence::Unknown));

    // 5-digit total (67-56-1): another common real key.
    records.push_back(rec("syn-cas-004", "67-56-1",
                          "Synthetic Reagent Delta",
                          {"RD-1"},
                          "CO", MatchConfidence::Exact));

    // 9-digit total (123456-78-0): made-up, checksum-valid key.
    records.push_back(rec("syn-cas-005", "123456-78-0",
                          "Synthetic Polymer Epsilon",
                          {"PE-1"},
                          "CC", MatchConfidence::Unknown));

    // 8-digit total (12345-67-4): made-up, checksum-valid key for the
    // intermediate digit-length bucket.
    records.push_back(rec("syn-cas-006", "12345-67-4",
                          "Synthetic Additive Zeta",
                          {"AZ-1"},
                          "CN", MatchConfidence::NameMatch));

    // 6-digit total (123-45-5): made-up, checksum-valid key.
    records.push_back(rec("syn-cas-007", "123-45-5",
                          "Synthetic Marker Eta",
                          {"ME-1"},
                          "CCO", MatchConfidence::Unknown));

    // Ambiguous synonym pair: syn-cas-002 and syn-cas-003 share
    // "synthetic solvent isomer mix".
    // Prefix pair: "Synthetic Solvent Alpha" and "Synthetic Solvent Beta"
    // both start with "Synthetic Solvent " (a strict prefix query hits both
    // in the NamePrefix tier unless an exact name matches first).

    LookupTable table(std::move(records));
    return table;
}

}  // namespace osp
