// Organic Synthesis Planner - compute dispatch implementation
// (OSP-COMPUTE-01).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/compute_dispatch.hpp"

#include <mutex>
#include <sstream>
#include <utility>

namespace osp {

std::string_view compute_dispatch_provenance() noexcept {
    return "compute-dispatch OSP-COMPUTE-01: portable capability snapshot "
           "(injected engine/CUDA probes, explicit worker policy) + "
           "deterministic first-principles batch dispatch over the real "
           "multicore scheduler; offline by default, CPU fallback explicit, "
           "invalid tasks never execute, every number passes the external + "
           "scheduler trust gates";
}

ComputeCapabilities discover_compute_capabilities(
    const EngineProbe& engine_probe, const CudaProbe& cuda_probe,
    unsigned worker_override) {
    ComputeCapabilities caps;
    caps.engines = probe_engines(engine_probe);
    caps.cuda = probe_cuda(cuda_probe);
    caps.worker_count =
        worker_override == 0 ? default_worker_count() : worker_override;
    if (engine_probe) {
        caps.engine_provenance =
            "engines via injected EngineProbe (deterministic, offline)";
    } else {
        caps.engine_provenance =
            "no EngineProbe injected: engines NotProbed, never assumed "
            "(local PATH lookup available via probe_local_engines())";
    }
    caps.cuda_provenance = caps.cuda.provenance;
    caps.worker_policy = std::string(worker_count_policy());
    return caps;
}

std::string format_capabilities(const ComputeCapabilities& caps) {
    std::ostringstream os;
    os << "engines (" << caps.engine_provenance << "):";
    for (const auto& e : caps.engines) {
        os << "\n  " << to_string(e.kind) << ": "
           << to_string(e.availability);
        if (!e.version.empty()) os << " version=" << e.version;
        os << " (" << e.probe_detail << ")";
    }
    os << "\ncuda (" << caps.cuda_provenance << "): "
       << to_string(caps.cuda.availability) << " - " << caps.cuda.detail;
    for (const auto& d : caps.cuda.devices) {
        os << "\n  device " << d.index << " " << d.name << " cc=" << d.major
           << "." << d.minor << " mp=" << d.multiprocessors;
    }
    os << "\nworkers: " << caps.worker_count << " (" << caps.worker_policy
       << ")";
    return os.str();
}

std::string format_external_outcome(
    const ExternalDispatchOutcome& outcome) {
    std::ostringstream os;
    os << outcome.request_id << " [" << to_string(outcome.engine) << "] "
       << (outcome.dispatched ? "dispatched" : "not-dispatched") << " "
       << to_string(outcome.sched_status) << " mode="
       << outcome.acceleration.mode;
    if (!outcome.acceleration.device_name.empty())
        os << " device=" << outcome.acceleration.device_name;
    os << " runner=" << to_string(outcome.external.status) << " calc="
       << to_string(outcome.calc.status);
    if (outcome.calc.status == CalcStatus::Completed &&
        !outcome.calc.energies.empty() &&
        outcome.calc.energies.front().energy_kj_per_mol.known()) {
        os << " energy_kj=" << *outcome.calc.energies.front()
                                   .energy_kj_per_mol.value;
    }
    os << " (" << outcome.detail << ")";
    return os.str();
}

std::string format_calc_outcome(const CalcDispatchOutcome& outcome) {
    std::ostringstream os;
    os << outcome.request_id << " [" << to_string(outcome.engine) << "] "
       << to_string(outcome.sched_status) << " mode="
       << outcome.acceleration.mode << " calc="
       << to_string(outcome.result.status);
    if (outcome.result.status == CalcStatus::Completed &&
        !outcome.result.energies.empty() &&
        outcome.result.energies.front().energy_kj_per_mol.known()) {
        os << " energy_kj=" << *outcome.result.energies.front()
                                    .energy_kj_per_mol.value;
    }
    os << " (" << outcome.detail << ")";
    return os.str();
}

namespace {

// Thread-safe side channel for ExternalResults: each scheduled body writes
// exactly one slot (single writer per index), the dispatcher reads after
// wait_idle(). The mutex makes the handoff explicit.
struct ExternalSlots {
    explicit ExternalSlots(std::size_t n) : results(n), present(n, false) {}
    void store(std::size_t i, ExternalResult r) {
        std::lock_guard<std::mutex> lock(mutex);
        results[i] = std::move(r);
        present[i] = true;
    }
    ExternalResult load(std::size_t i) {
        std::lock_guard<std::mutex> lock(mutex);
        return results[i];
    }
    bool has(std::size_t i) {
        std::lock_guard<std::mutex> lock(mutex);
        return present[i];
    }
    std::mutex mutex;
    std::vector<ExternalResult> results;
    std::vector<bool> present;
};

}  // namespace

std::vector<ExternalDispatchOutcome> dispatch_external_batch(
    const std::vector<ExternalTask>& tasks, const ExternalRunner& runner,
    const CudaProbeReport& cuda, unsigned worker_count,
    std::chrono::milliseconds per_job_time_limit) {
    std::vector<ExternalDispatchOutcome> out;
    out.reserve(tasks.size());
    for (const auto& t : tasks) {
        ExternalDispatchOutcome o;
        o.request_id = t.invocation.request_id;
        o.engine = t.invocation.engine;
        o.acceleration = decide_acceleration(t.invocation.engine, cuda);
        out.push_back(std::move(o));
    }
    if (tasks.empty()) return out;

    // Validate first (deterministic, no execution). Invalid tasks never
    // reach the scheduler or the runner.
    std::vector<std::size_t> valid_indices;
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        const auto issues = validate_invocation(tasks[i].invocation);
        if (!issues.empty()) {
            out[i].dispatched = false;
            out[i].sched_status = JobStatus::InvalidOutput;
            out[i].validation_issues = issues;
            ExternalResult ext;
            ext.request_id = tasks[i].invocation.request_id;
            ext.engine = tasks[i].invocation.engine;
            ext.status = RunnerStatus::InvalidOutput;
            ext.convergence = ConvergenceState::Unknown;
            ext.units = is_supported_energy_unit(
                            tasks[i].invocation.expected_units)
                            ? tasks[i].invocation.expected_units
                            : "Hartree";
            std::string d = "invalid invocation (never executed): ";
            for (std::size_t k = 0; k < issues.size(); ++k) {
                if (k > 0) d += "; ";
                d += issues[k].field + ": " + issues[k].message;
            }
            ext.detail = d;
            out[i].external = ext;
            out[i].calc = to_calc_result(ext, tasks[i].species_id);
            out[i].detail = d + " | acceleration=" +
                            out[i].acceleration.mode + "(" +
                            out[i].acceleration.reason + ")";
            continue;
        }
        valid_indices.push_back(i);
    }
    if (valid_indices.empty()) return out;

