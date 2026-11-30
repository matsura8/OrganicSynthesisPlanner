// Organic Synthesis Planner - real xtb engine runner for workers
// (OSP-ENGINE-01).
// SPDX-License-Identifier: Apache-2.0
//
// The core library never spawns processes (see core/osp/external_compute.hpp).
// This separate `osp_engines` library supplies the one piece the core leaves
// injectable: a real process runner for the ExternalRunner seam, plus an
// EngineRun that turns a worker CalcRequest into xtb single-point runs.
//
//  * Process launch: argv array only (never a shell string), absolute
//    executable path resolved from OSP_XTB / an explicit path / PATH, an
//    isolated scratch directory per job, stdout/stderr captured to files,
//    a hard timeout that kills the process, and scratch cleanup.
//  * Inputs: allowlisted species ids map to built-in reference geometries
//    (with explicit hydrogens) for small benchmark molecules; anything else
//    is refused, never guessed. Each job is a single point at that
//    geometry (no optimisation).
//  * Outputs: the live xtb log is parsed strictly (normal termination,
//    "convergence criteria satisfied", TOTAL ENERGY in Eh); everything else
//    stays unknown. The core trust gate and kJ/mol conversion apply.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/engine_adapters.hpp"
#include "core/osp/external_compute.hpp"
#include "core/osp/geometry.hpp"
#include "core/osp/molecule.hpp"

namespace osp {

// ---------- process launch ----------

struct ProcessSpec {
    std::string executable;              // absolute path
    std::vector<std::string> argv;       // argv[0] = program name
    std::string working_dir;             // must exist
    std::string stdout_path;             // captured stdout file
    std::string stderr_path;             // captured stderr file
    long long timeout_ms{120000};        // 0 = no timeout
    // Extra environment variables for the child (e.g. OMP_NUM_THREADS).
    std::vector<std::pair<std::string, std::string>> env;
};

struct ProcessOutcome {
    bool started{false};
    bool timed_out{false};
    int exit_code{-1};
    double wall_seconds{0.0};
    std::string error;                   // launch failure detail
};

// Launch one process and wait for it (or kill it at the timeout).
[[nodiscard]] ProcessOutcome run_process(const ProcessSpec& spec);

// ---------- locating xtb ----------

// Resolve the xtb executable: an explicit path (if non-empty) must exist;
// otherwise OSP_XTB, then every PATH entry ("xtb" / "xtb.exe"). The file
// name must be on the core allowlist.
[[nodiscard]] std::optional<std::string> locate_xtb(std::string_view explicit_path = {});

// A scratch root that passes the core path rules: the long, canonical temp
// directory (Windows 8.3 short names contain '~', which the rules reject)
// plus "osp-xtb", falling back to <current dir>/osp-xtb-scratch.
[[nodiscard]] std::string default_xtb_scratch_root();

// ---------- species geometries ----------

// Reference geometry (XYZ, Angstrom, explicit H) for an allowlisted species
// id such as "bench-h2o". nullopt when the worker has no geometry for it.
[[nodiscard]] std::optional<std::string> species_xyz(std::string_view species_id);
[[nodiscard]] std::vector<std::string> species_with_geometry();

// ---------- live output parsing ----------

// Parse a real xtb run: requires exit code 0, "normal termination",
// "convergence criteria satisfied" and a TOTAL ENERGY line in Eh.
// Non-convergence and abnormal termination are explicit failures.
[[nodiscard]] ExternalResult parse_xtb_run_output(std::string_view stdout_text,
                                                  std::string_view stderr_text,
                                                  int exit_code,
                                                  std::string_view request_id);

// ---------- runners ----------

struct XtbRunnerOptions {
    std::string xtb_path;                // resolved absolute path
    std::string scratch_root;            // isolated scratch root (created)
    long long timeout_ms{120000};
    int threads{1};                      // OMP_NUM_THREADS for the child
    bool keep_scratch{false};
};

// ExternalRunner that really executes the invocation (writes the input,
// runs xtb, parses the log, removes the scratch directory).
[[nodiscard]] ExternalRunner make_process_runner(const XtbRunnerOptions& opt);

// EngineRun for worker jobs: xtb engine, gfn1/gfn2, gas or ALPB(water),
// any charge/spin the allowlist accepts. One single point per species;
// `runner` defaults to make_process_runner(opt) and is injectable for tests.
[[nodiscard]] EngineRun make_xtb_engine_run(const XtbRunnerOptions& opt,
                                            ExternalRunner runner = {});

// ---------- geometry optimisation of drawn molecules (OSP-ENGINE-02) ----------

// What a real `xtb --opt` log says (markers checked against xtb 6.8.0).
struct XtbOptLog {
    bool normal_termination{false};
    bool converged{false};          // "GEOMETRY OPTIMIZATION CONVERGED AFTER N ITERATIONS"
    int iterations{0};
    std::optional<double> energy_eh;  // final TOTAL ENERGY
    std::string engine_version;
    std::string detail;
};
[[nodiscard]] XtbOptLog parse_xtb_opt_output(std::string_view stdout_text,
                                             std::string_view stderr_text, int exit_code);

// Parse an XYZ document into coordinates; checks the atom count and, when
// `expected_elements` is non-empty, the element order. nullopt on mismatch.
[[nodiscard]] std::optional<std::vector<std::array<double, 3>>> parse_xyz_coordinates(
    std::string_view xyz, const std::vector<std::string>& expected_elements = {});

struct XtbOptResult {
    bool ok{false};                 // converged optimisation with geometry
    std::string detail;             // explanation (always set)
    Molecule molecule;              // drawn molecule + explicit hydrogens
    GeometryResult geometry;        // measured xtb geometry (atoms incl. H)
    std::string xyz;                // optimised XYZ document
    std::string method{"gfn2"};
    std::string engine_version;
    double energy_eh{0.0};
    int iterations{0};
    int charge{0};
    int multiplicity{1};
    double wall_seconds{0.0};
};

// Optimise a drawn molecule with xtb: structure check (errors refuse),
// implicit H made explicit, a deterministic force-field start geometry,
// the core XYZ allowlist (H/C/N/O, <= 20 atoms), total charge from formal
// charges and multiplicity from electron parity, then `xtb --opt` in an
// isolated scratch directory with a hard timeout. Only a converged run is
// returned as ok; the final geometry comes from xtbopt.xyz.
[[nodiscard]] XtbOptResult optimize_with_xtb(const Molecule& drawn, const XtbRunnerOptions& opt,
                                             std::string method = "gfn2");

// "xtb 6.8.0 at <path>" or an explanation why xtb is unavailable.
[[nodiscard]] std::string probe_xtb(const XtbRunnerOptions& opt);

[[nodiscard]] std::string_view xtb_runner_provenance() noexcept;

}  // namespace osp
