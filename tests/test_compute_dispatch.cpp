// Organic Synthesis Planner - OSP-COMPUTE-01 checks: capability discovery,
// first-principles batch dispatch, CPU fallback and deterministic validation.
// All geometries are allowlisted low-risk educational XYZ (H2O); all runner
// outputs are illustrative synthetic captured fixtures, never real engine
// results. Deterministic, offline, no processes spawned, no GPU required.
// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/osp/compute_dispatch.hpp"
#include "core/osp/external_compute.hpp"
#include "test_framework.hpp"

using namespace osp;
using namespace std::chrono_literals;

namespace {

// Synthetic captured-output runner: parses the illustrative H2O fixture
// matching the invocation engine. Offline, deterministic, fast.
ExternalRunner synthetic_h2o_runner() {
    return [](const RunnerInvocation& inv) -> ExternalResult {
        ExternalResult r;
        if (inv.engine == EngineKind::Xtb) {
            r = parse_xtb_output(captured_xtb_h2o_output(), inv.request_id);
        } else if (inv.engine == EngineKind::Cp2k) {
            r = parse_cp2k_output(captured_cp2k_h2o_output(), inv.request_id);
        } else if (inv.engine == EngineKind::Psi4) {
            r = parse_psi4_output(captured_psi4_h2o_output(), inv.request_id);
        } else {
            r.request_id = inv.request_id;
            r.engine = inv.engine;
            r.status = RunnerStatus::InvalidOutput;
            r.detail = "synthetic runner has no fixture for this engine";
            return r;
        }
        r.wall_seconds = 0.01;
        return r;
    };
}

CudaProbeReport capable_cuda_report() {
    CudaProbe probe = [] {
        std::vector<CudaDeviceInfo> v;
        v.push_back({0, "Demo GTX", 6, 1, 4ull << 30, 15, 1392000});
        return std::optional<std::vector<CudaDeviceInfo>>(v);
    };
    return probe_cuda(probe);
}

CudaProbeReport old_gpu_report() {
    CudaProbeReport rep;
    rep.availability = EngineAvailability::Available;
    rep.devices.push_back({0, "Ancient", 2, 1, 1ull << 30, 4, 400000});
    rep.detail = "1 CUDA device(s) probed";
    rep.provenance = "test:old-gpu";
    return rep;
}

CalcRequest make_calc_req(std::string id, EngineKind e) {
    CalcRequest r;
    r.request_id = std::move(id);
    r.engine = e;
    r.method = "gfn2";
    r.charge_spin = "0 / singlet";
    r.solvent_model = "gas";
    r.species_ids = {"bench-h2o"};
    return r;
}

EngineRun canned_calc_run() {
    return [](const CalcRequest& q) -> CalcResult {
        CalcResult r;
        r.request_id = q.request_id;
        r.engine = q.engine;
        r.status = CalcStatus::Completed;
        r.engine_version = "canned-1.0";
        CalcEnergy e;
        e.species_id = "bench-h2o";
        e.energy_kj_per_mol = TriValue<double>{-321.0, "test:canned"};
        e.convergence = "scf-converged";
        r.energies.push_back(e);
        return r;
    };
}

}  // namespace

TEST_CASE(compute_capabilities_discovery_is_explicit) {
    auto engine_probe = [](EngineKind k) -> std::optional<std::string> {
        if (k == EngineKind::Xtb)
            return std::optional<std::string>("6.7.0");
        return std::nullopt;
    };
    const auto caps =
        discover_compute_capabilities(engine_probe, CudaProbe{}, 0);
    CHECK(caps.engines.size() == 5u);
    CHECK(caps.engines[2].availability == EngineAvailability::Available);
    CHECK(caps.cuda.availability == EngineAvailability::NotProbed);
    CHECK(caps.worker_count >= 1u);
    CHECK(caps.worker_count <= 8u);
    CHECK(!caps.engine_provenance.empty());
    CHECK(!caps.cuda_provenance.empty());
    CHECK(!caps.worker_policy.empty());
    CHECK(std::string(compute_dispatch_provenance()).find("offline") !=
          std::string::npos);
    const std::string text = format_capabilities(caps);
    CHECK(text.find("xtb") != std::string::npos);
    CHECK(text.find("cuda") != std::string::npos);
    CHECK(text.find("workers") != std::string::npos);
}

