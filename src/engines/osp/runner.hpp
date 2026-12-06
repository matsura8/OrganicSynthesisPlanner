// Organic Synthesis Planner - compute runner (OSP-COMPUTE-05).
// SPDX-License-Identifier: Apache-2.0
//
// `osp_cli --runner` is the long-running worker that runs on every linked
// computer (natively or in the Docker image under docker/runner). It
//
//  * detects what the computer can do - CPU count, NVIDIA CUDA GPUs (via
//    nvidia-smi: name, compute capability, memory), the engines installed
//    (xtb, tblite, PySCF, GPU4PySCF) and whether it runs in a container;
//  * announces itself on the local network (core/osp/discovery.hpp) so the
//    coordinator lists it with CUDA marked, even before it joins;
//  * joins the coordinator given with --server, or the first one whose
//    beacon it hears, sending its capabilities with every hello;
//  * claims and runs allowlisted jobs (xtb and tblite single points) and
//    returns verified results; falls back to discovery when the
//    coordinator goes away.
//
// The join token comes from OSP_WORKER_TOKEN or a file
// (OSP_WORKER_TOKEN_FILE / --token-file, e.g. a Docker secret). Without one
// the runner pairs (OSP-COMPUTE-06): it shows a verification code and waits
// for Accept in the coordinator's Servers tab, or uses a one-time PIN, then
// saves its own token (owner-only file). Tokens are never announced or logged.
#pragma once

#include <chrono>
#include <cstdlib>
#include <thread>
#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "core/osp/discovery.hpp"
#include "core/osp/engine_adapters.hpp"
#include "engines/osp/research_engines.hpp"
#include "engines/osp/xtb_runner.hpp"

