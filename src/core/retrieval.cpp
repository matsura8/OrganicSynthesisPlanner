// Organic Synthesis Planner - local retrieval index implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/retrieval.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>

namespace osp {

namespace {

// Lowercase alphanumeric tokenisation (deterministic, locale-stable).
std::vector<std::string> tokenize(std::string_view text) {
    std::vector<std::string> out;
    std::string cur;
    for (unsigned char c : text) {
        if (std::isalnum(c)) {
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else if (!cur.empty()) {
            out.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

}  // namespace

const SourcePermissions* RetrievalIndex::permissions_for(
    std::string_view source) const {
    for (const auto& [k, v] : permissions)
        if (k == source) return &v;
    return nullptr;
}

RetrievalResult retrieve(const RetrievalIndex& index, std::string_view query) {
    RetrievalResult res;
    res.query = std::string(query);
    res.provenance = index.provenance;

    const std::vector<std::string> qtok = tokenize(query);
    std::set<std::string> qset(qtok.begin(), qtok.end());

    struct Scored {
        int score{0};
        std::string doc_id;
    };
    std::vector<Scored> scored;

    for (const auto& doc : index.docs) {
        const SourcePermissions* perm = index.permissions_for(doc.source);
        if (!perm || !perm->allow_index) {
            ++res.skipped_unpermitted;
            continue;  // unknown source or indexing forbidden: never a hit
        }
        ++res.indexed_docs;
        if (qset.empty()) continue;
        std::vector<std::string> dtok = tokenize(doc.title + " " + doc.text);
        std::set<std::string> dset(dtok.begin(), dtok.end());
        int score = 0;
        for (const auto& q : qset)
            if (dset.count(q)) ++score;
        if (score > 0) scored.push_back({score, doc.id});
    }

    std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.doc_id < b.doc_id;
    });

    for (const auto& s : scored) {
        const EvidenceDoc* doc = nullptr;
        for (const auto& d : index.docs)
            if (d.id == s.doc_id) { doc = &d; break; }
        if (!doc) continue;
        const SourcePermissions* perm = index.permissions_for(doc->source);
        RetrievalHit hit;
        hit.doc_id = doc->id;
        hit.source = doc->source;
        hit.citation = doc->citation;
        hit.score = s.score;
        hit.display = (perm && perm->allow_display) ? PermissionDecision::Permitted
                                                    : PermissionDecision::DeniedByPermission;
        hit.title = hit.display == PermissionDecision::Permitted ? doc->title
                                                                  : std::string();
        hit.quote_permission =
            (perm && perm->allow_quote) ? PermissionDecision::Permitted
                                        : PermissionDecision::DeniedByPermission;
        if (hit.quote_permission == PermissionDecision::Permitted) {
            // Deterministic excerpt: first sentence-ish up to 120 chars.
            const std::string& t = doc->text;
            std::size_t end = std::min(t.size(), static_cast<std::size_t>(120));
            for (std::size_t i = 0; i < end; ++i)
                if (t[i] == '.') { end = i + 1; break; }
            hit.quote = t.substr(0, end);
        }
        res.hits.push_back(std::move(hit));
    }
    return res;
}

std::string_view demo_retrieval_provenance() noexcept {
    return "demo-retrieval-v1: synthetic demo evidence records, "
           "permission metadata illustrative - not real literature";
}

}  // namespace osp
