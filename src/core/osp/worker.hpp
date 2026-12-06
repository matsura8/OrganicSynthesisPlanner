// Organic Synthesis Planner - opt-in remote compute worker protocol
// (OSP-BUILD-05, hardened OSP-COMPUTE-02).
// SPDX-License-Identifier: Apache-2.0
//
// The roadmap's "independent opt-in C++ compute worker with typed jobs,
// authenticated transport, resource limits, retry and result-validation
// semantics". OSP-BUILD-05 implemented the PROTOCOL and an in-process
// loopback transport (the authorized isolated test environment): the same
// message types, authentication, leases, cancellation and result validation
// a socket transport carries, without opening any port by default.
// OSP-COMPUTE-02 adds bounded transport limits, a reviewed-calculation
// allowlist and resource caps to this same protocol, plus an opt-in
// localhost-only TCP transport (see osp/worker_net.hpp) carrying the exact
// same encoded messages. Nothing listens or connects unless the caller
// constructs a transport and a WorkerService explicitly.
//
// Rules:
//  * Opt-in: nothing listens or connects unless the caller constructs a
//    transport and a WorkerService explicitly.
//  * Typed messages: every message carries a MessageType and a payload
//    encoded with the core's compact line codec (base64url fields, '|'
//    separators). Unknown message types are rejected, never guessed.
//  * Authenticated: every client message carries a token; the service
//    checks it with a constant-time comparison and answers unauthorised
//    without touching the scheduler. The token is never echoed back.
//  * Bounded: every wire line, field, token and result is size-capped
//    (see kWorkerMax* below); oversize input is rejected, never truncated.
//  * Calculation payloads are private by default: the wire carries only
//    opaque payload_ref handles; the payload itself lives in a local
//    PayloadVault and never crosses the transport.
//  * Allowlisted calculations only: a claimed job's CalcRequest must pass
//    validate_worker_calc (reviewed engines, methods, solvents, charges and
//    low-risk educational species); otherwise the claim is denied with
//    policy-denied and the worker must not execute it.
//  * Per-job limits: deadline (milliseconds) travels with the job; the
//    service enforces it through the scheduler and the lease clock. The
//    service also caps tracked jobs (Config::max_jobs).
//  * Leases: a claimed job is leased for a bounded duration; the lease must
//    be renewed or the job returns to the queue (retry semantics), and a
//    result is only accepted from the current lease holder.
//  * Verified results: a submitted result must carry the current lease id
//    and passes the scheduler-side validation (echo + trust gate) before it
//    counts; otherwise it is rejected with an explicit reason.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/engine_adapters.hpp"
#include "core/osp/scheduler.hpp"

