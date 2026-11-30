// Organic Synthesis Planner - typed external-computation adapters and
// portable runner interface (OSP-CALIB-04).
// SPDX-License-Identifier: Apache-2.0
//
// Completes the typed tblite/xTB and CP2K interfaces and adds the planned
// Psi4 reference adapter where compatible. The core NEVER spawns a process,
// NEVER performs network I/O and NEVER links an engine directly: execution
// goes through the injected ExternalRunner hook, so the default offline
// build works with zero engines installed and tests inject canned results
// or parse captured outputs.
//
// Safety rules enforced by the types:
//  * executable allowlists: only bare allowlisted names per engine (xtb,
//    cp2k/cp2k.ssmp/cp2k.psmp, psi4); tblite and rdkit are library-only and
//    have no executable runner;
//  * array arguments: argv is a vector<string>, never a shell string, and is
//    never joined or interpreted;
//  * isolated scratch paths: every invocation names a scratch_root and a
//    scratch_dir that must validate as inside that root (no "..", no shell
//    metacharacters, no escape);
//  * timeouts: an explicit timeout_ms travels with every invocation and a
//    result that overruns it is downgraded to Timeout;
//  * unit/engine/version provenance: every result records its native units,
//    engine and version explicitly;
//  * explicit nonconvergence: convergence is a closed enum, and a
//    non-converged number is never trusted (energy stays unknown).
//
// Benchmark inputs are allowlisted low-risk educational geometries only
// (H2, H2O, CH4 XYZ). Captured outputs in this milestone are illustrative
// synthetic fixtures shaped like engine logs, never real predictions; live
// engine runs stay out of the build and tests (see
// docs/EXTERNAL-ENGINES.md).
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/calibration.hpp"
#include "core/osp/engine_adapters.hpp"
#include "core/osp/route.hpp"

