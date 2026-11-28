// Organic Synthesis Planner - route model implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/route.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace osp {

const Molecule* Dataset::find_molecule(std::string_view id) const {
    const auto it = std::find_if(molecules.begin(), molecules.end(),
                                 [&](const Molecule& m) { return m.id == id; });
    return it == molecules.end() ? nullptr : &*it;
}

const Reagent* Dataset::find_reagent(std::string_view id) const {
    const auto it = std::find_if(reagents.begin(), reagents.end(),
                                 [&](const Reagent& reagent) { return reagent.id == id; });
    return it == reagents.end() ? nullptr : &*it;
}

const Step* Dataset::find_step(std::string_view id) const {
    const auto it = std::find_if(steps.begin(), steps.end(),
                                 [&](const Step& st) { return st.id == id; });
    return it == steps.end() ? nullptr : &*it;
}

std::vector<ValidationIssue> validate_dataset(const Dataset& ds) {
    std::vector<ValidationIssue> issues;
    auto issue = [&](std::string owner, std::string msg) {
        issues.push_back({std::move(owner), std::move(msg)});
    };

    std::unordered_set<std::string> mol_ids, reagent_ids, step_ids, route_ids;
    for (const auto& m : ds.molecules)
        if (!mol_ids.insert(m.id).second) issue(m.id, "duplicate molecule id");
    for (const auto& r : ds.reagents) {
        if (!reagent_ids.insert(r.id).second) issue(r.id, "duplicate reagent id");
        if (r.name.empty()) issue(r.id, "reagent name must not be empty");
    }
    for (const auto& s : ds.steps) {
        if (!step_ids.insert(s.id).second) issue(s.id, "duplicate step id");
        if (s.reactant_ids.empty()) issue(s.id, "step has no reactants");
        if (s.product_ids.empty()) issue(s.id, "step has no products");
        for (const auto& id : s.reactant_ids)
            if (!ds.find_molecule(id)) issue(s.id, "unknown reactant molecule: " + id);
        for (const auto& id : s.product_ids)
            if (!ds.find_molecule(id)) issue(s.id, "unknown product molecule: " + id);
        for (const auto& id : s.reagent_ids)
            if (!ds.find_reagent(id)) issue(s.id, "unknown reagent: " + id);
    }
    for (const auto& rt : ds.routes) {
        if (!route_ids.insert(rt.id).second) issue(rt.id, "duplicate route id");
        if (rt.step_ids.empty()) issue(rt.id, "route has no steps");
        if (!ds.find_molecule(rt.target_molecule_id))
            issue(rt.id, "unknown target molecule: " + rt.target_molecule_id);
        for (const auto& sid : rt.step_ids)
            if (!ds.find_step(sid)) issue(rt.id, "unknown step: " + sid);
    }
    return issues;
}

RouteFacts compute_route_facts(const Dataset& ds, const Route& route) {
    RouteFacts f;
    double cost = 0.0, energy = 0.0;
    bool cost_ok = true, energy_ok = true;
    std::unordered_set<std::string> seen_reagents;

    for (const auto& sid : route.step_ids) {
        const Step* s = ds.find_step(sid);
        if (!s) continue;  // already reported by validate_dataset
        if (!s->reactant_ids.empty()) ++f.step_count;

        if (s->energy_kj_per_mol.known()) energy += *s->energy_kj_per_mol.value;
        else { energy_ok = false; ++f.unknown_energy_fields; }

        for (const auto& rid : s->reagent_ids) {
            if (seen_reagents.insert(rid).second) f.reagent_ids.push_back(rid);
            const Reagent* r = ds.find_reagent(rid);
            if (!r) continue;
            if (r->cost_usd_per_mol.known()) cost += *r->cost_usd_per_mol.value;
            else { cost_ok = false; ++f.unknown_cost_fields; }
            if (r->hazard == HazardStatus::Unknown) ++f.unknown_hazard_reagents;
            if (r->hazard == HazardStatus::ScreenedCaution) f.any_caution_hazard = true;
        }
    }

    if (cost_ok && !route.step_ids.empty())
        f.total_cost_usd = TriValue<double>{cost, "derived:fixture"};
    if (energy_ok && !route.step_ids.empty())
        f.total_energy_kj = TriValue<double>{energy, "derived:fixture"};
    return f;
}

}  // namespace osp