TEST_CASE(compute_capabilities_empty_probes_never_assumed) {
    const auto caps =
        discover_compute_capabilities(EngineProbe{}, CudaProbe{}, 3);
    for (const auto& e : caps.engines)
        CHECK(e.availability == EngineAvailability::NotProbed);
    CHECK(caps.cuda.availability == EngineAvailability::NotProbed);
    CHECK(caps.worker_count == 3u);
    CHECK(caps.engine_provenance.find("NotProbed") != std::string::npos);
}

TEST_CASE(benchmark_tasks_are_allowlisted_and_valid) {
    const auto a = benchmark_external_tasks("build/osp-scratch");
    const auto b = benchmark_external_tasks("build/osp-scratch");
    CHECK(a.size() == 3u);
    CHECK(a[0].invocation.engine == EngineKind::Xtb);
    CHECK(a[1].invocation.engine == EngineKind::Cp2k);
    CHECK(a[2].invocation.engine == EngineKind::Psi4);
    // All three derive from the same allowlisted H2O geometry.
    CHECK(validate_xyz(benchmark_xyz_h2o()).empty());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].invocation.request_id == b[i].invocation.request_id);
        CHECK(a[i].species_id == "bench-h2o");
        CHECK(validate_invocation(a[i].invocation).empty());
    }
    // xtb stages the XYZ verbatim; cp2k/psi4 stage rendered input decks
    // embedding the same H2O atom records (decks are not valid XYZ).
    CHECK(a[0].invocation.input_name == "input.xyz");
    CHECK(a[0].invocation.input_text == benchmark_xyz_h2o());
    CHECK(validate_xyz(a[0].invocation.input_text).empty());
    CHECK(a[1].invocation.input_name == "cp2k.inp");
    CHECK(a[1].invocation.input_text.find("RUN_TYPE ENERGY") !=
          std::string::npos);
    CHECK(a[1].invocation.input_text.find("&COORD") != std::string::npos);
    CHECK(a[1].invocation.input_text.find("&KIND O") != std::string::npos);
    CHECK(a[1].invocation.input_text.find("B3LYP") != std::string::npos);
    CHECK(a[1].invocation.input_text.find("def2-SVP") != std::string::npos);
    CHECK(a[1].invocation.input_text.find("O 0.000000 0.000000 0.000000") !=
          std::string::npos);
    CHECK(!validate_xyz(a[1].invocation.input_text).empty());
    CHECK(a[2].invocation.input_name == "input.dat");
    CHECK(a[2].invocation.input_text.find("molecule") != std::string::npos);
    CHECK(a[2].invocation.input_text.find("sto-3g") != std::string::npos);
    CHECK(a[2].invocation.input_text.find("energy('scf')") !=
          std::string::npos);
    CHECK(a[2].invocation.input_text.find("O 0.000000 0.000000 0.000000") !=
          std::string::npos);
    CHECK(!validate_xyz(a[2].invocation.input_text).empty());
    CHECK(a[0].invocation.request_id == "bench-xtb-h2o-gfn2-v1");
    const auto tbl = benchmark_tblite_request("");
    CHECK(tbl.request_id == "bench-tblite-h2o-gfn2-v1");
    CHECK(tbl.engine == EngineKind::Tblite);
    CHECK(tbl.method == "gfn2");
    CHECK(tbl.charge_spin == "0 / singlet");
    CHECK(tbl.solvent_model == "gas");
    CHECK(tbl.species_ids.size() == 1u);
    CHECK(tbl.species_ids[0] == "bench-h2o");
    const auto tbl2 = benchmark_tblite_request("custom-id");
    CHECK(tbl2.request_id == "custom-id");
    CHECK(tbl2.engine == EngineKind::Tblite);
}

