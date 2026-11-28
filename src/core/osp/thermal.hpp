// Organic Synthesis Planner - batch-level heat and energy model (OSP-BUILD-04).
// SPDX-License-Identifier: Apache-2.0
//
// Separates MOLECULAR quantities (per-mole reaction enthalpy carried by the
// reviewed demo templates) from BATCH-dependent process quantities: heat
// added, heat removed, peak cooling demand and purchased utility energy,
// including a purification stage. All numbers are explicitly synthetic
// fixture values over benign demo chemistry, never real plant predictions.
//
// Reproducibility: every computation takes an explicit Scenario (batch size,
// temperatures, hold times, utility assumptions). The demo scenario factory
// is versioned ("demo-scenario-v1") so a receipt can be replayed exactly.
// Unknown stays unknown: a step without a curated enthalpy contributes an
// unknown aggregate, never zero.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/assessments.hpp"
#include "core/osp/route.hpp"
#include "core/osp/search.hpp"

namespace osp {

// ---------- reproducible scenario inputs ----------

// One purification stage's energy demand inputs (demo fixture values).
struct PurificationEnergyInput {
    std::string technique;        // "lc" | "distillation" | "none"
    TriValue<double> duty_kj_per_batch;    // energy the technique needs
    TriValue<double> electricity_kwh_per_batch; // purchased electricity
    std::string source;
};

// A fully explicit, versioned process scenario. Deterministic inputs in,
// deterministic numbers out.
struct Scenario {
    std::string name;             // e.g. "demo-scenario-v1"
    std::string provenance;       // always states: synthetic fixture assumptions
    double batch_mol{1.0};        // scale of the demo batch (moles of target)
    double heat_up_from_c{20.0};  // starting temperature
    double heat_up_to_c{25.0};    // reaction temperature reached
    double cp_j_per_mol_k{150.0}; // demo volumetric heat capacity per mole
    double cooling_cop{2.0};      // demo chiller coefficient of performance
    double steam_kj_per_kwh_equiv{3600.0}; // demo utility conversion
    std::vector<PurificationEnergyInput> purification;  // per technique
    // Loss factor applied to heat REMOVED (jacket losses), demo assumption.
    double removal_loss_factor{1.10};

    [[nodiscard]] std::string describe() const;  // stable, replayable summary
};

// The versioned demo scenario used by the CLI and the tests.
[[nodiscard]] Scenario make_demo_scenario();
[[nodiscard]] std::string_view demo_scenario_provenance() noexcept;

// ---------- per-step batch thermal record ----------

// One step's batch-level thermal contribution. Molecular enthalpy
// (kJ/mol, from the template) is kept SEPARATE from batch duties (kJ/batch).
struct StepThermal {
    std::string step_key;                 // "<template-id>@<depth>"
    TriValue<double> molecular_enthalpy_kj_per_mol;  // signed: <0 exothermic
    TriValue<double> heat_added_kj;       // sensible heat to reach setpoint
    TriValue<double> heat_removed_kj;     // exotherm + losses (>= 0 when known)
    TriValue<double> peak_cooling_kw;     // demo: exotherm over hold time
    std::string note;                     // e.g. "enthalpy unknown - duties unknown"
};

// ---------- route-level thermal report ----------

struct ThermalReport {
    std::string route_id;
    std::string scenario_name;            // which scenario produced this
    std::vector<StepThermal> steps;
    // Route aggregates (unknown if ANY contributing step is unknown).
    TriValue<double> heat_added_kj;
    TriValue<double> heat_removed_kj;
    TriValue<double> peak_cooling_kw;
    TriValue<double> purification_electricity_kwh;  // purchased utility energy
    TriValue<double> total_energy_kj;     // heat added + removed + purification
    int unknown_fields{0};                // count of unknown components
    std::vector<std::string> notes;       // explicit gap statements
};

// Compute the batch thermal report for one searched route under one
// scenario. Deterministic: same route + same scenario -> same numbers.
// A step whose template enthalpy is unknown yields unknown duties for that
// step and an unknown route aggregate (never zero-filled).
//
// `step_enthalpy_override` (optional) supplies the signed molecular enthalpy
// per step directly, in route-step order, bypassing the corpus lookup. It
// exists for scenario studies and tests that need a specific demo enthalpy
// (e.g. an exothermic step) without mutating the curated corpus. When the
// vector is empty the corpus record is used, as normal.
[[nodiscard]] ThermalReport compute_thermal(
    const SearchRoute& route, const TemplateCorpus& corpus,
    const Scenario& scenario,
    const std::vector<TriValue<double>>& step_enthalpy_override = {});

// Energy ranking over several routes: lower total_energy_kj is better;
// routes with unknown totals rank after all known ones and are reported
// as unknown rather than guessed. Ties break on route id (deterministic).
struct EnergyRankedRoute {
    std::string route_id;
    TriValue<double> total_energy_kj;
    int unknown_fields{0};
};

struct EnergyRanking {
    std::vector<EnergyRankedRoute> ranked;   // best first
    bool ties_present{false};
    int unknown_total_count{0};              // routes kept, ranked last
    std::string scenario_name;
};

[[nodiscard]] EnergyRanking rank_routes_by_energy(
    const std::vector<ThermalReport>& reports);

}  // namespace osp
