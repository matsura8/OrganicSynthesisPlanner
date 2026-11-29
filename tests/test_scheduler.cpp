// Organic Synthesis Planner - OSP-BUILD-05 checks: multicore scheduler,
// CUDA capability detection and CPU/CUDA engine decisions.
// OSP-COMPUTE-01: build-aware CUDA assertions (CPU-only vs native).
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <atomic>
#include <chrono>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "core/osp/cuda_probe.hpp"
#include "core/osp/scheduler.hpp"

using namespace osp;
using namespace std::chrono_literals;

namespace {

CalcRequest make_req(std::string id, EngineKind e = EngineKind::Tblite) {
    CalcRequest r;
    r.request_id = std::move(id);
    r.engine = e;
    r.method = "gfn2";
    r.charge_spin = "0 / singlet";
    r.solvent_model = "gas";
    r.species_ids = {"demo-mol-a", "demo-mol-b"};
    return r;
}

CalcResult good_result(const CalcRequest& req) {
    CalcResult res;
    res.request_id = req.request_id;
    res.engine = req.engine;
    res.status = CalcStatus::Completed;
    res.engine_version = "canned-1.0";
    CalcEnergy e;
    e.species_id = req.species_ids.empty() ? "demo-mol-a" : req.species_ids[0];
    e.energy_kj_per_mol = TriValue<double>{-123.5, "test:canned"};
    e.convergence = "scf-converged";
    res.energies.push_back(e);
    return res;
}

}  // namespace

TEST_CASE(scheduler_runs_jobs_in_parallel_and_reports_in_submission_order) {
    ComputeScheduler sched(4);
    CHECK_EQ(sched.worker_count(), 4u);
    // Two jobs that only finish once both are running: proves two workers
    // execute concurrently (loopback-isolated, no timing flakiness beyond a
    // bounded join).
    std::atomic<int> running{0};
    std::atomic<bool> both_seen{false};
    auto barrier_body = [&](const CalcRequest& req, const JobContext&) {
        ++running;
        for (int i = 0; i < 200 && running.load() < 2; ++i)
            std::this_thread::sleep_for(1ms);
        if (running.load() >= 2) both_seen = true;
        --running;
        return good_result(req);
    };
    for (int i = 0; i < 2; ++i) {
        ComputeJob job;
        job.request = make_req("par-" + std::to_string(i));
        job.body = barrier_body;
        sched.submit(std::move(job));
    }
    sched.wait_idle();
    CHECK(both_seen.load());
    auto out = sched.outcomes();
    CHECK_EQ(out.size(), 2u);
    // Submission order preserved regardless of completion order.
    CHECK_EQ(out[0].request_id, std::string("par-0"));
    CHECK_EQ(out[1].request_id, std::string("par-1"));
    CHECK(out[0].status == JobStatus::Completed);
    CHECK(out[1].status == JobStatus::Completed);
}

TEST_CASE(scheduler_validates_results_and_keeps_failures_explicit) {
    ComputeScheduler sched(2);
    // Good job.
    {
        ComputeJob job;
        job.request = make_req("ok-1");
        job.body = [](const CalcRequest& r, const JobContext&) {
            return good_result(r);
        };
        sched.submit(std::move(job));
    }
    // Completed but non-converged -> trust gate downgrades.
    {
        ComputeJob job;
        job.request = make_req("bad-conv");
        job.body = [](const CalcRequest& r, const JobContext&) {
            CalcResult res = good_result(r);
            res.energies[0].convergence = "not-converged";
            return res;
        };
        sched.submit(std::move(job));
    }
    // Completed but unknown energy -> downgraded too.
    {
        ComputeJob job;
        job.request = make_req("bad-unknown");
        job.body = [](const CalcRequest& r, const JobContext&) {
            CalcResult res = good_result(r);
            res.energies[0].energy_kj_per_mol =
                TriValue<double>{std::nullopt, "test:gap"};
            return res;
        };
        sched.submit(std::move(job));
    }
    // Payload that does not echo the request -> rejected.
    {
        ComputeJob job;
        job.request = make_req("bad-echo");
        job.body = [](const CalcRequest&, const JobContext&) {
            return good_result(make_req("someone-else"));
        };
        sched.submit(std::move(job));
    }
    // Explicit engine failure stays a distinct failure state.
    {
        ComputeJob job;
        job.request = make_req("fail-1");
        job.body = [](const CalcRequest& r, const JobContext&) {
            CalcResult res;
            res.request_id = r.request_id;
            res.engine = r.engine;
            res.status = CalcStatus::EngineUnavailable;
            res.detail = "no engine in isolated test";
            return res;
        };
        sched.submit(std::move(job));
    }
    // Throwing body is recorded, never swallowed.
    {
        ComputeJob job;
        job.request = make_req("throw-1");
        job.body = [](const CalcRequest&, const JobContext&) -> CalcResult {
            throw std::runtime_error("boom");
        };
        sched.submit(std::move(job));
    }
    sched.wait_idle();
    auto out = sched.outcomes();
    CHECK_EQ(out.size(), 6u);
    CHECK(out[0].status == JobStatus::Completed);
    CHECK(out[1].status == JobStatus::InvalidOutput);
    CHECK(out[2].status == JobStatus::InvalidOutput);
    CHECK(out[3].status == JobStatus::InvalidOutput);
    CHECK(out[4].status == JobStatus::Failed);
    CHECK(out[5].status == JobStatus::ThrowFailed);
    // Submission order intact:
    const std::vector<std::string> expect = {"ok-1", "bad-conv", "bad-unknown",
                                             "bad-echo", "fail-1", "throw-1"};
    for (std::size_t i = 0; i < expect.size(); ++i)
        CHECK_EQ(out[i].request_id, expect[i]);
    // Failure details are explicit, never empty.
    CHECK(!out[1].detail.empty());
    CHECK(!out[5].detail.empty());
}