namespace osp {

// ---------- bounded-transport limits (OSP-COMPUTE-02) ----------
//
// Every wire line, field and tracked-job count is capped. Oversize input is
// rejected with an explicit reason, never truncated or silently dropped.
// The defaults are generous for the allowlisted educational workloads
// (H2/H2O/CH4 single points, demo molecules) and tight enough to bound
// memory on a localhost coordinator.
// OSP-COMPUTE-09: raised from 64 KiB / 8 KiB so a divided batch of 3D
// structures (xtbprops) and its per-atom results fit in one message.
inline constexpr std::size_t kWorkerMaxMessageBytes = 1024u * 1024u;
inline constexpr std::size_t kWorkerMaxFields = 16u;
inline constexpr std::size_t kWorkerMaxFieldBytes = 512u * 1024u;
inline constexpr std::size_t kWorkerMaxTokenBytes = 256u;
inline constexpr std::size_t kWorkerMaxClientIdBytes = 128u;
inline constexpr std::size_t kWorkerMaxJobIdBytes = 128u;
inline constexpr std::size_t kWorkerMaxPayloadRefBytes = 256u;
inline constexpr std::size_t kWorkerMaxEnergies = 32u;
inline constexpr std::size_t kWorkerMaxJobsDefault = 1024u;
inline constexpr long long kWorkerMaxDeadlineMs = 86400000LL;  // 24 h

// ---------- message model ----------

enum class MessageType : std::uint8_t {
    Hello,        // client handshake (token, client id)
    Submit,       // enqueue a typed job (payload by reference)
    Claim,        // worker asks for one available job
    Renew,        // renew the lease on a claimed job
    Cancel,       // client cancels a submitted job
    Status,       // client asks for one job's status
    Result,       // worker submits a result with its lease id
    Ack,          // service accepted a message
    Rejected,     // service refused a message (reason included)
    Clients,      // monitor asks for the connected-client roster (OSP-UI-01)
    Pair,         // runner asks to join without a token (OSP-COMPUTE-06)
    PairAdmin,    // admin approves/rejects requests, issues PINs, revokes
};

[[nodiscard]] constexpr std::string_view to_string(MessageType t) noexcept {
    switch (t) {
        case MessageType::Hello:   return "hello";
        case MessageType::Submit:  return "submit";
        case MessageType::Claim:   return "claim";
        case MessageType::Renew:   return "renew";
        case MessageType::Cancel:  return "cancel";
        case MessageType::Status:  return "status";
        case MessageType::Result:  return "result";
        case MessageType::Ack:     return "ack";
        case MessageType::Rejected: return "rejected";
        case MessageType::Clients: return "clients";
        case MessageType::Pair:    return "pair";
        case MessageType::PairAdmin: return "pair-admin";
    }
    return "invalid";
}

// Explicit rejection reasons - auditable, never a silent drop.
enum class RejectReason : std::uint8_t {
    UnknownMessageType,
    MalformedMessage,
    Unauthorised,
    UnknownJob,
    LeaseExpired,
    LeaseMismatch,
    PayloadMissing,
    ResultValidationFailed,
    DuplicateJobId,
    PolicyDenied,       // OSP-COMPUTE-02: calculation not allowlisted
    ResourceExhausted,  // OSP-COMPUTE-02: bounds / caps exceeded
};

[[nodiscard]] constexpr std::string_view to_string(RejectReason r) noexcept {
    switch (r) {
        case RejectReason::UnknownMessageType:      return "unknown-message-type";
        case RejectReason::MalformedMessage:        return "malformed-message";
        case RejectReason::Unauthorised:            return "unauthorised";
        case RejectReason::UnknownJob:              return "unknown-job";
        case RejectReason::LeaseExpired:            return "lease-expired";
        case RejectReason::LeaseMismatch:           return "lease-mismatch";
        case RejectReason::PayloadMissing:          return "payload-missing";
        case RejectReason::ResultValidationFailed:  return "result-validation-failed";
        case RejectReason::DuplicateJobId:          return "duplicate-job-id";
        case RejectReason::PolicyDenied:            return "policy-denied";
        case RejectReason::ResourceExhausted:       return "resource-exhausted";
    }
    return "invalid";
}

// One protocol message. `fields` carries the typed per-message content
// (job ids, lease ids, payload refs, status strings, reasons). CalcResult
// payloads ride in `result` for Result messages.
struct WorkerMessage {
    MessageType type{MessageType::Hello};
    std::string token;            // authentication token (never echoed)
    std::string client_id;        // worker/client identity label
    std::map<std::string, std::string> fields;
    std::optional<CalcResult> result;
};

// ---------- compact line codec ----------

// Encode/decode one message to a single line: base64url for every string
// field, '|' separators, so tokens and ids with arbitrary bytes survive.
// Decode returns nullopt on malformed input (never a partial guess).
[[nodiscard]] std::string encode_message(const WorkerMessage& msg);
[[nodiscard]] std::optional<WorkerMessage> decode_message(std::string_view line);
// Replies (roster, pool, jobs) carry many fields; requests stay capped at
// kWorkerMaxFields. Both are bounded by kWorkerMaxMessageBytes.
inline constexpr std::size_t kWorkerMaxReplyFields = 4096u;
[[nodiscard]] std::optional<WorkerMessage> decode_message(std::string_view line, std::size_t max_fields);

// ---------- connected-client roster (OSP-UI-01) ----------

// One client the coordinator has heard from recently. Identity is the
// self-declared client_id plus the peer address the TCP server observed
// (set by the server, never trusted from the wire). Role is derived from
// the messages seen: "worker" (claims/renews/results), "client" (submits,
// cancels, status) or "monitor" (only roster queries / hellos).
struct ConnectedClient {
    std::string client_id;
    std::string peer;              // "a.b.c.d" or "local" (in-process)
    std::string role;              // worker | client | monitor
    long long seconds_since_seen{0};
    std::uint64_t messages{0};
    std::uint64_t active_leases{0};
    std::uint64_t results_submitted{0};
    // OSP-COMPUTE-05: capabilities the client declared in its hello
    // ("key=value;..." - see core/osp/discovery.hpp), e.g. cuda=1.
    std::string capabilities;
};

// Hello field carrying a runner's capability string.
inline constexpr std::string_view kWorkerCapsField = "caps";

// A runner heard through local-network discovery (it may not have joined).
struct DiscoveredRunner {
    std::string runner_id;
    std::string address;        // sender IPv4 observed by the listener
    std::string capabilities;   // capability string from the announcement
    std::string joined;         // coordinator it reports working for
    long long seconds_since_seen{0};
};
// ---------- runner pairing (OSP-COMPUTE-06) ----------
//
// A runner without a token sends Pair (no token needed) with a random nonce:
//  * with a valid one-time PIN (fields["pin"]) it gets its own token at once;
//  * otherwise the request waits for approval. Both sides show the same
//    verification code (pairing_code(nonce)); an admin approves or rejects it
//    (PairAdmin, master token) and the runner's next Pair poll receives its
//    token. Per-runner tokens authenticate only their own client id, cannot
//    administer pairing, are stored hashed and can be revoked.
struct PendingPairing {
    std::string code;        // "K7F-2QX"
    std::string runner_id;
    std::string address;
    std::string capabilities;
    long long seconds_waiting{0};
};
struct PairedRunner {
    std::string runner_id;
    long long created_epoch{0};
};
// Verification code shown on the runner and in the GUI.
[[nodiscard]] std::string pairing_code(std::string_view nonce);
[[nodiscard]] std::vector<PendingPairing> decode_pending_reply(const WorkerMessage& reply);
[[nodiscard]] std::vector<PairedRunner> decode_paired_reply(const WorkerMessage& reply);
// Random token / nonce (alphanumeric, OS random source).
[[nodiscard]] std::string random_token(std::size_t length = 32);

// ---------- runner pool and proportional division (OSP-COMPUTE-07) ----------
//
// Active runners (role worker, seen in the last 30 s) form the pool. Each has
// a weight in items per minute: measured throughput (EWMA of claim->result
// seconds per species, times its parallel slots) once it has finished work,
// else its startup benchmark ("bench" capability) scaled by the pool's
// observed items-per-minute / bench ratio (or the raw benchmark when nothing
// has been measured yet). A Submit with fields["split"]="pool" divides the
// request's species across the runners that have the engine, proportional to
// weight (largest remainder), cuts each share into chunks (two per slot) and
// assigns them. Runners claim their own chunks first, then unassigned jobs,
// then other runners' queued chunks that have waited longer than
// Config::steal_after or whose runner went quiet (work stealing rebalances
// stragglers without overriding the proportional plan).
struct PoolMember {
    std::string runner_id;
    double weight{0.0};              // items/min (or benchmark units)
    std::string weight_source;       // "measured" | "benchmark"
    int slots{1};
    double bench{0.0};
    double seconds_per_item{0.0};    // measured, 0 = none yet
    long long items_done{0};
    int queued{0};                   // assigned chunks waiting
    int running{0};                  // leased chunks
    double share_pct{0.0};           // weight / pool total
};
struct BatchSummary {
    std::string batch_id;
    int parts{0};
    int done{0};
    int items{0};
    std::string plan;                // "gpu-node:12, runner-b:8, ..."
};
// OSP-COMPUTE-08: can a runner with this capability string execute jobs for
// `engine`? Its "jobs" list when present; older runners (no "jobs") run only
// xtb and tblite, and only when listed in "engines" (or no engines given).
[[nodiscard]] bool runner_can_run_engine(std::string_view caps_text, std::string_view engine);
// Largest-remainder division of n items by weight (non-negative weights).
[[nodiscard]] std::vector<int> proportional_split(int n, const std::vector<double>& weights);
[[nodiscard]] std::vector<PoolMember> decode_pool_reply(const WorkerMessage& reply);
[[nodiscard]] std::vector<BatchSummary> decode_batches_reply(const WorkerMessage& reply);

// Decode the "discovered.N" entries of a Clients Ack (empty when absent).
[[nodiscard]] std::vector<DiscoveredRunner> decode_discovered_reply(const WorkerMessage& reply);

// Wire field carrying the server-observed peer address. The TCP server
// overwrites it on every request so clients cannot spoof it.
inline constexpr std::string_view kWorkerPeerField = "_peer";

// Decode the roster from a Clients Ack (fields "count" + "client.N").
// Returns nullopt when the reply is not a well-formed roster.
[[nodiscard]] std::optional<std::vector<ConnectedClient>> decode_clients_reply(
    const WorkerMessage& reply);

// ---------- payload transfer (OSP-UI-02, opt-in) ----------
//
// By default payloads never leave the coordinator's vault. A coordinator
// started with Config::payload_transfer = true additionally
//  * accepts Submit messages that carry the job inline (fields["payload"])
//    instead of a pre-stored payload_ref - the request is allowlist-checked
//    before it is stored, and
//  * ships the request with every Claim ack (fields["payload"]) so a remote
//    worker without a shared vault can execute it. The worker re-checks the
//    allowlist locally before running anything.
// The encoding is the same base64url-per-field style as the rest of the
// codec; decode rejects anything malformed or oversize (4 KiB).
inline constexpr std::size_t kWorkerMaxPayloadBytes = 384u * 1024u;   // OSP-COMPUTE-09 (was 4 KiB)
// OSP-COMPUTE-09: xtbprops structures - at most this many atoms and bytes
// per XYZ block, and per-species result properties of at most this size.
inline constexpr std::size_t kWorkerMaxXyzAtoms = 200u;
inline constexpr std::size_t kWorkerMaxXyzBytes = 16u * 1024u;
inline constexpr std::size_t kWorkerMaxPropertiesBytes = 32u * 1024u;
[[nodiscard]] std::string encode_calc_request(const CalcRequest& request);
[[nodiscard]] std::optional<CalcRequest> decode_calc_request(
    std::string_view text);

// Coordinator-side job overview returned with the Clients roster
// (fields "job.N" = id, state, worker, result status).
struct JobSummary {
    std::string job_id;
    std::string state;       // waiting-payload|queued|leased|done|cancelled|expired
    std::string worker_id;   // current/last lease holder ("" if never claimed)
    std::string result_status;  // CalcStatus code when done, else ""
    std::string result_text;    // compact energy summary when done
};
[[nodiscard]] std::vector<JobSummary> decode_jobs_reply(const WorkerMessage& reply);

// ---------- payload vault (privacy by default) ----------

// Calculation payloads (species ids, method strings) stay in this vault;
// the wire only carries the opaque reference. The vault is process-local.
class PayloadVault {
  public:
    // Store one request under a caller-chosen id; returns the reference
    // handle placed on the wire. Re-storing the same id replaces it.
    std::string put(const std::string& job_key, CalcRequest request);
    [[nodiscard]] std::optional<CalcRequest> get(std::string_view payload_ref) const;
    [[nodiscard]] std::size_t size() const;
    void erase(std::string_view payload_ref);   // OSP-COMPUTE-09 retention

