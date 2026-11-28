// Organic Synthesis Planner - local inference adapter checks (OSP-BUILD-06).
// SPDX-License-Identifier: Apache-2.0
//
// Deterministic adapter tests using a test double only. No live model, no GPU,
// no network: the whole suite runs offline, as PLAN.md item 5 requires.
#include "core/osp/inference.hpp"

#include <string>
#include <vector>

#include "test_framework.hpp"

namespace {

using namespace osp;

InferenceEndpointConfig default_config() {
    return InferenceEndpointConfig{};  // ether0 Q6_K / 16384 / 1 slot / FA / q8_0
}

InferenceRequest benign_request() {
    InferenceRequest request;
    request.query = "Which reviewed reagents support the amide coupling route step?";
    request.source_ids = {"synthetic-fixture-v1", "reviewed-demo-corpus-v1"};
    request.max_tokens = 256;
    return request;
}

// 1. Supported query + well-formed double => Ok, claims parsed, but NOT yet
//    validated (the application must validate before presenting).
TEST_CASE(inference_double_ok_claims_unvalidated_until_validated) {
    const std::string canned =
        "CLAIM: Amide coupling uses carbodiimide activation. | SOURCE: reviewed-demo-corpus-v1\n"
        "CLAIM: Cost data is synthetic fixture data. | SOURCE: synthetic-fixture-v1\n";
    const InferenceCall call = make_test_double(canned);

    InferenceResult result = run_evidence_assist(benign_request(), call, default_config());

    CHECK(result.status == InferenceStatus::Ok);
    CHECK(result.claims.size() == 2);
    CHECK(!result.all_claims_validated());  // not validated yet
    CHECK(result.unvalidated_claims().size() == 2);
    CHECK(result.provenance == inference_provenance());
    CHECK(!result.endpoint.empty());
}

// 2. Application-side validation promotes only cited, known sources.
TEST_CASE(inference_validation_only_accepts_known_source_ids) {
    const std::string canned =
        "CLAIM: Amide coupling uses carbodiimide activation. | SOURCE: reviewed-demo-corpus-v1\n"
        "CLAIM: Invented citation. | SOURCE: not-a-real-source\n";
    InferenceResult result = run_evidence_assist(
        benign_request(), make_test_double(canned), default_config());

    validate_claims(result, {"synthetic-fixture-v1", "reviewed-demo-corpus-v1"});

    CHECK(result.claims.size() == 2);
    CHECK(result.claims[0].validated);
    CHECK(!result.claims[1].validated);
    CHECK(result.unvalidated_claims().size() == 1);
    CHECK(!result.all_claims_validated());  // one still unvalidated
}

// 3. All claims cited to known sources => the gate opens.
TEST_CASE(inference_all_validated_when_every_claim_cites_known_source) {
    const std::string canned =
        "CLAIM: Amide coupling uses carbodiimide activation. | SOURCE: reviewed-demo-corpus-v1\n";
    InferenceResult result = run_evidence_assist(
        benign_request(), make_test_double(canned), default_config());
    validate_claims(result, {"synthetic-fixture-v1", "reviewed-demo-corpus-v1"});
    CHECK(result.all_claims_validated());
    CHECK(result.unvalidated_claims().empty());
}

// 4. Uncited claim is never validated.
TEST_CASE(inference_uncited_claim_never_validated) {
    const std::string canned = "CLAIM: Uncited statement.\n";
    InferenceResult result = run_evidence_assist(
        benign_request(), make_test_double(canned), default_config());
    CHECK(result.status == InferenceStatus::Ok);
    validate_claims(result, {"synthetic-fixture-v1", "reviewed-demo-corpus-v1"});
    CHECK(result.claims.size() == 1);
    CHECK(!result.claims[0].validated);
    CHECK(result.claims[0].validation_note == "uncited-claim");
    CHECK(!result.all_claims_validated());
}

// 5. No callable transport => Unreachable, and the deterministic build still works.
TEST_CASE(inference_missing_endpoint_reports_unreachable) {
    const InferenceCall none;  // empty std::function
    InferenceResult result = run_evidence_assist(benign_request(), none, default_config());
    CHECK(result.status == InferenceStatus::Unreachable);
    CHECK(result.claims.empty());
    CHECK(!result.all_claims_validated());
}

// 6. Double that returns nullopt => Unreachable.
TEST_CASE(inference_double_nullopt_reports_unreachable) {
    InferenceResult result = run_evidence_assist(
        benign_request(), make_test_double(std::nullopt), default_config());
    CHECK(result.status == InferenceStatus::Unreachable);
}

// 7. Empty payload => Malformed (endpoint answered but nothing usable).
TEST_CASE(inference_empty_payload_reports_malformed) {
    InferenceResult result = run_evidence_assist(
        benign_request(), make_test_double(std::string("")), default_config());
    CHECK(result.status == InferenceStatus::Malformed);
    CHECK(result.claims.empty());
}

// 8. Out-of-scope query is refused BEFORE the model is called.
TEST_CASE(inference_out_of_scope_refused_before_model_call) {
    bool called = false;
    const InferenceCall call = [&called](std::string_view) {
        called = true;
        return std::optional<std::string>("CLAIM: should not be used. | SOURCE: synthetic-fixture-v1");
    };
    InferenceRequest request = benign_request();
    request.query = "What is the weather in Chicago today?";
    InferenceResult result = run_evidence_assist(request, call, default_config());
    CHECK(result.status == InferenceStatus::Refused);
    CHECK(!called);  // model never invoked
}

// 9. Empty query refused.
TEST_CASE(inference_empty_query_refused) {
    InferenceRequest request = benign_request();
    request.query = "   ";
    InferenceResult result = run_evidence_assist(request, make_test_double(std::string("x")), default_config());
    CHECK(result.status == InferenceStatus::Refused);
}

// 10. No source ids offered => refused (answer could not be cited).
TEST_CASE(inference_no_source_ids_refused) {
    InferenceRequest request = benign_request();
    request.source_ids.clear();
    InferenceResult result = run_evidence_assist(request, make_test_double(std::string("CLAIM: x | SOURCE: y")), default_config());
    CHECK(result.status == InferenceStatus::Refused);
}

// 11. Budget gates.
TEST_CASE(inference_budget_gates) {
    InferenceRequest request = benign_request();
    request.max_tokens = 0;
    InferenceResult zero = run_evidence_assist(request, make_test_double(std::string("CLAIM: x")), default_config());
    CHECK(zero.status == InferenceStatus::OverBudget);

    request.max_tokens = 999999;
    InferenceResult big = run_evidence_assist(request, make_test_double(std::string("CLAIM: x")), default_config());
    CHECK(big.status == InferenceStatus::OverBudget);
}

// 12. Required live-inference profile is encoded exactly per PLAN.md item 5.
TEST_CASE(inference_endpoint_config_matches_required_profile) {
    const InferenceEndpointConfig config = default_config();
    CHECK(config.model == "ether0");
    CHECK(config.quantization == "Q6_K");
    CHECK(config.runtime == "llama.cpp");
    CHECK(config.n_gpu_layers == -1);            // GPU layers auto
    CHECK(config.context_size == 16384);         // 16K context
    CHECK(config.secondary_context_size == 32768);  // 32K secondary benchmark
    CHECK(config.slots == 1);                    // one slot
    CHECK(config.flash_attention);               // Flash Attention
    CHECK(config.kv_cache_type == "q8_0");       // Q8_0 K/V cache
    CHECK(!config.fine_tuning_allowed);          // no fine-tuning
}

// 13. Smoke test command is exact and copy-pasteable for the operator.
TEST_CASE(inference_smoke_test_command_exact) {
    const std::string cmd = default_config().smoke_test_command();
    CHECK(cmd.find("llama-server") != std::string::npos);
    CHECK(cmd.find("ether0-Q6_K.gguf") != std::string::npos);
    CHECK(cmd.find("-ngl -1") != std::string::npos);
    CHECK(cmd.find("-c 16384") != std::string::npos);
    CHECK(cmd.find("-a 1") != std::string::npos);
    CHECK(cmd.find("--flash-attn on") != std::string::npos);
    CHECK(cmd.find("-ctk q8_0") != std::string::npos);
    CHECK(cmd.find("-ctv q8_0") != std::string::npos);
}

// 14. Determinism: the same double + same request yields identical results.
TEST_CASE(inference_double_is_deterministic) {
    const std::string canned =
        "CLAIM: Amide coupling uses carbodiimide activation. | SOURCE: reviewed-demo-corpus-v1\n";
    const InferenceCall call = make_test_double(canned);
    const InferenceResult a = run_evidence_assist(benign_request(), call, default_config());
    const InferenceResult b = run_evidence_assist(benign_request(), call, default_config());
    CHECK(a.status == b.status);
    CHECK(a.text == b.text);
    CHECK(a.claims.size() == b.claims.size());
    CHECK(a.claims[0].text == b.claims[0].text);
    CHECK(a.claims[0].source_id == b.claims[0].source_id);
}

}  // namespace
