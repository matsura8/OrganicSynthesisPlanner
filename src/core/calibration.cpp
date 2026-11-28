// Organic Synthesis Planner - recipe schema, validation and reviewed
// low-risk calibration fixtures (ORD-calibration increment 1).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/calibration.hpp"

#include <string>
#include <utility>

namespace osp {
namespace {

// Fixed-width field encoding for signatures: length-prefixed so embedded
// separators can never collide (reproducible across runs and platforms).
void sig_field(std::string& out, std::string_view name, std::string_view v) {
    out += name;
    out += '=';
    out += std::to_string(v.size());
    out += ':';
    out += v;
    out += ';';
}

bool contains(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

}  // namespace

std::string CalculationRecipe::signature() const {
    std::string s;
    sig_field(s, "engine", engine);
    s += "family=";
    s += to_string(family);
    s += ';';
    sig_field(s, "method", method);
    sig_field(s, "basis", basis);
    s += "disp=";
    s += to_string(dispersion);
    s += ';';
    s += "solvent=";
    s += to_string(solvent);
    s += ';';
    sig_field(s, "charge_spin", charge_spin);
    s += "conf=";
    s += to_string(conformers);
    s += ';';
    s += "thermal=";
    s += to_string(thermal);
    s += ';';
    s += "state=";
    s += to_string(standard_state);
    s += ';';
    sig_field(s, "conv", convergence);
    return s;
}

std::vector<RecipeIssue> validate_recipe(const CalculationRecipe& r) {
    std::vector<RecipeIssue> issues;
    auto add = [&](std::string field, std::string msg) {
        issues.push_back({r.id, std::move(field), std::move(msg)});
    };
    if (r.id.empty())      add("id", "recipe id must be non-empty");
    if (r.version.empty()) add("version", "recipe version must be non-empty");
    if (r.engine.empty())  add("engine", "engine must be non-empty");
    if (r.method.empty())  add("method", "method must be non-empty");
    if (!contains(r.charge_spin, " / "))
        add("charge_spin",
            "charge_spin must record both charge and spin, e.g. \"0 / singlet\"");
    if (r.family == CalcFamily::NumericalReference) {
        if (r.engine != "reference")
            add("engine",
                "numerical-reference recipes must use engine \"reference\"");
        if (r.solvent != SolventModel::Gas)
            add("solvent",
                "numerical-reference recipes must be gas-phase bare references");
        if (r.dispersion != DispersionModel::None)
            add("dispersion",
                "numerical-reference recipes must not claim a dispersion correction");
    }
    if ((r.family == CalcFamily::TransitionState ||
         r.family == CalcFamily::GeometryOptimisation) &&
        r.convergence.empty())
        add("convergence",
            "transition-state and geometry-optimisation recipes must record "
            "convergence thresholds");
    if (r.conformers == ConformerTreatment::BoltzmannWeighted &&
        r.standard_state == StandardState::UnknownState)
        add("standard_state",
            "boltzmann-weighted conformer treatment requires a stated standard state");
    return issues;
}

const CalculationRecipe* CalibrationSet::find_recipe(std::string_view id) const {
    for (const auto& r : recipes)
        if (r.id == id) return &r;
    return nullptr;
}

const RecipeValue* CalibrationSet::find_value(std::string_view id) const {
    for (const auto& v : values)
        if (v.value_id == id) return &v;
    return nullptr;
}

std::vector<RecipeIssue> validate_calibration_set(const CalibrationSet& set) {
    std::vector<RecipeIssue> issues;
    // Unique recipe ids + per-recipe schema.
    for (std::size_t i = 0; i < set.recipes.size(); ++i) {
        const auto& r = set.recipes[i];
        for (std::size_t j = 0; j < i; ++j)
            if (set.recipes[j].id == r.id) {
                issues.push_back({r.id, "id", "duplicate recipe id"});
                break;
            }
        auto ri = validate_recipe(r);
        issues.insert(issues.end(), ri.begin(), ri.end());
    }
    // Unique value ids + referential integrity + field sanity.
    for (std::size_t i = 0; i < set.values.size(); ++i) {
        const auto& v = set.values[i];
        for (std::size_t j = 0; j < i; ++j)
            if (set.values[j].value_id == v.value_id) {
                issues.push_back({v.value_id, "value_id", "duplicate value id"});
                break;
            }
        if (v.value_id.empty())
            issues.push_back({v.value_id, "value_id", "value id must be non-empty"});
        if (v.quantity.empty())
            issues.push_back({v.value_id, "quantity", "quantity must be non-empty"});
        if (v.value.known() && v.units.empty())
            issues.push_back({v.value_id, "units",
                              "a known value must state its units"});
        if (!v.value.known() && v.failure_detail.empty())
            issues.push_back({v.value_id, "failure_detail",
                              "an unknown value must state why it is unknown"});
        if (set.find_recipe(v.recipe_id) == nullptr)
            issues.push_back({v.value_id, "recipe_id",
                              "value references unknown recipe '" + v.recipe_id + "'"});
    }
    return issues;
}

namespace {

CalculationRecipe base_recipe(std::string id, std::string version) {
    CalculationRecipe r;
    r.id = std::move(id);
    r.version = std::move(version);
    r.engine = "xtb";
    r.family = CalcFamily::ScfSinglePoint;
    r.method = "gfn2";
    r.basis = "";  // gfn-xTB carries its own effective Hamiltonian
    r.dispersion = DispersionModel::GrimmeD3;  // gfn2 includes D3(BJ)
    r.solvent = SolventModel::Gas;
    r.charge_spin = "0 / singlet";
    r.conformers = ConformerTreatment::SingleStructure;
    r.thermal = ThermalCorrection::None;
    r.standard_state = StandardState::OneBarGas;
    r.convergence = "SCF 1e-8 Eh";
    r.provenance = "reviewed low-risk synthetic calibration recipe fixture";
    return r;
}

RecipeValue make_value(std::string id, std::string recipe_id,
                       std::string species, std::string quantity,
                       double v, std::string units, double unc) {
    RecipeValue val;
    val.value_id = std::move(id);
    val.recipe_id = std::move(recipe_id);
    val.species_id = std::move(species);
    val.quantity = std::move(quantity);
    val.value = TriValue<double>{v, "fixture:calib-fixture-v1"};
    val.units = std::move(units);
    val.convergence_state = "scf-converged";
    val.uncertainty_kj = TriValue<double>{unc, "fixture:engine-stated"};
    val.uncertainty_note =
        "engine-stated half-width " + std::to_string(unc) + " kJ/mol";
    return val;
}

}  // namespace

std::string_view calibration_fixture_provenance() noexcept {
    return "reviewed low-risk synthetic calibration fixture "
           "(calib-fixture-v1): benign demo esterification-style chemistry, "
           "illustrative numbers only, never real predictions";
}

CalibrationSet make_calibration_fixture_set() {
    CalibrationSet set;
    set.name = "calib-fixture-v1";
    set.provenance = std::string(calibration_fixture_provenance());

    // R1 and R2: identical settings, different ids/versions -> comparable.
    set.recipes.push_back(base_recipe("recipe-xtb-gfn2-v1", "1.0.0"));
    auto r2 = base_recipe("recipe-tblite-gfn2-v1", "1.0.0");
    r2.engine = "tblite";  // engine is part of the signature: R2 != R1
    set.recipes.push_back(std::move(r2));

    // R3: differs from R1 only in basis -> recipe mismatch.
    auto r3 = base_recipe("recipe-xtb-gfn2-def2-v1", "1.0.0");
    r3.basis = "def2-SVP";
    set.recipes.push_back(std::move(r3));

    // R4: differs from R1 only in standard state -> recipe mismatch.
    auto r4 = base_recipe("recipe-xtb-gfn2-1m-v1", "1.0.0");
    r4.standard_state = StandardState::OneMolar;
    set.recipes.push_back(std::move(r4));

    // R5: bare numerical-reference recipe (schema-valid).
    CalculationRecipe r5;
    r5.id = "recipe-ref-dlpno-v1";
    r5.version = "1.0.0";
    r5.engine = "reference";
    r5.family = CalcFamily::NumericalReference;
    r5.method = "DLPNO-CCSD(T)";
    r5.basis = "cc-pV(T+d)Z-F12";
    r5.charge_spin = "0 / singlet";
    r5.standard_state = StandardState::OneBarGas;
    r5.convergence = "TRRHF 1e-8, TRMP2 1e-7";
    r5.provenance = set.provenance;
    set.recipes.push_back(std::move(r5));

    // R6: schema-invalid (missing version, malformed charge_spin,
    // geometry-optimisation without a convergence record).
    CalculationRecipe r6;
    r6.id = "recipe-broken-v1";
    r6.engine = "xtb";
    r6.family = CalcFamily::GeometryOptimisation;
    r6.method = "gfn2";
    r6.charge_spin = "singlet";  // missing charge separator
    r6.standard_state = StandardState::OneBarGas;
    r6.provenance = set.provenance;
    set.recipes.push_back(std::move(r6));

    // Values (each exercises one comparison path; see the evidence fixture
    // for the paired expectations).
    // V1: agreement (experimental, within band).
    set.values.push_back(make_value("val-agree-v1", "recipe-xtb-gfn2-v1",
                                    "mol-ester", "reaction-energy", -32.0,
                                    "kJ/mol", 1.5));
    // V2: recipe mismatch (def2 basis vs the reference-named R1 recipe).
    set.values.push_back(make_value("val-mismatch-v2", "recipe-xtb-gfn2-def2-v1",
                                    "mol-ester2", "reaction-energy", -30.5,
                                    "kJ/mol", 1.5));
    // V3: disagreement (far beyond 2x band).
    set.values.push_back(make_value("val-disagree-v3", "recipe-xtb-gfn2-v1",
                                    "mol-acid", "solvation-energy", -55.0,
                                    "kJ/mol", 2.0));
    // V4: marginal (beyond band, within 2x band).
    set.values.push_back(make_value("val-marginal-v4", "recipe-xtb-gfn2-v1",
                                    "mol-alcohol", "reaction-energy", -20.0,
                                    "kJ/mol", 1.0));
    // V5: computed value unknown (failed calculation) AND reference value
    // unknown -> reference-value-unknown gate fires first.
    RecipeValue v5;
    v5.value_id = "val-unknown-v5";
    v5.recipe_id = "recipe-xtb-gfn2-v1";
    v5.species_id = "mol-unknown";
    v5.quantity = "reaction-energy";
    v5.units = "kJ/mol";
    v5.convergence_state = "not-converged";
    v5.failure_detail = "engine did not converge within 200 cycles";
    set.values.push_back(std::move(v5));
    // V6: known value, no stated uncertainty -> capped at marginal.
    auto v6 = make_value("val-nounc-v6", "recipe-xtb-gfn2-v1",
                         "mol-nounc", "reaction-energy", -41.8, "kJ/mol", 0.0);
    v6.uncertainty_kj = TriValue<double>{};
    v6.uncertainty_note.clear();
    set.values.push_back(std::move(v6));
    // V7: value under the schema-invalid recipe -> schema-invalid abstain.
    set.values.push_back(make_value("val-schema-v7", "recipe-broken-v1",
                                    "mol-ester", "atomisation-energy", -100.0,
                                    "kJ/mol", 1.0));
    // V8: no evidence record for the pair -> missing-evidence abstain.
    set.values.push_back(make_value("val-noref-v8", "recipe-xtb-gfn2-v1",
                                    "mol-noref", "reaction-energy", -10.0,
                                    "kJ/mol", 1.0));
    // V9: units differ from the reference record -> units-mismatch.
    set.values.push_back(make_value("val-units-v9", "recipe-xtb-gfn2-v1",
                                    "mol-ester", "reaction-energy-kcal", -7.7,
                                    "kcal/mol", 0.4));
    // V10: non-converged computed side with evidence present -> non-converged.
    auto v10 = make_value("val-nonconv-v10", "recipe-xtb-gfn2-v1",
                          "mol-nonconv", "reaction-energy", -25.0, "kJ/mol", 1.0);
    v10.convergence_state = "not-converged";
    set.values.push_back(std::move(v10));
    // V11: numerical reference naming R1, computed under R2 (tblite engine)
    // -> recipe mismatch; also proves R1-vs-R1 exact match works via V12.
    set.values.push_back(make_value("val-refmismatch-v11", "recipe-tblite-gfn2-v1",
                                    "mol-ester2", "reaction-energy", -31.2,
                                    "kJ/mol", 0.5));
    // V12: numerical reference naming R1, computed under R1 -> comparable;
    // delta -0.2 within band 4.0+1.5=5.5 -> agreement.
    set.values.push_back(make_value("val-refmatch-v12", "recipe-xtb-gfn2-v1",
                                    "mol-ester3", "reaction-energy", -31.2,
                                    "kJ/mol", 1.5));

    return set;
}

}  // namespace osp
