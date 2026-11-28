// Organic Synthesis Planner - offline CAS lookup table implementation.
// SPDX-License-Identifier: Apache-2.0
//
// Pure, deterministic, offline. No network, no live registry access.
#include "core/osp/cas.hpp"

#include <algorithm>
#include <cctype>
#include <string>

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

}  // namespace osp