    // slots outlives sched: job bodies write into it until the pool is joined.
    ExternalSlots slots(tasks.size());
    ComputeScheduler sched(worker_count == 0 ? 1u : worker_count);

    for (std::size_t vi = 0; vi < valid_indices.size(); ++vi) {
        const std::size_t i = valid_indices[vi];
        const RunnerInvocation inv = tasks[i].invocation;
        const std::string species = tasks[i].species_id;
        CalcRequest sched_req;
        sched_req.engine = inv.engine;
        sched_req.method = inv.method_label;
        sched_req.charge_spin = "external-invocation";
        sched_req.solvent_model = "external-invocation";
        sched_req.species_ids = {species};
        sched_req.request_id = inv.request_id;
        ComputeJob job;
        job.request = sched_req;
        job.time_limit = per_job_time_limit;
        job.body = [inv, species, &runner, &slots,
                    i](const CalcRequest&,
                       const JobContext&) -> CalcResult {
            ExternalResult ext = run_external(inv, runner);
            slots.store(i, ext);
            return to_calc_result(ext, species);
        };
        sched.submit(std::move(job));
    }
    sched.wait_idle();
    const auto sched_outcomes = sched.outcomes();
    // Scheduler outcomes are in submission order of the valid tasks.
    for (std::size_t vi = 0;
         vi < valid_indices.size() && vi < sched_outcomes.size(); ++vi) {
        const std::size_t i = valid_indices[vi];
        const auto& so = sched_outcomes[vi];
        out[i].dispatched = true;
        out[i].sched_status = so.status;
        out[i].calc = so.result;
        if (slots.has(i)) {
            out[i].external = slots.load(i);
        } else {
            // The body threw before storing: keep the gap explicit.
            ExternalResult ext;
            ext.request_id = tasks[i].invocation.request_id;
            ext.engine = tasks[i].invocation.engine;
            ext.status = RunnerStatus::InvalidOutput;
            ext.convergence = ConvergenceState::Unknown;
            ext.units = "Hartree";
            ext.detail =
                "job body threw before producing an external result "
                "(see scheduler detail)";
            out[i].external = ext;
        }
        out[i].detail = so.detail + " | acceleration=" +
                        out[i].acceleration.mode + "(" +
                        out[i].acceleration.reason + ")";
    }
    return out;
}

