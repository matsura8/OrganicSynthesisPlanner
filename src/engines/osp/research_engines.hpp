// Organic Synthesis Planner - research engines with editable parameters
// (OSP-ENGINE-06): PySCF (ab initio / DFT) and tblite (xTB tight binding
// with ALPB, GBSA, GB, GBE, COSMO, CPCM and PCM solvation).
// SPDX-License-Identifier: Apache-2.0
//
// For research into computational methods every setting is a named,
// validated parameter. One schema per engine drives the GUI forms, the CLI
// (key=value), saved presets (JSON) and the provenance stored with each
// result, so a result always says exactly which settings produced it.
//
//  * tblite: the `tblite` executable (LGPL-3.0, separate process), single
//    points with method, SCF accuracy, electronic temperature, guess, mixer,
//    solver, solvation model + solvent / dielectric, Born kernel, solution
//    state, electric field and an optional custom parametrization file
//    (--param) for tuning the Hamiltonian itself. With a solvent model the
//    gas-phase energy is computed too, giving the solvation energy. CPCM,
//    PCM and COSMO need a tblite built with ddX; builds without it say so.
//  * PySCF: Python + PySCF (Apache-2.0) run through the bundled runner
//    script osp_pyscf_runner.py (separate process, JSON in / JSON out, no
//    code from the job is evaluated). Method (HF, DFT, MP2, CCSD, CCSD(T)),
//    reference, functional, basis (+ per-element overrides), dispersion,
//    grid, density fitting, SCF convergence controls, solvent (PCM family,
//    ddCOSMO, SMD), frozen core, geometry optimisation (geomeTRIC).
//    PySCF has no Windows builds: on Windows point the app at a Python
//    inside WSL ("wsl:<distro>:<python path>") or run it on a Linux worker.
//
// Processes are launched with run_process() (argv array, isolated scratch,
// hard timeout); free-text values are character-checked before use.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/molecule.hpp"