  private:
    mutable std::mutex mutex_;
    std::map<std::string, CalcRequest> by_ref_;
};

// ---------- lease model ----------

struct JobLease {
    std::string job_id;
    std::string lease_id;
    std::string worker_id;
    std::chrono::steady_clock::time_point expires{};

    [[nodiscard]] bool live(std::chrono::steady_clock::time_point now) const {
        return now < expires;
    }
};

// ---------- reviewed-calculation allowlist (OSP-COMPUTE-02) ----------
//
// The worker only runs allowlisted calculations through the reviewed
// adapter seams (run_calculation / run_external). The coordinator enforces
// the same policy at claim time so a non-allowlisted job is never handed
// out. Allowlists cover low-risk educational workloads only:
//
//  * engines: tblite, xtb, cp2k, psi4 (rdkit is a structure codec, not a
//    compute engine, and is denied here);
//  * methods: tblite/xtb gfn2|gfn1; cp2k B3LYP|PBE on def2-SVP|
//    DZVP-MOLOPT-SR-GTH with none|grimme-d3|grimme-d4 dispersion suffixes;
//    psi4 scf|b3lyp|mp2 on sto-3g|cc-pvdz|def2-svp;
//  * solvents: gas, alpb(water), cpcm(water) (either case for the prefix);
//  * charge/spin: "<charge> / <mult>" with charge in [-5,5] and mult in
//    singlet..quintet (the format_charge_spin vocabulary);
//  * species: demo-mol-a, demo-mol-b, or bench-<kebab> educational ids;
//  * request ids: 1-128 chars of [A-Za-z0-9-_.], non-empty.
//
// Empty issue list == allowlisted and runnable.
struct WorkerPolicyIssue {
    std::string field;
    std::string message;
};

[[nodiscard]] std::vector<EngineKind> worker_allowlisted_engines();
[[nodiscard]] bool worker_engine_allowlisted(EngineKind engine) noexcept;
[[nodiscard]] std::vector<std::string> worker_allowlisted_methods(
    EngineKind engine);
[[nodiscard]] bool worker_method_allowlisted(
    EngineKind engine, std::string_view method);
// OSP-COMPUTE-08: PySCF worker methods are "<method>/<basis>[/<dispersion>]",
// case-insensitive: method HF, MP2, CCSD or a functional (B3LYP, PBE, PBE0,
// TPSS, M06-2X, wB97X-V, r2SCAN, B97-D); basis STO-3G, 3-21G, 6-31G*,
// 6-31G**, 6-311G**, def2-SVP, def2-TZVP, cc-pVDZ, cc-pVTZ, aug-cc-pVDZ;
// dispersion d3bj or d4 (functionals only). Anything else is refused.
struct PyscfWorkerMethod {
    std::string method;       // "HF" | "MP2" | "CCSD" | "DFT"
    std::string xc;           // functional (DFT only), lower case
    std::string basis;        // lower case
    std::string dispersion;   // "" | "d3bj" | "d4"
    bool gradient{false};     // OSP-COMPUTE-10 pyscfprops "+grad": also the nuclear gradient
};
[[nodiscard]] std::optional<PyscfWorkerMethod> parse_pyscf_worker_method(std::string_view method);
// OSP-COMPUTE-10: pyscfprops methods: a PySCF worker method (HF or DFT only,
// no post-HF), optionally followed by "+grad" for the analytic gradient.
[[nodiscard]] std::optional<PyscfWorkerMethod> parse_pyscfprops_method(std::string_view method);
// OSP-COMPUTE-10: pyscfprops solvents: "gas" or "pcm(<name>)" for a fixed list
// of solvents. Returns "gas" or the solvent name; nullopt when not allowed.
[[nodiscard]] std::optional<std::string> pyscfprops_solvent(std::string_view solvent);
// OSP-COMPUTE-10: pyscfprops structures are limited to this many atoms (DFT cost).
inline constexpr std::size_t kWorkerMaxDftAtoms = 80u;
// OSP-COMPUTE-09: an XYZ block for xtbprops: atom count line (1..200), a
// printable comment line, then exactly that many "Element x y z" lines with
// allowed elements (H B C N O F Si P S Cl Br I) and finite coordinates within
// 1000 Angstrom. "" when valid, else the reason.
// extended_elements (pyscfprops): also Li, Na, K and Pd.
[[nodiscard]] std::string validate_worker_xyz(std::string_view xyz, bool extended_elements = false);
// xtbprops species labels: "m-" followed by 8..64 lowercase hex digits.
[[nodiscard]] bool worker_structure_label_ok(std::string_view label) noexcept;
// Encoded CalcResult (the wire form used in Result messages; also returned
// as the Status field "result_codec" for xtbprops jobs).
[[nodiscard]] std::string encode_calc_result(const CalcResult& result);
[[nodiscard]] std::optional<CalcResult> decode_calc_result(std::string_view text);
[[nodiscard]] std::vector<std::string> worker_allowlisted_solvents();
[[nodiscard]] bool worker_solvent_allowlisted(
    std::string_view solvent) noexcept;
[[nodiscard]] bool worker_charge_spin_allowlisted(
    std::string_view charge_spin) noexcept;
[[nodiscard]] bool worker_species_allowlisted(
    std::string_view species) noexcept;
[[nodiscard]] bool worker_request_id_wellformed(
    std::string_view request_id) noexcept;
[[nodiscard]] std::vector<WorkerPolicyIssue> validate_worker_calc(
    const CalcRequest& request);
[[nodiscard]] std::string_view worker_policy_provenance() noexcept;
[[nodiscard]] std::string_view worker_bounds_provenance() noexcept;

// ---------- service ----------

// The opt-in worker service: owns the scheduler, the vault and the lease
// bookkeeping, and answers protocol messages. Construct explicitly; nothing
// runs until a message arrives.
class WorkerService {
  public:
    struct Config {
        std::string auth_token;               // shared secret for clients
        std::chrono::milliseconds lease_duration{std::chrono::seconds(30)};
        unsigned workers{2};                  // scheduler pool size
        std::string service_name{"osp-worker"};
        std::size_t max_jobs{kWorkerMaxJobsDefault};  // tracked-job cap
        // OSP-COMPUTE-09: finished (done/cancelled) jobs are forgotten after
        // this long, and earlier, oldest first, when the tracked-job cap is
        // reached (never before min_retention, so results can be fetched).
        std::chrono::milliseconds finished_retention{std::chrono::minutes(60)};
        std::chrono::milliseconds min_retention{std::chrono::seconds(120)};
        // OSP-COMPUTE-09: a failed job is retried on a different runner,
        // up to this many attempts in total; a runner with at least
        // quarantine_failures failures among its last 10 results for an
        // engine gets no work for that engine for quarantine_for.
        int max_attempts{3};
        int quarantine_failures{5};
        std::chrono::milliseconds quarantine_for{std::chrono::minutes(10)};
        // OSP-UI-02: opt-in payload transfer for remote workers (see
        // encode_calc_request). Off by default: payloads stay in the vault.
        bool payload_transfer{false};
        // OSP-COMPUTE-06: runner pairing. Per-runner tokens are stored as
        // SHA-256 hashes in this file ("" = kept in memory only).
        std::string credentials_path;
        std::chrono::seconds pin_ttl{std::chrono::minutes(10)};
        int pin_max_attempts{5};
        std::chrono::seconds pair_request_ttl{std::chrono::minutes(15)};
        // OSP-COMPUTE-07: another runner's queued part may be taken over once
        // it has waited this long (or at once when its runner went quiet).
        std::chrono::milliseconds steal_after{std::chrono::seconds(15)};
    };

