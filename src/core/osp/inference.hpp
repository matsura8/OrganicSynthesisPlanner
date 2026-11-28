// Organic Synthesis Planner - local evidence-assistant inference adapter (OSP-BUILD-06).
// SPDX-License-Identifier: Apache-2.0
//
// A structured, dependency-free seam between the planner and a private local
// evidence assistant (an "evidence assistant" / chemistry specialist served by
// llama.cpp). The adapter is deliberately transport-agnostic: the caller
// injects an `InferenceCall` (the real llama.cpp HTTP/completion call in
// production, a deterministic test double in tests). Nothing here performs
// network I/O, and nothing here makes a scientific claim.
//
// Design rules enforced by this module (PLAN.md roadmap item 5):
//   * Deterministic first draft: adapter tests use a test double, never a live
//     model, so the build and CTest pass fully offline with no GPU.
//   * The endpoint is private and configurable (never hard-coded, never probed
//     from elsewhere).
//   * The assistant's answer is NEVER trusted as chemistry. Every scientific
//     claim must be independently validated by the application against a
//     reviewed source ID before it is presented; an unvalidated claim is
//     reported as unvalidated, never as a prediction.
//   * Supported-chemistry scope is enforced: an out-of-scope query is refused
//     before the model is ever called.
//   * No fine-tuning / training / public publishing in this milestone.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osp {

// ---------- status ----------

// Outcome of one structured inference exchange. `Refused` means the request
// never reached the model because the application rejected it (out of scope,
// empty query, budget exceeded) - the assistant is not at fault and no claim
// was produced.
enum class InferenceStatus {
    Ok,           // structured answer accepted by the adapter (claims still
                  // subject to application-side validation)
    Unreachable,  // no callable endpoint (endpoint down / not configured)
    Malformed,    // endpoint answered but the payload was empty or unparseable
    Refused,      // application-level gate rejected the request pre-flight
    OverBudget,   // request would exceed the configured context/token budget
};

// Human-readable, stable status token for CLI/report output.
const char* to_string(InferenceStatus status);

// ---------- request / result ----------

// One evidence-assistant question. `source_ids` are the reviewed/synthetic
// source identifiers the caller is prepared to cite; the adapter requires at
// least one, so an answer can never float free of provenance.
struct InferenceRequest {
    std::string query;
    std::vector<std::string> source_ids;
    int max_tokens = 256;
};

// A single scientific claim extracted from the assistant answer. The adapter
// never decides truth; `validated` is set only by the application after it
// re-checks the claim against the cited source record.
struct InferenceClaim {
    std::string text;
    std::string source_id;  // empty => uncited, therefore never validated
    bool validated = false;
    std::string validation_note;
};

// Structured result of one exchange. `text` is the raw assistant answer kept
// for audit; `claims` is the parsed, per-claim view used for validation.
struct InferenceResult {
    InferenceStatus status = InferenceStatus::Unreachable;
    std::string text;
    std::string endpoint;      // the configured private endpoint label
    std::string provenance;    // dataset/adapter provenance label
    std::vector<InferenceClaim> claims;
    std::string note;          // adapter diagnostics (never a scientific claim)

    bool ok() const { return status == InferenceStatus::Ok; }

    // True only when every claim is cited AND application-validated. This is
    // the single gate the rest of the application must consult before
    // presenting anything as a scientific statement.
    bool all_claims_validated() const;

    // Claims that are still unvalidated (uncited or not yet checked).
    std::vector<InferenceClaim> unvalidated_claims() const;
};

// ---------- injected transport ----------

// The transport seam. Returns the assistant's raw answer, or std::nullopt when
// the endpoint is unavailable. The real implementation talks to the operator's
// private llama.cpp endpoint; tests inject `make_test_double`.
using InferenceCall = std::function<std::optional<std::string>(std::string_view prompt)>;

// ---------- configuration (private + configurable, per PLAN.md) ----------

// The operator workstation profile required for live inference. Defaults match
// PLAN.md item 5 exactly: ether0 Q6_K under llama.cpp, GPU layers auto, 16,384
// context, one slot, Flash Attention on, Q8_0 K/V cache. 32,768 context is a
// measured secondary benchmark profile, not the default.
struct InferenceEndpointConfig {
    std::string model = "ether0";
    std::string quantization = "Q6_K";
    std::string runtime = "llama.cpp";
    std::string host = "gpu-node";      // the workstation currently hosting the model
    int port = 8080;
    int n_gpu_layers = -1;          // -1 == auto (all layers offloaded)
    int context_size = 16384;       // primary profile
    int secondary_context_size = 32768;  // secondary benchmark only
    int slots = 1;                  // one slot
    bool flash_attention = true;
    std::string kv_cache_type = "q8_0";  // Q8_0 K/V cache
    bool fine_tuning_allowed = false;    // no training in this task

    // Endpoint label used in reports; kept configurable, never hard-probed.
    std::string endpoint_label() const;

    // Exact operator smoke test for this profile (documentation + CLI echo).
    std::string smoke_test_command() const;
};

// ---------- supported-chemistry scope gate ----------

// The curated families this milestone supports. Anything outside these is
// refused before the model is called, so the assistant cannot wander into
// chemistry the application cannot validate.
enum class ChemistryScope {
    Supported,
    OutOfScope,
    EmptyQuery,
};

ChemistryScope classify_scope(std::string_view query);

// ---------- adapter ----------

// Run one deterministic evidence-assist exchange. Order of operations (fixed,
// so tests are deterministic):
//   1. scope gate (EmptyQuery / OutOfScope -> Refused, model never called)
//   2. budget gate (max_tokens <= 0 or over context budget -> OverBudget)
//   3. transport (no callable -> Unreachable)
//   4. parse (empty/unparseable payload -> Malformed)
//   5. otherwise Ok with parsed claims, all initially unvalidated
InferenceResult run_evidence_assist(const InferenceRequest& request,
                                    const InferenceCall& call,
                                    const InferenceEndpointConfig& config);

// ---------- deterministic test double ----------

// A canned-answer double. `canned` is returned verbatim for every prompt; a
// nullopt double models an unreachable endpoint, an empty string models a
// malformed payload. Deterministic by construction: no clock, no RNG, no I/O.
InferenceCall make_test_double(std::optional<std::string> canned);

// Stable provenance label for this milestone's adapter evidence.
std::string_view inference_provenance();

// Parse the assistant's answer into claims. The wire format is intentionally
// strict and line-based so parsing is deterministic and auditable:
//   CLAIM: <text> | SOURCE: <source-id>
// Lines that do not match are ignored (and counted in `note`).
std::vector<InferenceClaim> parse_claims(std::string_view answer,
                                         const std::vector<std::string>& allowed_source_ids,
                                         std::string* note_out = nullptr);

// Application-side validation: a claim becomes validated only when its source
// id is one the caller actually holds (i.e. it was offered in the request and
// resolves in `known_source_ids`). Never infers truth from the model itself.
void validate_claims(InferenceResult& result,
                     const std::vector<std::string>& known_source_ids);

}  // namespace osp
