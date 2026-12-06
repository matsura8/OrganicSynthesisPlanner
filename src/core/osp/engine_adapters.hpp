// Organic Synthesis Planner - typed calculation-engine adapter interfaces
// (OSP-BUILD-04).
// SPDX-License-Identifier: Apache-2.0
//
// Isolated adapter seams for the roadmap's compute engines (RDKit, tblite,
// xTB, CP2K, Psi4). Following the OSP-BUILD-02 pattern, the core NEVER links an
// engine directly and NEVER performs network or process I/O itself: probe
// and run hooks are injected, so the default offline build works with zero
// engines installed and tests inject canned results. When an engine is not
// available the adapter returns an explicit unavailable state and callers
// fall back to curated fixture data - the fallback is always labelled, never
// silently substituted.
//
// Engine outputs (energies, barriers) are kept distinct from experimental
// and reviewed-template evidence per the roadmap.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/evidence.hpp"

namespace osp {

// The engines this milestone defines adapter seams for. Psi4 is the
// planned wavefunction/DFT reference adapter (OSP-CALIB-04); it is a
// command-line engine like xtb/cp2k and is probed the same explicit way.
enum class EngineKind : std::uint8_t {
    Rdkit,
    Tblite,
    Xtb,
    Cp2k,
    Psi4,
    // OSP-COMPUTE-08: PySCF single points on worker runners (HF, DFT, MP2,
    // CCSD; GPU4PySCF when the runner has a usable GPU).
    Pyscf,
    // OSP-COMPUTE-09: GFN2-xTB optimisation + properties (energy, frontier
    // orbitals, charges, Fukui indices) for submitted 3D structures.
    XtbProps,
    // OSP-COMPUTE-10: PySCF single point (optionally with gradient) plus
    // properties (orbitals, dipole, Mulliken charges, Mayer bond orders)
    // for submitted 3D structures, with IEF-PCM in a named solvent.
    PyscfProps,
};

[[nodiscard]] constexpr std::string_view to_string(EngineKind e) noexcept {
    switch (e) {
        case EngineKind::Rdkit:  return "rdkit";
        case EngineKind::Tblite: return "tblite";
        case EngineKind::Xtb:    return "xtb";
        case EngineKind::Cp2k:   return "cp2k";
        case EngineKind::Psi4:   return "psi4";
        case EngineKind::Pyscf:  return "pyscf";
        case EngineKind::XtbProps: return "xtbprops";
        case EngineKind::PyscfProps: return "pyscfprops";
    }
    return "invalid";
}

// Availability state of one engine on this host. Explicit states keep
// "not installed", "installed but not probed", and "probe failed" distinct.
enum class EngineAvailability : std::uint8_t {
    Available,          // probe hook reported the engine responds
    NotInstalled,       // probe hook reports the binary/library is absent
    NotProbed,          // no probe hook injected: state unknown, never assumed
    ProbeFailed,        // probe ran but the engine did not answer validly
};

[[nodiscard]] constexpr std::string_view to_string(EngineAvailability a) noexcept {
    switch (a) {
        case EngineAvailability::Available:    return "available";
        case EngineAvailability::NotInstalled: return "not-installed";
        case EngineAvailability::NotProbed:    return "not-probed";
        case EngineAvailability::ProbeFailed:  return "probe-failed";
    }
    return "invalid";
}

// Injectable probe hook: returns the engine's version string when the
// engine answers, nullopt when it is absent or unresponsive. Implementing
// this with a real process/library probe is a later milestone; the CLI
// injects a PATH-lookup probe and tests inject canned answers.
using EngineProbe = std::function<std::optional<std::string>(EngineKind kind)>;

struct EngineStatus {
    EngineKind kind{EngineKind::Rdkit};
    EngineAvailability availability{EngineAvailability::NotProbed};
    std::string version;            // empty unless Available
    std::string probe_detail;       // human-readable probe outcome
};

// Probe every engine through one injected hook. Deterministic order:
// rdkit, tblite, xtb, cp2k, psi4.
[[nodiscard]] std::vector<EngineStatus> probe_engines(const EngineProbe& probe);

// ---------- typed calculation request/result ----------

// One isolated calculation request. `species_ids` reference curated demo
// molecules; the adapter seam never invents structures.
struct CalcRequest {
    EngineKind engine{EngineKind::Tblite};
    std::string method;             // e.g. "gfn2", "B3LYP/def2-SVP" (recorded verbatim)
    std::string charge_spin;        // e.g. "0 / singlet"
    std::string solvent_model;      // e.g. "gas", "ALPB(water)"
    std::vector<std::string> species_ids;
    std::string request_id;         // caller-assigned, echoed in the result
    // OSP-COMPUTE-09/10 (engines xtbprops, pyscfprops): one XYZ block per species id,
    // validated strictly by the worker policy. Empty for every other engine.
    std::vector<std::string> structures;
};

// Explicit outcome states for a calculation. Failure states are distinct so
// gaps are reportable and fallback decisions are auditable.
enum class CalcStatus : std::uint8_t {
    Completed,        // engine returned a converged numeric result
    EngineUnavailable,// engine not Available for this host/build
    Failed,           // engine ran but did not converge / errored
    Timeout,          // engine did not answer within the limit
    InvalidOutput,    // output arrived but was not interpretable
};

[[nodiscard]] constexpr std::string_view to_string(CalcStatus s) noexcept {
    switch (s) {
        case CalcStatus::Completed:        return "completed";
        case CalcStatus::EngineUnavailable: return "engine-unavailable";
        case CalcStatus::Failed:           return "failed";
        case CalcStatus::Timeout:          return "timeout";
        case CalcStatus::InvalidOutput:    return "invalid-output";
    }
    return "invalid";
}

// One numeric energy in kJ/mol. Kept as a typed record so a computed value
// is never confused with a reviewed-template fixture value.
struct CalcEnergy {
    std::string species_id;
    TriValue<double> energy_kj_per_mol;  // unknown when the engine omitted it
    std::string convergence;             // e.g. "scf-converged" or "not-converged"
    // OSP-COMPUTE-09 (xtbprops): JSON object with energy_eh, homo_ev, lumo_ev,
    // dipole_d and per-atom charges, f_plus, f_minus (input atom order).
    std::string properties;
};

struct CalcResult {
    std::string request_id;
    EngineKind engine{EngineKind::Tblite};
    CalcStatus status{CalcStatus::EngineUnavailable};
    std::vector<CalcEnergy> energies;
    std::string engine_version;     // recorded for reproducibility
    std::string detail;             // failure/timeout/invalid-output explanation
    double wall_seconds{0.0};       // recorded runtime, demo precision
};

// Injectable run hook: executes one request and returns the raw result.
// Tests inject canned results; a live process adapter is a later milestone.
using EngineRun = std::function<CalcResult(const CalcRequest& req)>;

// Execute one calculation through the adapter seam. Guarantees:
//  * if `run` is empty -> EngineUnavailable result (never a fake number);
//  * the request id and engine are always echoed into the result;
//  * a Completed result with any non-converged or unknown energy is
//    downgraded to InvalidOutput (numbers must be trustworthy to count).
[[nodiscard]] CalcResult run_calculation(const CalcRequest& req,
                                         const EngineRun& run);

// ---------- fixture fallback ----------

// Curated fixture energy used when an engine is unavailable. The fallback
// record is explicitly labelled (source prefix "fixture:") and carries
// EvidenceKind::SyntheticFixture provenance so it is never mistaken for a
// computed value.
struct FallbackEnergy {
    std::string species_id;
    TriValue<double> energy_kj_per_mol;
    std::string citation;
};

[[nodiscard]] std::vector<FallbackEnergy> fixture_energies_for(
    const CalcRequest& req);

// Resolve one request: try the engine, and on any non-Completed status fall
// back to the curated fixtures, reporting WHICH path produced each number.
struct ResolvedEnergy {
    std::string species_id;
    TriValue<double> energy_kj_per_mol;
    bool from_engine{false};        // false => curated fixture fallback
    std::string origin;             // "engine:<ver>" or "fixture:<citation>"
};

[[nodiscard]] std::vector<ResolvedEnergy> resolve_energies(
    const CalcRequest& req, const EngineRun& run);

// Local availability check for the CLI: a PATH-lookup probe for the
// command-line engines (xtb, cp2k, psi4) and the compiled-RDKit flag for
// rdkit; tblite is library-only and reports not-probed without a native
// build. Returns statuses with provenance stating the check was a PATH
// lookup.
[[nodiscard]] std::vector<EngineStatus> probe_local_engines();
[[nodiscard]] std::string_view engine_probe_provenance() noexcept;

}  // namespace osp
