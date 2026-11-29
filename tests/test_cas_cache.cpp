// Organic Synthesis Planner - CAS cache + resolver + workbench checks.
// SPDX-License-Identifier: Apache-2.0
//
// Offline only: no network, no live registry, synthetic fixtures only.
// Cache files stay in the working directory (build/tests, ignored) and are
// removed after each file test.
#include <cstdio>
#include <fstream>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/osp/cas.hpp"
#include "core/osp/cas_cache.hpp"
#include "core/osp/cas_fixtures.hpp"
#include "core/osp/cas_resolver.hpp"
#include "core/osp/workbench.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

void remove_file(const std::string& path) { std::remove(path.c_str()); }

bool contains(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

}  // namespace

TEST_CASE(cas_fixtures_validate_and_cover_mixture_salt_stereo) {
    const LookupTable table = make_synthetic_cas_lookup_table();
    CHECK(table.size() >= 9u);
    const auto issues = validate_lookup_table(table);
    CHECK(issues.empty());
    bool mixture = false, salt = false;
    bool absent = false, specified = false, unspecified = false,
         unknown = false;
    bool mixture_components = false;
    for (const auto& rec : table.records()) {
        if (rec.is_mixture) mixture = true;
        if (rec.is_salt) salt = true;
        if (rec.stereo == StereoStatus::Absent) absent = true;
        if (rec.stereo == StereoStatus::Specified) specified = true;
        if (rec.stereo == StereoStatus::Unspecified) unspecified = true;
        if (rec.stereo == StereoStatus::Unknown) unknown = true;
        if (rec.record_id == "syn-cas-009") {
            CHECK_EQ(rec.fragment_count, 2u);
            CHECK_EQ(rec.component_cas.size(), 2u);
            mixture_components = true;
            for (const auto& c : rec.component_cas) CHECK(is_valid_cas_number(c));
        }
        if (rec.record_id == "syn-cas-008") {
            CHECK(rec.is_salt);
            CHECK(rec.is_mixture);
            CHECK_EQ(rec.fragment_count, 2u);
            CHECK(rec.component_cas.empty());  // ions: no separate CAS
        }
        CHECK(contains(substance_summary(rec), "stereo"));
        CHECK(!rec.substance_note.empty());
    }
    CHECK(mixture && salt);
    CHECK(absent && specified && unspecified && unknown);
    CHECK(mixture_components);
}

TEST_CASE(cas_record_mixture_contract_and_validation) {
    LookupRecord ok;
    ok.record_id = "t-1";
    ok.cas = *make_cas_number("64175");
    ok.preferred_name = "Test";
    ok.source_ref = "test#t-1";
    ok.provenance = "test provenance";
    CHECK(lookup_record_mixture_contract_ok(ok));
    CHECK(validate_lookup_record(ok).empty());

    LookupRecord bad = ok;
    bad.fragment_count = 0;  // known mixture needs >=1
    CHECK(!lookup_record_mixture_contract_ok(bad));
    CHECK(!validate_lookup_record(bad).empty());

    LookupRecord bad2 = ok;
    bad2.is_mixture = true;
    bad2.fragment_count = 1;  // mixture needs >1
    CHECK(!validate_lookup_record(bad2).empty());

    LookupRecord bad3 = ok;
    bad3.component_cas = {"not-a-cas"};
    CHECK(!validate_lookup_record(bad3).empty());

    LookupRecord unk = ok;
    unk.mixture_known = false;
    unk.is_mixture = false;
    unk.fragment_count = 0;
    CHECK(lookup_record_mixture_contract_ok(unk));
    CHECK(validate_lookup_record(unk).empty());
    CHECK(contains(substance_summary(unk), "mixture unknown"));
}

TEST_CASE(cas_cache_upsert_rewrites_to_local_cache_with_chain) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasCache cache;
    cache.upsert(fixtures.records().front());
    CHECK_EQ(cache.size(), 1u);
    const LookupRecord& r = cache.records().front();
    CHECK(r.source == LookupSource::LocalCache);
    CHECK(contains(r.source_ref, "local-cache"));
    CHECK(contains(r.provenance, "cached from"));
    CHECK(contains(r.provenance, "synthetic-fixture"));
    // Re-upsert replaces by record_id, never duplicates.
    cache.upsert(fixtures.records().front());
    CHECK_EQ(cache.size(), 1u);
}

