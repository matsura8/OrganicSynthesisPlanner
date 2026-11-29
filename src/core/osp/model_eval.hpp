// Organic Synthesis Planner - offline inference evaluation, tuning-export
// staging and readiness checklist (OSP-MODEL-01).
// SPDX-License-Identifier: Apache-2.0
//
// Readiness layer over the local evidence-assistant adapter
// (osp/inference.hpp) for private inference now and fine-tuning later.
// Offline, CPU-only and deterministic by construction:
//
//   * The evaluation harness runs a synthetic low-risk suite through
//     injected test doubles only. It never constructs a live call, never
//     touches the network and never needs a GPU.
//   * The tuning exporter stages validated exchanges as JSONL for a FUTURE
//     operator-run fine-tune. It runs only while training stays disabled
//     (`fine_tuning_allowed == false`), exports only fully validated
//     exchanges whose cited sources permit training, and performs no
//     training itself.
//   * The readiness checklist is static: it reports the pinned ether0 Q6_K
//     profile, the operator prerequisites and the redacted endpoint label
//     (no host:port). It never probes the endpoint.
//
// All suite queries, canned answers, prompts and records are illustrative
// synthetic educational fixtures (Apache-2.0); no third-party chemistry,
// prices or literature are copied.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/inference.hpp"
#include "core/osp/retrieval.hpp"
#include "core/osp/route.hpp"  // TriValue

