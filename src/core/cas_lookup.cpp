// Organic Synthesis Planner - offline CAS lookup table implementation.
// SPDX-License-Identifier: Apache-2.0
//
// Pure, deterministic, offline. No network, no live registry access.
#include "core/osp/cas.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <unordered_set>

namespace osp {
namespace {

// ASCII case-insensitive equality.
bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char x = static_cast<char>(
            std::tolower(static_cast<unsigned char>(a[i])));
        const char y = static_cast<char>(
            std::tolower(static_cast<unsigned char>(b[i])));
        if (x != y) return false;
    }
    return true;
}

// ASCII case-insensitive strict prefix match: `q` must be a proper prefix of
// `name` (q shorter than name, and name starts with q case-insensitively).
bool is_strict_prefix_ci(std::string_view q, std::string_view name) noexcept {
    if (q.empty() || q.size() >= name.size()) return false;
    for (std::size_t i = 0; i < q.size(); ++i) {
        const char x = static_cast<char>(
            std::tolower(static_cast<unsigned char>(q[i])));
        const char y = static_cast<char>(
            std::tolower(static_cast<unsigned char>(name[i])));
        if (x != y) return false;
    }
    return true;
}

// Best (smallest) match kind a record has against a text query.
LookupMatchKind best_text_match(const LookupRecord& rec,
                                std::string_view q) noexcept {
    if (iequals(rec.preferred_name, q)) return LookupMatchKind::Synonym;
    for (const auto& syn : rec.synonyms)
        if (iequals(syn, q)) return LookupMatchKind::Synonym;
    if (is_strict_prefix_ci(q, rec.preferred_name))
        return LookupMatchKind::NamePrefix;
    for (const auto& syn : rec.synonyms)
        if (is_strict_prefix_ci(q, syn)) return LookupMatchKind::NamePrefix;
    return LookupMatchKind::None;
}

// Deterministic ordering within a tier: CAS digits, then record id.
bool hit_less(const LookupHit& a, const LookupHit& b) noexcept {
    if (a.record.cas.digits() != b.record.cas.digits())
        return a.record.cas.digits() < b.record.cas.digits();
    return a.record.record_id < b.record.record_id;
}

}  // namespace

LookupResult LookupTable::lookup(const CasNumber& cas) const {
    LookupResult res;
    res.query = cas.dotted();
    res.normalized_query = cas.digits();
    res.query_was_cas = true;
    res.query_looked_cas = true;
    res.cas_reject = CasRejectReason::None;

    for (const auto& rec : records_) {
        if (rec.cas == cas)
            res.candidates.push_back(LookupHit{rec, LookupMatchKind::ExactCas});
    }
    std::sort(res.candidates.begin(), res.candidates.end(), hit_less);
    res.ambiguous = res.candidates.size() > 1;
    return res;
}

LookupResult LookupTable::lookup(std::string_view query) const {
    LookupResult res;
    res.query = std::string(query);

    // First: does the query parse as a CAS number?
    const CasParseResult parsed = parse_cas_number(query);
    res.normalized_query = parsed.normalized;
    res.query_looked_cas = parsed.normalized.size() >= 3;
    if (parsed.ok()) {
        res.query_was_cas = true;
        res.cas_reject = CasRejectReason::None;
        for (const auto& rec : records_) {
            if (rec.cas == *parsed.number)
                res.candidates.push_back(
                    LookupHit{rec, LookupMatchKind::ExactCas});
        }
        std::sort(res.candidates.begin(), res.candidates.end(), hit_less);
        res.ambiguous = res.candidates.size() > 1;
        return res;
    }
    if (res.query_looked_cas) res.cas_reject = parsed.reason;

    // Text lookup: trim surrounding ASCII whitespace from the query.
    std::string_view q = query;
    while (!q.empty() && std::isspace(static_cast<unsigned char>(q.front())))
        q.remove_prefix(1);
    while (!q.empty() && std::isspace(static_cast<unsigned char>(q.back())))
        q.remove_suffix(1);

    if (q.empty()) return res;  // no candidates, not ambiguous

    std::vector<LookupHit> synonyms, prefixes;
    for (const auto& rec : records_) {
        const LookupMatchKind kind = best_text_match(rec, q);
        if (kind == LookupMatchKind::Synonym)
            synonyms.push_back(LookupHit{rec, kind});
        else if (kind == LookupMatchKind::NamePrefix)
            prefixes.push_back(LookupHit{rec, kind});
    }
    std::sort(synonyms.begin(), synonyms.end(), hit_less);
    std::sort(prefixes.begin(), prefixes.end(), hit_less);

    // Top tier wins: exact-name/synonym matches beat prefix matches.
    // Ambiguity is judged only within the top tier.
    if (!synonyms.empty()) {
        res.candidates = std::move(synonyms);
        res.ambiguous = res.candidates.size() > 1;
    } else if (!prefixes.empty()) {
        res.candidates = std::move(prefixes);
        res.ambiguous = res.candidates.size() > 1;
    }
    return res;
}

