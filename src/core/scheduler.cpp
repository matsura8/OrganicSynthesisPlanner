// Organic Synthesis Planner - multicore compute scheduler implementation
// (OSP-BUILD-05, completed OSP-COMPUTE-01).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/scheduler.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace osp {

namespace {
// Default worker cap: keep at least one hardware thread free for the
// operator's desktop on the demo host, and never spawn more than this.
constexpr unsigned kMaxDefaultWorkers = 8;
}  // namespace

// ---------- default worker count ----------

unsigned default_worker_count() noexcept {
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 1;  // unknown: stay conservative, single worker
    if (hw > 2) --hw;     // leave one thread for the desktop/UI
    return std::min(hw, kMaxDefaultWorkers);
}

std::string_view worker_count_policy() noexcept {
    return "default workers = min(hardware_concurrency - 1, 8), floor 1; "
           "explicit worker counts are honoured verbatim";
}

// ---------- scheduler ----------

ComputeScheduler::ComputeScheduler(unsigned worker_count) {
    const unsigned n = worker_count == 0 ? 1 : worker_count;
    workers_.reserve(n);
    for (unsigned i = 0; i < n; ++i)
        workers_.emplace_back([this] { worker_loop(); });
}

ComputeScheduler::~ComputeScheduler() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        // Shutting down abandons queued work instead of running it all:
        // destruction must not block for the whole queue, and job bodies may
        // capture caller state that is already being torn down. Running jobs
        // are asked to stop and joined below.
        while (!queue_.empty()) {
            auto e = queue_.front();
            queue_.pop_front();
            e->cancel->store(true, std::memory_order_release);
            finish_locked(e, JobStatus::RejectedLimits, CalcResult{},
                          "scheduler shut down - not executed");
        }
        for (auto& e : all_)
            if (e->state == EntryState::Running)
                e->cancel->store(true, std::memory_order_release);
    }
    cv_work_.notify_all();
    for (auto& t : workers_)
        if (t.joinable()) t.join();
}

std::uint64_t ComputeScheduler::submit(ComputeJob job) {
    if (!job.body)
        throw std::invalid_argument("ComputeJob.body must be injected");
    auto e = std::make_shared<Entry>();
    std::lock_guard<std::mutex> lock(mutex_);
    e->id = next_id_++;
    e->job = std::move(job);
    e->cancel = std::make_shared<std::atomic<bool>>(false);
    e->outcome.job_id = e->id;
    e->outcome.request_id = e->job.request.request_id;
    e->outcome.engine = e->job.request.engine;
    if (e->job.time_limit.count() > 0) {
        e->has_deadline = true;
        e->deadline = std::chrono::steady_clock::now() + e->job.time_limit;
    }
    queue_.push_back(e);
    all_.push_back(e);
    cv_work_.notify_one();
    return e->id;  // read before moving the owning shared_ptr (use-after-move)
}

void ComputeScheduler::cancel(std::uint64_t job_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& e : all_) {
        if (e->id != job_id) continue;
        e->cancel->store(true, std::memory_order_release);
        if (e->state == EntryState::Queued) {
            // Never started: drop from the queue and record the rejection.
            queue_.erase(std::remove(queue_.begin(), queue_.end(), e),
                         queue_.end());
            finish_locked(e, JobStatus::RejectedLimits, CalcResult{},
                          "cancelled while queued - per-job limit: "
                          "not executed");
        }
        // Running: the body observes should_stop() and returns; the worker
        // records Cancelled. Done: nothing to do.
        return;
    }
}

void ComputeScheduler::wait_idle() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_idle_.wait(lock, [this] {
        return stop_ || (queue_.empty() &&
                         active_.load(std::memory_order_acquire) == 0);
    });
}

std::vector<JobOutcome> ComputeScheduler::outcomes() const {
    std::vector<JobOutcome> out;
    std::lock_guard<std::mutex> lock(mutex_);
    out.reserve(all_.size());
    for (const auto& e : all_)
        if (e->has_outcome) out.push_back(e->outcome);
    return out;
}

std::size_t ComputeScheduler::submitted_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return all_.size();
}

std::size_t ComputeScheduler::active_count() const {
    return active_.load(std::memory_order_acquire);
}

