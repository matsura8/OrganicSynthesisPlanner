// Organic Synthesis Planner - opt-in localhost TCP compute worker
// transport and worker agent (OSP-COMPUTE-02).
// SPDX-License-Identifier: Apache-2.0
//
// Portable C++ coordinator and opt-in worker client over hermetic
// localhost TCP. Carries the exact same typed WorkerMessage lines as the
// loopback transport (see osp/worker.hpp), with the same authentication,
// bounds, leases, cancellation, verified results and privacy defaults,
// plus:
//
//  * Opt-in only: nothing binds, listens or connects unless the caller
//    constructs a WorkerTcpServer / WorkerTcpTransport explicitly. There
//    is no autostart, no service installer and no public exposure.
//  * Localhost by default: the server binds 127.0.0.1 with an ephemeral
//    port (port 0); the client only connects to 127.0.0.1 or "localhost"
//    and refuses any other host without connecting.
//  * Remote is opt-in (OSP-UI-01): a server configured with an explicit
//    non-loopback bind_address (e.g. 0.0.0.0) accepts remote peers, and a
//    client configured with allow_remote=true connects to a named host.
//    The shared token still gates every message; there is no TLS, so use
//    remote mode only on a trusted LAN or through an SSH tunnel/VPN (see
//    docs/WORKER-NETWORK.md).
//  * Bounded: one request line + '\\n' per connection, replies are one
//    line + '\\n'; lines over kWorkerMaxMessageBytes are rejected with
//    resource-exhausted; recv/send timeouts bound every connection.
//  * Allowlisted execution only: WorkerAgent resolves each claimed
//    payload_ref against its local vault, enforces validate_worker_calc,
//    and executes solely through the injected reviewed adapter seam
//    (run_calculation). Non-allowlisted or locally-missing payloads are
//    never executed; the lease is left to expire for retry/accounting.
//  * CPU-only offline build: POSIX sockets on Linux/macOS, Winsock2 on
//    Windows (ws2_32, linked by src/core/CMakeLists.txt). No third-party
//    networking dependency.
//
// Hermetic acceptance tests live in tests/test_worker_net.cpp (localhost
// only, ephemeral ports, short timeouts, synthetic payloads).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "core/osp/engine_adapters.hpp"
#include "core/osp/worker.hpp"

namespace osp {

// ---------- localhost TCP client transport ----------

// One request/reply transact over a short-lived localhost TCP connection.
// Connects to 127.0.0.1:port (or "localhost", mapped to 127.0.0.1), sends
// one encoded line + '\\n', reads one reply line, closes. Every operation
// is explicit; nothing runs in the background and no state persists
// between calls.
class WorkerTcpTransport {
  public:
    struct Config {
        std::string host{"127.0.0.1"};  // 127.0.0.1 / localhost unless
                                        // allow_remote is set
        int port{0};                    // server's port (> 0)
        bool allow_remote{false};       // opt-in: connect to other hosts
        std::chrono::milliseconds io_timeout{std::chrono::seconds(5)};
        std::size_t max_line_bytes{kWorkerMaxMessageBytes};
    };

    explicit WorkerTcpTransport(Config cfg) : cfg_(std::move(cfg)) {}

    // Encode -> TCP round trip -> decode. On transport failure (refused
    // host, connect/recv/send error, timeout, oversize line, undecodable
    // reply) returns a Rejected message with an explicit transport detail
    // instead of throwing, so acceptance tests can assert the gap.
    [[nodiscard]] WorkerMessage send(const WorkerMessage& msg) const;

    // Raw-line variant (exercises the codec on the wire path). The caller
    // supplies the encoded line without '\\n'; the reply is the decoded
    // reply line without '\\n' (empty on transport failure - use send()
    // for failure details).
    [[nodiscard]] std::string send_line(std::string_view encoded) const;

    [[nodiscard]] const Config& config() const { return cfg_; }

  private:
    Config cfg_;
};

// ---------- localhost TCP coordinator server ----------

// Opt-in localhost coordinator: binds 127.0.0.1 with an ephemeral port,
// serves WorkerService::handle over short-lived connections (one request
// line per connection, sequential handling), and stops on request.
// Construct explicitly; nothing binds until start() and every socket
// closes on stop()/destruction.
class WorkerTcpServer {
  public:
    struct Config {
        std::chrono::milliseconds accept_poll{std::chrono::milliseconds(50)};
        std::chrono::milliseconds io_timeout{std::chrono::seconds(5)};
        std::size_t max_line_bytes{kWorkerMaxMessageBytes};
        // OSP-UI-01: IPv4 address to bind. Loopback by default; any other
        // address (e.g. "0.0.0.0") is the explicit opt-in for remote
        // peers. Port 0 picks an ephemeral port.
        std::string bind_address{"127.0.0.1"};
        int port{0};
    };

