// Organic Synthesis Planner - batch utility and cost accounting (OSP-APP-06).
// SPDX-License-Identifier: Apache-2.0
//
// Completes the batch-level accounting started by thermal.hpp: heat input,
// heat removal, peak cooling and separation energy, with activation barriers
// and reaction enthalpies kept SEPARATE from purchased utility demand.
// Connects explicit units, batch scale, per-step yields / material balances,
// structured assumptions and yield-scaled reagent costs to route comparisons
// and deterministic readable exports.
//
// Every board, yield, enthalpy, barrier, cost and duty in the demo fixtures
// is ILLUSTRATIVE SYNTHETIC data over benign low-risk educational chemistry,
// never a real plant prediction, catalog price or measured thermochemistry.
// Unknown stays unknown: any unknown yield, cost, enthalpy or separation
// measurement yields an unknown aggregate, never zero.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/evidence.hpp"
#include "core/osp/route.hpp"
#include "core/osp/search.hpp"
#include "core/osp/step_evidence.hpp"
#include "core/osp/thermal.hpp"

namespace osp {

// ---------- provenance ----------

[[nodiscard]] std::string_view demo_accounting_provenance() noexcept;

// ---------- closed unit vocabularies ----------
//
// Batch accounting uses explicit closed vocabularies; anything outside them
// is rejected (nullopt / false), never guessed. Per-mole molecular energies
// reuse convert_to_kj_per_mol() from external_compute.hpp (Hartree, kJ/mol,
// kcal/mol, eV, J/mol); the helpers below cover batch duties, amounts,
// temperatures, times and power.

[[nodiscard]] std::vector<std::string> supported_batch_energy_units();
[[nodiscard]] bool is_supported_batch_energy_unit(std::string_view u) noexcept;
[[nodiscard]] std::optional<double> convert_batch_energy_to_kj(
    double value, std::string_view from_units) noexcept;

[[nodiscard]] std::vector<std::string> supported_power_units();
[[nodiscard]] bool is_supported_power_unit(std::string_view u) noexcept;
[[nodiscard]] std::optional<double> convert_power_to_kw(
    double value, std::string_view from_units) noexcept;

[[nodiscard]] std::vector<std::string> supported_amount_units();
[[nodiscard]] bool is_supported_amount_unit(std::string_view u) noexcept;
[[nodiscard]] std::optional<double> convert_amount_to_mol(
    double value, std::string_view from_units) noexcept;

[[nodiscard]] std::vector<std::string> supported_temp_units();
[[nodiscard]] bool is_supported_temp_unit(std::string_view u) noexcept;
[[nodiscard]] std::optional<double> convert_temp_to_c(
    double value, std::string_view from_units) noexcept;

[[nodiscard]] std::vector<std::string> supported_time_units();
[[nodiscard]] bool is_supported_time_unit(std::string_view u) noexcept;
[[nodiscard]] std::optional<double> convert_time_to_h(
    double value, std::string_view from_units) noexcept;

// ---------- molecular energetics (barriers vs enthalpies) ----------
//
// Per-template reaction enthalpy (signed kJ/mol, negative == exothermic in
// the demo sign convention) and activation barrier (kJ/mol, always >= 0
// when known). BOTH are molecular quantities kept SEPARATE from batch
// utility demand: only the enthalpy's exothermic part sizes heat removal;
// the barrier NEVER enters any duty, peak or total (verified by tests).
// When the board has no row for a template, both stay unknown; the corpus
// legacy energy_kj_per_mol is used as an enthalpy fallback (documented in
// assess_energetics) so pre-existing fixtures keep working, but barriers
// have no fallback and stay unknown.

struct EnergeticsRow {
    std::string template_id;
    TriValue<double> enthalpy_kj_per_mol;
    TriValue<double> barrier_kj_per_mol;
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    std::string note;
};

struct EnergeticsBoard {
    std::string name;
    std::string provenance;
    std::vector<std::string> covered_scopes;
    std::vector<EnergeticsRow> rows;

    [[nodiscard]] const EnergeticsRow* find_row(
        std::string_view template_id) const;
    [[nodiscard]] bool scope_covered(std::string_view scope) const noexcept;
};

[[nodiscard]] EnergeticsBoard make_demo_energetics_board();
[[nodiscard]] std::string_view demo_energetics_provenance() noexcept;
[[nodiscard]] std::vector<ValidationIssue> validate_energetics_board(
    const EnergeticsBoard& board);

struct StepEnergetics {
    std::string step_key;
    std::string template_id;
    TriValue<double> enthalpy_kj_per_mol;
    TriValue<double> barrier_kj_per_mol;
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    bool record_present{false};
    bool out_of_scope{false};
    std::string note;
};

// Scope-enforced per-step energetics. Missing rows and out-of-scope steps
// yield unknown enthalpy/barrier with an explicit note. `corpus_fallback`
// supplies the legacy Template.energy_kj_per_mol as enthalpy when the board
// has no enthalpy (barriers never fall back).
[[nodiscard]] std::vector<StepEnergetics> assess_energetics(
    const SearchRoute& route, const EnergeticsBoard& board,
    const TemplateCorpus* corpus_fallback = nullptr);

// ---------- yields ----------
//
// Per-template isolated yield as a fraction in (0, 1]. Unknown stays
// unknown; zero, negative and >1 values are validation failures, never
// silently clamped.

struct YieldRow {
    std::string template_id;
    TriValue<double> yield_fraction;
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    std::string note;
};

struct YieldBoard {
    std::string name;
    std::string provenance;
    std::vector<std::string> covered_scopes;
    std::vector<YieldRow> rows;