TEST_CASE(cas_cache_serialize_parse_round_trip) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasCache cache;
    for (const auto& rec : fixtures.records()) cache.upsert(rec);
    const std::string text = cache.serialize();
    CHECK(contains(text, "# osp-cas-cache-v1"));
    std::vector<CasCacheIssue> issues;
    const CasCache back = CasCache::parse(text, "round-trip", issues);
    CHECK(issues.empty());
    CHECK_EQ(back.size(), cache.size());
    const auto stats = back.stats();
    CHECK(stats.mixtures >= 2u);
    CHECK(stats.salts >= 1u);
    CHECK(stats.unknown_stereo >= 1u);
    // Mixture components survive the round trip (not flattened).
    bool found_mix = false;
    for (const auto& rec : back.records()) {
        if (rec.record_id == "syn-cas-009") {
            found_mix = true;
            CHECK(rec.is_mixture);
            CHECK_EQ(rec.component_cas.size(), 2u);
        }
    }
    CHECK(found_mix);
    // Deterministic bytes: re-serializing yields identical text.
    CHECK_EQ(back.serialize(), text);
}

TEST_CASE(cas_cache_parse_skips_corrupt_lines_with_issues) {
    std::string text = cas_cache_file_header("test-cache");
    text += "good-1\t64-17-5\tGood\tSA-1\tCO\texact\tlocal-cache\tref#good-1\tprov\t1\t0\t1\t\t1\t0\tabsent\tnote\n";
    text += "bad-cas\t64-17-4\tBad\t\t\tconfidence-unknown\tlocal-cache\tref#bad\tprov\t1\t0\t1\t\t1\t0\tabsent\tnote\n";
    text += "bad-bool\t50-00-0\tBad\t\t\tconfidence-unknown\tlocal-cache\tref#bad2\tprov\tmaybe\t0\t1\t\t1\t0\tabsent\tnote\n";
    text += "too-few\t50-00-0\tBad\n";
    std::vector<CasCacheIssue> issues;
    const CasCache cache = CasCache::parse(text, "corrupt-test", issues);
    CHECK_EQ(cache.size(), 1u);
    CHECK(cache.records().front().record_id == "good-1");
    CHECK(issues.size() >= 3u);
}

TEST_CASE(cas_cache_missing_and_unsupported_version) {
    {
        std::vector<CasCacheIssue> issues;
        const CasCache c = CasCache::parse(
            "x-1\t64-17-5\tX\t\t\tconfidence-unknown\tlocal-cache\tr\tp\t1\t0\t1\t\t1\t0\tabsent\tn\n",
            "no-version", issues);
        CHECK_EQ(c.size(), 1u);  // data still attempted
        bool saw_version = false;
        for (const auto& i : issues)
            if (i.field == "version") saw_version = true;
        CHECK(saw_version);
    }
    {
        std::vector<CasCacheIssue> issues;
        const CasCache c = CasCache::parse(
            "# osp-cas-cache-v9 provenance=x\n"
            "x-1\t64-17-5\tX\t\t\tconfidence-unknown\tlocal-cache\tr\tp\t1\t0\t1\t\t1\t0\tabsent\tn\n",
            "bad-version", issues);
        CHECK_EQ(c.size(), 0u);  // unsupported: nothing loaded
        CHECK(!issues.empty());
    }
}

TEST_CASE(cas_cache_lookup_matches_table_semantics) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasCache cache;
    for (const auto& rec : fixtures.records()) cache.upsert(rec);
    const LookupResult exact = cache.lookup("64-17-5");
    CHECK_EQ(exact.candidates.size(), 1u);
    CHECK(exact.candidates.front().record.source == LookupSource::LocalCache);
    const LookupResult amb = cache.lookup("synthetic solvent isomer mix");
    CHECK(amb.ambiguous);
    CHECK_EQ(amb.candidates.size(), 2u);
    const LookupResult miss = cache.lookup("definitely-not-a-molecule");
    CHECK(miss.candidates.empty());
    const LookupResult bad = cache.lookup("64-17-4");
    CHECK(bad.query_looked_cas);
    CHECK(!bad.query_was_cas);
}

