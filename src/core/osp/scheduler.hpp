// Organic Synthesis Planner - multicore compute scheduler (OSP-BUILD-05,
// completed OSP-COMPUTE-01).
// SPDX-License-Identifier: Apache-2.0
//
// In-process parallel scheduling of calculation jobs across worker threads.
// Design rules carried over from earlier milestones:
//  * The core performs no engine I/O itself: job bodies are injected
//    callables (tests inject canned bodies; the CLI injects a demo body that
//    routes through the OSP-BUILD-04 adapter seam).
//  * Unknown stays unknown: a job that fails, times out, is rejected by its
//    per-job limits, or whose result fails validation is reported with an
//    explicit status - never a zero-filled or silently retried number.
//  * Deterministic reporting: results are returned in submission order
//    regardless of the order worker threads finish them. wait_idle() returns
//    only after every submitted outcome is recorded (OSP-COMPUTE-01).
//  * Per-job limits (deadline, cancellation) are enforced cooperatively:
//    the job body receives a JobContext and must honour should_stop(); the
//    scheduler records the limit breach and stops waiting, it never kills a
//    running thread.
//  * Results are validated before acceptance: the result payload must echo
//    the job's request_id and engine, and a "completed" payload with any
//    non-converged or unknown energy is downgraded to invalid-output
//    (same trust gate as run_calculation in OSP-BUILD-04).
//  * Payloads are private: nothing the scheduler logs or returns echoes the
//    species ids beyond what the caller already holds.
//  * Thread safety (OSP-COMPUTE-01): submit/cancel/wait_idle/outcomes are
//    safe to call concurrently from any thread; every outcome mutation
//    happens under the scheduler mutex together with the in-flight count
//    update, so wait_idle() cannot observe completion before the outcome
//    is visible.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "core/osp/engine_adapters.hpp"
#include "core/osp/route.hpp"

namespace osp {

// ---------- job model ----------

// Explicit job outcome states. Failure states stay distinct so gaps are
// reportable and retry/fallback decisions are auditable.
enum class JobStatus : std::uint8_t {
    Completed,        // body finished and the result passed validation
    Failed,           // body reported failure (engine error, non-convergence)
    InvalidOutput,    // body completed but the payload failed validation
    RejectedLimits,   // never started: per-job limits already breached
                      // (deadline passed or cancelled while queued)
    Cancelled,        // cancellation observed while the body was running
    Timeout,          // deadline observed while the body was running
    ThrowFailed,      // body threw an exception (recorded, never swallowed)
};

[[nodiscard]] constexpr std::string_view to_string(JobStatus s) noexcept {
    switch (s) {
        case JobStatus::Completed:      return "completed";
        case JobStatus::Failed:         return "failed";
        case JobStatus::InvalidOutput:  return "invalid-output";
        case JobStatus::RejectedLimits: return "rejected-limits";
        case JobStatus::Cancelled:      return "cancelled";
        case JobStatus::Timeout:        return "timeout";
        case JobStatus::ThrowFailed:    return "throw-failed";
    }
    return "invalid";
}

// Cooperative cancellation/deadline view handed to a running job body.
// Bodies MUST poll should_stop() between units of work and return a
// Cancelled/Timeout CalcResult when it turns true.
struct JobContext {
    std::uint64_t job_id{0};
    std::shared_ptr<std::atomic<bool>> cancel;
    std::chrono::steady_clock::time_point deadline{};
    bool has_deadline{false};

    [[nodiscard]] bool cancel_requested() const noexcept {
        return cancel && cancel->load(std::memory_order_acquire);
    }
    [[nodiscard]] bool deadline_passed() const noexcept {
        return has_deadline && std::chrono::steady_clock::now() >= deadline;
    }
    [[nodiscard]] bool should_stop() const noexcept {
        return cancel_requested() || deadline_passed();
    }
};

// A calculation job submitted to the scheduler. The request carries the
// typed engine/method/species information; the body executes it (injected,
// never owned by the core).
struct ComputeJob {
    CalcRequest request;
    std::function<CalcResult(const CalcRequest&, const JobContext&)> body;
    // Per-job time limit (zero == no deadline). Cancellation is available
    // for every job through cancel(job_id); the deadline is the second
    // per-job limit and is enforced both at admission and cooperatively.
    std::chrono::milliseconds time_limit{};
};

// One job's recorded outcome, in submission order.
struct JobOutcome {
    std::uint64_t job_id{0};
    std::string request_id;
    EngineKind engine{EngineKind::Tblite};
    JobStatus status{JobStatus::RejectedLimits};
    CalcResult result;                 // payload when the body produced one
    std::string detail;                // explicit explanation for gaps
    double wall_seconds{0.0};          // measured, demo precision
};

// ---------- scheduler ----------

// Fixed-size thread pool over a FIFO job queue. Construct with an explicit
// worker count (0 is clamped to 1) so tests can pin parallelism.
class ComputeScheduler {
  public:
    explicit ComputeScheduler(unsigned worker_count);
    ~ComputeScheduler();