    WorkerService(Config cfg, PayloadVault& vault);

    // Handle one decoded message; returns the reply (Ack or Rejected, or a
    // data-carrying Ack for Claim/Status). The reply never contains the
    // token and never contains payload contents beyond ids.
    [[nodiscard]] WorkerMessage handle(const WorkerMessage& msg);

    // Convenience: register a job body for jobs submitted through this
    // service (the loopback demo injects an adapter-backed body; tests
    // inject canned bodies). Without a body, claimed jobs are executed by
    // the default body if one was set.
    using JobBodyFactory =
        std::function<std::function<CalcResult(const CalcRequest&,
                                               const JobContext&)>()>;
    void set_job_body_factory(JobBodyFactory factory);

    // Drive the internal scheduler to completion (used by the loopback
    // transport after jobs are submitted).
    void run_until_idle();

    // Current lease for a job, if any (inspection for tests/CLI receipts).
    [[nodiscard]] std::optional<JobLease> lease_for(std::string_view job_id) const;

    [[nodiscard]] std::string_view service_name() const { return cfg_.service_name; }

    // Clients heard from within `window` (OSP-UI-01), sorted by role then
    // id. Monitors are included so the roster is complete; callers that
    // count remote participants skip role == "monitor".
    [[nodiscard]] std::vector<ConnectedClient> connected_clients(
        std::chrono::seconds window = std::chrono::seconds(60)) const;