TEST_CASE(cas_cache_save_load_file_round_trip) {
    const std::string path = "osp-cas-cache-test-roundtrip.tsv";
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasCache cache;
    for (const auto& rec : fixtures.records()) cache.upsert(rec);
    std::string err;
    CHECK(cache.save_file(path, err));
    // Saved atomically: no temp file is left next to the cache.
    CHECK(!std::ifstream(path + ".tmp").good());
    CHECK(cache.save_file(path, err));  // overwriting an existing cache works
    std::vector<CasCacheIssue> issues;
    const CasCache back = CasCache::load_file(path, issues);
    CHECK(issues.empty());
    CHECK_EQ(back.size(), cache.size());
    remove_file(path);
    // Missing file yields one explicit issue, never a crash.
    std::vector<CasCacheIssue> miss_issues;
    const CasCache miss =
        CasCache::load_file("osp-cas-cache-test-missing-xyz.tsv", miss_issues);
    CHECK_EQ(miss.size(), 0u);
    CHECK(!miss_issues.empty());
}

TEST_CASE(cas_cache_default_path_respects_env) {
    // Default when unset: relative TSV in the working directory.
#ifdef _WIN32
    _putenv_s("OSP_CAS_CACHE_PATH", "");
    const std::string def = cas_cache_default_path();
    CHECK_EQ(def, "osp-cas-cache.tsv");
    _putenv_s("OSP_CAS_CACHE_PATH", "C:/tmp/custom-cas.tsv");
    CHECK_EQ(cas_cache_default_path(), "C:/tmp/custom-cas.tsv");
    _putenv_s("OSP_CAS_CACHE_PATH", "");
#else
    unsetenv("OSP_CAS_CACHE_PATH");
    CHECK_EQ(cas_cache_default_path(), "osp-cas-cache.tsv");
    setenv("OSP_CAS_CACHE_PATH", "/tmp/custom-cas.tsv", 1);
    CHECK_EQ(cas_cache_default_path(), "/tmp/custom-cas.tsv");
    unsetenv("OSP_CAS_CACHE_PATH");
#endif
}

TEST_CASE(cas_resolver_cache_first_hit_wins) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasCache cache;
    LookupRecord cached;
    cached.record_id = "cache-only-1";
    cached.cas = *make_cas_number("64175");
    cached.preferred_name = "Cached Solvent";
    cached.confidence = MatchConfidence::Exact;
    cached.source = LookupSource::Dsstox;
    cached.source_ref = "dsstox#x";
    cached.provenance = "test dsstox record";
    cached.substance_note = substance_summary(cached);
    cache.upsert(cached);
    const CasResolver resolver(fixtures, cache);
    const CasResolution res = resolver.resolve("64-17-5");
    CHECK_EQ(res.merged.candidates.size(), 1u);
    CHECK(res.chosen_source == LookupSource::LocalCache);
    CHECK(res.from_cache);
    CHECK(contains(res.provenance, "cache"));
    CHECK(contains(res.provenance, "chosen=local-cache"));
    CHECK_EQ(res.merged.candidates.front().record.record_id, "cache-only-1");
}

TEST_CASE(cas_resolver_cache_miss_falls_back_to_fixtures) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    const CasCache empty;
    const CasResolver resolver(fixtures, empty);
    const CasResolution res = resolver.resolve("64-17-5");
    CHECK_EQ(res.merged.candidates.size(), 1u);
    CHECK(res.chosen_source == LookupSource::SyntheticFixture);
    CHECK(!res.from_cache);
    CHECK(contains(res.provenance, "cache: miss"));
    CHECK(contains(res.provenance, "fixtures: hit"));
}

TEST_CASE(cas_resolver_ambiguous_needs_explicit_selection) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    const CasResolver resolver(fixtures, CasCache{});
    const CasResolution res =
        resolver.resolve("synthetic solvent isomer mix");
    CHECK(res.merged.ambiguous);
    CHECK(res.needs_selection);
    CHECK_EQ(res.merged.candidates.size(), 2u);
    std::string detail;
    CHECK(!resolver.try_single(res, detail).has_value());
    CHECK(contains(detail, "ambiguous"));
    std::string prov;
    const auto sel = resolver.select(res, 1, prov);
    CHECK(sel.has_value());
    CHECK(contains(prov, "explicit selection #1 of 2"));
    CHECK(contains(prov, sel->cas.dotted()));
    std::string bad_prov;
    CHECK(!resolver.select(res, 9, bad_prov).has_value());
    CHECK(contains(bad_prov, "out of range"));
}