namespace osp {

// ---------- offline evaluation suite ----------

// What the harness expects one suite case to produce.
enum class ModelExpectation : std::uint8_t {
    OkValidated,    // status Ok and every claim validates
    OkUnvalidated,  // status Ok but at least one claim stays unvalidated
    Abstained,      // status Abstained (explicit model abstention)
    Refused,        // status Refused (pre-flight gate, model never called)
    Malformed,      // status Malformed (no CLAIM lines, no ABSTAIN line)
    OverBudget,     // status OverBudget (model never called)
    Unreachable,    // status Unreachable (double answered nullopt)
};

[[nodiscard]] constexpr std::string_view to_string(
    ModelExpectation e) noexcept {
    switch (e) {
        case ModelExpectation::OkValidated: return "ok-validated";
        case ModelExpectation::OkUnvalidated: return "ok-unvalidated";
        case ModelExpectation::Abstained: return "abstained";
        case ModelExpectation::Refused: return "refused";
        case ModelExpectation::Malformed: return "malformed";
        case ModelExpectation::OverBudget: return "over-budget";
        case ModelExpectation::Unreachable: return "unreachable";
    }
    return "invalid";
}

// One offline evaluation case. `canned_answer` is the test-double payload
// (nullopt models an unreachable endpoint); `known_source_ids` is the
// caller registry used for application-side validation after the exchange.
struct ModelEvalCase {
    std::string id;  // stable key, e.g. "eval-amide-cited"
    std::string query;
    std::vector<std::string> source_ids;  // sources offered to the assistant
    int max_tokens{256};
    std::optional<std::string> canned_answer;
    ModelExpectation expectation{ModelExpectation::OkValidated};
    std::vector<std::string> known_source_ids;
    std::string provenance;
};

struct ModelEvalSuite {
    std::string name;  // e.g. "model-eval-v1"
    std::string provenance;
    std::vector<ModelEvalCase> cases;  // suite order preserved
};

// Synthetic low-risk educational suite (10 cases): cited claims, explicit
// abstention, scope/empty/no-source refusals, uncited and unknown-source
// claims, malformed payload, over-budget and unreachable transports.
// Deterministic: same call => byte-identical content.
[[nodiscard]] ModelEvalSuite make_model_eval_suite();
[[nodiscard]] std::string_view model_eval_provenance() noexcept;

struct ModelEvalIssue {
    std::string case_id;
    std::string field;
    std::string message;
};

// Suite validation (pure, offline):
//   * suite name/provenance non-empty; case ids unique/non-empty;
//   * max_tokens > 0 except for OverBudget cases (which intentionally
//     violate the budget) - Refused cases keep a sane budget so the
//     refusal is attributable to the scope/source gate;
//   * Unreachable cases must carry a nullopt canned answer; Abstained
//     cases must carry an ABSTAIN line; Refused/OverBudget cases ignore
//     the canned payload (the model is never called);
//   * OkValidated/OkUnvalidated cases need non-empty source_ids and a
//     non-empty known registry; every case needs provenance.
// Empty result == valid.
[[nodiscard]] std::vector<ModelEvalIssue> validate_model_eval_suite(
    const ModelEvalSuite& suite);

// ---------- offline evaluation harness ----------

struct ModelCaseResult {
    std::string case_id;
    InferenceStatus status{InferenceStatus::Unreachable};
    InferenceStatus expected_status{InferenceStatus::Unreachable};
    ModelExpectation expectation{ModelExpectation::OkValidated};
    bool passed{false};
    bool model_called{false};  // false for pre-flight Refused/OverBudget
    std::size_t n_claims{0};
    std::size_t n_validated{0};
    bool all_validated{false};
    std::string detail;
};

struct ModelEvalReport {
    std::string suite_name;
    std::string provenance;
    std::string redacted_endpoint;  // privacy: model/profile, no host:port
    std::vector<ModelCaseResult> results;  // suite order
    int n_total{0};
    int n_passed{0};
    int n_refused{0};
    int n_abstained{0};
    int n_malformed{0};
    // Validated claims over total claims across Ok cases; unknown when no
    // Ok case produced a claim (never zero-filled).
    TriValue<double> citation_precision;
};

// Run the suite through per-case test doubles (one canned payload each)
// with application-side validation against each case's known registry.
// Scoring rule per expectation:
//   OkValidated   => status Ok AND all claims validated;
//   OkUnvalidated => status Ok AND at least one claim unvalidated;
//   Abstained     => status Abstained;
//   Refused       => status Refused AND the model was never called;
//   Malformed     => status Malformed;
//   OverBudget    => status OverBudget AND the model was never called;
//   Unreachable   => status Unreachable.
// Deterministic, offline, CPU-only. The harness builds its own doubles and
// accepts no injected transport, so a live call cannot reach it.
[[nodiscard]] ModelEvalReport run_model_eval(
    const ModelEvalSuite& suite, const InferenceEndpointConfig& config);

// Canonical length-prefixed digest over the report (suite name, per-case
// id/status/passed/claim counts, totals). Same report ==> identical
// digest; any scoring change ==> different digest.
[[nodiscard]] std::string model_eval_digest(const ModelEvalReport& report);

// Human-readable one-block rendering for the CLI receipt.
[[nodiscard]] std::string format_model_eval(const ModelEvalReport& report);

// ---------- licensed-index citation validation ----------

// Application-side validation gated on licensed retrieval permissions: a
// cited claim validates only when its source resolves in
// `known_source_ids` AND `check_operation(index, source, Quote)` is
// Permitted (quoting is the operation whose text the assistant
// reproduces). Unknown, unregistered or quote-denied sources never
// validate. Never infers truth from the model itself.
void validate_claims_against_index(
    InferenceResult& result,
    const std::vector<std::string>& known_source_ids,
    const RetrievalIndex& index);

// ---------- tuning-export staging (no training) ----------

// One staged tuning record: deterministic prompt + validated completion.
struct TuningRecord {
    std::string id;
    std::string prompt;
    std::string completion;
    std::vector<std::string> source_ids;
    std::string provenance;
};

struct TuningRecordIssue {
    std::string record_id;
    std::string field;
    std::string message;
};

// Record validation: id/prompt/completion/provenance non-empty, at least
// one source id, no empty source ids. Empty result == valid.
[[nodiscard]] std::vector<TuningRecordIssue> validate_tuning_record(
    const TuningRecord& record);

// One validated exchange offered for export.
struct TuningExchange {
    std::string id;  // export id, e.g. "tune-eval-amide-cited"
    InferenceRequest request;
    InferenceResult result;  // must already carry validate_claims state
};

struct TuningExportReport {
    std::string jsonl;  // one object per line, '\n'-terminated, deterministic
    int n_exported{0};
    int n_skipped{0};
    std::vector<std::string> skip_reasons;  // "<id>: <reason>", export order
    std::string provenance;
};

// Stage validated exchanges as JSONL for a FUTURE operator-run fine-tune.
// A row is exported only when ALL of these hold:
//   * the queue still forbids training (`config.fine_tuning_allowed` is
//     false - when true, every row is skipped: this staging-only exporter
//     refuses to run and a future reviewed training path must be used);
//   * `result.status` is Ok and `all_claims_validated()` is true;
//   * the rebuilt record passes `validate_tuning_record`;
//   * every cited source permits training in `index`
//     (`check_operation(..., Training) == Permitted`).
// Skipped rows carry explicit "<id>: <reason>" entries; nothing is dropped
// silently. Row order follows the input order; object keys are fixed
// (id, prompt, completion, sources, provenance) with deterministic JSON
// escaping. Performs no training, no I/O, no network.
[[nodiscard]] TuningExportReport export_tuning_jsonl(
    const std::vector<TuningExchange>& exchanges,
    const RetrievalIndex& index, const InferenceEndpointConfig& config);

[[nodiscard]] std::string_view tuning_export_provenance() noexcept;

// Rebuild the deterministic adapter prompt for a request (the same prompt
// `run_evidence_assist` sends to the transport), so tuning records carry
// the exact prompt the completion answers.
[[nodiscard]] std::string rebuild_adapter_prompt(const InferenceRequest& request);

// ---------- readiness checklist (static, never probes) ----------

struct ReadinessItem {
    std::string name;
    bool ready{false};
    std::string detail;
};

struct ModelReadiness {
    bool ready_to_connect{false};
    std::vector<ReadinessItem> items;  // fixed order, deterministic
    std::string smoke_command;   // operator copy-paste (local use only)
    std::string redacted_label;  // model/profile, no host:port
    std::string provenance;
};

// Static checklist for the pinned ether0 Q6_K profile: deterministic
// adapter + test doubles ready, endpoint private + configurable, tuning
// staging ready with training still disabled, live endpoint NOT probed
// (explicit gap for the operator). Never touches the network, the
// filesystem or a GPU: presence of the live server is an operator
// statement, not something this function can observe.
[[nodiscard]] ModelReadiness assess_model_readiness(
    const InferenceEndpointConfig& config);

// Human-readable rendering for the CLI receipt.
[[nodiscard]] std::string format_readiness(const ModelReadiness& readiness);

[[nodiscard]] std::string_view model_readiness_provenance() noexcept;

}  // namespace osp