    [[nodiscard]] const YieldRow* find_row(
        std::string_view template_id) const;
    [[nodiscard]] bool scope_covered(std::string_view scope) const noexcept;
};

[[nodiscard]] YieldBoard make_demo_yield_board();
[[nodiscard]] std::string_view demo_yield_provenance() noexcept;
[[nodiscard]] std::vector<ValidationIssue> validate_yield_board(
    const YieldBoard& board);

struct StepYield {
    std::string step_key;
    std::string template_id;
    TriValue<double> yield_fraction;
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
    bool record_present{false};
    bool out_of_scope{false};
    std::string note;
};

[[nodiscard]] std::vector<StepYield> assess_yields(
    const SearchRoute& route, const YieldBoard& board);

// ---------- separation energies ----------
//
// Per-technique batch duties for the purification choice. The utility layer
// picks ONE technique per step from the SeparationBoard verdicts (feasible
// beats limited; infeasible/unsupported/unknown never count as viable) and
// prices it with this board. Demo duties match the legacy scenario LC stage
// so route-level comparisons stay interpretable.

struct SeparationEnergyRow {
    std::string technique;  // "lc" | "distillation"
    TriValue<double> duty_kj_per_batch;
    TriValue<double> electricity_kwh_per_batch;
    std::string source;
    std::string note;
};

struct SeparationEnergyBoard {
    std::string name;
    std::string provenance;
    std::vector<SeparationEnergyRow> rows;

