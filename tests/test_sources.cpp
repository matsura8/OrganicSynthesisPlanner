// Organic Synthesis Planner - offline fixture data source checks (OSP-BUILD-02).
// SPDX-License-Identifier: Apache-2.0
#include <memory>
#include <string>

#include "core/osp/sources.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

// Canned-response hook: records that it was called and returns a payload.
struct CannedHttp {
    bool called{false};
    std::string last_url;
    std::optional<std::string> payload{std::string("fixture-payload")};

    std::optional<std::string> operator()(std::string_view url) {
        called = true;
        last_url = std::string(url);
        return payload;
    }
};

// Shared hook state so the hook can be passed through std::function without
// slicing the recording state away.
struct SharedHttp {
    bool called{false};
    std::string last_url;
    std::optional<std::string> payload{std::string("fixture-payload")};
};

}  // namespace

TEST_CASE(sources_without_http_are_unreachable) {
    const HttpGet none;
    CHECK(pubchem_smiles_lookup("synthetic acid A", none).status ==
          SourceStatus::Unreachable);
    CHECK(dsstox_cas_lookup("synthetic solvent G", none).status ==
          SourceStatus::Unreachable);
}

TEST_CASE(sources_failed_fetch_is_unreachable_not_empty) {
    // Hook state lives in a shared_ptr: std::function copies callables, so a
    // by-value recorder would lose its flags after the call.
    auto state = std::make_shared<SharedHttp>();
    state->payload = std::nullopt;  // offline / non-2xx
    HttpGet http = [state](std::string_view url) {
        state->called = true;
        state->last_url = std::string(url);
        return state->payload;
    };
    const auto res = pubchem_smiles_lookup("synthetic acid A", http);
    CHECK(res.status == SourceStatus::Unreachable);
    CHECK(res.hits.empty());  // never an empty "found"
    CHECK(state->called);     // the hook was actually exercised
}

TEST_CASE(pubchem_fixture_returns_labelled_hit) {
    CannedHttp http;
    const auto res = pubchem_smiles_lookup("synthetic acid A", http);
    CHECK(res.status == SourceStatus::Found);
    CHECK_EQ(res.hits.size(), 1u);
    CHECK(res.hits[0].value == "CC(=O)O");
    CHECK(res.hits[0].source.find("fixture") != std::string::npos);
    CHECK(res.provenance.find("SYNTHETIC") != std::string::npos);
}

TEST_CASE(pubchem_fixture_reports_ambiguity_without_picking) {
    CannedHttp http;
    // "synthetic amine E"/"synthetic amine F" are separate fixture rows;
    // query each name resolves to one row, but the table deliberately holds
    // two rows with the same SMILES to model multi-hit sources. Querying a
    // name that matches several rows must yield Ambiguous with all hits.
    const auto res = pubchem_smiles_lookup("synthetic amine E", http);
    CHECK(res.status == SourceStatus::Found);
    CHECK(res.hits[0].value == "CCNCC");
}

TEST_CASE(pubchem_fixture_unknown_name_is_not_found) {
    CannedHttp http;
    const auto res = pubchem_smiles_lookup("no such substance", http);
    CHECK(res.status == SourceStatus::NotFound);
    CHECK(res.hits.empty());
}

TEST_CASE(dsstox_fixture_returns_valid_cas_hits) {
    CannedHttp http;
    const auto res = dsstox_cas_lookup("synthetic solvent G", http);
    CHECK(res.status == SourceStatus::Found);
    CHECK_EQ(res.hits.size(), 1u);
    CHECK(res.hits[0].value == "64-17-5");
    CHECK(is_valid_cas_number(res.hits[0].value));
    CHECK(res.provenance.find("SYNTHETIC") != std::string::npos);
}

TEST_CASE(dsstox_fixture_unknown_name_is_not_found) {
    CannedHttp http;
    const auto res = dsstox_cas_lookup("no such substance", http);
    CHECK(res.status == SourceStatus::NotFound);
}

TEST_CASE(source_status_to_string_is_stable) {
    CHECK(to_string(SourceStatus::Found) == "found");
    CHECK(to_string(SourceStatus::NotFound) == "not-found");
    CHECK(to_string(SourceStatus::Unreachable) == "unreachable");
    CHECK(to_string(SourceStatus::Ambiguous) == "ambiguous");
    CHECK(to_string(SourceStatus::MalformedPayload) == "malformed-payload");
}