TEST_CASE(dispatch_external_batch_happy_path_with_acceleration) {
    const auto tasks = benchmark_external_tasks("build/osp-scratch");
    const auto cuda = capable_cuda_report();
    auto out = dispatch_external_batch(tasks, synthetic_h2o_runner(), cuda,
                                       2, 0ms);
    CHECK(out.size() == 3u);
    // Submission order preserved.
    CHECK(out[0].request_id == "bench-xtb-h2o-gfn2-v1");
    CHECK(out[1].request_id == "bench-cp2k-h2o-b3lyp-v1");
    CHECK(out[2].request_id == "bench-psi4-h2o-scf-v1");
    for (const auto& o : out) {
        CHECK(o.dispatched);
        CHECK(o.validation_issues.empty());
        CHECK(o.sched_status == JobStatus::Completed);
        CHECK(o.external.status == RunnerStatus::Completed);
        CHECK(o.calc.status == CalcStatus::Completed);
        CHECK(o.calc.energies.size() == 1u);
        CHECK(o.calc.energies[0].energy_kj_per_mol.known());
        CHECK(o.calc.energies[0].convergence == "scf-converged");
        CHECK(o.calc.energies[0].energy_kj_per_mol.source.find(
                  "converted:Hartree") != std::string::npos);
        CHECK(!o.detail.empty());
        CHECK(!format_external_outcome(o).empty());
    }
    // xtb is CUDA-capable on the demo GPU; cp2k/psi4 stay CPU-only.
    CHECK(out[0].acceleration.cuda_allowed);
    CHECK(out[0].acceleration.mode == "cuda");
    CHECK(out[0].acceleration.device_name == "Demo GTX");
    CHECK(!out[1].acceleration.cuda_allowed);
    CHECK(out[1].acceleration.mode == "cpu");
    CHECK(out[1].acceleration.reason.find("no CUDA path") !=
          std::string::npos);
    CHECK(!out[2].acceleration.cuda_allowed);
    // Energies are the synthetic Hartree fixtures converted to kJ/mol.
    CHECK(std::abs(*out[0].calc.energies[0].energy_kj_per_mol.value -
                   (-5.123456789012 * 2625.499639)) < 1e-3);
    CHECK(std::abs(*out[1].calc.energies[0].energy_kj_per_mol.value -
                   (-75.123456789012 * 2625.499639)) < 1e-2);
}

TEST_CASE(dispatch_external_batch_cpu_fallback_still_completes) {
    const auto tasks = benchmark_external_tasks("build/osp-scratch");
    // NotProbed CUDA: xtb falls back with an explicit reason.
    CudaProbeReport notprobed;
    auto out_np = dispatch_external_batch(tasks, synthetic_h2o_runner(),
                                          notprobed, 2, 0ms);
    CHECK(out_np[0].acceleration.mode == "cpu");
    CHECK(out_np[0].acceleration.reason.find("cuda-not-probed") !=
          std::string::npos);
    CHECK(out_np[0].sched_status == JobStatus::Completed);
    // Too-old GPU: same fallback, different reason, still completes.
    auto out_old = dispatch_external_batch(tasks, synthetic_h2o_runner(),
                                           old_gpu_report(), 2, 0ms);
    CHECK(!out_old[0].acceleration.cuda_allowed);
    CHECK(out_old[0].acceleration.reason.find(
              "minimum compute capability") != std::string::npos);
    CHECK(out_old[0].sched_status == JobStatus::Completed);
    CHECK(out_old[0].calc.energies[0].energy_kj_per_mol.known());
}

TEST_CASE(dispatch_external_batch_invalid_never_executes) {
    auto tasks = benchmark_external_tasks("build/osp-scratch");
    tasks[1].invocation.executable = "not-allowlisted";
    tasks[1].invocation.argv[0] = "not-allowlisted";
    bool called = false;
    ExternalRunner runner = [&](const RunnerInvocation& inv) {
        called = called || (inv.request_id == "bench-cp2k-h2o-b3lyp-v1");
        return synthetic_h2o_runner()(inv);
    };
    auto out = dispatch_external_batch(tasks, runner, capable_cuda_report(),
                                       2, 0ms);
    CHECK(out.size() == 3u);
    CHECK(out[0].dispatched);
    CHECK(out[0].sched_status == JobStatus::Completed);
    CHECK(!out[1].dispatched);
    CHECK(out[1].sched_status == JobStatus::InvalidOutput);
    CHECK(!out[1].validation_issues.empty());
    CHECK(out[1].external.status == RunnerStatus::InvalidOutput);
    CHECK(out[1].calc.status == CalcStatus::InvalidOutput);
    CHECK(out[1].calc.energies.empty());
    CHECK(out[1].detail.find("never executed") != std::string::npos);
    CHECK(out[2].dispatched);
    CHECK(!called);
}

