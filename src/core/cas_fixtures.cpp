// Organic Synthesis Planner - synthetic CAS lookup fixtures implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/cas_fixtures.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace osp {
namespace {

// Parses one fixture CAS key. Every fixture CAS below is checksum-valid,
// so parsing must succeed; when it does not, the record keeps the default
// CasNumber and validate_lookup_table() fails loudly in tests rather than
// silently carrying an invalid number. Stateless and deterministic: no
// shared mutable cache, so repeated calls and concurrent test binaries
// always see the same result.
std::optional<CasNumber> fixture_cas(std::string_view dotted) {
    return parse_cas_number(dotted).number;
}

LookupRecord rec(std::string record_id, std::string_view dotted_cas,
                 std::string preferred, std::vector<std::string> synonyms,
                 std::string smiles, MatchConfidence confidence,
                 StereoStatus stereo = StereoStatus::Absent,
                 bool is_mixture = false, std::size_t fragments = 1,
                 std::vector<std::string> components = {},
                 bool is_salt = false) {
    LookupRecord r;
    r.record_id = std::move(record_id);
    const std::optional<CasNumber> cn = fixture_cas(dotted_cas);
    if (cn) r.cas = *cn;
    r.preferred_name = std::move(preferred);
    r.synonyms = std::move(synonyms);
    r.smiles_hint = std::move(smiles);
    r.confidence = confidence;
    r.source = LookupSource::SyntheticFixture;
    r.source_ref = "fixture:synthetic-cas-v1#" + r.record_id;
    r.provenance = synthetic_cas_provenance();
    r.mixture_known = true;
    r.is_mixture = is_mixture;
    r.fragment_count = fragments;
    r.component_cas = std::move(components);
    r.salt_known = true;
    r.is_salt = is_salt;
    r.stereo = stereo;
    r.substance_note = substance_summary(r);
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
                          "CO", MatchConfidence::Exact, StereoStatus::Absent));

    // 5-digit total (50-00-0): exercises a check digit of 0.
    records.push_back(rec("syn-cas-002", "50-00-0",
                          "Synthetic Solvent Beta",
                          {"SB-1", "synthetic solvent isomer mix"},
                          "C=O", MatchConfidence::NameMatch,
                          StereoStatus::Absent));

    // 7-digit total (7732-18-5): the Wikipedia worked-example checksum.
    // Stereo Unknown keeps the unknown-stereo path visible.
    records.push_back(rec("syn-cas-003", "7732-18-5",
                          "Synthetic Carrier Gamma",
                          {"CG-1", "synthetic solvent isomer mix"},
                          "O", MatchConfidence::Unknown,
                          StereoStatus::Unknown));

    // 5-digit total (67-56-1): another common real key.
    records.push_back(rec("syn-cas-004", "67-56-1",
                          "Synthetic Reagent Delta",
                          {"RD-1"},
                          "CO", MatchConfidence::Exact, StereoStatus::Absent));

    // 9-digit total (123456-78-0): made-up, checksum-valid key.
    records.push_back(rec("syn-cas-005", "123456-78-0",
                          "Synthetic Polymer Epsilon",
                          {"PE-1"},
                          "CC", MatchConfidence::Unknown,
                          StereoStatus::Unspecified));

    // 8-digit total (12345-67-4): made-up, checksum-valid key for the
    // intermediate digit-length bucket.
    records.push_back(rec("syn-cas-006", "12345-67-4",
                          "Synthetic Additive Zeta",
                          {"AZ-1"},
                          "CN", MatchConfidence::NameMatch,
                          StereoStatus::Specified));

    // 6-digit total (123-45-5): made-up, checksum-valid key.
    records.push_back(rec("syn-cas-007", "123-45-5",
                          "Synthetic Marker Eta",
                          {"ME-1"},
                          "CCO", MatchConfidence::Unknown,
                          StereoStatus::Unknown));

    // 7-digit total (7647-14-5): real NaCl-like key, synthetic salt label.
    // Salt with 2 fragments (cation/anion), no separate component CAS.
    records.push_back(rec("syn-cas-008", "7647-14-5",
                          "Synthetic Salt Theta",
                          {"ST-1", "synthetic salt theta"},
                          "[Na+].[Cl-]", MatchConfidence::Exact,
                          StereoStatus::Absent, true, 2,
                          std::vector<std::string>{}, true));

    // 6-digit total (800-70-4): made-up, checksum-valid key for a mixture.
    // Two known components (not flattened), stereo Unknown.
    records.push_back(rec("syn-cas-009", "800-70-4",
                          "Synthetic Mixture Kappa",
                          {"MK-1", "synthetic mixture kappa"},
                          "CCO.CC", MatchConfidence::Unknown,
                          StereoStatus::Unknown, true, 2,
                          std::vector<std::string>{"64-17-5", "67-56-1"},
                          false));

    // Ambiguous synonym pair: syn-cas-002 and syn-cas-003 share
    // "synthetic solvent isomer mix".
    // Prefix pair: "Synthetic Solvent Alpha" and "Synthetic Solvent Beta"
    // both start with "Synthetic Solvent " (a strict prefix query hits both
    // in the NamePrefix tier unless an exact name matches first).
    // Salt/mixture pair: syn-cas-008 (salt, ions) and syn-cas-009 (mixture
    // with known components) keep multi-component handling visible.

    LookupTable table(std::move(records));
    return table;
}

}  // namespace osp