    ComputeScheduler(const ComputeScheduler&) = delete;
    ComputeScheduler& operator=(const ComputeScheduler&) = delete;

    // Submit one job; returns the scheduler-assigned job id used to
    // correlate outcomes and cancellation. Submission order is preserved in
    // the outcome list. Throws std::invalid_argument on an empty body.
    std::uint64_t submit(ComputeJob job);

    // Ask a submitted job to stop. If it has not started, it is recorded as
    // RejectedLimits (never executed). If running, its JobContext flips to
    // stop and the body is expected to observe it.
    void cancel(std::uint64_t job_id);

    // Block until every submitted job has an outcome. Idempotent.
    void wait_idle();

    // Outcomes for all finished jobs, in submission order.
    [[nodiscard]] std::vector<JobOutcome> outcomes() const;

    [[nodiscard]] unsigned worker_count() const noexcept {
        return static_cast<unsigned>(workers_.size());
    }
    [[nodiscard]] std::size_t submitted_count() const;
    [[nodiscard]] std::size_t active_count() const;

  private:
    enum class EntryState : std::uint8_t { Queued, Running, Done };

    struct Entry {
        std::uint64_t id{0};
        ComputeJob job;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::chrono::steady_clock::time_point deadline{};
        bool has_deadline{false};
        EntryState state{EntryState::Queued};
        std::chrono::steady_clock::time_point started{};
        JobOutcome outcome;
        bool has_outcome{false};
    };

    void worker_loop();
    void finish_locked(std::shared_ptr<Entry> e, JobStatus status,
                       CalcResult res, std::string detail);

    std::vector<std::thread> workers_;
    std::deque<std::shared_ptr<Entry>> queue_;
    std::vector<std::shared_ptr<Entry>> all_;  // submission order
    mutable std::mutex mutex_;
    std::condition_variable cv_work_;
    std::condition_variable cv_idle_;
    bool stop_{false};
    std::uint64_t next_id_{1};
    std::atomic<unsigned> active_{0};
};

// How many hardware threads the scheduler may use by default. Explicitly
// capped so the demo host stays responsive; the cap is reported, never
// silently applied.
[[nodiscard]] unsigned default_worker_count() noexcept;
[[nodiscard]] std::string_view worker_count_policy() noexcept;

// ---------- CUDA capability detection (optional, injected) ----------
// OSP-COMPUTE-01: the default build links no CUDA runtime and probes only
// through the injected CudaProbe hook (deterministic, offline). A native
// probe is available only when the project is configured with
// OSP_WITH_CUDA=ON and a CUDA Toolkit is found; see docs/CUDA.md and
// src/core/osp/cuda_probe.hpp. Capability checks and CPU fallback stay
// identical in both builds.

// Result of one CUDA device capability probe. Values are device facts
// (compute capability, memory, clocks) - never chemistry results.
struct CudaDeviceInfo {
    int index{0};
    std::string name;
    int major{0};                 // compute capability major
    int minor{0};                 // compute capability minor
    std::uint64_t total_memory_bytes{0};
    int multiprocessors{0};
    int clock_khz{0};
};

// Injectable probe hook: returns the device list when a CUDA runtime is
// present and answers, nullopt when absent/unresponsive. The default build
// links no CUDA runtime; tests inject canned device lists and the CLI
// reports the compiled state explicitly.
using CudaProbe = std::function<std::optional<std::vector<CudaDeviceInfo>>()>;

// Compiled-in CUDA support state of this build.
[[nodiscard]] bool cuda_support_compiled() noexcept;
[[nodiscard]] std::string_view cuda_support_detail() noexcept;

// Probe CUDA through an injected hook. Without a hook the state is
// NotProbed (never assumed). Deterministic device order as returned.
struct CudaProbeReport {
    EngineAvailability availability{EngineAvailability::NotProbed};
    std::vector<CudaDeviceInfo> devices;
    std::string detail;
    std::string provenance;       // states how the probe was performed
};

[[nodiscard]] CudaProbeReport probe_cuda(const CudaProbe& probe);

// Decide whether one engine may use CUDA acceleration on this host:
//  * engines that have no CUDA path at this milestone (rdkit, tblite, cp2k,
//    psi4) -> cpu-only with an explicit reason;
//  * xtb with a probed CUDA device of capability >= cuda_min_capability()
//    -> cuda-capable on the first qualifying device;
//  * absent/unresponsive probe -> cpu-only, reason "cuda-unavailable";
//  * NotProbed -> cpu-only, reason "cuda-not-probed" (never assumed).
struct AccelerationDecision {
    EngineKind engine{EngineKind::Tblite};
    bool cuda_allowed{false};
    std::string mode;             // "cpu" | "cuda"
    std::string reason;           // explicit, auditable
    std::string device_name;      // chosen device when cuda_allowed
};

[[nodiscard]] AccelerationDecision decide_acceleration(
    EngineKind engine, const CudaProbeReport& cuda);

// Minimum compute capability accepted for the CUDA path (demo policy,
// expressed as major*10+minor).
[[nodiscard]] constexpr int cuda_min_capability() noexcept { return 35; }

}  // namespace osp