std::vector<CalcDispatchOutcome> dispatch_calc_batch(
    const std::vector<CalcRequest>& requests, const EngineRun& run,
    const CudaProbeReport& cuda, unsigned worker_count,
    std::chrono::milliseconds per_job_time_limit) {
    std::vector<CalcDispatchOutcome> out;
    out.reserve(requests.size());
    for (const auto& r : requests) {
        CalcDispatchOutcome o;
        o.request_id = r.request_id;
        o.engine = r.engine;
        o.acceleration = decide_acceleration(r.engine, cuda);
        out.push_back(std::move(o));
    }
    if (requests.empty()) return out;

    ComputeScheduler sched(worker_count == 0 ? 1u : worker_count);
    for (const auto& req : requests) {
        ComputeJob job;
        job.request = req;
        job.time_limit = per_job_time_limit;
        job.body = [&run](const CalcRequest& q,
                          const JobContext&) -> CalcResult {
            return run_calculation(q, run);
        };
        sched.submit(std::move(job));
    }
    sched.wait_idle();
    const auto sched_outcomes = sched.outcomes();
    for (std::size_t i = 0; i < out.size() && i < sched_outcomes.size();
         ++i) {
        out[i].sched_status = sched_outcomes[i].status;
        out[i].result = sched_outcomes[i].result;
        out[i].detail = sched_outcomes[i].detail + " | acceleration=" +
                        out[i].acceleration.mode + "(" +
                        out[i].acceleration.reason + ")";
    }
    return out;
}

std::vector<ExternalTask> benchmark_external_tasks(
    std::string_view scratch_root) {
    const std::string root =
        scratch_root.empty() ? "build/osp-scratch" : std::string(scratch_root);
    const std::string xyz = benchmark_xyz_h2o();
    std::vector<ExternalTask> tasks;

    XtbConfig xtb;
    xtb.method = "gfn2";
    xtb.charge = 0;
    xtb.spin_multiplicity = 1;
    xtb.solvent = "gas";
    xtb.xyz = xyz;
    xtb.species_id = "bench-h2o";
    xtb.request_id = "bench-xtb-h2o-gfn2-v1";
    xtb.timeout_ms = kDefaultRunnerTimeoutMs;
    xtb.scratch_root = root;
    tasks.push_back({xtb_to_invocation(xtb, "bench-xtb-h2o"), "bench-h2o"});

    Cp2kConfig cp2k;
    cp2k.functional = "B3LYP";
    cp2k.basis = "def2-SVP";
    cp2k.dispersion = "none";
    cp2k.solvent = "gas";
    cp2k.charge = 0;
    cp2k.spin_multiplicity = 1;
    cp2k.xyz = xyz;
    cp2k.species_id = "bench-h2o";
    cp2k.request_id = "bench-cp2k-h2o-b3lyp-v1";
    cp2k.timeout_ms = kDefaultRunnerTimeoutMs;
    cp2k.scratch_root = root;
    tasks.push_back({cp2k_to_invocation(cp2k, "bench-cp2k-h2o"), "bench-h2o"});

    Psi4Config psi4;
    psi4.method = "scf";
    psi4.basis = "sto-3g";
    psi4.charge = 0;
    psi4.spin_multiplicity = 1;
    psi4.xyz = xyz;
    psi4.species_id = "bench-h2o";
    psi4.request_id = "bench-psi4-h2o-scf-v1";
    psi4.timeout_ms = kDefaultRunnerTimeoutMs;
    psi4.scratch_root = root;
    tasks.push_back({psi4_to_invocation(psi4, "bench-psi4-h2o"), "bench-h2o"});

    return tasks;
}

CalcRequest benchmark_tblite_request(std::string_view request_id) {
    TbliteConfig cfg;
    cfg.method = "gfn2";
    cfg.charge = 0;
    cfg.spin_multiplicity = 1;
    cfg.solvent = "gas";
    cfg.xyz = benchmark_xyz_h2o();
    cfg.species_id = "bench-h2o";
    cfg.request_id = request_id.empty() ? "bench-tblite-h2o-gfn2-v1"
                                        : std::string(request_id);
    return tblite_to_calc_request(cfg);
}

}  // namespace osp