std::string substance_summary(const LookupRecord& rec) {
    std::ostringstream os;
    if (!rec.mixture_known) {
        os << "mixture unknown (fragment count not determined)";
    } else if (rec.is_mixture) {
        os << "mixture with " << rec.fragment_count << " fragments";
        if (!rec.component_cas.empty()) {
            os << " (components ";
            for (std::size_t i = 0; i < rec.component_cas.size(); ++i) {
                if (i > 0) os << ", ";
                os << rec.component_cas[i];
            }
            os << "; not flattened)";
        } else {
            os << " (components unknown; not flattened)";
        }
    } else {
        os << "single-component";
    }
    if (!rec.salt_known) {
        os << ", salt unknown";
    } else {
        os << ", salt " << (rec.is_salt ? "yes" : "no");
    }
    os << ", stereo " << to_string(rec.stereo);
    return os.str();
}

bool lookup_record_mixture_contract_ok(const LookupRecord& rec) noexcept {
    if (!rec.mixture_known) {
        if (rec.is_mixture) return false;
        if (rec.fragment_count != 0) return false;
    } else {
        if (rec.fragment_count < 1) return false;
        if (rec.is_mixture != (rec.fragment_count > 1)) return false;
    }
    if (!rec.is_mixture && !rec.component_cas.empty()) return false;
    if (!rec.salt_known && rec.is_salt) return false;
    return true;
}

std::vector<std::string> validate_lookup_record(const LookupRecord& rec) {
    std::vector<std::string> issues;
    if (rec.record_id.empty())
        issues.push_back("record_id is empty (must name the record)");
    if (rec.source_ref.empty())
        issues.push_back("source_ref is empty (provenance is never implied)");
    if (rec.provenance.empty())
        issues.push_back("provenance is empty (must name the source + data status)");
    if (!is_valid_cas_number(rec.cas.dotted()))
        issues.push_back("cas '" + rec.cas.dotted() +
                         "' fails checksum validation");
    if (!lookup_record_mixture_contract_ok(rec))
        issues.push_back(
            "mixture/salt contract violated: mixture_known=" +
            std::string(rec.mixture_known ? "yes" : "no") + " is_mixture=" +
            std::string(rec.is_mixture ? "yes" : "no") + " fragments=" +
            std::to_string(rec.fragment_count) + " components=" +
            std::to_string(rec.component_cas.size()) + " salt_known=" +
            std::string(rec.salt_known ? "yes" : "no") + " is_salt=" +
            std::string(rec.is_salt ? "yes" : "no"));
    for (const auto& comp : rec.component_cas) {
        if (!is_valid_cas_number(comp))
            issues.push_back("component_cas '" + comp +
                             "' fails checksum validation");
    }
    return issues;
}

std::vector<LookupTableIssue> validate_lookup_table(const LookupTable& table) {
    std::vector<LookupTableIssue> issues;
    std::unordered_set<std::string> seen;
    for (const auto& rec : table.records()) {
        if (rec.record_id.empty()) {
            issues.push_back({"", "record_id",
                              "record id is empty (must be non-empty)"});
        } else if (!seen.insert(rec.record_id).second) {
            issues.push_back({rec.record_id, "record_id",
                              "duplicate record id in lookup table"});
        }
        for (const auto& msg : validate_lookup_record(rec)) {
            std::string field = "record";
            if (msg.rfind("record_id", 0) == 0)
                field = "record_id";
            else if (msg.rfind("source_ref", 0) == 0)
                field = "source_ref";
            else if (msg.rfind("provenance", 0) == 0)
                field = "provenance";
            else if (msg.rfind("cas ", 0) == 0 || msg.rfind("cas '", 0) == 0)
                field = "cas";
            else if (msg.rfind("mixture", 0) == 0)
                field = "mixture";
            else if (msg.rfind("component_cas", 0) == 0)
                field = "component_cas";
            issues.push_back({rec.record_id, field, msg});
        }
    }
    return issues;
}

}  // namespace osp