TEST_CASE(scheduler_cancellation_rejects_queued_and_stops_running) {
    ComputeScheduler sched(1);  // one worker: the second job stays queued
    std::atomic<bool> first_started{false};
    std::atomic<bool> second_ran{false};

    ComputeJob j1;
    j1.request = make_req("run-1");
    j1.body = [&](const CalcRequest& r, const JobContext& ctx) {
        first_started = true;
        for (int i = 0; i < 400 && !ctx.should_stop(); ++i)
            std::this_thread::sleep_for(5ms);
        CalcResult res;
        res.request_id = r.request_id;
        res.engine = r.engine;
        res.status = ctx.cancel_requested() ? CalcStatus::Timeout
                                            : CalcStatus::Completed;
        if (res.status == CalcStatus::Completed) return good_result(r);
        res.detail = "observed cancellation";
        return res;
    };
    ComputeJob j2;
    j2.request = make_req("queued-2");
    j2.body = [&](const CalcRequest& r, const JobContext&) {
        second_ran = true;
        return good_result(r);
    };
    const auto id1 = sched.submit(std::move(j1));
    const auto id2 = sched.submit(std::move(j2));
    for (int i = 0; i < 400 && !first_started.load(); ++i)
        std::this_thread::sleep_for(5ms);
    CHECK(first_started.load());
    sched.cancel(id2);  // queued -> rejected without execution
    sched.cancel(id1);  // running -> body observes stop
    sched.wait_idle();
    CHECK(!second_ran.load());
    auto out = sched.outcomes();
    CHECK_EQ(out.size(), 2u);
    CHECK(out[0].status == JobStatus::Cancelled);
    CHECK(out[1].status == JobStatus::RejectedLimits);
}

TEST_CASE(scheduler_deadline_rejects_expired_before_admission) {
    ComputeScheduler sched(1);
    std::atomic<bool> blocker_started{false};
    ComputeJob blocker;
    blocker.request = make_req("blocker");
    blocker.body = [&](const CalcRequest& r, const JobContext&) {
        blocker_started = true;
        for (int i = 0; i < 400; ++i)
            std::this_thread::sleep_for(5ms);
        return good_result(r);
    };
    sched.submit(std::move(blocker));
    for (int i = 0; i < 400 && !blocker_started.load(); ++i)
        std::this_thread::sleep_for(5ms);
    ComputeJob late;
    late.request = make_req("late-1");
    late.time_limit = 10ms;  // will already be expired at admission
    late.body = [](const CalcRequest& r, const JobContext&) {
        return good_result(r);
    };
    sched.submit(std::move(late));
    std::this_thread::sleep_for(120ms);
    sched.wait_idle();
    auto out = sched.outcomes();
    CHECK_EQ(out.size(), 2u);
    CHECK(out[1].status == JobStatus::RejectedLimits);
    CHECK(out[1].detail.find("deadline") != std::string::npos);
}

