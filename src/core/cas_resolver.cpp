// Organic Synthesis Planner - cache-first CAS resolver implementation.
// SPDX-License-Identifier: Apache-2.0
//
// Dependency-free, CPU-only, fully offline. See cas_resolver.hpp.
#include "core/osp/cas_resolver.hpp"

#include <algorithm>
#include <sstream>

namespace osp {
namespace {

std::optional<StereoStatus> stereo_from_token(std::string_view tok) {
    if (tok == "absent") return StereoStatus::Absent;
    if (tok == "specified") return StereoStatus::Specified;
    if (tok == "unspecified") return StereoStatus::Unspecified;
    if (tok == "unknown") return StereoStatus::Unknown;
    return std::nullopt;
}

// Converts one transport SourceHit (CAS in value) into a LookupRecord.
// Returns nullopt when the hit CAS is invalid (should not happen: the
// transport already validated checksums, but the resolver re-checks and
// drops rather than trusting).
std::optional<LookupRecord> hit_to_record(const SourceHit& h,
                                          std::string_view transport_prov) {
    const CasParseResult parsed = parse_cas_number(h.value);
    if (!parsed.ok()) return std::nullopt;
    LookupRecord rec;
    // Record id: transport source_ref leaf (already contains the CAS for
    // DSSTox/CC, e.g. "dsstox-transport#64-17-5").
    rec.record_id = h.source_ref;
    rec.cas = *parsed.number;
    rec.preferred_name = h.display_name;
    rec.smiles_hint = h.smiles_hint;
    rec.confidence = h.confidence;
    rec.source = h.source_kind;
    rec.source_ref = h.source_ref;
    rec.provenance = std::string(transport_prov) + " ref=" + h.source_ref;
    rec.mixture_known = h.mixture_known;
    rec.is_mixture = h.is_mixture;
    rec.fragment_count = h.fragment_count;
    rec.component_cas = h.component_cas;
    rec.salt_known = h.salt_known;
    rec.is_salt = h.is_salt;
    const std::optional<StereoStatus> st = stereo_from_token(h.stereo);
    rec.stereo = st ? *st : StereoStatus::Unknown;
    rec.substance_note = h.substance_note.empty() ? substance_summary(rec)
                                                  : h.substance_note;
    if (!validate_lookup_record(rec).empty()) return std::nullopt;
    return rec;
}

// Builds a LookupResult from converted transport hits, preserving the
// query parse state from `query`.
LookupResult result_from_transport_hits(
    std::string_view query, const std::vector<SourceHit>& hits,
    std::string_view transport_prov, LookupMatchKind cas_kind) {
    LookupResult res;
    res.query = std::string(query);
    const CasParseResult parsed = parse_cas_number(query);
    res.normalized_query = parsed.normalized;
    res.query_looked_cas = parsed.normalized.size() >= 3;
    res.query_was_cas = parsed.ok();
    res.cas_reject = res.query_looked_cas && !parsed.ok()
                         ? parsed.reason
                         : CasRejectReason::None;
    for (const auto& h : hits) {
        const std::optional<LookupRecord> rec =
            hit_to_record(h, transport_prov);
        if (!rec) continue;
        LookupMatchKind kind = LookupMatchKind::Synonym;
        if (res.query_was_cas) kind = cas_kind;  // ExactCas for CAS queries
        res.candidates.push_back(LookupHit{*rec, kind});
    }
    std::sort(res.candidates.begin(), res.candidates.end(),
              [](const LookupHit& a, const LookupHit& b) {
                  if (a.record.cas.digits() != b.record.cas.digits())
                      return a.record.cas.digits() < b.record.cas.digits();
                  return a.record.record_id < b.record.record_id;
              });
    res.ambiguous = res.candidates.size() > 1;
    return res;
}

std::string mixture_note_for(const LookupResult& res) {
    std::ostringstream os;
    bool any_mix = false, any_salt = false, any_unknown_stereo = false;
    for (const auto& hit : res.candidates) {
        if (hit.record.is_mixture) any_mix = true;
        if (hit.record.is_salt) any_salt = true;
        if (hit.record.stereo == StereoStatus::Unknown)
            any_unknown_stereo = true;
    }
    if (any_mix) os << "; mixture present (fragments kept, not flattened)";
    if (any_salt) os << "; salt present";
    if (any_unknown_stereo) os << "; unknown stereo present (kept explicit)";
    return os.str();
}

}  // namespace

CasResolver::CasResolver(LookupTable fixtures, CasCache cache,
                         CasResolverPolicy policy, HttpGet dsstox_http,
                         DsstoxTransportConfig dsstox_cfg, HttpGet cc_http,
                         CasCommonChemistryConfig cc_cfg)
    : fixtures_(std::move(fixtures)),
      cache_(std::move(cache)),
      policy_(policy),
      dsstox_http_(std::move(dsstox_http)),
      dsstox_cfg_(std::move(dsstox_cfg)),
      cc_http_(std::move(cc_http)),
      cc_cfg_(std::move(cc_cfg)) {}

CasResolution CasResolver::resolve(std::string_view query) const {
    CasResolution out;
    out.query = std::string(query);
    std::ostringstream prov;
    prov << cas_resolver_provenance() << " query='" << query << "'";

    const CasParseResult qparse = parse_cas_number(query);
    if (qparse.ok()) {
        prov << " (parsed as CAS " << qparse.number->dotted() << ")";
    } else if (!qparse.normalized.empty() &&
               qparse.normalized.size() >= 3) {
        prov << " (CAS-like '" << qparse.normalized << "' rejected: "
             << to_string(qparse.reason) << ")";
    } else {
        prov << " (name query)";
    }

    const bool want_cache = policy_.use_cache;
    const bool cache_first =
        want_cache && policy_.use_cache_first;
    const bool cache_after =
        want_cache && !policy_.use_cache_first;

    LookupResult cache_res;
    bool cache_tried = false;
    bool cache_hit = false;
    auto try_cache = [&]() {
        cache_tried = true;
        cache_res = cache_.lookup(query);
        cache_hit = !cache_res.candidates.empty();
        prov << "; cache: "
             << (cache_hit ? "hit (" +
                                 std::to_string(cache_res.candidates.size()) +
                                 ", ambiguous=" +
                                 std::string(cache_res.ambiguous ? "yes"
                                                                 : "no") +
                                 ")"
                           : "miss (0)");
    };

    LookupResult fixture_res;
    bool fixtures_tried = false;
    bool fixtures_hit = false;
    auto try_fixtures = [&]() {
        fixtures_tried = true;
        fixture_res = fixtures_.lookup(query);
        fixtures_hit = !fixture_res.candidates.empty();
        prov << "; fixtures: "
             << (fixtures_hit
                     ? "hit (" +
                           std::to_string(fixture_res.candidates.size()) +
                           ", ambiguous=" +
                           std::string(fixture_res.ambiguous ? "yes" : "no") +
                           ")"
                     : "miss (0)");
    };

    if (cache_first) try_cache();
    if (policy_.use_fixtures) {
        // Cache-first hit wins without consulting fixtures (source choice
        // stays visible in the provenance below).
        if (!(cache_first && cache_hit)) try_fixtures();
    } else {
        prov << "; fixtures: skipped (disabled)";
    }
    if (cache_after && !(fixtures_tried && fixtures_hit)) try_cache();
    if (want_cache && !cache_tried) {
        prov << "; cache: skipped (disabled by order)";
    } else if (!want_cache) {
        prov << "; cache: skipped (disabled)";
    }

    // Winner so far: cache or fixtures (first hit in order wins).
    bool have_winner = false;
    if (cache_tried && cache_hit &&
        (cache_first || !(fixtures_tried && fixtures_hit))) {
        out.merged = cache_res;
        out.chosen_source = LookupSource::LocalCache;
        out.from_cache = true;
        have_winner = true;
        if (cache_first && policy_.use_fixtures)
            prov << "; fixtures: not consulted (cache-first hit)";
    } else if (fixtures_tried && fixtures_hit) {
        out.merged = fixture_res;
        out.chosen_source = LookupSource::SyntheticFixture;
        out.from_cache = false;
        have_winner = true;
        if (cache_after) prov << "; cache: not consulted (fixtures hit)";
    }

    // Transports only run when nothing won so far (offline sources first).
    if (!have_winner && policy_.use_dsstox) {
        const SourceResult<LookupRecord> tr =
            dsstox_transport_lookup(query, dsstox_http_, dsstox_cfg_);
        out.transport_statuses.emplace_back(LookupSource::Dsstox, tr.status);
        prov << "; dsstox: " << to_string(tr.status) << " (" << tr.hits.size()
             << ")";
        if ((tr.status == SourceStatus::Found ||
             tr.status == SourceStatus::Ambiguous) &&
            !tr.hits.empty()) {
            out.merged = result_from_transport_hits(
                query, tr.hits, tr.provenance, LookupMatchKind::ExactCas);
            if (!out.merged.candidates.empty()) {
                out.chosen_source = LookupSource::Dsstox;
                out.from_cache = false;
                have_winner = true;
            } else {
                prov << " [transport hits dropped: invalid records]";
            }
        }
    } else if (!have_winner) {
        prov << "; dsstox: skipped (disabled)";
    }

    if (!have_winner && policy_.use_common_chemistry) {
        const SourceResult<LookupRecord> tr =
            cas_common_chemistry_lookup(query, cc_http_, cc_cfg_);
        out.transport_statuses.emplace_back(LookupSource::CasCommonChemistry,
                                            tr.status);
        prov << "; cas-cc: " << to_string(tr.status) << " (" << tr.hits.size()
             << ")";
        if ((tr.status == SourceStatus::Found ||
             tr.status == SourceStatus::Ambiguous) &&
            !tr.hits.empty()) {
            out.merged = result_from_transport_hits(
                query, tr.hits, tr.provenance, LookupMatchKind::ExactCas);
            if (!out.merged.candidates.empty()) {
                out.chosen_source = LookupSource::CasCommonChemistry;
                out.from_cache = false;
                have_winner = true;
            } else {
                prov << " [transport hits dropped: invalid records]";
            }
        }
    } else if (!have_winner) {
        prov << "; cas-cc: skipped ("
             << (policy_.use_common_chemistry ? "disabled" : "opt-in pending")
             << ")";
    }

    if (!have_winner) {
        // No source matched: keep an empty LookupResult with the query
        // parse state so callers see miss vs. invalid-CAS distinctly.
        const LookupTable empty;
        out.merged = empty.lookup(query);
        out.chosen_source = LookupSource::SyntheticFixture;
        out.from_cache = false;
        prov << "; chosen=none (miss everywhere)";
    } else {
        // Truncation (explicit, never silent).
        if (policy_.max_candidates > 0 &&
            out.merged.candidates.size() > policy_.max_candidates) {
            out.merged.candidates.resize(policy_.max_candidates);
            out.merged.ambiguous = out.merged.candidates.size() > 1;
            out.truncated = true;
            prov << "; truncated to " << policy_.max_candidates;
        }
        out.needs_selection = out.merged.ambiguous;
        prov << "; chosen=" << to_string(out.chosen_source)
             << " from_cache=" << (out.from_cache ? "yes" : "no")
             << " candidates=" << out.merged.candidates.size()
             << " ambiguous=" << (out.merged.ambiguous ? "yes" : "no")
             << " needs_selection=" << (out.needs_selection ? "yes" : "no");
        prov << mixture_note_for(out.merged);
    }

    prov << "; pubchem: n/a for CAS resolution (SMILES-only transport)";
    out.provenance = prov.str();
    return out;
}

std::optional<LookupRecord> CasResolver::select(
    const CasResolution& res, std::size_t index,
    std::string& provenance_out) const {
    if (index >= res.merged.candidates.size()) {
        std::ostringstream os;
        os << "select failed: index " << index << " out of range (0.."
           << (res.merged.candidates.empty()
                   ? 0
                   : res.merged.candidates.size() - 1)
           << ") for query '" << res.query << "'";
        provenance_out = os.str();
        return std::nullopt;
    }
    const LookupRecord& rec = res.merged.candidates[index].record;
    std::ostringstream os;
    os << "explicit selection #" << index << " of "
       << res.merged.candidates.size() << " for query '" << res.query
       << "' via " << to_string(res.chosen_source)
       << (res.from_cache ? " (cached)" : " (not cached)") << ": "
       << rec.preferred_name << " " << rec.cas.dotted() << " ["
       << substance_summary(rec) << "]; resolver: " << res.provenance;
    provenance_out = os.str();
    return rec;
}

std::optional<LookupRecord> CasResolver::try_single(
    const CasResolution& res, std::string& detail_out) const {
    if (res.merged.candidates.empty()) {
        detail_out = "no candidates for query '" + res.query +
                     "' (miss everywhere; see resolver provenance)";
        return std::nullopt;
    }
    if (res.merged.candidates.size() > 1) {
        detail_out = "ambiguous: " +
                     std::to_string(res.merged.candidates.size()) +
                     " candidates for query '" + res.query +
                     "' - select explicitly via select(index), the first one "
                     "is never assumed correct";
        return std::nullopt;
    }
    std::string prov;
    std::optional<LookupRecord> rec = select(res, 0, prov);
    detail_out = prov;
    return rec;
}

std::string_view cas_resolver_provenance() noexcept {
    return "cas-resolver-v1: cache-first, single-source winner, explicit "
           "selection for ambiguity (offline unless transports injected)";
}

}  // namespace osp