    // OSP-COMPUTE-05: record a runner announcement heard on the local
    // network; reported with the Clients roster ("discovered.N").
    void note_discovered(const std::string& runner_id, const std::string& address,
                         const std::string& capabilities, const std::string& joined);
    [[nodiscard]] std::vector<DiscoveredRunner> discovered_runners(
        std::chrono::seconds window = std::chrono::seconds(60)) const;

    // OSP-COMPUTE-07: the runner pool with weights (engine "" = all).
    [[nodiscard]] std::vector<PoolMember> pool(const std::string& engine = {}) const;

    // OSP-COMPUTE-06: pairing state (also reported with the Clients roster).
    [[nodiscard]] std::vector<PendingPairing> pending_pairings() const;
    [[nodiscard]] std::vector<PairedRunner> paired_runners() const;
    // Load per-runner credentials from Config::credentials_path (called by
    // the constructor; returns false if the file exists but is unreadable).
    bool load_credentials();

  private:
    enum class TrackedState : std::uint8_t {
        WaitingPayload,  // submitted, payload ref not yet resolvable
        Queued,          // payload resolved, waiting for a claim
        Leased,          // claimed by a worker, lease live
        Done,            // verified result accepted
        Cancelled,       // client cancelled
        Expired,         // lease expired, returned to queue (retryable)
    };

