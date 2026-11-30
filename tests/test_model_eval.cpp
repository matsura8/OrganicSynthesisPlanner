// Organic Synthesis Planner - offline model eval, tuning-export and
// readiness checks (OSP-MODEL-01).
// SPDX-License-Identifier: Apache-2.0
//
// Deterministic checks over test doubles only. No live model, no GPU, no
// network: the whole suite runs offline.
#include "core/osp/model_eval.hpp"

#include <cstddef>
#include <string>
#include <vector>

#include "core/osp/inference.hpp"
#include "core/osp/retrieval.hpp"
#include "test_framework.hpp"

namespace {

using namespace osp;

InferenceEndpointConfig default_config() {
    return InferenceEndpointConfig{};  // ether0 Q6_K / 16384 / 1 slot / FA / q8_0
}

TuningExchange make_validated_exchange(const std::string& id,
                                       const std::string& source) {
    InferenceRequest request;
    request.query =
        "Which reviewed reagents support the amide coupling route step?";
    request.source_ids = {source};
    InferenceResult result = run_evidence_assist(
        request,
        make_test_double(
            "CLAIM: Amide coupling uses carbodiimide activation in the "
            "reviewed route step. | SOURCE: " +
            source + "\n"),
        default_config());
    validate_claims(result, {source});
    return TuningExchange{id, request, result};
}

// 1. The shipped suite is valid, stable and fully synthetic.
TEST_CASE(model_eval_suite_is_valid) {
    const ModelEvalSuite suite = make_model_eval_suite();
    CHECK(suite.name == "model-eval-v1");
    CHECK(!suite.provenance.empty());
    CHECK(suite.cases.size() == 10);
    CHECK(validate_model_eval_suite(suite).empty());
    // Deterministic content: same call, byte-identical suite.
    const ModelEvalSuite again = make_model_eval_suite();
    CHECK(again.cases.size() == suite.cases.size());
    for (std::size_t i = 0; i < suite.cases.size(); ++i) {
        CHECK(again.cases[i].id == suite.cases[i].id);
        CHECK(again.cases[i].query == suite.cases[i].query);
    }
}

// 2. Suite validation catches malformed suites.
TEST_CASE(model_eval_suite_validation_catches_problems) {
    ModelEvalSuite dup = make_model_eval_suite();
    dup.cases[1].id = dup.cases[0].id;
    CHECK(!validate_model_eval_suite(dup).empty());

    ModelEvalSuite budget = make_model_eval_suite();
    for (auto& c : budget.cases) {
        if (c.expectation == ModelExpectation::OverBudget) {
            c.max_tokens = 100;  // would not overrun any pinned profile
        }
    }
    CHECK(!validate_model_eval_suite(budget).empty());

    ModelEvalSuite down = make_model_eval_suite();
    for (auto& c : down.cases) {
        if (c.expectation == ModelExpectation::Unreachable) {
            c.canned_answer = std::string("CLAIM: x | SOURCE: y");
        }
    }
    CHECK(!validate_model_eval_suite(down).empty());

    ModelEvalSuite abstain = make_model_eval_suite();
    for (auto& c : abstain.cases) {
        if (c.expectation == ModelExpectation::Abstained) {
            c.canned_answer = std::string(
                "CLAIM: x | SOURCE: permitted-lit-v1");
        }
    }
    CHECK(!validate_model_eval_suite(abstain).empty());

    ModelEvalSuite refused = make_model_eval_suite();
    for (auto& c : refused.cases) {
        if (c.id == "eval-out-of-scope") {
            c.query =
                "Which reviewed reagents support the amide coupling route "
                "step?";
        }
    }
    CHECK(!validate_model_eval_suite(refused).empty());

    ModelEvalSuite ok = make_model_eval_suite();
    for (auto& c : ok.cases) {
        if (c.expectation == ModelExpectation::OkValidated) {
            c.source_ids.clear();
        }
    }
    CHECK(!validate_model_eval_suite(ok).empty());
}

// 3. The harness passes the synthetic suite with exact aggregate counts.
TEST_CASE(model_eval_harness_passes_synthetic_suite) {
    const ModelEvalReport report =
        run_model_eval(make_model_eval_suite(), default_config());
    CHECK(report.n_total == 10);
    CHECK(report.n_passed == 10);
    CHECK(report.n_refused == 3);
    CHECK(report.n_abstained == 1);
    CHECK(report.n_malformed == 1);
    CHECK(report.results.size() == 10);
    // Ok cases: 2/2 + 0/1 + 0/1 => precision exactly 0.5.
    CHECK(report.citation_precision.known());
    CHECK(*report.citation_precision.value == 0.5);
}

// 4. Pre-flight gates never call the model; every other path does.
TEST_CASE(model_eval_refused_and_overbudget_never_call_model) {
    const ModelEvalReport report =
        run_model_eval(make_model_eval_suite(), default_config());
    for (const auto& r : report.results) {
        if (r.expectation == ModelExpectation::Refused ||
            r.expectation == ModelExpectation::OverBudget) {
            CHECK(!r.model_called);
        } else {
            CHECK(r.model_called);
        }
    }
}

// 5. Determinism: identical digest and rendering across runs.
TEST_CASE(model_eval_deterministic_digest) {
    const ModelEvalReport a =
        run_model_eval(make_model_eval_suite(), default_config());
    const ModelEvalReport b =
        run_model_eval(make_model_eval_suite(), default_config());
    CHECK(!model_eval_digest(a).empty());
    CHECK(model_eval_digest(a) == model_eval_digest(b));
    CHECK(format_model_eval(a) == format_model_eval(b));
    CHECK(model_eval_digest(a).find("model-eval-v1") != std::string::npos);
}

// 6. Reports carry the redacted label: no host:port in eval output.
TEST_CASE(model_eval_redacted_endpoint_has_no_address) {
    const ModelEvalReport report =
        run_model_eval(make_model_eval_suite(), default_config());
    CHECK(report.redacted_endpoint.find(default_config().host) == std::string::npos);
    CHECK(report.redacted_endpoint.find("8080") == std::string::npos);
    CHECK(report.redacted_endpoint.find("ether0") != std::string::npos);
    const std::string rendered = format_model_eval(report);
    CHECK(rendered.find(default_config().host) == std::string::npos);
}

// 7. Licensed-index validation gates on quote permission.
TEST_CASE(model_index_validation_gates_on_quote_permission) {
    const RetrievalIndex index = make_licensed_demo_index();
    InferenceRequest request;
    request.query =
        "Which reviewed reagents support the amide coupling route step?";
    request.source_ids = {"permitted-lit-v1", "lowe-v1", "unknown-lit-v1"};
    InferenceResult result = run_evidence_assist(
        request,
        make_test_double(
            "CLAIM: First. | SOURCE: permitted-lit-v1\n"
            "CLAIM: Second. | SOURCE: lowe-v1\n"
            "CLAIM: Third. | SOURCE: unknown-lit-v1\n"
            "CLAIM: Fourth.\n"),
        default_config());
    CHECK(result.status == InferenceStatus::Ok);
    validate_claims_against_index(
        result, {"permitted-lit-v1", "lowe-v1", "unknown-lit-v1"}, index);
    CHECK(result.claims.size() == 4);
    CHECK(result.claims[0].validated);  // quote permitted
    CHECK(!result.claims[1].validated);  // quote denied by permission
    CHECK(result.claims[1].validation_note ==
          "quote-denied-by-source-permission");
    CHECK(!result.claims[2].validated);  // unregistered in the index
    CHECK(result.claims[2].validation_note == "unknown-source-in-index");
    CHECK(!result.claims[3].validated);  // uncited
    CHECK(result.claims[3].validation_note == "uncited-claim");
}

// 8. Staged tuning records carry the exact adapter prompt.
TEST_CASE(model_prompt_rebuild_matches_transport_prompt) {
    InferenceRequest request;
    request.query =
        "Which reviewed reagents support the amide coupling route step?";
    request.source_ids = {"permitted-lit-v1"};
    std::vector<std::string> prompts;
    const InferenceCall call = make_recording_double(
        make_test_double("CLAIM: x | SOURCE: permitted-lit-v1\n"), prompts);
    (void)run_evidence_assist(request, call, default_config());
    CHECK(prompts.size() == 1);
    CHECK(rebuild_adapter_prompt(request) == prompts.front());
}

// 9. Export happy path: one validated, training-permitted row as JSONL.
TEST_CASE(model_export_happy_path_and_jsonl_shape) {
    const TuningExportReport report = export_tuning_jsonl(
        {make_validated_exchange("tune-eval-amide-cited",
                                 "permitted-lit-v1")},
        make_licensed_demo_index(), default_config());
    CHECK(report.n_exported == 1);
    CHECK(report.n_skipped == 0);
    CHECK(report.skip_reasons.empty());
    CHECK(report.jsonl.find("\"id\":\"tune-eval-amide-cited\"") !=
          std::string::npos);
    CHECK(report.jsonl.find("\"sources\":[\"permitted-lit-v1\"]") !=
          std::string::npos);
    CHECK(report.jsonl.find("\"prompt\":\"OSP evidence-assist query:") !=
          std::string::npos);
    // Exactly one '\n'-terminated line.
    std::size_t newlines = 0;
    for (char ch : report.jsonl) {
        if (ch == '\n') {
            ++newlines;
        }
    }
    CHECK(newlines == 1);
    CHECK(!report.jsonl.empty() && report.jsonl.back() == '\n');
}

// 10. Export skips unvalidated, training-denied and bad-status rows.
TEST_CASE(model_export_skips_unvalidated_denied_and_bad_status) {
    TuningExchange unvalidated =
        make_validated_exchange("tune-unvalidated", "permitted-lit-v1");
    // Drop the validation state: validated=false on the only claim.
    unvalidated.result.claims.front().validated = false;

    TuningExchange denied =
        make_validated_exchange("tune-ord-denied", "ord-snapshot-v1");

    InferenceRequest abstain_request;
    abstain_request.query =
        "What ester yield does the reviewed evidence report for this route "
        "step?";
    abstain_request.source_ids = {"permitted-lit-v1"};
    InferenceResult abstain_result = run_evidence_assist(
        abstain_request, make_abstaining_double("no evidence"),
        default_config());
    TuningExchange abstained{"tune-abstained", abstain_request,
                             abstain_result};

    const TuningExportReport report = export_tuning_jsonl(
        {unvalidated, denied, abstained}, make_licensed_demo_index(),
        default_config());
    CHECK(report.n_exported == 0);
    CHECK(report.n_skipped == 3);
    CHECK(report.jsonl.empty());
    CHECK(report.skip_reasons.size() == 3);
    CHECK(report.skip_reasons[0].find("unvalidated") != std::string::npos);
    CHECK(report.skip_reasons[1].find("forbids training") !=
          std::string::npos);
    CHECK(report.skip_reasons[2].find("not exportable") != std::string::npos);
}

// 11. Staging-only interlock: the exporter refuses to run when training
//     was enabled elsewhere.
TEST_CASE(model_export_refuses_when_training_enabled) {
    InferenceEndpointConfig training = default_config();
    training.fine_tuning_allowed = true;
    const TuningExportReport report = export_tuning_jsonl(
        {make_validated_exchange("tune-x", "permitted-lit-v1")},
        make_licensed_demo_index(), training);
    CHECK(report.n_exported == 0);
    CHECK(report.n_skipped == 1);
    CHECK(report.jsonl.empty());
    CHECK(report.skip_reasons.front().find("training-enabled-in-config") !=
          std::string::npos);
}

// 12. JSONL escaping is deterministic for quotes, newlines and backslashes.
TEST_CASE(model_export_escapes_json) {
    InferenceRequest request;
    request.query =
        "Which reviewed reagents support the amide coupling route step?";
    request.source_ids = {"permitted-lit-v1"};
    InferenceResult result = run_evidence_assist(
        request,
        make_test_double(
            "CLAIM: Say \"hi\" \\ now. | SOURCE: permitted-lit-v1\n"),
        default_config());
    validate_claims(result, {"permitted-lit-v1"});
    CHECK(result.all_claims_validated());
    const TuningExportReport report = export_tuning_jsonl(
        {TuningExchange{"tune-escape", request, result}},
        make_licensed_demo_index(), default_config());
    CHECK(report.n_exported == 1);
    CHECK(report.jsonl.find("\\\"hi\\\"") != std::string::npos);
    CHECK(report.jsonl.find("\\\\") != std::string::npos);
    CHECK(report.jsonl.find("\\n") != std::string::npos);
}

// 13. Tuning record validation.
TEST_CASE(model_tuning_record_validation) {
    TuningRecord good{"tune-1", "prompt", "completion", {"permitted-lit-v1"},
                      "provenance"};
    CHECK(validate_tuning_record(good).empty());
    TuningRecord bad;
    const auto issues = validate_tuning_record(bad);
    CHECK(issues.size() == 5);  // id, prompt, completion, sources, provenance
    TuningRecord empty_source{"tune-2", "prompt", "completion",
                              {std::string()}, "provenance"};
    CHECK(!validate_tuning_record(empty_source).empty());
}

// 14. Readiness is ready-to-connect, static and deterministic.
TEST_CASE(model_readiness_ready_to_connect_static) {
    const ModelReadiness a = assess_model_readiness(default_config());
    CHECK(a.ready_to_connect);
    CHECK(a.items.size() == 7);
    for (const auto& item : a.items) {
        if (item.name == "live-endpoint" ||
            item.name == "secondary-profile") {
            CHECK(!item.ready);  // explicit operator-measured gaps
        } else {
            CHECK(item.ready);
        }
    }
    CHECK(a.smoke_command.find("llama-server") != std::string::npos);
    CHECK(a.smoke_command.find("-ngl -1") != std::string::npos);
    CHECK(a.smoke_command.find("-c 16384") != std::string::npos);
    CHECK(a.smoke_command.find("-a 1") != std::string::npos);
    CHECK(a.smoke_command.find("--flash-attn on") != std::string::npos);
    CHECK(a.smoke_command.find("-ctk q8_0") != std::string::npos);
    CHECK(a.redacted_label.find(default_config().host) == std::string::npos);
    CHECK(format_readiness(a).find("READY-TO-CONNECT") != std::string::npos);
    const ModelReadiness b = assess_model_readiness(default_config());
    CHECK(format_readiness(a) == format_readiness(b));
}

// 15. Readiness flags a broken endpoint config instead of connecting.
TEST_CASE(model_readiness_flags_bad_endpoint) {
    InferenceEndpointConfig bad_host = default_config();
    bad_host.host.clear();
    const ModelReadiness a = assess_model_readiness(bad_host);
    CHECK(!a.ready_to_connect);

    InferenceEndpointConfig bad_port = default_config();
    bad_port.port = 0;
    const ModelReadiness b = assess_model_readiness(bad_port);
    CHECK(!b.ready_to_connect);
}

}  // namespace