void ComputeScheduler::finish_locked(std::shared_ptr<Entry> e, JobStatus status,
                                     CalcResult res, std::string detail) {
    e->outcome.status = status;
    e->outcome.result = std::move(res);
    e->outcome.detail = std::move(detail);
    if (e->state == EntryState::Running) {
        auto now = std::chrono::steady_clock::now();
        std::chrono::duration<double> wall = now - e->started;
        e->outcome.wall_seconds = wall.count();
    }
    e->state = EntryState::Done;
    e->has_outcome = true;
    cv_idle_.notify_all();
    // A finished (or admission-rejected) job frees this worker; wake a
    // peer so queued entries keep draining even when bodies reject early.
    cv_work_.notify_all();
}

void ComputeScheduler::worker_loop() {
    for (;;) {
        std::shared_ptr<Entry> e;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_work_.wait(lock, [this] {
                return stop_ || !queue_.empty();
            });
            if (stop_ && queue_.empty()) return;
            if (queue_.empty()) continue;
            e = queue_.front();
            queue_.pop_front();
            // Admission check: per-job limits already breached -> the job
            // never runs and the next one is picked up immediately.
            if (e->cancel->load(std::memory_order_acquire)) {
                finish_locked(e, JobStatus::RejectedLimits, CalcResult{},
                              "cancelled before admission - per-job limit: "
                              "not executed");
                continue;
            }
            if (e->has_deadline &&
                std::chrono::steady_clock::now() >= e->deadline) {
                finish_locked(e, JobStatus::RejectedLimits, CalcResult{},
                              "deadline passed before admission - per-job "
                              "limit: not executed");
                continue;
            }
            e->state = EntryState::Running;
            e->started = std::chrono::steady_clock::now();
            // active_ counts jobs in flight so wait_idle() can observe
            // completion across all pool threads.
            active_.fetch_add(1, std::memory_order_acq_rel);
        }

        JobContext ctx;
        ctx.job_id = e->id;
        ctx.cancel = e->cancel;
        ctx.deadline = e->deadline;
        ctx.has_deadline = e->has_deadline;

        CalcResult res;
        bool threw = false;
        std::string throw_detail;
        try {
            res = e->job.body(e->job.request, ctx);
        } catch (const std::exception& ex) {
            threw = true;
            throw_detail = std::string("job body threw: ") + ex.what();
        } catch (...) {
            threw = true;
            throw_detail = "job body threw a non-standard exception";
        }

        // Decide the outcome without holding the mutex (pure inspection of
        // the body's payload and the cooperative stop flags), then record it
        // under the mutex together with the in-flight decrement. wait_idle()
        // observes queue_ + active_ under that same mutex, so it cannot
        // return before the outcome is visible (OSP-COMPUTE-01 hardening).
        JobStatus status = JobStatus::Failed;
        std::string detail;
        bool use_empty_result = false;
        if (threw) {
            status = JobStatus::ThrowFailed;
            detail = std::move(throw_detail);
            use_empty_result = true;
        } else if (res.request_id != e->job.request.request_id ||
                   res.engine != e->job.request.engine) {
            // Echo check: the payload must identify the job it belongs to.
            status = JobStatus::InvalidOutput;
            detail =
                "result did not echo request_id/engine - payload rejected, "
                "value not accepted";
        } else if (ctx.cancel_requested()) {
            // Cooperative limit observation (the body was told to stop).
            status = JobStatus::Cancelled;
            detail = "cancellation observed while running";
        } else if (ctx.deadline_passed()) {
            status = JobStatus::Timeout;
            detail = "deadline observed while running";
        } else if (res.status == CalcStatus::Completed) {
            // Trust gate (same semantics as run_calculation in
            // OSP-BUILD-04): a Completed payload with any unknown or
            // non-converged energy is downgraded.
            bool untrusted = false;
            for (const auto& en : res.energies) {
                if (!en.energy_kj_per_mol.known() ||
                    en.convergence != "scf-converged") {
                    untrusted = true;
                    break;
                }
            }
            if (untrusted) {
                status = JobStatus::InvalidOutput;
                detail =
                    "completed payload carried unknown or non-converged "
                    "energies - downgraded";
            } else {
                status = JobStatus::Completed;
                detail = "result validated";
            }
        } else {
            // Body reported an explicit non-completed state: keep it
            // distinct.
            status = JobStatus::Failed;
            switch (res.status) {
                case CalcStatus::EngineUnavailable:
                    detail = "body reported engine-unavailable";
                    break;
                case CalcStatus::Failed:
                    detail =
                        "body reported failure (non-convergence or error)";
                    break;
                case CalcStatus::Timeout:
                    detail = "body reported its own timeout";
                    break;
                case CalcStatus::InvalidOutput:
                    detail = "body reported invalid output";
                    break;
                default:
                    detail = "body reported a non-completed state";
                    break;
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_.fetch_sub(1, std::memory_order_acq_rel);
            if (use_empty_result) {
                finish_locked(e, status, CalcResult{}, std::move(detail));
            } else {
                finish_locked(e, status, std::move(res), std::move(detail));
            }
        }
    }
}