    // Two overloads instead of a defaulted Config argument: a default
    // argument of `Config{}` inside the enclosing class definition is
    // rejected by GCC ("default member initializer ... required before the
    // end of its enclosing class"). The single-argument form delegates to
    // the two-argument form with a default Config (defined in worker_net.cpp
    // where both classes are complete).
    WorkerTcpServer(WorkerService& service);
    WorkerTcpServer(WorkerService& service, Config cfg);
    ~WorkerTcpServer();

    WorkerTcpServer(const WorkerTcpServer&) = delete;
    WorkerTcpServer& operator=(const WorkerTcpServer&) = delete;

    // Bind 127.0.0.1:0, listen and start the accept thread. Returns true
    // on success; on failure returns false and records a human-readable
    // detail (never throws, never binds a non-loopback address).
    bool start();
    void stop();

    [[nodiscard]] bool running() const;
    // Actual ephemeral port (> 0 when running, 0 otherwise).
    [[nodiscard]] int port() const;
    [[nodiscard]] std::string address() const { return cfg_.bind_address; }
    // True when bound to a non-loopback address (remote peers accepted).
    [[nodiscard]] bool remote_enabled() const;
    [[nodiscard]] std::string last_error() const;

  private:
    void accept_loop();

    WorkerService& service_;
    Config cfg_;
    mutable std::mutex mutex_;
    std::thread accept_thread_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> running_{false};
    // Native listen handle: POSIX fd or Winsock SOCKET, stored portably.
    std::intptr_t listen_handle_{-1};
    int port_{0};
    std::string last_error_;
};

// ---------- opt-in worker agent ----------

// Executes claimed jobs through the reviewed adapter seam. The agent is a
// thin typed loop over a transact function (loopback or TCP): claim one
// job, resolve its payload_ref against the local vault, enforce the
// allowlist, run via run_calculation(req, run), submit the verified
// result. It never invents payloads, never bypasses the allowlist and
// never runs without an injected EngineRun hook.
class WorkerAgent {
  public:
    struct Outcome {
        bool had_work{false};       // a job was claimed (or denied)
        bool executed{false};       // the adapter actually ran
        bool result_accepted{false};  // the coordinator acked the result
        std::string job_id;
        std::string detail;  // explicit explanation for every path
    };

    // send_fn performs one request/reply transact (e.g. loopback
    // transport or TCP transport send). local_vault resolves payload_ref
    // handles on the worker side; run is the reviewed adapter seam.
    WorkerAgent(std::function<WorkerMessage(const WorkerMessage&)> send_fn,
                std::string token, std::string worker_id,
                PayloadVault& local_vault, EngineRun run);

    // One claim -> validate -> execute -> submit cycle. Returns
    // had_work=false only when the coordinator reports no available job.
    // Policy-denied, locally-missing and adapter-gap paths return
    // had_work=true with executed=false and an explicit detail; the lease
    // (if any) is left to expire so the coordinator can requeue/retry.
    [[nodiscard]] Outcome poll_once();

    // Repeated poll_once until no work remains or max_polls is reached.
    // Returns every per-poll outcome in order.
    [[nodiscard]] std::vector<Outcome> run_until_empty(int max_polls);

  private:
    WorkerMessage base(MessageType type) const;

    std::function<WorkerMessage(const WorkerMessage&)> send_fn_;
    std::string token_;
    std::string worker_id_;
    PayloadVault* vault_;
    EngineRun run_;
};

// OSP-UI-02: deterministic synthetic runner for demos and remote-worker
// smoke tests. Energies are a stable hash of method + species, labelled
// synthetic - never a chemistry result. Real engines plug in through the
// same EngineRun seam.
[[nodiscard]] EngineRun make_synthetic_engine_run();

// Provenance receipts for CLI/test output.
[[nodiscard]] std::string_view worker_net_provenance() noexcept;
[[nodiscard]] std::string_view worker_agent_provenance() noexcept;

}  // namespace osp