namespace osp {

// ---------- parameter schema ----------

enum class ParamType { Choice, Integer, Real, Bool, Text, Path };

struct EngineParam {
    std::string key;
    std::string label;
    std::string group;     // GUI grouping, e.g. "SCF", "Solvation"
    std::string help;
    ParamType type{ParamType::Text};
    std::string default_value;      // "" with optional = program default
    std::vector<std::string> choices;
    double min{0.0}, max{0.0};      // Integer / Real bounds
    bool optional{false};           // empty value allowed
};

struct ResearchEngineInfo {
    std::string id;       // "pyscf" | "tblite"
    std::string name;
    std::string license;
    std::string summary;
    std::vector<EngineParam> params;
};

[[nodiscard]] const ResearchEngineInfo& pyscf_engine_info();
[[nodiscard]] const ResearchEngineInfo& tblite_engine_info();
[[nodiscard]] const ResearchEngineInfo* research_engine_info(std::string_view id);
[[nodiscard]] const EngineParam* find_param(const ResearchEngineInfo& info, std::string_view key);

using ParamSet = std::map<std::string, std::string>;

[[nodiscard]] ParamSet default_params(const ResearchEngineInfo& info);
// Defaults filled in for missing keys.
[[nodiscard]] ParamSet complete_params(const ResearchEngineInfo& info, const ParamSet& p);
// "key: problem" for every invalid or unknown key (empty == valid), plus
// cross-parameter rules (e.g. a solvent model needs a solvent).
[[nodiscard]] std::vector<std::string> validate_params(const ResearchEngineInfo& info,
                                                       const ParamSet& p);
[[nodiscard]] std::string params_to_json(const ParamSet& p);
[[nodiscard]] std::optional<ParamSet> params_from_json(std::string_view json, std::string& error);
// "key=value" items (CLI).
[[nodiscard]] std::optional<ParamSet> parse_param_assignments(const std::vector<std::string>& items,
                                                              std::string& error);
// Compact "method=DFT xc=PBE0 basis=def2-TZVP" text; with only_changed the
// parameters still at their default are left out.
[[nodiscard]] std::string describe_params(const ResearchEngineInfo& info, const ParamSet& p,
                                          bool only_changed = true);

// Solvent names shared by both engines, with the dielectric constants used
// for PySCF's PCM-type models (tblite uses its own parametrization by name).
[[nodiscard]] const std::vector<std::pair<std::string, double>>& research_solvents();

// ---------- input ----------

inline constexpr int kMaxResearchAtoms = 500;

struct ResearchInput {
    std::string xyz;        // standard XYZ text (count, comment, atoms), Angstrom
    int charge{0};
    int multiplicity{1};
    std::string label;
};

// XYZ shape, elements H..Rn, finite coordinates, atom limit, and electron
// count vs multiplicity parity.
[[nodiscard]] std::vector<std::string> validate_research_input(const ResearchInput& in,
                                                               int max_atoms = kMaxResearchAtoms);
// Drawn/workbench molecule -> input: explicit hydrogens, charge from formal
// charges, multiplicity from electron parity; the coordinates are
// `optimised_xyz` when given (atom order of prepare_xtb_input), otherwise
// the force-field start geometry.
[[nodiscard]] std::optional<ResearchInput> research_input_from_molecule(
    const Molecule& drawn, const std::string& optimised_xyz, std::string& error);

// ---------- running ----------

struct ResearchRunOptions {
    // tblite: absolute path to tblite(.exe).
    // PySCF: absolute path to a Python with PySCF, or "wsl:<distro>:<python>"
    // on Windows (e.g. "wsl:Debian:/home/me/osp-pyscf/bin/python").
    std::string program;
    std::string runner_script;   // PySCF: osp_pyscf_runner.py
    std::string scratch_root;
    long long timeout_ms{3600000};
    int threads{1};
    bool keep_scratch{false};
};

// OSP-COMPUTE-10: the PySCF runner's "--version" JSON, launched like real jobs
// (also for "wsl:<distro>:<python>"); empty when it could not be run.
[[nodiscard]] std::string pyscf_runner_version_json(const std::string& python,
                                                    const std::string& runner_script,
                                                    const std::string& scratch_root,
                                                    long long timeout_ms);

struct ResearchResult {
    bool ok{false};
    std::string engine;
    std::string detail;            // failure reason, or a one-line summary
    ParamSet params;               // complete parameter set as run
    std::optional<double> energy_eh;
    std::optional<double> gas_energy_eh;   // gas-phase reference (solvated runs)
    std::optional<double> solvation_kj;    // E(solvent) - E(gas), kJ/mol
    std::optional<double> homo_ev, lumo_ev, dipole_debye;
    std::optional<int> scf_cycles;
    std::optional<int> opt_steps;
    std::optional<int> basis_functions;
    bool converged{false};
    std::string optimised_xyz;     // PySCF task=optimize
    std::vector<double> charges;   // Mulliken (PySCF)
    std::string program_version;
    std::string device;            // PySCF: "cpu" | "gpu" as run (device=auto decides)
    std::string device_reason;     // PySCF device=auto: why
    double wall_seconds{0.0};
    std::string log_tail;          // last lines of the program output
    std::string raw_json;          // PySCF: the runner's full result document (OSP-COMPUTE-10)
};

// tblite argv after the program name ("run", options..., xyz file).
[[nodiscard]] std::vector<std::string> tblite_arguments(const ParamSet& complete,
                                                        const ResearchInput& in,
                                                        std::string_view xyz_file,
                                                        std::string_view json_file,
                                                        bool gas_phase);
[[nodiscard]] ResearchResult parse_tblite_output(std::string_view json, std::string_view log,
                                                 int exit_code);
[[nodiscard]] ResearchResult run_tblite(const ResearchInput& in, const ParamSet& params,
                                        const ResearchRunOptions& opt);

// Job document for the runner script.
[[nodiscard]] std::string pyscf_job_json(const ResearchInput& in, const ParamSet& complete);
[[nodiscard]] ResearchResult parse_pyscf_output(std::string_view result_json, std::string_view log,
                                                int exit_code);
[[nodiscard]] ResearchResult run_pyscf(const ResearchInput& in, const ParamSet& params,
                                       const ResearchRunOptions& opt);

// OSP_TBLITE, the folder of `xtb_path`, then PATH.
[[nodiscard]] std::optional<std::string> locate_tblite(std::string_view explicit_path = {},
                                                       std::string_view xtb_path = {});
// OSP_PYSCF_PYTHON (path or wsl: spec), else "python3"/"python" on PATH.
// Only a usable PySCF counts: check with probe_pyscf().
[[nodiscard]] std::optional<std::string> locate_pyscf_python(std::string_view explicit_value = {});
// OSP_PYSCF_RUNNER, else the first existing candidate.
// OSP-RXN-02: a Python with RDKit, NumPy, SciPy and scikit-learn for the
// reaction assessment: OSP_RXNMODEL_PYTHON, else python3/python on PATH.
[[nodiscard]] std::optional<std::string> locate_rxnmodel_python();
// OSP_RXNMODEL_SCRIPT, else the first existing candidate (assess.py).
[[nodiscard]] std::optional<std::string> locate_rxnmodel_script(const std::vector<std::string>& candidates);
[[nodiscard]] std::optional<std::string> locate_pyscf_runner(
    const std::vector<std::string>& candidates);
// "tblite 0.8.0 at ..." / "PySCF 2.15.1 (Python 3.12 at ...)" or the reason
// it is unavailable. `ok` tells which.
[[nodiscard]] std::string probe_tblite(const ResearchRunOptions& opt, bool* ok = nullptr);
[[nodiscard]] std::string probe_pyscf(const ResearchRunOptions& opt, bool* ok = nullptr);

// Windows path -> WSL path (C:\a\b -> /mnt/c/a/b); other paths unchanged.
[[nodiscard]] std::string to_wsl_path(std::string_view path);

// Multi-line text of a result (CLI, clipboard).
[[nodiscard]] std::string format_research_result(const ResearchResult& r);

[[nodiscard]] std::string_view research_engines_provenance() noexcept;

}  // namespace osp