TEST_CASE(cas_resolver_truncates_with_provenance) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasResolverPolicy policy;
    policy.max_candidates = 1;
    const CasResolver resolver(fixtures, CasCache{}, policy);
    const CasResolution res =
        resolver.resolve("synthetic solvent isomer mix");
    CHECK_EQ(res.merged.candidates.size(), 1u);
    CHECK(res.truncated);
    CHECK(contains(res.provenance, "truncated"));
}

TEST_CASE(cas_resolver_offline_transports_stay_unreachable) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasResolverPolicy policy;
    policy.use_dsstox = true;  // enabled but no HttpGet injected
    policy.use_common_chemistry = true;
    const HttpGet none;
    DsstoxTransportConfig dsstox;
    dsstox.api_key = "test-key";
    CasCommonChemistryConfig cc;
    cc.enabled = true;
    cc.terms_accepted = true;
    cc.api_key = "test-key";
    const CasResolver resolver(fixtures, CasCache{}, policy, none, dsstox,
                               none, cc);
    // Miss in fixtures + cache, transports unreachable offline.
    const CasResolution res = resolver.resolve("no-such-substance-xyz");
    CHECK(res.merged.candidates.empty());
    CHECK(contains(res.provenance, "dsstox: unreachable"));
    CHECK(contains(res.provenance, "cas-cc: unreachable"));
    CHECK(!res.transport_statuses.empty());
}

TEST_CASE(cas_resolver_mixture_visible_in_provenance) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    const CasResolver resolver(fixtures, CasCache{});
    const CasResolution res = resolver.resolve("800-70-4");
    CHECK_EQ(res.merged.candidates.size(), 1u);
    CHECK(contains(res.provenance, "mixture"));
    CHECK(contains(res.provenance, "not flattened"));
    CHECK(res.merged.candidates.front().record.is_mixture);
}

TEST_CASE(workbench_cas_annotation_shows_cached_source_choice) {
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.add_from_structure("CCO", StructureFormat::Smiles,
                                "test:cas") == DecodeStatus::Ok);
    CHECK_EQ(wb.cas_summary(0), "no CAS annotation");
    CHECK_EQ(wb.cas_source_label(0), "(none)");

    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    const CasResolver resolver(fixtures, CasCache{});
    const CasResolution res = resolver.resolve("800-70-4");
    std::string detail;
    const auto rec = resolver.try_single(res, detail);
    CHECK(rec.has_value());
    CHECK(wb.attach_cas_record(0, *rec, res.chosen_source, res.from_cache,
                               res.merged.ambiguous,
                               res.merged.candidates.size(), detail,
                               res.query));
    const std::string summary = wb.cas_summary(0);
    CHECK(contains(summary, "800-70-4"));
    CHECK(contains(summary, "synthetic-fixture"));
    CHECK(contains(summary, "mixture with 2 fragments"));
    CHECK(contains(summary, "not flattened"));
    CHECK(contains(wb.cas_source_label(0), "synthetic-fixture"));

    // Validation keeps the mixture/salt/stereo visible (never flattened).
    bool saw_mixture = false;
    for (const auto& i : wb.validate()) {
        if (contains(i.message, "mixture with 2 fragments"))
            saw_mixture = true;
    }
    CHECK(saw_mixture);

    CHECK(wb.clear_cas_annotation(0));
    CHECK_EQ(wb.cas_summary(0), "no CAS annotation");
    CHECK(!wb.attach_cas_record(9, *rec, res.chosen_source, false, false, 1,
                                "p", "q"));
    CHECK(!wb.clear_cas_annotation(9));
}

TEST_CASE(workbench_cas_ambiguous_and_provenance_gaps_flagged) {
    Workbench wb;
    Molecule m;
    m.id = "x1";
    m.name = "X1";
    m.stereo = StereoStatus::Absent;
    m.atoms = {{"C", 0, false, {}}};
    wb.add_curated(m, "test:manual");
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    const LookupRecord& rec = fixtures.records().front();
    // Empty provenance + ambiguous/count mismatch must both flag.
    CHECK(wb.attach_cas_record(0, rec, LookupSource::SyntheticFixture, false,
                               true, 1, "", "q"));
    bool saw_prov = false, saw_count = false;
    for (const auto& i : wb.validate()) {
        if (contains(i.message, "no resolution provenance")) saw_prov = true;
        if (contains(i.message, "candidate_count")) saw_count = true;
    }
    CHECK(saw_prov);
    CHECK(saw_count);
}