    [[nodiscard]] const SeparationEnergyRow* find_row(
        std::string_view technique) const;
};

[[nodiscard]] SeparationEnergyBoard make_demo_separation_energy_board();
[[nodiscard]] std::string_view demo_separation_energy_provenance() noexcept;
[[nodiscard]] std::vector<ValidationIssue> validate_separation_energy_board(
    const SeparationEnergyBoard& board);

// ---------- material balances ----------
//
// Backwards-required moles from the target batch through per-step yields.
// Assumptions (explicit, recorded per report):
//  * 1:1 stoichiometry per reactant (each reactant needs the full step
//    product moles divided by the step yield);
//  * shared molecules sum across consuming steps (conservative);
//  * any unknown yield, zero/non-positive target, or unknown downstream
//    requirement propagates unknown upstream, never a guess.
// Steps are processed from the final product backwards using depth order
// (depth 0 == final step first); per-molecule requirements accumulate.

struct StepMaterial {
    std::string step_key;
    std::string template_id;
    std::vector<std::string> reactant_ids;
    std::string product_id;
    TriValue<double> yield_fraction;
    TriValue<double> product_mol;        // moles of product this step must make
    TriValue<double> reactant_mol_each;  // moles per reactant (1:1 assumption)
    bool record_present{false};
    bool out_of_scope{false};
    std::string note;
};

struct MoleculeRequirement {
    std::string molecule_id;
    TriValue<double> required_mol;
    bool is_leaf{false};  // true when no step in the route produces it
};

struct MaterialBalance {
    std::string route_id;
    double target_mol{0.0};
    std::vector<StepMaterial> steps;  // route order (final step first)
    std::vector<MoleculeRequirement> molecules;  // sorted by id
    TriValue<double> total_feedstock_mol;
    TriValue<double> overall_yield;  // product of step yields, else unknown
    int unknown_fields{0};
    std::vector<std::string> notes;
    std::string provenance;
};

[[nodiscard]] MaterialBalance compute_material_balance(
    const SearchRoute& route, const YieldBoard& board, double target_mol);

// ---------- yield-scaled costs ----------
//
// Reagent + feedstock costs scaled by the material balance (moles required).
// Assumptions (explicit per report):
//  * reagents are consumed at 1 mol per mol of step product;
//  * feedstocks are priced per mole from the inventory line;
//  * any unknown cost, unknown required moles, or missing record yields an
//    unknown step/route total, never zero.
// The legacy unscaled RouteFacts totals are left untouched for backward
// compatibility; this report is the scale-aware view.

struct StepCost {
    std::string step_key;
    std::string template_id;
    TriValue<double> required_mol;  // step product moles from the balance
    std::vector<std::string> reagent_ids;
    TriValue<double> step_reagent_cost_usd;
    std::string note;
};

struct LeafCost {
    std::string molecule_id;
    TriValue<double> required_mol;
    TriValue<double> cost_usd;
    std::string source;
};

struct CostReport {
    std::string route_id;
    double target_mol{0.0};
    std::vector<StepCost> steps;
    std::vector<LeafCost> leaves;  // sorted by molecule id
    TriValue<double> total_reagent_cost_usd;
    TriValue<double> total_feedstock_cost_usd;
    TriValue<double> total_cost_usd;
    int unknown_fields{0};
    std::vector<std::string> notes;
    std::string provenance;
};

[[nodiscard]] CostReport compute_scaled_costs(
    const SearchRoute& route, const Dataset& ds, const Inventory& inv,
    const MaterialBalance& material);

// ---------- completed batch utilities ----------
//
// Yield-scaled heat duties plus purchased cooling electricity and per-step
// separation energy. Molecular enthalpy sizes the exotherm; the barrier is
// carried alongside for display and NEVER enters any duty or total.
// Hold times come from the ConditionsBoard time_h when known and positive,
// else the documented 1 h demo default. Cooling electricity is
// heat_removed_kj / COP / 3600 (kWh). Separation picks one technique per
// step by verdict tier (feasible > limited; infeasible/unsupported/unknown
// never viable) then lower total kJ-equivalent. Route totals sum known
// steps; any unknown step duty yields an unknown route total.
// `base_thermal` is the legacy unscaled compute_thermal() report, kept for
// backward-compatible display and cross-checks.

struct StepUtility {
    std::string step_key;
    std::string template_id;
    TriValue<double> enthalpy_kj_per_mol;
    TriValue<double> barrier_kj_per_mol;  // separate, never in duties
    TriValue<double> required_mol;
    TriValue<double> heat_added_kj;
    TriValue<double> heat_removed_kj;
    TriValue<double> peak_cooling_kw;
    TriValue<double> cooling_electricity_kwh;
    TriValue<double> separation_kj;
    TriValue<double> separation_kwh;
    std::string separation_technique;  // "lc" | "distillation" | "none"
    std::string note;
};

struct UtilityReport {
    std::string route_id;
    std::string scenario_name;
    double target_mol{0.0};
    std::vector<StepUtility> steps;
    ThermalReport base_thermal;  // legacy unscaled duties, for compatibility
    TriValue<double> heat_added_kj;
    TriValue<double> heat_removed_kj;
    TriValue<double> peak_cooling_kw;
    TriValue<double> cooling_electricity_kwh;
    TriValue<double> separation_kj;
    TriValue<double> separation_kwh;
    TriValue<double> total_energy_kj;  // added + removed + sep duty + elec
    TriValue<double> total_purchased_kwh;  // cooling + separation electricity
    int unknown_fields{0};
    std::vector<std::string> notes;
    std::vector<std::string> assumptions;
    std::string provenance;
};

[[nodiscard]] UtilityReport compute_utility(
    const SearchRoute& route, const TemplateCorpus& corpus,
    const EnergeticsBoard& energetics, const YieldBoard& yields,
    const ConditionsBoard& conditions, const SeparationBoard& separation,
    const SeparationEnergyBoard& sep_energy, const Scenario& scenario,
    double target_mol);

// ---------- route accounting aggregate ----------

struct RouteAccounting {
    std::string route_id;
    double target_mol{0.0};
    MaterialBalance material;
    CostReport costs;
    UtilityReport utility;
    std::vector<StepEnergetics> energetics;
    std::vector<std::string> assumptions;
    std::string provenance;
};

[[nodiscard]] RouteAccounting compute_route_accounting(
    const SearchRoute& route, const Dataset& ds,
    const TemplateCorpus& corpus, const Inventory& inv,
    const EnergeticsBoard& energetics, const YieldBoard& yields,
    const ConditionsBoard& conditions, const SeparationBoard& separation,
    const SeparationEnergyBoard& sep_energy, const Scenario& scenario,
    double target_mol);

[[nodiscard]] bool accounting_complete(const RouteAccounting& a) noexcept;

// ---------- presentation (shared by CLI, GUI, tests, exports) ----------

[[nodiscard]] std::string format_amount_mol(const TriValue<double>& v);
[[nodiscard]] std::string format_yield(const TriValue<double>& v);
[[nodiscard]] std::string format_energetics(const StepEnergetics& e);
[[nodiscard]] std::string format_material(const MaterialBalance& m);
[[nodiscard]] std::string format_scaled_cost(const CostReport& c);
[[nodiscard]] std::string format_utility(const UtilityReport& u);
[[nodiscard]] std::string format_accounting(const RouteAccounting& a);
[[nodiscard]] std::string format_assumptions(
    const std::vector<std::string>& assumptions);

// ---------- deterministic readable exports ----------
//
// Route-level CSV (one row per route, id order) and per-step CSV (one row
// per step, route-id then step-key order). Unknowns render as the literal
// "unknown", never zero-filled. Comment lines (#) carry the format version,
// provenance, scenario, units and assumptions so the file is self-describing.
// Byte-stable: same inputs always produce identical bytes.

[[nodiscard]] std::string accounting_csv_header();
[[nodiscard]] std::string accounting_step_csv_header();
[[nodiscard]] std::string export_accounting_csv(
    const std::vector<RouteAccounting>& rows, const std::string& provenance,
    const Scenario& scenario);
[[nodiscard]] std::string export_step_accounting_csv(
    const std::vector<RouteAccounting>& rows, const std::string& provenance,
    const Scenario& scenario);

}  // namespace osp
