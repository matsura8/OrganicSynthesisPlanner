// Organic Synthesis Planner - local evidence-assistant inference adapter
// (OSP-BUILD-06, hardened by OSP-MODEL-01).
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
//     from elsewhere). Host/port overrides come from the process environment
//     only; reports and exports use the redacted label (no host:port).
//   * The assistant's answer is NEVER trusted as chemistry. Every scientific
//     claim must be independently validated by the application against a
//     reviewed source ID before it is presented; an unvalidated claim is
//     reported as unvalidated, never as a prediction.
//   * Supported-chemistry scope is enforced: an out-of-scope query is refused
//     before the model is ever called.
//   * The assistant may explicitly abstain (`ABSTAIN: <reason>`); abstention
//     is a first-class outcome, distinct from malformed output.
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
    Abstained,    // the assistant explicitly declined (ABSTAIN line, no claims)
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
    std::string abstention_reason;  // non-empty only when status == Abstained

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
    std::string host = "localhost";      // the workstation currently hosting the model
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
//   4. abstention (ABSTAIN line(s) with no CLAIM lines -> Abstained)
//   5. parse (empty/unparseable payload -> Malformed)
//   6. otherwise Ok with parsed claims, all initially unvalidated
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

// ---------- model-side abstention (OSP-MODEL-01) ----------

// The assistant may explicitly decline to answer with a line:
//   ABSTAIN: <reason>
// Returns the trimmed reason of the first ABSTAIN line, or std::nullopt when
// the answer carries none. Case-insensitive marker, deterministic.
std::optional<std::string> parse_abstention(std::string_view answer);

// ---------- validated structured output (OSP-MODEL-01) ----------

// One strict schema problem. `line` is the 1-based physical line number, or
// 0 for answer-level problems (empty answer, mixed CLAIM + ABSTAIN).
struct StructuredIssue {
    int line{0};
    std::string field;
    std::string message;
};

// Strict schema check over the assistant answer. The lenient `parse_claims`
// path above stays the runtime parser (deterministic, auditable); this
// validator is the offline conformance gate used by evaluation and export.
// Rules:
//   * every non-blank line must be a CLAIM line or an ABSTAIN line;
//   * a CLAIM line needs non-empty text and `| SOURCE: <id>` with a
//     non-empty id that the caller offered (`allowed_source_ids`);
//   * duplicate (text, source) claims are rejected;
//   * an ABSTAIN line needs a non-empty reason;
//   * the answer must carry at least one CLAIM or ABSTAIN line, and must not
//     mix CLAIM and ABSTAIN lines.
// Empty result == conformant. Pure, offline, deterministic.
std::vector<StructuredIssue> validate_structured_answer(
    std::string_view answer,
    const std::vector<std::string>& allowed_source_ids);

// ---------- citation checks (OSP-MODEL-01) ----------

// Per-claim citation verdict against a registry of source ids the caller
// actually holds. `CitedKnown` is necessary but not sufficient for
// presentation: the application must still run `validate_claims` (or the
// licensed-index gate in osp/model_eval.hpp) before showing anything.
enum class CitationVerdict {
    CitedKnown,   // cited and resolvable in the caller's registry
    Uncited,      // no source id attached (never validated)
    UnknownSource,  // cites an id the caller does not hold
};

const char* to_string(CitationVerdict verdict);

struct CitationCheck {
    std::size_t claim_index{0};
    CitationVerdict verdict{CitationVerdict::Uncited};
    std::string source_id;
    std::string detail;
};

// One check per claim, in claim order. Pure, offline, deterministic.
std::vector<CitationCheck> check_citations(
    const std::vector<InferenceClaim>& claims,
    const std::vector<std::string>& known_source_ids);

// ---------- private endpoint configuration (OSP-MODEL-01) ----------

// Redacted endpoint label for reports, eval receipts and tuning exports:
// runtime/model/profile WITHOUT host:port, so the private endpoint address
// never leaves the operator workstation in a file.
std::string redacted_endpoint_label(const InferenceEndpointConfig& config);

// Environment snapshot for deterministic config overrides (pure, testable).
struct EndpointEnv {
    std::optional<std::string> host;       // OSP_INFERENCE_HOST
    std::optional<std::string> port_text;  // OSP_INFERENCE_PORT (decimal)
};

struct EndpointConfigIssue {
    std::string field;
    std::string message;
};

// Apply env overrides onto a config. Unset fields keep their defaults; an
// empty host or an invalid port (not decimal 1-65535) yields one issue and
// keeps the default. Pure, offline, deterministic.
std::vector<EndpointConfigIssue> apply_endpoint_env(
    InferenceEndpointConfig& config, const EndpointEnv& env);

// Read OSP_INFERENCE_HOST / OSP_INFERENCE_PORT from the process environment
// and apply them via `apply_endpoint_env`. Reads the environment only: never
// probes the network, never touches the filesystem. Endpoint files and env
// exports stay outside Git (see .gitignore).
std::vector<EndpointConfigIssue> load_private_endpoint_config(
    InferenceEndpointConfig& config);

// ---------- richer deterministic test doubles (OSP-MODEL-01) ----------

// Scripted double: the i-th call (0-based) returns script[i]; calls past the
// end repeat the last entry. An empty script behaves like nullopt
// (unreachable) for every call. Copies share the call position, so the
// sequence is deterministic under copies; single-threaded use only.
InferenceCall make_scripted_double(
    std::vector<std::optional<std::string>> script);

// Abstaining double: every prompt yields "ABSTAIN: <reason>".
InferenceCall make_abstaining_double(std::string reason);

// Prompt recorder for doubles: the returned call delegates to `inner` while
// appending every prompt to `prompts`. The caller keeps `prompts` alive for
// the whole exchange. Used to prove pre-flight gates never call the model.
InferenceCall make_recording_double(InferenceCall inner,
                                    std::vector<std::string>& prompts);

}  // namespace osp
