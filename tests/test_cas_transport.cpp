// Organic Synthesis Planner - DSSTox/PubChem/CC transport checks.
// SPDX-License-Identifier: Apache-2.0
//
// Offline only: every HttpGet is a canned double, never a live request.
// Payloads are SYNTHETIC shaped like the real APIs (valid CAS checksums,
// synthetic names), never real registry data.
#include <optional>
#include <string>

#include "core/osp/sources.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

bool contains(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

DsstoxTransportConfig dsstox_test_cfg() {
    DsstoxTransportConfig cfg;
    cfg.api_key = "test-key-synthetic";
    return cfg;
}

CasCommonChemistryConfig cc_test_cfg() {
    CasCommonChemistryConfig cfg;
    cfg.enabled = true;
    cfg.terms_accepted = true;
    cfg.api_key = "test-key-synthetic";
    return cfg;
}

}  // namespace

TEST_CASE(transport_url_encode_and_request_urls) {
    CHECK_EQ(url_encode("synthetic acid A"), "synthetic%20acid%20A");
    CHECK_EQ(url_encode("64-17-5"), "64-17-5");
    CHECK(contains(url_encode("a/b?c"), "%2F"));
    const std::string pug =
        pubchem_request_url("synthetic acid A", PubChemTransportConfig{});
    CHECK(contains(pug, "pubchem"));
    CHECK(pug.ends_with("/compound/name/synthetic%20acid%20A/property/Title,SMILES/JSON"));
    const std::string dx =
        dsstox_request_url("synthetic solvent G", dsstox_test_cfg());
    CHECK(contains(dx, "by-name"));
    CHECK(contains(dx, "synthetic%20solvent%20G"));
    CHECK(!contains(dx, "test-key-synthetic"));  // key never in URL
    const std::string cc =
        cas_common_chemistry_request_url("64-17-5", cc_test_cfg());
    CHECK(contains(cc, "search?q="));
    CHECK(!contains(cc, "test-key-synthetic"));
}

TEST_CASE(pubchem_transport_parses_canned_payload) {
    const std::string payload =
        R"({"PropertyTable":{"Properties":[)"
        R"({"CID":1,"Title":"synthetic acid A","SMILES":"CC(=O)O"})"
        R"(]}})";
    std::string url;
    bool called = false;
    const auto res = pubchem_transport_lookup(
        "synthetic acid A",
        make_canned_http_double(payload, &url, &called));
    CHECK(called);
    CHECK(contains(url, "synthetic%20acid%20A"));
    CHECK(res.status == SourceStatus::Found);
    CHECK_EQ(res.hits.size(), 1u);
    CHECK_EQ(res.hits[0].value, "CC(=O)O");
    CHECK(res.hits[0].source_kind == LookupSource::PubChem);
    CHECK(contains(res.provenance, "pubchem"));
}

TEST_CASE(pubchem_transport_ambiguous_not_found_and_malformed) {
    const std::string two =
        R"({"PropertyTable":{"Properties":[)"
        R"({"CID":1,"Title":"synthetic amine E","IsomericSMILES":"CCNCC"},)"
        R"({"CID":2,"Title":"synthetic amine F","IsomericSMILES":"CCNCC"})"
        R"(]}})";
    const auto amb = pubchem_transport_lookup(
        "synthetic amine", make_canned_http_double(two));
    CHECK(amb.status == SourceStatus::Ambiguous);
    CHECK_EQ(amb.hits.size(), 2u);

    const auto none = pubchem_transport_lookup(
        "nothing", make_canned_http_double(
                       R"({"PropertyTable":{"Properties":[]}})"));
    CHECK(none.status == SourceStatus::NotFound);
    CHECK(none.hits.empty());

    const auto malformed = pubchem_transport_lookup(
        "x", make_canned_http_double(R"({"oops": true})"));
    CHECK(malformed.status == SourceStatus::MalformedPayload);

    const auto empty = pubchem_transport_lookup(
        "x", make_canned_http_double(std::string("")));
    CHECK(empty.status == SourceStatus::MalformedPayload);
}