TEST_CASE(scheduler_rejects_empty_body) {
    ComputeScheduler sched(1);
    bool threw = false;
    try {
        ComputeJob job;
        job.request = make_req("no-body");
        sched.submit(std::move(job));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE(default_worker_count_is_capped_and_reported) {
    const unsigned n = default_worker_count();
    CHECK(n >= 1u);
    CHECK(n <= 8u);
    CHECK(std::string(worker_count_policy()).find("hardware_concurrency") !=
          std::string::npos);
}

// ---------- CUDA capability detection ----------

TEST_CASE(cuda_probe_without_hook_is_not_probed) {
    auto rep = probe_cuda(CudaProbe{});
    CHECK(rep.availability == EngineAvailability::NotProbed);
    CHECK(rep.devices.empty());
    CHECK(rep.detail.find("never assumed") != std::string::npos);
    // Compiled state is explicit either way (build-aware for OSP-COMPUTE-01).
#ifdef OSP_WITH_CUDA
    CHECK(cuda_support_compiled());
    CHECK(std::string(cuda_support_detail()).find("OSP_WITH_CUDA=ON") !=
          std::string::npos);
#else
    CHECK(!cuda_support_compiled());  // default CPU-only build
    CHECK(std::string(cuda_support_detail()).find("OSP_WITH_CUDA=OFF") !=
          std::string::npos);
#endif
    CHECK(!cuda_support_detail().empty());
    CHECK(!std::string(native_cuda_probe_provenance()).empty());
}

TEST_CASE(native_cuda_probe_reports_honestly_without_throwing) {
    // The native hook must be safe to call on any host: CPU-only builds
    // return an empty hook (NotProbed), native builds query the runtime and
    // report Available / NotInstalled / ProbeFailed explicitly.
    CudaProbe native = native_cuda_probe();
#ifdef OSP_WITH_CUDA
    CHECK(cuda_support_compiled());
    CHECK(static_cast<bool>(native));
    auto rep = probe_cuda(native);
    CHECK(rep.availability == EngineAvailability::Available ||
          rep.availability == EngineAvailability::NotInstalled ||
          rep.availability == EngineAvailability::ProbeFailed);
    CHECK(!rep.detail.empty());
    CHECK(!rep.provenance.empty());
#else
    CHECK(!static_cast<bool>(native));
    auto rep = probe_cuda(native);
    CHECK(rep.availability == EngineAvailability::NotProbed);
#endif
}

TEST_CASE(cuda_probe_canned_devices_and_absent_runtime) {
    CudaProbe two_devices = [] {
        std::vector<CudaDeviceInfo> v;
        v.push_back({0, "Demo GTX", 6, 1, 4ull << 30, 15, 1392000});
        v.push_back({1, "Older GPU", 3, 0, 2ull << 30, 6, 900000});
        return std::optional<std::vector<CudaDeviceInfo>>(v);
    };
    auto rep = probe_cuda(two_devices);
    CHECK(rep.availability == EngineAvailability::Available);
    CHECK_EQ(rep.devices.size(), 2u);

    CudaProbe none = [] {
        return std::optional<std::vector<CudaDeviceInfo>>(
            std::vector<CudaDeviceInfo>{});
    };
    auto rep2 = probe_cuda(none);
    CHECK(rep2.availability == EngineAvailability::NotInstalled);

    CudaProbe dead = [] { return std::optional<std::vector<CudaDeviceInfo>>(); };
    auto rep3 = probe_cuda(dead);
    CHECK(rep3.availability == EngineAvailability::ProbeFailed);
}

TEST_CASE(cpu_cuda_decisions_are_explicit_per_engine) {
    CudaProbeReport avail;
    avail.availability = EngineAvailability::Available;
    avail.devices.push_back({0, "Demo GTX", 6, 1, 4ull << 30, 15, 1392000});

    auto xtb = decide_acceleration(EngineKind::Xtb, avail);
    CHECK(xtb.cuda_allowed);
    CHECK_EQ(xtb.mode, std::string("cuda"));
    CHECK_EQ(xtb.device_name, std::string("Demo GTX"));

    for (EngineKind e : {EngineKind::Rdkit, EngineKind::Tblite, EngineKind::Cp2k,
                         EngineKind::Psi4}) {
        auto d = decide_acceleration(e, avail);
        CHECK(!d.cuda_allowed);
        CHECK_EQ(d.mode, std::string("cpu"));
        CHECK(d.reason.find("no CUDA path") != std::string::npos);
    }

    CudaProbeReport notprobed;  // default: NotProbed
    auto x2 = decide_acceleration(EngineKind::Xtb, notprobed);
    CHECK(!x2.cuda_allowed);
    CHECK(x2.reason.find("cuda-not-probed") != std::string::npos);

    CudaProbeReport too_old;
    too_old.availability = EngineAvailability::Available;
    too_old.devices.push_back({0, "Ancient", 2, 1, 1ull << 30, 4, 400000});
    auto x3 = decide_acceleration(EngineKind::Xtb, too_old);
    CHECK(!x3.cuda_allowed);
    CHECK(x3.reason.find("minimum compute capability") != std::string::npos);
}

// Code review 2026-11-29: destroying the scheduler abandons queued jobs
// instead of running the whole queue.
TEST_CASE(scheduler_destructor_abandons_queued_jobs) {
    std::atomic<int> ran{0};
    std::atomic<bool> release{false};
    {
        ComputeScheduler sched(1);
        ComputeJob first;
        first.request = make_req("first");
        first.body = [&](const CalcRequest& r, const JobContext& ctx) {
            while (!release.load() && !ctx.cancel_requested())
                std::this_thread::sleep_for(1ms);
            ++ran;
            return good_result(r);
        };
        sched.submit(std::move(first));
        for (int i = 0; i < 5; ++i) {
            ComputeJob j;
            j.request = make_req("queued-" + std::to_string(i));
            j.body = [&](const CalcRequest& r, const JobContext&) {
                ++ran;
                return good_result(r);
            };
            sched.submit(std::move(j));
        }
        while (sched.active_count() == 0) std::this_thread::sleep_for(1ms);
    }  // destructor: cancels the running job, abandons the five queued ones
    CHECK_EQ(ran.load(), 1);
}