    struct TrackedJob {
        std::string job_id;                  // client-assigned id
        std::string payload_ref;
        std::optional<CalcRequest> request;  // resolved from vault
        TrackedState state{TrackedState::WaitingPayload};
        std::optional<JobLease> lease;
        int claim_count{0};                  // retry accounting
        std::optional<CalcResult> result;    // verified result when Done
        std::string detail;
        std::chrono::steady_clock::time_point submitted{};
        std::chrono::steady_clock::time_point deadline{};
        bool has_deadline{false};
        std::string last_worker;             // last lease holder (OSP-UI-02)
        // OSP-COMPUTE-07: pool division.
        std::string assigned_worker;         // planned runner ("" = anyone)
        std::string batch_id;
        int item_count{1};
        std::chrono::steady_clock::time_point claimed_at{};
        std::chrono::steady_clock::time_point finished{};   // OSP-COMPUTE-09
        std::vector<std::string> failed_on;                 // runners that failed it
    };
    // OSP-COMPUTE-09: forget finished jobs (see Config::finished_retention).
    void purge_finished_locked(std::size_t need_free);

    WorkerMessage ack(std::string_view client_id) const;
    WorkerMessage reject(std::string_view client_id, RejectReason reason,
                         std::string detail) const;
    bool authorised(const WorkerMessage& msg) const;
    [[nodiscard]] TrackedJob* find_locked(std::string_view job_id);
    void expire_leases_locked(std::chrono::steady_clock::time_point now);
    void note_client_locked(const WorkerMessage& msg);
    [[nodiscard]] std::vector<ConnectedClient> roster_locked(
        std::chrono::seconds window) const;

