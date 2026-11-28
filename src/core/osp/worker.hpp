// Organic Synthesis Planner - opt-in remote compute worker protocol
// (OSP-BUILD-05).
// SPDX-License-Identifier: Apache-2.0
//
// The roadmap's "independent opt-in C++ compute worker with typed jobs,
// authenticated transport, resource limits, retry and result-validation
// semantics". This milestone implements the PROTOCOL and an in-process
// loopback transport (the authorized isolated test environment): the same
// message types, authentication, leases, cancellation and result validation
// a later socket transport will carry, without opening any port by default.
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
//  * Calculation payloads are private by default: the wire carries only
//    opaque payload_ref handles; the payload itself lives in a local
//    PayloadVault and never crosses the transport.
//  * Per-job limits: deadline (milliseconds) travels with the job; the
//    service enforces it through the scheduler and the lease clock.
//  * Leases: a claimed job is leased for a bounded duration; the lease must
//    be renewed or the job returns to the queue (retry semantics), and a
//    result is only accepted from the current lease holder.
//  * Verified results: a submitted result must carry the current lease id
//    and passes the scheduler-side validation (echo + trust gate) before it
//    counts; otherwise it is rejected with an explicit reason.
#pragma once

#include <chrono>
#include <cstdint>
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
    };

    WorkerMessage ack(std::string_view client_id) const;
    WorkerMessage reject(std::string_view client_id, RejectReason reason,
                         std::string detail) const;
    bool authorised(const WorkerMessage& msg) const;
    [[nodiscard]] TrackedJob* find_locked(std::string_view job_id);
    void expire_leases_locked(std::chrono::steady_clock::time_point now);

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
// in the background.
class WorkerClient {
  public:
    WorkerClient(LoopbackTransport& transport, std::string token,
                 std::string client_id)
        : transport_(&transport), token_(std::move(token)),
          client_id_(std::move(client_id)) {}

    // Handshake; returns false on rejection (e.g. wrong token).
    bool hello();

    // Submit a job whose payload is already in the vault under `payload_ref`
    // (the vault lives beside the service; the client only names the ref).
    // `deadline_ms` is the per-job limit carried on the wire (0 = none).
    WorkerMessage submit(std::string job_id, std::string payload_ref,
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

    // Ask for one job's status (fields["state"], fields["detail"]).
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

    LoopbackTransport* transport_;
    std::string token_;
    std::string client_id_;
};

// Lease policy receipt for CLI output.
[[nodiscard]] std::string_view worker_protocol_provenance() noexcept;

}  // namespace osp