namespace osp {

struct GpuInfo {
    std::string name;
    std::string compute_capability;  // "8.6"
    long long memory_mib{0};
    long long free_mib{-1};   // -1 = unknown
};

// NVIDIA GPUs from `nvidia-smi` (empty when there is none or no driver).
[[nodiscard]] std::vector<GpuInfo> query_nvidia_gpus(const std::string& scratch_root = {});
// Path of nvidia-smi if present.
[[nodiscard]] std::optional<std::string> locate_nvidia_smi();

struct RunnerProbeOptions {
    std::string xtb_path;        // resolved paths ("" = not available)
    std::string tblite_path;
    std::string pyscf_python;
    std::string pyscf_runner;
    std::string scratch_root;
    std::string version{"osp-runner-1"};
};

// host, os, cpus, cuda, gpus, driver, engines, container, version
// (run_runner adds slots, bench and jobs).
[[nodiscard]] CapabilityMap detect_runner_capabilities(const RunnerProbeOptions& opt);

// Worker jobs for engine tblite (allowlisted methods gfn1/gfn2, gas or
// ALPB(water)) as single points at the built-in reference geometries.
[[nodiscard]] EngineRun make_tblite_engine_run(const ResearchRunOptions& opt);

// OSP-COMPUTE-08: PySCF parameters for a worker job (allowlisted
// "<method>/<basis>[/<dispersion>]", gas or CPCM(water)); nullopt with the
// reason in `why` when the request cannot run.
[[nodiscard]] std::optional<ParamSet> pyscf_params_for_job(const CalcRequest& req, bool gpu, int threads,
                                                           std::string& why);
// Worker jobs for engine pyscf: single points at the built-in reference
// geometries. With `gpu_usable`, one slot at a time may use the GPU
// (GPU4PySCF, device=auto: only jobs of 150+ basis functions, smaller ones
// are faster on the CPU) and the rest run on the CPU; a failed GPU run is
// retried on the CPU,
// and after two such failures in a row the GPU is no longer used.
[[nodiscard]] EngineRun make_pyscf_engine_run(const ResearchRunOptions& opt, bool gpu_usable);

// How many jobs of one runner may use its GPU at the same time. A lone
// 25-atom gradient leaves an A4000 mostly idle; three together finish 2.3 times
// faster per job. OSP_GPU_JOBS overrides the default of 3 (1 = one at a time).
class GpuPlaces {
public:
    explicit GpuPlaces(int places = default_places()) : free_(places) {}
    bool try_lock() {
        std::lock_guard<std::mutex> l(mu_);
        if (free_ <= 0) return false;
        --free_;
        return true;
    }
    void lock() {   // BasicLockable; the runner itself only uses try_lock
        while (!try_lock()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    void unlock() {
        std::lock_guard<std::mutex> l(mu_);
        ++free_;
    }
    static int default_places() {
        const char* e = std::getenv("OSP_GPU_JOBS");
        const int n = e ? std::atoi(e) : 3;
        return n < 1 ? 1 : n > 16 ? 16 : n;
    }

private:
    std::mutex mu_;
    int free_;
};

// OSP-COMPUTE-10: PySCF single points (with gradient for "+grad" methods) and
// properties for submitted structures; the result's per-species properties
// are the PySCF runner's JSON document (energy, homo_ev, lumo_ev,
// dipole_debye, mulliken, mayer [[i,j,order]], gradient in Eh/bohr).
[[nodiscard]] CalcResult run_pyscfprops(const CalcRequest& req, const ResearchRunOptions& opt,
                                        bool gpu_usable, GpuPlaces& gpu_lock,
                                        std::atomic<int>& gpu_failures);

// OSP-COMPUTE-09: parse an xtb --vfukui single point (stdout) and its
// "charges" file into the xtbprops properties JSON; nullopt with `why`.
[[nodiscard]] std::optional<std::string> parse_xtbprops_output(const std::string& out,
                                                               const std::string& charges_text,
                                                               std::size_t n_atoms, double& energy_eh,
                                                               std::string& why);
// Worker jobs for engine xtbprops: per submitted XYZ structure, a GFN2-xTB
// optimisation and a single point with Fukui indices.
[[nodiscard]] EngineRun make_xtbprops_engine_run(const XtbRunnerOptions& opt);

// Dispatch by engine: xtb, tblite and PySCF when available, explicit
// EngineUnavailable otherwise.
[[nodiscard]] EngineRun make_runner_engine_run(const XtbRunnerOptions& xtb,
                                               const ResearchRunOptions& tblite,
                                               const EngineRun& pyscf = {});

struct RunnerConfig {
    std::string id;                    // runner id (default: hostname)
    std::string server_host;           // "" = find one through discovery
    int server_port{0};
    std::string token;
    int discovery_port{kDiscoveryPort};   // listen here for server beacons
    int announce_port{kDiscoveryPort};    // send runner announcements here
    bool announce{true};
    bool broadcast{true};                  // announce to interface broadcasts
    std::vector<std::string> announce_to;  // extra unicast targets
    RunnerProbeOptions probe;
    XtbRunnerOptions xtb;
    ResearchRunOptions tblite;
    ResearchRunOptions pyscf;          // program = Python with PySCF, runner_script
    int max_cycles{0};                 // 0 = run until stopped (tests use > 0)
    int idle_sleep_ms{2000};
    // OSP-COMPUTE-06: without a token the runner pairs: with a one-time PIN
    // from the coordinator's "Add runner" (pair_pin), or by asking to join
    // and waiting for the admin's Accept. The issued token is saved here.
    std::string pair_pin;
    std::string token_file;            // "" = default_runner_token_path()
    // OSP-COMPUTE-07: jobs run in parallel (0 = auto: CPUs / 4, 1..8); the
    // startup benchmark gives the coordinator a speed estimate.
    int slots{0};
    bool benchmark{true};
};

// All-core CPU benchmark (about 0.4 s): millions of floating-point kernel
// iterations per second summed over threads. Relative speed only.
[[nodiscard]] double cpu_benchmark_score(unsigned threads = 0);

// Where a paired runner keeps its token: the file worker-token in
// %ProgramData%\OrganicSynthesisPlanner\runner on Windows,
// ~/.config/osp/worker-token elsewhere.
[[nodiscard]] std::string default_runner_token_path();

// Token from OSP_WORKER_TOKEN, else the file named by `file` or
// OSP_WORKER_TOKEN_FILE (first line, trimmed). "" when none.
[[nodiscard]] std::string read_worker_token(const std::string& file = {});

// Run until `stop` becomes true (or max_cycles). Progress goes to `log`.
// Without a token the runner pairs first (see RunnerConfig::pair_pin).
// Returns 0 on a clean stop, 2 for configuration errors.
int run_runner(RunnerConfig cfg, const std::atomic<bool>& stop, std::ostream& log);

}  // namespace osp