TEST_CASE(pubchem_transport_offline_and_disabled) {
    const HttpGet none;
    CHECK(pubchem_transport_lookup("synthetic acid A", none).status ==
          SourceStatus::Unreachable);
    CHECK(pubchem_transport_lookup(
              "synthetic acid A",
              make_canned_http_double(std::nullopt))
              .status == SourceStatus::Unreachable);
    bool called = false;
    PubChemTransportConfig disabled;
    disabled.enabled = false;
    CHECK(pubchem_transport_lookup(
              "synthetic acid A",
              make_canned_http_double(std::string("{}"), nullptr, &called),
              disabled)
              .status == SourceStatus::Unreachable);
    CHECK(!called);  // disabled: HttpGet never called
}

TEST_CASE(dsstox_transport_parses_mixture_salt_stereo) {
    const std::string payload =
        R"({"results":[)"
        R"({"casrn":"64-17-5","preferredName":"synthetic solvent G",)"
        R"("smiles":"CCO","mixture":false,"salt":false,"stereo":"absent"})"
        R"(]})";
    std::string url;
    const auto res = dsstox_transport_lookup(
        "synthetic solvent G",
        make_canned_http_double(payload, &url), dsstox_test_cfg());
    CHECK(contains(url, "by-name"));
    CHECK(res.status == SourceStatus::Found);
    CHECK_EQ(res.hits.size(), 1u);
    CHECK_EQ(res.hits[0].value, "64-17-5");
    CHECK(is_valid_cas_number(res.hits[0].value));
    CHECK(res.hits[0].source_kind == LookupSource::Dsstox);
    CHECK(!res.hits[0].is_mixture);
    CHECK(res.hits[0].mixture_known);
    CHECK_EQ(res.hits[0].stereo, "absent");
    CHECK_EQ(res.hits[0].smiles_hint, "CCO");
}

TEST_CASE(dsstox_transport_mixture_components_and_ambiguity) {
    const std::string payload =
        R"({"results":[)"
        R"({"casrn":"64-17-5","preferredName":"synthetic mix A",)"
        R"("mixture":true,"stereo":"unknown",)"
        R"("components":["64-17-5","67-56-1"]},)"
        R"({"casrn":"67-56-1","preferredName":"synthetic mix B"})"
        R"(]})";
    const auto res = dsstox_transport_lookup(
        "synthetic mix", make_canned_http_double(payload), dsstox_test_cfg());
    CHECK(res.status == SourceStatus::Ambiguous);
    CHECK_EQ(res.hits.size(), 2u);
    // First hit (sorted by source_ref == CAS order) carries components.
    CHECK(res.hits[0].is_mixture);
    CHECK_EQ(res.hits[0].component_cas.size(), 2u);
    // Second hit omits mixture/salt/stereo: unknown, never assumed.
    CHECK(!res.hits[1].mixture_known);
    CHECK(!res.hits[1].salt_known);
    CHECK_EQ(res.hits[1].stereo, "unknown");
}

TEST_CASE(dsstox_transport_cas_query_keeps_exact_only) {
    const std::string payload =
        R"({"results":[)"
        R"({"casrn":"64-17-5","preferredName":"synthetic solvent G"},)"
        R"({"casrn":"67-56-1","preferredName":"synthetic solvent H"})"
        R"(]})";
    const auto res = dsstox_transport_lookup(
        "64-17-5", make_canned_http_double(payload), dsstox_test_cfg());
    CHECK(res.status == SourceStatus::Found);
    CHECK_EQ(res.hits.size(), 1u);
    CHECK_EQ(res.hits[0].value, "64-17-5");
}

