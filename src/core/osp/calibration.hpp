// Organic Synthesis Planner - versioned calculation recipes and calibration
// provenance (ORD-calibration increment 1).
// SPDX-License-Identifier: Apache-2.0
//
// A CalculationRecipe pins every parameter that must match for two computed
// values to be comparable: engine, method, basis, dispersion, solvation
// model, charge/spin, conformer treatment, numerical convergence settings,
// thermal-correction treatment and standard state. Recipes are versioned and
// validated against a closed schema vocabulary BEFORE any comparison is
// attempted. This increment deliberately stops at fixed-recipe comparison:
// no fitting, no training, no live engine service, no external publication.
//
// Reproducibility rules enforced here:
//  * unknown values stay unknown (TriValue), never zero-filled;
//  * a comparison is only "comparable" when BOTH sides are schema-valid and
//    their recipe signatures match exactly (when the reference names one);
//  * every comparison carries a ProvenanceRecord naming the recipe ids,
//    versions and evidence classes on both sides.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/evidence.hpp"   // EvidenceKind, Confidence
#include "core/osp/route.hpp"      // TriValue

namespace osp {

// ---------- closed schema vocabulary ----------

// Calculation families this milestone recognises. Anything outside this
// closed set is a schema violation, not a free-form string.
enum class CalcFamily : std::uint8_t {
    ScfSinglePoint,       // converged electronic energy of one species
    GeometryOptimisation, // relaxed structure (energy at the minimum)
    TransitionState,      // saddle point + frequency check -> barrier
    Thermochemistry,      // thermal correction / enthalpy of a species
    NumericalReference,   // high-level reference value (GMTKN55-style)
};

[[nodiscard]] constexpr std::string_view to_string(CalcFamily f) noexcept {
    switch (f) {
        case CalcFamily::ScfSinglePoint:       return "scf-single-point";
        case CalcFamily::GeometryOptimisation: return "geometry-optimisation";
        case CalcFamily::TransitionState:      return "transition-state";
        case CalcFamily::Thermochemistry:      return "thermochemistry";
        case CalcFamily::NumericalReference:   return "numerical-reference";
    }
    return "invalid";
}

// Closed solvation-model vocabulary. "gas" is an explicit standard-state
// choice, not an absence of data.
enum class SolventModel : std::uint8_t {
    Gas,
    CpcmWater,
    CpcmAcetonitrile,
    AlpbWater,
};

[[nodiscard]] constexpr std::string_view to_string(SolventModel s) noexcept {
    switch (s) {
        case SolventModel::Gas:              return "gas";
        case SolventModel::CpcmWater:        return "cpcm(water)";
        case SolventModel::CpcmAcetonitrile: return "cpcm(acetonitrile)";
        case SolventModel::AlpbWater:        return "alpb(water)";
    }
    return "invalid";
}

// Closed dispersion-correction vocabulary.
enum class DispersionModel : std::uint8_t {
    None,
    GrimmeD3,
    GrimmeD4,
};

[[nodiscard]] constexpr std::string_view to_string(DispersionModel d) noexcept {
    switch (d) {
        case DispersionModel::None:     return "none";
        case DispersionModel::GrimmeD3: return "grimme-d3";
        case DispersionModel::GrimmeD4: return "grimme-d4";
    }
    return "invalid";
}

// Conformer treatment for multi-conformer species.
enum class ConformerTreatment : std::uint8_t {
    SingleStructure,   // one curated structure only
    BoltzmannWeighted, // weighted ensemble, weights recorded separately
    LowestEnergyOnly,  // best of an explicit search
};

[[nodiscard]] constexpr std::string_view to_string(ConformerTreatment c) noexcept {
    switch (c) {
        case ConformerTreatment::SingleStructure:   return "single-structure";
        case ConformerTreatment::BoltzmannWeighted: return "boltzmann-weighted";
        case ConformerTreatment::LowestEnergyOnly:  return "lowest-energy-only";
    }
    return "invalid";
}

// Thermal-correction treatment. A barrier without a stated thermal policy
// is not comparable to one with a policy.
enum class ThermalCorrection : std::uint8_t {
    None,              // electronic energy only
    Harmonic298K,      // standard harmonic-oscillator 298.15 K
    Quasiharmonic298K, // quasi-harmonic variant
};

[[nodiscard]] constexpr std::string_view to_string(ThermalCorrection t) noexcept {
    switch (t) {
        case ThermalCorrection::None:              return "none";
        case ThermalCorrection::Harmonic298K:      return "harmonic-298k";
        case ThermalCorrection::Quasiharmonic298K: return "quasiharmonic-298k";
    }
    return "invalid";
}

// Standard-state convention. Comparing values under different conventions
// is a recipe mismatch, never silently corrected.
enum class StandardState : std::uint8_t {
    OneMolar,     // 1 mol/L solution convention
    OneBarGas,    // 1 bar ideal-gas convention
    UnknownState, // not recorded -> blocks comparability
};

[[nodiscard]] constexpr std::string_view to_string(StandardState s) noexcept {
    switch (s) {
        case StandardState::OneMolar:     return "1-molar";
        case StandardState::OneBarGas:    return "1-bar-gas";
        case StandardState::UnknownState: return "state-unknown";
    }
    return "invalid";
}

// ---------- the versioned recipe ----------

// One pinned calculation recipe. `id` is a stable project-assigned key
// (e.g. "recipe-xtb-gfn2-v1"); engine/method/basis strings are recorded
// verbatim from the engine invocation.
struct CalculationRecipe {
    std::string id;       // stable recipe key, non-empty
    std::string version;  // recipe version, non-empty
    std::string engine;   // e.g. "xtb", "tblite", "cp2k", "psi4", "reference"
    CalcFamily family{CalcFamily::ScfSinglePoint};
    std::string method;   // e.g. "gfn2", "B3LYP", "DLPNO-CCSD(T)"
    std::string basis;    // e.g. "", "def2-SVP", "cc-pV(T+d)Z-F12"
    DispersionModel dispersion{DispersionModel::None};
    SolventModel solvent{SolventModel::Gas};
    std::string charge_spin;  // e.g. "0 / singlet", "0 / doublet"
    ConformerTreatment conformers{ConformerTreatment::SingleStructure};
    ThermalCorrection thermal{ThermalCorrection::None};
    StandardState standard_state{StandardState::UnknownState};
    // Numerical convergence thresholds, engine-verbatim strings
    // (e.g. "SCF 1e-8 Eh", "GRAD 1e-3 Eh/bohr"). Empty = not recorded.
    std::string convergence;
    std::string provenance;  // what this recipe description came from