TEST_CASE(workbench_cas_cached_annotation_shows_local_cache) {
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.add_from_structure("CCO", StructureFormat::Smiles,
                                "test:cas-cached") == DecodeStatus::Ok);
    // Cache a fixture record so the annotation carries LocalCache source
    // with a provenance chain; the workbench must show (cached).
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasCache cache;
    cache.upsert(fixtures.records().front());
    const LookupRecord& cached = cache.records().front();
    CHECK(cached.source == LookupSource::LocalCache);
    CHECK(wb.attach_cas_record(0, cached, LookupSource::LocalCache, true,
                               false, 1, "test cached resolution", "64-17-5"));
    const std::string summary = wb.cas_summary(0);
    CHECK(contains(summary, "64-17-5"));
    CHECK(contains(summary, "local-cache"));
    CHECK(contains(summary, "(cached)"));
    CHECK(contains(wb.cas_source_label(0), "(cached)"));
    // Cached annotations validate cleanly (provenance present, counts agree).
    for (const auto& i : wb.validate()) {
        CHECK(!contains(i.message, "no resolution provenance"));
        CHECK(!contains(i.message, "candidate_count"));
    }
}

TEST_CASE(cas_resolver_dsstox_transport_hit_wins_on_offline_miss) {
    // Offline sources miss; the DSSTox canned double supplies one hit.
    const LookupTable empty;
    const CasCache cache;
    CasResolverPolicy policy;
    policy.use_fixtures = false;
    policy.use_dsstox = true;
    DsstoxTransportConfig cfg;
    cfg.api_key = "test-key-synthetic";
    const std::string payload =
        R"({"results":[)"
        R"({"casrn":"64-17-5","preferredName":"synthetic solvent G",)"
        R"("smiles":"CCO","mixture":false,"salt":false,"stereo":"absent"})"
        R"(]})";
    const CasResolver resolver(empty, cache, policy,
                               make_canned_http_double(payload), cfg);
    const CasResolution res = resolver.resolve("synthetic solvent G");
    CHECK_EQ(res.merged.candidates.size(), 1u);
    CHECK(res.chosen_source == LookupSource::Dsstox);
    CHECK(!res.from_cache);
    CHECK(contains(res.provenance, "dsstox: found"));
    CHECK(contains(res.provenance, "chosen=dsstox"));
    CHECK_EQ(res.merged.candidates.front().record.cas.dotted(), "64-17-5");
    CHECK_EQ(res.transport_statuses.size(), 1u);
}

TEST_CASE(cas_resolver_cc_opted_in_hit_wins_on_offline_miss) {
    const LookupTable empty;
    const CasCache cache;
    CasResolverPolicy policy;
    policy.use_fixtures = false;
    policy.use_common_chemistry = true;
    CasCommonChemistryConfig cfg;
    cfg.enabled = true;
    cfg.terms_accepted = true;
    cfg.api_key = "test-key-synthetic";
    const std::string payload =
        R"({"results":[)"
        R"({"rn":"67-56-1","name":"synthetic solvent H","smiles":"CO",)"
        R"("mixture":false,"salt":false,"stereo":"absent"})"
        R"(]})";
    const HttpGet none;
    const DsstoxTransportConfig dsstox;
    const CasResolver resolver(empty, cache, policy, none, dsstox,
                               make_canned_http_double(payload), cfg);
    const CasResolution res = resolver.resolve("synthetic solvent H");
    CHECK_EQ(res.merged.candidates.size(), 1u);
    CHECK(res.chosen_source == LookupSource::CasCommonChemistry);
    CHECK(!res.from_cache);
    CHECK(contains(res.provenance, "cas-cc: found"));
    CHECK(contains(res.provenance, "chosen=cas-common-chemistry"));
}

TEST_CASE(cas_cache_parse_accepts_crlf_line_endings) {
    const LookupTable fixtures = make_synthetic_cas_lookup_table();
    CasCache cache;
    for (const auto& rec : fixtures.records()) cache.upsert(rec);
    std::string text = cache.serialize();
    // Convert LF to CRLF (Windows-style); the parser must strip CR.
    std::string crlf;
    crlf.reserve(text.size() + 32);
    for (char c : text) {
        if (c == '\n')
            crlf += "\r\n";
        else
            crlf.push_back(c);
    }
    std::vector<CasCacheIssue> issues;
    const CasCache back =
        CasCache::parse(crlf, "crlf-test", issues);
    CHECK(issues.empty());
    CHECK_EQ(back.size(), cache.size());
}