TEST_CASE(dispatch_external_batch_offline_and_untrusted_explicit) {
    const auto tasks = benchmark_external_tasks("build/osp-scratch");
    // Empty runner: EngineUnavailable, never numbers.
    auto out_off =
        dispatch_external_batch(tasks, ExternalRunner{},
                                capable_cuda_report(), 2, 0ms);
    for (const auto& o : out_off) {
        CHECK(o.dispatched);
        CHECK(o.sched_status == JobStatus::Failed);
        CHECK(o.external.status == RunnerStatus::EngineUnavailable);
        CHECK(o.calc.status == CalcStatus::EngineUnavailable);
        CHECK(o.calc.energies.empty());
        CHECK(!o.detail.empty());
    }
    // Non-converged runner output: Failed, energy stays unknown.
    ExternalRunner nonconv = [](const RunnerInvocation& inv) {
        ExternalResult r = parse_xtb_output(
            captured_xtb_nonconverged_output(), inv.request_id);
        r.wall_seconds = 0.01;
        return r;
    };
    std::vector<ExternalTask> one{tasks[0]};
    auto out_nc = dispatch_external_batch(one, nonconv,
                                          capable_cuda_report(), 1, 0ms);
    CHECK(out_nc.size() == 1u);
    CHECK(out_nc[0].external.status == RunnerStatus::Failed);
    CHECK(out_nc[0].calc.status == CalcStatus::Failed);
    CHECK(out_nc[0].calc.energies.empty());
    CHECK(out_nc[0].sched_status == JobStatus::Failed);
    // Timeout overrun: downgraded to Timeout, energy dropped.
    ExternalRunner slow = [](const RunnerInvocation& inv) {
        ExternalResult r = parse_xtb_output(captured_xtb_h2o_output(),
                                            inv.request_id);
        r.wall_seconds = 5.0;
        return r;
    };
    std::vector<ExternalTask> one_timeout{tasks[0]};
    one_timeout[0].invocation.timeout_ms = 100;
    auto out_to = dispatch_external_batch(one_timeout, slow,
                                          capable_cuda_report(), 1, 0ms);
    CHECK(out_to[0].external.status == RunnerStatus::Timeout);
    CHECK(!out_to[0].external.energy.known());
    CHECK(out_to[0].calc.status == CalcStatus::Timeout);
}

TEST_CASE(dispatch_external_batch_deterministic_and_ordered) {
    const auto tasks = benchmark_external_tasks("build/osp-scratch");
    const auto cuda = capable_cuda_report();
    auto a = dispatch_external_batch(tasks, synthetic_h2o_runner(), cuda, 2,
                                     0ms);
    auto b = dispatch_external_batch(tasks, synthetic_h2o_runner(), cuda, 2,
                                     0ms);
    CHECK(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].request_id == b[i].request_id);
        CHECK(a[i].sched_status == b[i].sched_status);
        CHECK(a[i].external.status == b[i].external.status);
        CHECK(a[i].acceleration.mode == b[i].acceleration.mode);
        CHECK(a[i].acceleration.reason == b[i].acceleration.reason);
        if (a[i].calc.energies.empty()) {
            CHECK(b[i].calc.energies.empty());
        } else {
            CHECK(*a[i].calc.energies[0].energy_kj_per_mol.value ==
                  *b[i].calc.energies[0].energy_kj_per_mol.value);
        }
    }
    // Six tasks across workers: submission order still preserved.
    std::vector<ExternalTask> six;
    for (int i = 0; i < 6; ++i) {
        ExternalTask t = tasks[static_cast<std::size_t>(i) % tasks.size()];
        t.invocation.request_id += "-rep" + std::to_string(i);
        six.push_back(std::move(t));
    }
    auto out6 = dispatch_external_batch(six, synthetic_h2o_runner(), cuda,
                                        4, 0ms);
    CHECK(out6.size() == 6u);
    for (int i = 0; i < 6; ++i)
        CHECK(out6[static_cast<std::size_t>(i)].request_id ==
              six[static_cast<std::size_t>(i)].invocation.request_id);
    // Worker count 0 is clamped to 1 and still completes.
    auto out0 = dispatch_external_batch(tasks, synthetic_h2o_runner(), cuda,
                                        0, 0ms);
    CHECK(out0.size() == 3u);
    CHECK(out0[0].sched_status == JobStatus::Completed);
}