    struct ClientRecord {
        std::string peer;
        std::string role;
        std::chrono::steady_clock::time_point last_seen{};
        std::uint64_t messages{0};
        std::uint64_t results{0};
        std::string caps;
    };
    std::map<std::string, ClientRecord> clients_;  // keyed by client_id
    struct DiscoveredRecord {
        std::string address, caps, joined;
        std::chrono::steady_clock::time_point last_seen{};
    };
    std::map<std::string, DiscoveredRecord> discovered_;  // keyed by runner id
    [[nodiscard]] std::vector<DiscoveredRunner> discovered_locked(std::chrono::seconds window) const;
    struct Credential {
        std::string runner_id;
        std::string token_sha256;
        long long created_epoch{0};
    };
    struct PairRequest {
        std::string runner_id, address, caps, code;
        std::chrono::steady_clock::time_point created{};
        enum class State { Pending, Approved, Rejected } state{State::Pending};
        std::string token;  // issued token awaiting delivery
    };
    struct Pin {
        std::string code;
        std::chrono::steady_clock::time_point expires{};
        int attempts{0};
    };
    struct PoolStat {
        double ewma_seconds_per_item{0.0};   // 0 = no measurement yet
        long long items_done{0};
        std::vector<bool> recent;            // OSP-COMPUTE-09: last 10 results ok?
        std::chrono::steady_clock::time_point last_failure{};
    };
    [[nodiscard]] bool quarantined_locked(const std::string& runner, const std::string& engine) const;
    struct Batch {
        std::vector<std::string> parts;
        std::string plan;
        int items{0};
    };
    std::map<std::string, std::map<std::string, PoolStat>> pool_stats_;   // runner -> engine
    std::map<std::string, Batch> batches_;
    [[nodiscard]] std::vector<PoolMember> pool_locked(const std::string& engine) const;
    std::vector<Credential> credentials_;
    std::map<std::string, PairRequest> pair_requests_;  // keyed by nonce
    std::optional<Pin> pin_;
    WorkerMessage handle_pair_locked(const WorkerMessage& msg);
    WorkerMessage handle_pair_admin_locked(const WorkerMessage& msg);
    std::string issue_credential_locked(const std::string& runner_id);
    void save_credentials_locked() const;
    [[nodiscard]] bool master_token(const WorkerMessage& msg) const;