    // Deterministic signature: identical signature <=> identical settings.
    // Excludes id/version/provenance (identity metadata) so two recipes
    // pinned with the same settings compare; includes every setting that
    // changes the meaning of the number.
    [[nodiscard]] std::string signature() const;
};

// Schema validation issue for one recipe field.
struct RecipeIssue {
    std::string recipe_id;
    std::string field;
    std::string message;
};

// Validates one recipe against the closed schema. Rules:
//  * id, version, engine and method non-empty;
//  * charge_spin must contain " / " (charge and spin both recorded);
//  * numerical-reference recipes must use engine "reference" and keep the
//    bare-reference treatment (solvent gas, dispersion none);
//  * TransitionState and GeometryOptimisation recipes must record a
//    non-empty convergence string;
//  * BoltzmannWeighted conformer treatments require a known standard state.
// Returns one issue per problem; empty result == schema-valid.
[[nodiscard]] std::vector<RecipeIssue> validate_recipe(
    const CalculationRecipe& recipe);

// ---------- recipe-attached computed values ----------

// One computed value produced under one recipe. The recipe id must resolve
// to a registered recipe; the value itself is a TriValue so a failed or
// omitted calculation stays unknown.
struct RecipeValue {
    std::string value_id;           // unique within a comparison set
    std::string recipe_id;          // must exist in the recipe registry
    std::string species_id;         // curated species this value describes
    std::string quantity;           // e.g. "electronic-energy", "barrier"
    TriValue<double> value;         // numeric value in `units`
    std::string units;              // e.g. "kJ/mol"
    std::string convergence_state;  // e.g. "scf-converged", "not-converged"
    TriValue<double> uncertainty_kj;   // stated half-width when available
    std::string uncertainty_note;      // engine-stated uncertainty, verbatim
    std::string failure_detail;        // non-empty when the value is unknown
};

// Registry of recipes + values forming one calibration comparison world.
struct CalibrationSet {
    std::string name;        // e.g. "calib-fixture-v1"
    std::string provenance;  // always states: synthetic/reviewed demo
    std::vector<CalculationRecipe> recipes;
    std::vector<RecipeValue> values;

    [[nodiscard]] const CalculationRecipe* find_recipe(std::string_view id) const;
    [[nodiscard]] const RecipeValue* find_value(std::string_view id) const;
};

// Referential + schema validation over a whole set: recipe schema, unique
// recipe/value ids, every value's recipe_id resolves, value units and
// quantity non-empty, unknown values carry a failure detail.
[[nodiscard]] std::vector<RecipeIssue> validate_calibration_set(
    const CalibrationSet& set);

// ---------- the reviewed low-risk fixture datasets ----------

// Reviewed low-risk recipe/value fixture set (benign demo chemistry:
// esterification-style species already used by the synthetic dataset).
// Contains: two numerically identical recipes under different ids, recipes
// differing only in basis / only in standard state, one bare numerical-
// reference recipe, one schema-invalid recipe, and values exercising every
// comparison path (agreement, marginal, disagreement, each abstention).
// Deterministic: same call => byte-identical content.
[[nodiscard]] CalibrationSet make_calibration_fixture_set();
[[nodiscard]] std::string_view calibration_fixture_provenance() noexcept;

}  // namespace osp