// ---------- CUDA capability detection ----------

bool cuda_support_compiled() noexcept {
#ifdef OSP_WITH_CUDA
    return true;
#else
    return false;
#endif
}

std::string_view cuda_support_detail() noexcept {
#ifdef OSP_WITH_CUDA
    return "CUDA runtime compiled in (OSP_WITH_CUDA=ON)";
#else
    return "CUDA runtime not compiled in (OSP_WITH_CUDA=OFF): capability "
           "detection runs through injected probes only";
#endif
}

CudaProbeReport probe_cuda(const CudaProbe& probe) {
    CudaProbeReport rep;
    rep.provenance = cuda_support_detail();
    if (!probe) {
        rep.availability = EngineAvailability::NotProbed;
        rep.detail = "no CUDA probe injected - state unknown, never assumed";
        return rep;
    }
    auto devices = probe();
    if (!devices) {
        rep.availability = EngineAvailability::ProbeFailed;
        rep.detail = "CUDA probe ran but the runtime did not answer";
        return rep;
    }
    if (devices->empty()) {
        rep.availability = EngineAvailability::NotInstalled;
        rep.detail = "CUDA probe answered with zero devices";
        return rep;
    }
    rep.availability = EngineAvailability::Available;
    rep.devices = std::move(*devices);
    rep.detail = std::to_string(rep.devices.size()) + " CUDA device(s) probed";
    return rep;
}

AccelerationDecision decide_acceleration(EngineKind engine,
                                         const CudaProbeReport& cuda) {
    AccelerationDecision d;
    d.engine = engine;
    d.mode = "cpu";
    switch (engine) {
        case EngineKind::Rdkit:
            d.reason = "no CUDA path defined for rdkit at this milestone";
            return d;
        case EngineKind::Tblite:
            d.reason = "no CUDA path defined for tblite at this milestone";
            return d;
        case EngineKind::Cp2k:
            d.reason = "no CUDA path defined for cp2k at this milestone";
            return d;
        case EngineKind::Psi4:
            d.reason = "no CUDA path defined for psi4 at this milestone";
            return d;
        case EngineKind::Pyscf:
            d.reason = "pyscf uses GPU4PySCF on runners that report a usable GPU";
            return d;
        case EngineKind::XtbProps:
            d.reason = "xtbprops runs xtb on the CPU of pool runners";
            return d;
        case EngineKind::PyscfProps:
            d.reason = "pyscfprops uses GPU4PySCF on runners that report a usable GPU";
            return d;
        case EngineKind::Xtb:
            break;
    }
    // xtb is the only engine with a CUDA path at this milestone.
    switch (cuda.availability) {
        case EngineAvailability::NotProbed:
            d.reason = "cuda-not-probed: no probe injected, CPU-only";
            return d;
        case EngineAvailability::ProbeFailed:
        case EngineAvailability::NotInstalled:
            d.reason = "cuda-unavailable: probe found no usable device, "
                       "CPU-only";
            return d;
        case EngineAvailability::Available:
            break;
    }
    for (const auto& dev : cuda.devices) {
        const int cap = dev.major * 10 + dev.minor;
        if (cap >= cuda_min_capability()) {
            d.cuda_allowed = true;
            d.mode = "cuda";
            d.reason = "xtb CUDA path allowed on probed device with compute "
                       "capability " + std::to_string(dev.major) + "." +
                       std::to_string(dev.minor);
            d.device_name = dev.name;
            return d;
        }
    }
    d.reason = "cuda-unavailable: no probed device meets the minimum compute "
               "capability (3.5), CPU-only";
    return d;
}

}  // namespace osp
