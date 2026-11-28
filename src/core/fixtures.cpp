// Organic Synthesis Planner - synthetic fixture dataset implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/fixtures.hpp"

namespace osp {
namespace {

constexpr const char* kProvenance =
    "synthetic-fixture-v1: all values are illustrative scaffolding data, "
    "not chemistry predictions or real catalog values";

Molecule mol(std::string id, std::string name, std::string smiles,
             StereoStatus stereo, std::vector<Atom> atoms) {
    Molecule m;
    m.id = std::move(id);
    m.name = std::move(name);
    m.smiles_hint = std::move(smiles);
    m.stereo = stereo;
    m.atoms = std::move(atoms);
    return m;
}

Reagent reag(std::string id, std::string name, std::optional<double> cost,
             HazardStatus hazard) {
    Reagent r;
    r.id = std::move(id);
    r.name = std::move(name);
    r.cost_usd_per_mol = TriValue<double>{cost, "fixture:synthetic-catalog-v1"};
    r.hazard = hazard;
    return r;
}

Step step(std::string id, std::string name,
          std::vector<std::string> reactants, std::vector<std::string> products,
          std::vector<std::string> reagents, std::optional<double> energy) {
    Step s;
    s.id = std::move(id);
    s.name = std::move(name);
    s.reactant_ids = std::move(reactants);
    s.product_ids = std::move(products);
    s.reagent_ids = std::move(reagents);
    s.energy_kj_per_mol = TriValue<double>{energy, "fixture:synthetic-energy-v1"};
    return s;
}

Route route(std::string id, std::string name, std::vector<std::string> steps,
            std::string target) {
    Route r;
    r.id = std::move(id);
    r.name = std::move(name);
    r.step_ids = std::move(steps);
    r.target_molecule_id = std::move(target);
    return r;
}

}  // namespace

Dataset make_synthetic_dataset() {
    Dataset ds;
    ds.name = "synthetic-fixture-v1";
    ds.provenance = kProvenance;

    ds.molecules = {
        mol("mol-sm-a", "Synthetic SM A", "CC(=O)O", StereoStatus::Absent,
            {{"C", 0, false, {}}, {"C", 1, false, {}}, {"O", 2, false, {}},
             {"O", 3, false, {}}}),
        mol("mol-sm-b", "Synthetic SM B (stereo specified)", "C[C@H](N)C(=O)O",
            StereoStatus::Specified,
            {{"C", 0, false, {}}, {"C", 1, true, {"@@"}}, {"N", 2, false, {}},
             {"C", 3, false, {}}, {"O", 4, false, {}}, {"O", 5, false, {}}}),
        mol("mol-intermediate", "Synthetic Intermediate", "CC(=O)OC",
            StereoStatus::Unspecified,
            {{"C", 0, false, {}}, {"C", 1, false, {}}, {"O", 2, false, {}},
             {"C", 3, true, {}}, {"H", 4, false, {}}}),
        mol("mol-target", "Synthetic Target", "CC(C)OC(=O)C",
            StereoStatus::Unknown,
            {{"C", 0, false, {}}, {"C", 1, true, {}}, {"C", 2, false, {}},
             {"O", 3, false, {}}, {"C", 4, false, {}}, {"O", 5, false, {}}}),
        mol("mol-other-target", "Other Synthetic Target", "CCNCC",
            StereoStatus::Absent,
            {{"C", 0, false, {}}, {"C", 1, false, {}}, {"N", 2, false, {}},
             {"C", 3, false, {}}, {"C", 4, false, {}}}),
    };

    ds.reagents = {
        reag("rg-cat-cheap", "Synthetic Catalyst Cheap", 12.50,
             HazardStatus::ScreenedSafer),
        reag("rg-cat-pricey", "Synthetic Catalyst Pricey", 87.00,
             HazardStatus::ScreenedSafer),
        reag("rg-solvent-caution", "Synthetic Solvent Caution", 4.25,
             HazardStatus::ScreenedCaution),
        reag("rg-ligand-unknown-cost", "Synthetic Ligand (cost unknown)",
             std::nullopt, HazardStatus::ScreenedSafer),
        reag("rg-base-unknown-hazard", "Synthetic Base (hazard unknown)", 9.99,
             HazardStatus::Unknown),
    };

    ds.steps = {
        step("st-esterify", "Synthetic esterification",
             {"mol-sm-a"}, {"mol-intermediate"},
             {"rg-cat-cheap"}, 42.0),
        step("st-esterify-alt", "Synthetic esterification (alt catalyst)",
             {"mol-sm-a"}, {"mol-intermediate"},
             {"rg-cat-pricey", "rg-solvent-caution"}, 38.0),
        step("st-coupling", "Synthetic coupling",
             {"mol-intermediate", "mol-sm-b"}, {"mol-target"},
             {"rg-base-unknown-hazard"}, 65.0),
        step("st-coupling-unknown-energy", "Synthetic coupling (energy unknown)",
             {"mol-intermediate", "mol-sm-b"}, {"mol-target"},
             {"rg-ligand-unknown-cost"}, std::nullopt),
        step("st-aminate", "Synthetic amination",
             {"mol-sm-a"}, {"mol-other-target"},
             {"rg-base-unknown-hazard"}, 51.0),
    };

    ds.routes = {
        // Cheapest, 2 steps, all known, one unknown-hazard reagent.
        route("route-a", "Route A (cheap)", {"st-esterify", "st-coupling"},
              "mol-target"),
        // Pricier and caution-flagged solvent, 2 steps, all known.
        route("route-b", "Route B (pricey + caution solvent)",
              {"st-esterify-alt", "st-coupling"}, "mol-target"),
        // Unknown cost AND unknown energy, 2 steps.
        route("route-c", "Route C (unknown cost and energy)",
              {"st-esterify", "st-coupling-unknown-energy"}, "mol-target"),
        // Ties with route-d on every objective (same steps, same facts).
        route("route-d", "Route D (twin of A)", {"st-esterify", "st-coupling"},
              "mol-target"),
        // Different target, to test scoping.
        route("route-e", "Route E (other target)", {"st-aminate"},
              "mol-other-target"),
    };

    return ds;
}

}  // namespace osp