namespace osp {

// ---------- explicit convergence ----------

enum class ConvergenceState : std::uint8_t {
    Converged,     // engine reports its convergence criteria were met
    NotConverged,  // engine reports non-convergence (energy untrusted)
    Unknown,       // no convergence statement found (energy untrusted)
};

[[nodiscard]] constexpr std::string_view to_string(ConvergenceState c) noexcept {
    switch (c) {
        case ConvergenceState::Converged:    return "converged";
        case ConvergenceState::NotConverged: return "not-converged";
        case ConvergenceState::Unknown:      return "convergence-unknown";
    }
    return "invalid";
}

// ---------- runner outcome ----------

enum class RunnerStatus : std::uint8_t {
    Completed,        // runner finished and produced output to parse
    Timeout,          // wall time exceeded the invocation timeout
    EngineUnavailable,// no runner hook or engine not available
    Failed,           // engine ran but reported failure / non-convergence
    InvalidOutput,    // output arrived but was not interpretable
};

[[nodiscard]] constexpr std::string_view to_string(RunnerStatus s) noexcept {
    switch (s) {
        case RunnerStatus::Completed:         return "completed";
        case RunnerStatus::Timeout:           return "timeout";
        case RunnerStatus::EngineUnavailable: return "engine-unavailable";
        case RunnerStatus::Failed:            return "failed";
        case RunnerStatus::InvalidOutput:     return "invalid-output";
    }
    return "invalid";
}

// Map a runner outcome onto the adapter CalcStatus vocabulary.
[[nodiscard]] constexpr CalcStatus to_calc_status(RunnerStatus s) noexcept {
    switch (s) {
        case RunnerStatus::Completed:         return CalcStatus::Completed;
        case RunnerStatus::Timeout:           return CalcStatus::Timeout;
        case RunnerStatus::EngineUnavailable: return CalcStatus::EngineUnavailable;
        case RunnerStatus::Failed:            return CalcStatus::Failed;
        case RunnerStatus::InvalidOutput:     return CalcStatus::InvalidOutput;
    }
    return CalcStatus::InvalidOutput;
}

// ---------- validation issue ----------

struct ExternalIssue {
    std::string field;
    std::string message;
};

// ---------- supported native energy units ----------

// Closed native-unit vocabulary for external results. Engines in this
// milestone report Hartree natively; conversions to kJ/mol are explicit.
[[nodiscard]] std::vector<std::string> supported_energy_units();
[[nodiscard]] bool is_supported_energy_unit(std::string_view units) noexcept;

// Convert a native energy to kJ/mol. Returns nullopt for unsupported
// units (never guesses). Factors are documented in the implementation.
[[nodiscard]] std::optional<double> convert_to_kj_per_mol(
    double value, std::string_view from_units) noexcept;

// ---------- executable allowlists ----------

// True for engines with a command-line runner in this milestone.
// tblite and rdkit are library-only: no executable, no argv runner.
[[nodiscard]] constexpr bool runner_capable(EngineKind engine) noexcept {
    return engine == EngineKind::Xtb || engine == EngineKind::Cp2k ||
           engine == EngineKind::Psi4;
}

// Bare allowlisted executable names for one engine (both "xtb" and
// "xtb.exe" spellings are listed so Windows and POSIX share one policy).
[[nodiscard]] std::vector<std::string> allowlisted_executables(
    EngineKind engine);
[[nodiscard]] bool is_allowlisted_executable(
    EngineKind engine, std::string_view executable) noexcept;
[[nodiscard]] std::string_view external_runner_provenance() noexcept;

// ---------- isolated scratch paths ----------

// Maximum timeout accepted on an invocation (24 h in ms). Zero means an
// explicit "no timeout".
inline constexpr long long kMaxRunnerTimeoutMs = 86400000LL;
inline constexpr long long kDefaultRunnerTimeoutMs = 60000LL;

// Validate that `scratch_dir` is isolated inside `scratch_root`. Rules
// (pure string checks, no filesystem I/O, portable across Windows and
// POSIX):
//  * both paths non-empty; no NUL/newline/shell metacharacters;
//  * no ".." or "." segments; both '/' and '\\' count as separators and a
//    Windows drive prefix ("C:/" or "C:\\") is accepted;
//  * scratch_dir must equal scratch_root or start with scratch_root + '/'
//    after separator normalisation and trailing-slash stripping.
// Empty result == isolated and acceptable.
[[nodiscard]] std::vector<ExternalIssue> validate_scratch_path(
    std::string_view scratch_root, std::string_view scratch_dir);

// A job key is the caller-chosen leaf name for a scratch directory:
// 1-64 chars of [A-Za-z0-9-_]. Anything else is rejected so the leaf can
// never escape the root.
[[nodiscard]] bool is_safe_job_key(std::string_view key) noexcept;
[[nodiscard]] std::vector<ExternalIssue> validate_job_key(
    std::string_view key);

// Deterministic leaf join: "<root>/osp-ext-<key>". The caller must have
// validated `key` with is_safe_job_key first; an unsafe key yields an
// empty string (never a guessed path).
[[nodiscard]] std::string make_isolated_scratch_dir(
    std::string_view scratch_root, std::string_view job_key);

// ---------- runner invocation ----------

// One portable external-engine invocation. `argv` is the full argument
// array (argv[0] == executable by convention) and is NEVER joined into a
// shell string. `input_text` is the file content the (out-of-core) spawner
// writes to <scratch_dir>/<input_name> before launch.
struct RunnerInvocation {
    EngineKind engine{EngineKind::Xtb};
    std::string executable;            // bare allowlisted name, e.g. "xtb"
    std::vector<std::string> argv;      // argv[0] must equal executable
    std::string scratch_root;          // isolation root, e.g. "build/osp-scratch"
    std::string scratch_dir;           // isolated leaf inside scratch_root
    std::string input_name;            // bare filename, e.g. "input.xyz"
    std::string input_text;            // file content, non-empty
    long long timeout_ms{kDefaultRunnerTimeoutMs};
    std::string expected_units{"Hartree"};
    std::string method_label;          // verbatim method tag for provenance
    std::string request_id;            // caller-assigned, echoed in results
};

[[nodiscard]] bool invocation_has_timeout(
    const RunnerInvocation& inv) noexcept;

// Validate one invocation without executing anything. Checks the engine is
// runner-capable, the executable is allowlisted, argv is a well-formed
// array, scratch paths are isolated, the input name is a bare filename,
// the timeout is in range, expected_units is supported, and the method
// label / request id are non-empty. Empty result == runnable.
[[nodiscard]] std::vector<ExternalIssue> validate_invocation(
    const RunnerInvocation& inv);

// ---------- runner result ----------

// One external-engine result with full provenance. `energy` is in `units`
// (native engine units, usually Hartree). A non-converged or unknown
// convergence always carries an unknown energy - never a trusted number.
struct ExternalResult {
    std::string request_id;
    EngineKind engine{EngineKind::Xtb};
    RunnerStatus status{RunnerStatus::EngineUnavailable};
    ConvergenceState convergence{ConvergenceState::Unknown};
    TriValue<double> energy;           // native units, unknown unless trusted
    std::string units{"Hartree"};      // closed vocabulary, see above
    std::string engine_version;        // empty == unknown-version (explicit)
    std::string stdout_text;           // captured engine log (may be empty)
    std::string stderr_text;
    double wall_seconds{0.0};
    std::string detail;                // explicit explanation for gaps
};

// True only when the result is Completed AND converged AND carries a known
// energy in supported units.
[[nodiscard]] bool external_result_trustworthy(
    const ExternalResult& result) noexcept;

// Apply the trust gate: a Completed result that is not trustworthy is
// downgraded to InvalidOutput (non-converged) or Failed as appropriate,
// with an explicit detail. Non-Completed results pass through with their
// request id and engine echoed.
[[nodiscard]] ExternalResult finalize_external_result(
    ExternalResult result);

// Convert a trustworthy external result to the adapter CalcResult
// vocabulary for one species. The native energy is converted to kJ/mol
// with an explicit provenance note; an untrustworthy result converts to a
// non-Completed CalcResult (never a fake number).
[[nodiscard]] CalcResult to_calc_result(
    const ExternalResult& result, std::string_view species_id);

// ---------- injected runner ----------

// The execution seam. Returns the engine's captured result for one
// invocation. The real implementation (process spawn, file staging,
// timeout kill) lives outside the core; tests inject canned results.
using ExternalRunner =
    std::function<ExternalResult(const RunnerInvocation& inv)>;

// Execute one invocation through the seam. Guarantees:
//  * an invalid invocation -> InvalidOutput without calling the runner;
//  * an empty runner -> EngineUnavailable (never a fake number);
//  * request id and engine are always echoed;
//  * a result that overruns timeout_ms is downgraded to Timeout;
//  * the trust gate from finalize_external_result always applies.
[[nodiscard]] ExternalResult run_external(
    const RunnerInvocation& inv, const ExternalRunner& runner);

// ---------- XYZ geometry validation ----------

// Allowlisted elements for benchmark geometries: H, C, N, O only. Any
// other element is rejected so only benign low-risk educational inputs
// can flow through the typed interfaces.
[[nodiscard]] std::vector<std::string> allowlisted_xyz_elements();
[[nodiscard]] bool is_allowlisted_xyz_element(
    std::string_view element) noexcept;

// Validate one XYZ document: first line atom count, second line comment,
// then one "<element> <x> <y> <z>" line per atom. Checks the count
// matches, elements are allowlisted, coordinates parse as doubles, and
// the atom count is within [1, max_atoms]. Empty result == acceptable.
// The default (20) covers the benchmark/worker inputs; OSP-ENGINE-05 lets
// xtb optimisations of the user's own drawn molecules use up to
// kMaxXyzAtomsDrawn atoms (hydrogens included).
inline constexpr int kMaxXyzAtomsDefault = 20;
inline constexpr int kMaxXyzAtomsDrawn = 1000;
[[nodiscard]] std::vector<ExternalIssue> validate_xyz(
    std::string_view xyz, int max_atoms = kMaxXyzAtomsDefault);

// Format a charge/spin pair the way engine configs record it, e.g.
// "0 / singlet". Multiplicity 1..5 maps to singlet..quintet.
[[nodiscard]] std::string format_charge_spin(
    int charge, int multiplicity);

// ---------- typed tblite interface (library-only) ----------

// Tblite has no executable runner: the typed config validates inputs,
// renders a CalcRequest for the OSP-BUILD-04 seam, and derives a pinned
// CalculationRecipe for calibration. Execution itself stays behind the
// injected EngineRun hook (offline by default).
struct TbliteConfig {
    std::string method{"gfn2"};        // "gfn2" | "gfn1"
    int charge{0};                     // [-5, 5]
    int spin_multiplicity{1};          // [1, 5]
    std::string solvent{"gas"};        // "gas" | "alpb(water)"
    std::string xyz;                   // allowlisted XYZ document
    std::string species_id;            // curated species key
    std::string request_id;            // caller-assigned
};

[[nodiscard]] std::vector<std::string> tblite_allowed_methods();
[[nodiscard]] std::vector<std::string> tblite_allowed_solvents();
[[nodiscard]] std::vector<ExternalIssue> validate_tblite_config(
    const TbliteConfig& cfg);
[[nodiscard]] CalcRequest tblite_to_calc_request(
    const TbliteConfig& cfg);
[[nodiscard]] CalculationRecipe tblite_config_recipe(
    const TbliteConfig& cfg);

// ---------- typed xTB interface (executable runner) ----------

struct XtbConfig {
    std::string method{"gfn2"};        // "gfn2" | "gfn1"
    int charge{0};
    int spin_multiplicity{1};          // rendered as --uhf <mult - 1>
    std::string solvent{"gas"};        // "gas" | "alpb(water)"
    std::string xyz;
    std::string species_id;
    std::string request_id;
    long long timeout_ms{kDefaultRunnerTimeoutMs};
    std::string scratch_root{"build/osp-scratch"};
    // OSP-ENGINE-05: XYZ atom limit for this run (1..kMaxXyzAtomsDrawn).
    int max_atoms{kMaxXyzAtomsDefault};
};

[[nodiscard]] std::vector<std::string> xtb_allowed_methods();
[[nodiscard]] std::vector<std::string> xtb_allowed_solvents();
[[nodiscard]] std::vector<ExternalIssue> validate_xtb_config(
    const XtbConfig& cfg);
// Render a runnable invocation for one safe job key. The caller must
// validate the config first; rendering is deterministic and assumes a
// valid config (invalid configs still render deterministically, but the
// caller must not execute them).
[[nodiscard]] RunnerInvocation xtb_to_invocation(
    const XtbConfig& cfg, std::string_view job_key);
[[nodiscard]] CalculationRecipe xtb_config_recipe(const XtbConfig& cfg);

// ---------- typed CP2K interface (executable runner) ----------

struct Cp2kConfig {
    std::string functional{"B3LYP"};   // "B3LYP" | "PBE"
    std::string basis{"def2-SVP"};     // "def2-SVP" | "DZVP-MOLOPT-SR-GTH"
    std::string dispersion{"none"};    // "none" | "grimme-d3" | "grimme-d4"
    std::string solvent{"gas"};        // "gas" | "cpcm(water)"
    int charge{0};
    int spin_multiplicity{1};
    std::string xyz;
    std::string species_id;
    std::string request_id;
    long long timeout_ms{kDefaultRunnerTimeoutMs};
    std::string scratch_root{"build/osp-scratch"};
};

[[nodiscard]] std::vector<std::string> cp2k_allowed_functionals();
[[nodiscard]] std::vector<std::string> cp2k_allowed_basis_sets();
[[nodiscard]] std::vector<std::string> cp2k_allowed_dispersions();
[[nodiscard]] std::vector<std::string> cp2k_allowed_solvents();
[[nodiscard]] std::vector<ExternalIssue> validate_cp2k_config(
    const Cp2kConfig& cfg);
// Deterministic minimal Quickstep input deck (CPU-only, ENERGY run type).
[[nodiscard]] std::string cp2k_render_input(const Cp2kConfig& cfg);
[[nodiscard]] RunnerInvocation cp2k_to_invocation(
    const Cp2kConfig& cfg, std::string_view job_key);
[[nodiscard]] CalculationRecipe cp2k_config_recipe(const Cp2kConfig& cfg);

// ---------- typed Psi4 reference interface (executable runner) ----------

// The planned independent reference adapter: small closed method/basis
// vocabulary, gas-phase only, suitable as a calibration reference where
// the host provides Psi4. Never assumed installed.
struct Psi4Config {
    std::string method{"scf"};         // "scf" | "b3lyp" | "mp2"
    std::string basis{"sto-3g"};       // "sto-3g" | "cc-pvdz" | "def2-svp"
    int charge{0};
    int spin_multiplicity{1};
    std::string xyz;
    std::string species_id;
    std::string request_id;
    long long timeout_ms{kDefaultRunnerTimeoutMs};
    std::string scratch_root{"build/osp-scratch"};
};

[[nodiscard]] std::vector<std::string> psi4_allowed_methods();
[[nodiscard]] std::vector<std::string> psi4_allowed_basis_sets();
[[nodiscard]] std::vector<ExternalIssue> validate_psi4_config(
    const Psi4Config& cfg);
// Deterministic minimal Psi4 input (molecule + set + energy call).
[[nodiscard]] std::string psi4_render_input(const Psi4Config& cfg);
[[nodiscard]] RunnerInvocation psi4_to_invocation(
    const Psi4Config& cfg, std::string_view job_key);
[[nodiscard]] CalculationRecipe psi4_config_recipe(const Psi4Config& cfg);

// ---------- allowlisted benchmark inputs ----------

// One low-risk benchmark case: a benign educational geometry plus the
// pinned method label it is meant to exercise. Geometries are illustrative
// (not optimised) and carry explicit synthetic provenance.
struct BenchmarkCase {
    std::string case_id;           // e.g. "bench-xtb-h2o-gfn2-v1"
    std::string description;
    EngineKind engine{EngineKind::Xtb};
    std::string xyz;               // allowlisted XYZ document
    std::string charge_spin;       // e.g. "0 / singlet"
    std::string method_label;      // pinned verbatim label
    std::string provenance;
};

// Illustrative XYZ documents (H2, H2O, CH4). Deterministic, H/C/N/O only.
[[nodiscard]] std::string benchmark_xyz_h2();
[[nodiscard]] std::string benchmark_xyz_h2o();
[[nodiscard]] std::string benchmark_xyz_ch4();

// Four pinned cases (one per external engine on H2O) plus the H2/CH4
// geometries above as additional allowlisted inputs.
[[nodiscard]] std::vector<BenchmarkCase> external_benchmark_cases();
[[nodiscard]] std::string_view external_benchmark_provenance() noexcept;

// ---------- captured-output fixtures and parsers ----------

// Illustrative synthetic captured outputs shaped like engine logs for the
// H2O benchmark (one per engine). Each carries a version line, a native-
// unit energy line and an explicit convergence statement. They are
// fixtures for deterministic parser tests, never real engine results.
[[nodiscard]] std::string captured_xtb_h2o_output();
[[nodiscard]] std::string captured_tblite_h2o_output();
[[nodiscard]] std::string captured_cp2k_h2o_output();
[[nodiscard]] std::string captured_psi4_h2o_output();

// Non-converged variants: same shape but with an explicit failure
// statement and no trusted energy.
[[nodiscard]] std::string captured_xtb_nonconverged_output();
[[nodiscard]] std::string captured_tblite_nonconverged_output();
[[nodiscard]] std::string captured_cp2k_nonconverged_output();
[[nodiscard]] std::string captured_psi4_nonconverged_output();
[[nodiscard]] std::string_view captured_output_provenance() noexcept;

// Deterministic parsers over captured logs. Each returns a fully
// attributed ExternalResult in native Hartree units:
//  * energy + converged marker -> Completed + Converged + known energy;
//  * non-converged marker -> Failed + NotConverged + unknown energy;
//  * otherwise -> InvalidOutput + Unknown + unknown energy.
// Version is extracted when present, else left empty (unknown-version).
[[nodiscard]] ExternalResult parse_xtb_output(
    std::string_view stdout_text, std::string_view request_id);
[[nodiscard]] ExternalResult parse_tblite_output(
    std::string_view stdout_text, std::string_view request_id);
[[nodiscard]] ExternalResult parse_cp2k_output(
    std::string_view stdout_text, std::string_view request_id);
[[nodiscard]] ExternalResult parse_psi4_output(
    std::string_view stdout_text, std::string_view request_id);

}  // namespace osp
