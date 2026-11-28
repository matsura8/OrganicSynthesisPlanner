// Organic Synthesis Planner - offline fixture data sources implementation.
// SPDX-License-Identifier: Apache-2.0
//
// The fixture tables below are SYNTHETIC educational records. They exist so
// the workbench can demonstrate a source-backed lookup flow (query ->
// labelled candidates -> explicit ambiguity) without any network access and
// without claiming real PubChem/DSSTox content. A live adapter will replace
// the canned payloads behind the same HttpGet interface in a later milestone.
#include "core/osp/sources.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace osp {
namespace {

constexpr const char* kPubChemProvenance =
    "pubchem-offline-v1: SYNTHETIC canned payload shaped like a PubChem name "
    "response; not real PubChem data, no network access";

constexpr const char* kDsstoxProvenance =
    "dsstox-offline-v1: SYNTHETIC canned payload shaped like an EPA DSSTox "
    "substance response; not real DSSTox data, no network access";

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(
                              static_cast<unsigned char>(c)));
    return s;
}

// One synthetic row of the offline PubChem-like name->SMILES table.
struct PcRow {
    const char* name;       // synthetic label
    const char* smiles;     // synthetic structure string
    const char* record_id;  // e.g. "syn-pc-001"
};

const std::vector<PcRow>& pc_table() {
    static const std::vector<PcRow> rows = {
        {"synthetic acid A", "CC(=O)O", "syn-pc-001"},
        {"synthetic amino acid B", "C[C@H](N)C(=O)O", "syn-pc-002"},
        {"synthetic ester C", "CC(=O)OC", "syn-pc-003"},
        {"synthetic ether D", "CC(C)OC", "syn-pc-004"},
        {"synthetic amine E", "CCNCC", "syn-pc-005"},
        {"synthetic amine F", "CCNCC", "syn-pc-006"},  // same SMILES, ambiguity
    };
    return rows;
}

// One synthetic row of the offline DSSTox-like name->CAS table.
struct DxRow {
    const char* name;       // synthetic label
    const char* cas;        // checksum-valid synthetic registry number
    const char* record_id;  // e.g. "syn-dx-001"
};

const std::vector<DxRow>& dx_table() {
    static const std::vector<DxRow> rows = {
        {"synthetic solvent G", "64-17-5", "syn-dx-001"},
        {"synthetic solvent H", "67-56-1", "syn-dx-002"},
        {"synthetic salt I", "7732-18-5", "syn-dx-003"},
        {"synthetic salt J", "7647-14-5", "syn-dx-004"},
        {"synthetic base K", "1310-73-2", "syn-dx-005"},
    };
    return rows;
}

}  // namespace

SourceResult<std::string> pubchem_smiles_lookup(std::string_view name,
                                                const HttpGet& http) {
    SourceResult<std::string> out;
    out.query = std::string(name);
    out.provenance = kPubChemProvenance;

    if (!http) {
        out.status = SourceStatus::Unreachable;
        return out;
    }
    // A live adapter would build a real URL here; the fixture source only
    // needs the hook to have been exercised, so the payload is canned.
    const std::optional<std::string> payload =
        http("fixture://pubchem-offline-v1/name/" + out.query);
    if (!payload) {
        out.status = SourceStatus::Unreachable;
        return out;
    }

    const std::string q = lower(out.query);
    for (const auto& r : pc_table()) {
        if (q == lower(r.name)) {
            out.hits.push_back({r.name, r.smiles,
                                "fixture:pubchem-offline-v1",
                                std::string("pubchem-offline-v1#") +
                                    r.record_id});
        }
    }
    std::sort(out.hits.begin(), out.hits.end(),
              [](const SourceHit& a, const SourceHit& b) {
                  return a.source_ref < b.source_ref;
              });
    out.hits.erase(std::unique(out.hits.begin(), out.hits.end(),
                               [](const SourceHit& a, const SourceHit& b) {
                                   return a.source_ref == b.source_ref;
                               }),
                   out.hits.end());

    if (out.hits.empty()) {
        out.status = SourceStatus::NotFound;
        return out;
    }
    // Several distinct records for one name: report ambiguity, never pick.
    out.status = out.hits.size() > 1 ? SourceStatus::Ambiguous
                                     : SourceStatus::Found;
    return out;
}

SourceResult<LookupRecord> dsstox_cas_lookup(std::string_view name,
                                             const HttpGet& http) {
    SourceResult<LookupRecord> out;
    out.query = std::string(name);
    out.provenance = kDsstoxProvenance;

    if (!http) {
        out.status = SourceStatus::Unreachable;
        return out;
    }
    const std::optional<std::string> payload =
        http("fixture://dsstox-offline-v1/name/" + out.query);
    if (!payload) {
        out.status = SourceStatus::Unreachable;
        return out;
    }

    const std::string q = lower(out.query);
    for (const auto& r : dx_table()) {
        if (q != lower(r.name)) continue;
        const std::optional<CasNumber> cas = parse_cas_number(r.cas).number;
        if (!cas) continue;  // fixture guard; table is checksum-valid
        LookupRecord rec;
        rec.record_id = r.record_id;
        rec.cas = *cas;
        rec.preferred_name = r.name;
        rec.confidence = MatchConfidence::NameMatch;  // synthetic fixture level
        rec.source = LookupSource::SyntheticFixture;
        rec.source_ref = std::string("dsstox-offline-v1#") + r.record_id;
        rec.provenance = kDsstoxProvenance;
        out.hits.push_back({rec.preferred_name, cas->dotted(),
                            "fixture:dsstox-offline-v1", rec.source_ref});
        // The typed record travels inside SourceHit.value only as text;
        // callers needing the full record use the lookup table path.
    }
    std::sort(out.hits.begin(), out.hits.end(),
              [](const SourceHit& a, const SourceHit& b) {
                  return a.source_ref < b.source_ref;
              });

    if (out.hits.empty()) {
        out.status = SourceStatus::NotFound;
        return out;
    }
    out.status = out.hits.size() > 1 ? SourceStatus::Ambiguous
                                     : SourceStatus::Found;
    return out;
}

std::string_view pubchem_offline_provenance() noexcept {
    return kPubChemProvenance;
}

std::string_view dsstox_offline_provenance() noexcept {
    return kDsstoxProvenance;
}

}  // namespace osp