    Config cfg_;
    PayloadVault& vault_;
    ComputeScheduler scheduler_;
    JobBodyFactory body_factory_;
    mutable std::mutex mutex_;
    std::map<std::string, TrackedJob> jobs_;  // keyed by client job id
    std::uint64_t lease_counter_{0};
    std::uint64_t internal_counter_{0};
};

// ---------- loopback transport ----------

// In-process request/reply transport: the authorized isolated test
// environment for this milestone. No sockets, no ports, no firewall change.
// A later milestone swaps this for a TCP/TLS transport carrying the exact
// same encoded messages.
class LoopbackTransport {
  public:
    explicit LoopbackTransport(WorkerService& service) : service_(service) {}

    // Encode -> decode -> handle -> encode -> decode, exactly as a socket
    // round trip would. Returns the decoded reply.
    [[nodiscard]] WorkerMessage send(const WorkerMessage& msg);

    // Raw-line variant (exercises the codec on the wire path).
    [[nodiscard]] std::string send_line(std::string_view encoded);

  private:
    WorkerService& service_;
};

// ---------- client convenience ----------

// Small typed client over a transport: hides the message plumbing, keeps
// the token client-side. All operations are explicit calls; nothing runs
// in the background. The loopback constructor covers the in-process
// transport; the generic constructor covers any request/reply transport
// with the same semantics (notably the OSP-COMPUTE-02 localhost TCP
// transport), via a caller-supplied transact function.
class WorkerClient {
  public:
    WorkerClient(LoopbackTransport& transport, std::string token,
                 std::string client_id)
        : transport_(&transport), token_(std::move(token)),
          client_id_(std::move(client_id)) {}

    WorkerClient(std::function<WorkerMessage(const WorkerMessage&)> send_fn,
                 std::string token, std::string client_id)
        : transport_(nullptr), send_fn_(std::move(send_fn)),
          token_(std::move(token)), client_id_(std::move(client_id)) {}

    // Handshake; returns false on rejection (e.g. wrong token).
    bool hello();

    // Submit a job whose payload is already in the vault under `payload_ref`
    // (the vault lives beside the service; the client only names the ref).
    // `deadline_ms` is the per-job limit carried on the wire (0 = none).
    WorkerMessage submit(std::string job_id, std::string payload_ref,
                         long long deadline_ms);

    // OSP-UI-02: submit a job with its request inline (requires a
    // coordinator with payload_transfer enabled).
    WorkerMessage submit_inline(std::string job_id, const CalcRequest& request,
                                long long deadline_ms);
    // OSP-COMPUTE-07: divide the request's species across the runner pool.
    [[nodiscard]] WorkerMessage submit_divided(std::string batch_id, const CalcRequest& request,
                                               long long deadline_ms);

    // Claim one queued job (worker side). On ack, fields carry job_id,
    // payload_ref and lease_id.
    WorkerMessage claim();

    // Renew a lease.
    WorkerMessage renew(std::string job_id, std::string lease_id);

    // Submit a result; the service validates lease + payload before ack.
    WorkerMessage submit_result(std::string job_id, std::string lease_id,
                                const CalcResult& result);

    // Client-side cancellation.
    WorkerMessage cancel(std::string job_id);

    // Ask for one job's status (fields["state"], fields["Detail"] plus a
    // lowercase "detail" alias for OSP-BUILD-05 loopback clients).
    WorkerMessage status(std::string job_id);

    // Test-visible aliases (used by the auth check to inspect the raw
    // reply of a hello with a wrong token; hello() only returns bool).
    WorkerMessage base_for_test(MessageType type) const { return base(type); }
    WorkerMessage transact_for_test(WorkerMessage msg) const {
        return transact(std::move(msg));
    }

  private:
    WorkerMessage base(MessageType type) const;
    WorkerMessage transact(WorkerMessage msg) const;

    LoopbackTransport* transport_{nullptr};
    std::function<WorkerMessage(const WorkerMessage&)> send_fn_;
    std::string token_;
    std::string client_id_;
};

// Lease policy receipt for CLI output.
[[nodiscard]] std::string_view worker_protocol_provenance() noexcept;

}  // namespace osp