TEST_CASE(dsstox_transport_invalid_cas_is_malformed) {
    const auto res = dsstox_transport_lookup(
        "x", make_canned_http_double(
                 R"({"results":[{"casrn":"64-17-4","preferredName":"bad"}]})"),
        dsstox_test_cfg());
    CHECK(res.status == SourceStatus::MalformedPayload);
    CHECK(res.hits.empty());
}

TEST_CASE(dsstox_transport_requires_key_and_reports_offline) {
    DsstoxTransportConfig no_key;
    bool called = false;
    CHECK(dsstox_transport_lookup(
              "synthetic solvent G",
              make_canned_http_double(std::string("{}"), nullptr, &called),
              no_key)
              .status == SourceStatus::Unreachable);
    CHECK(!called);  // missing key: never called
    const HttpGet none;
    CHECK(dsstox_transport_lookup("synthetic solvent G", none,
                                  dsstox_test_cfg())
              .status == SourceStatus::Unreachable);
    CHECK(dsstox_transport_lookup(
              "synthetic solvent G",
              make_canned_http_double(std::nullopt), dsstox_test_cfg())
              .status == SourceStatus::Unreachable);
    CHECK(dsstox_transport_lookup(
              "x", make_canned_http_double(std::string("")),
              dsstox_test_cfg())
              .status == SourceStatus::MalformedPayload);
    CHECK(dsstox_transport_lookup(
              "x", make_canned_http_double(R"({"results":[]})"),
              dsstox_test_cfg())
              .status == SourceStatus::NotFound);
}

TEST_CASE(cas_cc_optin_pending_never_calls_http) {
    const std::string payload = R"({"results":[]})";
    {
        CasCommonChemistryConfig def;  // fully disabled by default
        bool called = false;
        const auto res = cas_common_chemistry_lookup(
            "64-17-5",
            make_canned_http_double(payload, nullptr, &called), def);
        CHECK(res.status == SourceStatus::Unreachable);
        CHECK(!called);
        CHECK(contains(res.provenance, "opt-in"));
    }
    {
        CasCommonChemistryConfig cfg;
        cfg.enabled = true;  // terms still missing
        bool called = false;
        CHECK(cas_common_chemistry_lookup(
                  "64-17-5",
                  make_canned_http_double(payload, nullptr, &called), cfg)
                  .status == SourceStatus::Unreachable);
        CHECK(!called);
    }
    {
        CasCommonChemistryConfig cfg;
        cfg.enabled = true;
        cfg.terms_accepted = true;  // key still missing
        bool called = false;
        CHECK(cas_common_chemistry_lookup(
                  "64-17-5",
                  make_canned_http_double(payload, nullptr, &called), cfg)
                  .status == SourceStatus::Unreachable);
        CHECK(!called);
    }
}

TEST_CASE(cas_cc_parses_when_opted_in) {
    const std::string payload =
        R"({"results":[)"
        R"({"rn":"64-17-5","name":"synthetic solvent G","smiles":"CCO",)"
        R"("mixture":false,"salt":false,"stereo":"absent"})"
        R"(]})";
    std::string url;
    const auto res = cas_common_chemistry_lookup(
        "synthetic solvent G",
        make_canned_http_double(payload, &url), cc_test_cfg());
    CHECK(contains(url, "search?q="));
    CHECK(res.status == SourceStatus::Found);
    CHECK_EQ(res.hits.size(), 1u);
    CHECK_EQ(res.hits[0].value, "64-17-5");
    CHECK(res.hits[0].source_kind == LookupSource::CasCommonChemistry);
    const auto bad = cas_common_chemistry_lookup(
        "x", make_canned_http_double(
                 R"({"results":[{"rn":"64-17-4","name":"bad"}]})"),
        cc_test_cfg());
    CHECK(bad.status == SourceStatus::MalformedPayload);
    const auto none = cas_common_chemistry_lookup(
        "x", make_canned_http_double(R"({"results":[]})"), cc_test_cfg());
    CHECK(none.status == SourceStatus::NotFound);
}
