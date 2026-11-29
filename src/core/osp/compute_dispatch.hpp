// Organic Synthesis Planner - compute capability discovery and
// first-principles task dispatch (OSP-COMPUTE-01).
// SPDX-License-Identifier: Apache-2.0
//
// Completes the multicore story: a portable host-capability snapshot plus a
// deterministic batch dispatcher for compatible first-principles tasks
// (xTB/CP2K/Psi4 runner invocations and tblite/CalcRequest calculations)
// over the real ComputeScheduler. Rules:
//
//  * Offline and portable by default: no process spawn, no network, no CUDA
//    linkage. Execution goes through the injected ExternalRunner / EngineRun
//    hooks; tests inject canned results, the CLI demo injects a synthetic
//    captured-output runner.
//  * Capability discovery is explicit: engines via the injected EngineProbe,
//    CUDA via the injected CudaProbe, workers via default_worker_count() or
//    an explicit override. Absent probes report NotProbed, never assumed.
//  * Graceful CPU fallback: every task records its AccelerationDecision
//    (decide_acceleration); a cuda-unavailable / not-probed / too-old GPU
//    falls back to CPU with an explicit reason and the batch still runs.
//  * Deterministic validation: invalid invocations never execute (runner
//    not called); every executed result passes the external trust gate
//    (finalize_external_result), the Calc conversion (to_calc_result) and
//    the scheduler echo + trust gate. Outcomes return in submission order.
//  * Benchmark inputs are allowlisted low-risk educational geometries only
//    (H2O here); captured-output runners in tests/CLI are illustrative
//    synthetic fixtures, never real predictions.
//
// CUDA execution at this milestone is decision-only: a qualifying xtb task
// records mode=cuda as an advisory for an out-of-core spawner, but the
// injected runner still executes (CPU in tests/CLI). Native CUDA runtime
// verification is separate (see docs/CUDA.md).
#pragma once

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/engine_adapters.hpp"
#include "core/osp/external_compute.hpp"
#include "core/osp/scheduler.hpp"

namespace osp {

// ---------- capability discovery ----------

// One portable host-capability snapshot: engine availability, CUDA
// devices and the scheduler pool size. All fields carry provenance.
struct ComputeCapabilities {
    std::vector<EngineStatus> engines;
    CudaProbeReport cuda;
    unsigned worker_count{1};
    std::string engine_provenance;
    std::string cuda_provenance;
    std::string worker_policy;
};

// Discover capabilities through injected hooks. worker_override == 0 means
// "use default_worker_count()"; any other value is honoured verbatim.
// Empty hooks report NotProbed explicitly (never assumed).
[[nodiscard]] ComputeCapabilities discover_compute_capabilities(
    const EngineProbe& engine_probe, const CudaProbe& cuda_probe,
    unsigned worker_override);

[[nodiscard]] std::string_view compute_dispatch_provenance() noexcept;

// Human-readable multi-line summary for CLI receipts. Deterministic field
// order: engines (rdkit, tblite, xtb, cp2k, psi4), CUDA, workers.
[[nodiscard]] std::string format_capabilities(
    const ComputeCapabilities& caps);

// ---------- external (runner) batch dispatch ----------

// One first-principles runner task: a validated RunnerInvocation plus the
// species label its converted CalcResult carries. species_id is
// caller-chosen (benchmark tasks use "bench-h2o").
struct ExternalTask {
    RunnerInvocation invocation;
    std::string species_id;
};

// One dispatched runner outcome, in submission order. dispatched == false
// means validation failed and the runner was never called.
struct ExternalDispatchOutcome {
    std::string request_id;
    EngineKind engine{EngineKind::Xtb};
    AccelerationDecision acceleration;
    ExternalResult external;
    CalcResult calc;
    JobStatus sched_status{JobStatus::RejectedLimits};
    std::string detail;
    bool dispatched{false};
    std::vector<ExternalIssue> validation_issues;
};

// Dispatch one batch of runner invocations over a ComputeScheduler pool.
// Guarantees:
//  * outcomes are in submission order, one per task;
//  * invalid invocations are reported with validation_issues and never
//    execute (runner not called);
//  * valid tasks record their AccelerationDecision (CPU fallback explicit)
//    and execute via run_external(invocation, runner) inside scheduler
//    bodies, then convert via to_calc_result(ext, species_id);
//  * an empty runner yields EngineUnavailable explicitly (never numbers);
//  * per_job_time_limit applies to every scheduled job (zero == none).
[[nodiscard]] std::vector<ExternalDispatchOutcome> dispatch_external_batch(
    const std::vector<ExternalTask>& tasks, const ExternalRunner& runner,
    const CudaProbeReport& cuda, unsigned worker_count,
    std::chrono::milliseconds per_job_time_limit);

[[nodiscard]] std::string format_external_outcome(
    const ExternalDispatchOutcome& outcome);

// ---------- CalcRequest batch dispatch (tblite + adapter seam) ----------

// One dispatched CalcRequest outcome, in submission order. Covers the
// library-only tblite path (TbliteConfig -> CalcRequest) and any other
// adapter-seam calculation through the same scheduler + acceleration
// + validation semantics as the runner batch.
struct CalcDispatchOutcome {
    std::string request_id;
    EngineKind engine{EngineKind::Tblite};
    AccelerationDecision acceleration;
    CalcResult result;
    JobStatus sched_status{JobStatus::RejectedLimits};
    std::string detail;
};

[[nodiscard]] std::vector<CalcDispatchOutcome> dispatch_calc_batch(
    const std::vector<CalcRequest>& requests, const EngineRun& run,
    const CudaProbeReport& cuda, unsigned worker_count,
    std::chrono::milliseconds per_job_time_limit);

[[nodiscard]] std::string format_calc_outcome(
    const CalcDispatchOutcome& outcome);

// ---------- allowlisted benchmark tasks ----------

// Deterministic H2O runner tasks for xtb, cp2k and psi4 (in that order)
// under scratch_root (empty means "build/osp-scratch"). All derive from
// the allowlisted illustrative H2O XYZ (species "bench-h2o", pinned
// request ids bench-*-h2o-*-v1, safe job keys bench-xtb/cp2k/psi4-h2o):
// the xtb task stages that XYZ verbatim (input.xyz), while the cp2k and
// psi4 tasks stage rendered input decks (cp2k.inp / input.dat) embedding
// the same H2O atom records. Only the xtb input_text is valid XYZ.
[[nodiscard]] std::vector<ExternalTask> benchmark_external_tasks(
    std::string_view scratch_root);

// Deterministic tblite H2O CalcRequest for the Calc batch path. An empty
// request_id selects the pinned "bench-tblite-h2o-gfn2-v1".
[[nodiscard]] CalcRequest benchmark_tblite_request(
    std::string_view request_id);

}  // namespace osp