TEST_CASE(dispatch_calc_batch_tblite_and_xtb_with_fallback) {
    std::vector<CalcRequest> reqs;
    reqs.push_back(benchmark_tblite_request("calc-tblite-1"));
    reqs.push_back(make_calc_req("calc-xtb-1", EngineKind::Xtb));
    auto out = dispatch_calc_batch(reqs, canned_calc_run(),
                                   capable_cuda_report(), 2, 0ms);
    CHECK(out.size() == 2u);
    CHECK(out[0].request_id == "calc-tblite-1");
    CHECK(out[1].request_id == "calc-xtb-1");
    for (const auto& o : out) {
        CHECK(o.sched_status == JobStatus::Completed);
        CHECK(o.result.status == CalcStatus::Completed);
        CHECK(o.result.energies.size() == 1u);
        CHECK(o.result.energies[0].energy_kj_per_mol.known());
        CHECK(!format_calc_outcome(o).empty());
    }
    // tblite stays CPU-only; xtb uses CUDA on the capable device.
    CHECK(out[0].acceleration.mode == "cpu");
    CHECK(out[0].acceleration.reason.find("no CUDA path") !=
          std::string::npos);
    CHECK(out[1].acceleration.mode == "cuda");
    // CPU fallback with NotProbed CUDA still completes.
    CudaProbeReport notprobed;
    auto out_cpu =
        dispatch_calc_batch(reqs, canned_calc_run(), notprobed, 2, 0ms);
    CHECK(out_cpu[1].acceleration.mode == "cpu");
    CHECK(out_cpu[1].sched_status == JobStatus::Completed);
    // Empty run hook: EngineUnavailable stays explicit.
    auto out_off =
        dispatch_calc_batch(reqs, EngineRun{}, capable_cuda_report(), 2,
                            0ms);
    for (const auto& o : out_off) {
        CHECK(o.sched_status == JobStatus::Failed);
        CHECK(o.result.status == CalcStatus::EngineUnavailable);
    }
}

TEST_CASE(scheduler_wait_idle_is_deterministic_for_many_jobs) {
    // OSP-COMPUTE-01 hardening: wait_idle() returns only after every
    // outcome is recorded, even under concurrent outcomes() polling.
    ComputeScheduler sched(4);
    const int kJobs = 20;
    for (int i = 0; i < kJobs; ++i) {
        ComputeJob job;
        job.request = make_calc_req("many-" + std::to_string(i),
                                    EngineKind::Tblite);
        job.body = [](const CalcRequest& r, const JobContext&) {
            std::this_thread::sleep_for(1ms);
            CalcResult res;
            res.request_id = r.request_id;
            res.engine = r.engine;
            res.status = CalcStatus::Completed;
            res.engine_version = "canned-1.0";
            CalcEnergy e;
            e.species_id = "bench-h2o";
            e.energy_kj_per_mol = TriValue<double>{-1.0, "test:many"};
            e.convergence = "scf-converged";
            res.energies.push_back(e);
            return res;
        };
        sched.submit(std::move(job));
    }
    CHECK(sched.submitted_count() == static_cast<std::size_t>(kJobs));
    // Poll outcomes() concurrently: must never crash or exceed submissions.
    for (int i = 0; i < 50; ++i) {
        auto snap = sched.outcomes();
        CHECK(snap.size() <= static_cast<std::size_t>(kJobs));
        if (snap.size() == static_cast<std::size_t>(kJobs)) break;
        std::this_thread::sleep_for(1ms);
    }
    sched.wait_idle();
    CHECK(sched.active_count() == 0u);
    auto out = sched.outcomes();
    CHECK(out.size() == static_cast<std::size_t>(kJobs));
    for (int i = 0; i < kJobs; ++i) {
        CHECK(out[static_cast<std::size_t>(i)].request_id ==
              "many-" + std::to_string(i));
        CHECK(out[static_cast<std::size_t>(i)].status ==
              JobStatus::Completed);
    }
    // wait_idle() is idempotent.
    sched.wait_idle();
    CHECK(sched.outcomes().size() == static_cast<std::size_t>(kJobs));
}
