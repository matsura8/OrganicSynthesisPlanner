// Organic Synthesis Planner - reproducible route export (OSP-BUILD-07).
// SPDX-License-Identifier: Apache-2.0
//
// Deterministic, offline, CPU-only export of the curated fixture dataset.
// Output is byte-stable across runs and platforms: routes and steps are
// emitted in id order, all four objectives are shown per route, and unknown
// values stay the literal token "unknown" (never zero-filled).
#include "core/osp/fixtures.hpp"
#include "core/osp/ranking.hpp"
#include "core/osp/route.hpp"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

// Tri-state value rendering: unknown is explicit, known values fixed-precision.
void write_tri(std::ostream& os, const osp::TriValue<double>& v) {
    if (!v.known()) {
        os << "unknown";
        return;
    }
    os << std::fixed << std::setprecision(3) << *v.value;
}

std::string hazard_join(const osp::Dataset& ds, const osp::RouteFacts& facts) {
    // Deterministic hazard summary per reagent id (facts.reagent_ids is
    // deduplicated in step order; sort for a platform-stable column).
    std::vector<std::string> ids = facts.reagent_ids;
    std::sort(ids.begin(), ids.end());
    std::string out;
    for (const auto& id : ids) {
        const osp::Reagent* r = ds.find_reagent(id);
        if (!out.empty()) out += ",";
        out += id + ":" + std::string(r ? to_string(r->hazard) : "missing");
    }
    return out;
}

std::string stereo_join(const osp::Dataset& ds, const osp::Route& route) {
    std::vector<std::string> parts;
    for (const auto& step_id : route.step_ids) {
        const osp::Step* s = ds.find_step(step_id);
        if (!s) continue;
        for (const auto& mol_id : s->reactant_ids) {
            const osp::Molecule* m = ds.find_molecule(mol_id);
            if (m) parts.push_back(mol_id + ":" + std::string(to_string(m->stereo)));
        }
    }
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (const auto& p : parts) {
        if (!out.empty()) out += ",";
        out += p;
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    std::string out_path;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--out" && i + 1 < argc) out_path = argv[++i];

    const osp::Dataset ds = osp::make_synthetic_dataset();

    std::vector<const osp::Route*> routes;
    for (const auto& r : ds.routes) routes.push_back(&r);
    std::sort(routes.begin(), routes.end(),
              [](const osp::Route* a, const osp::Route* b) { return a->id < b->id; });

    std::ostringstream buf;
    buf << "# OrganicSynthesisPlanner route-export v1\n";
    buf << "dataset=" << ds.name << "\n";
    buf << "provenance=" << ds.provenance << "\n";
    buf << "objectives=reagent-cost,energy,step-count,safer-reagents\n";
    buf << "columns=route_id,target_molecule_id,step_count,total_cost_usd,"
           "total_energy_kj,unknown_cost_fields,unknown_energy_fields,"
           "unknown_hazard_reagents,any_caution_hazard,reagent_hazards,"
           "reactant_stereo\n";
    for (const auto* route : routes) {
        const osp::RouteFacts facts = osp::compute_route_facts(ds, *route);
        buf << route->id << ',' << route->target_molecule_id << ','
            << facts.step_count << ',';
        write_tri(buf, facts.total_cost_usd);
        buf << ',';
        write_tri(buf, facts.total_energy_kj);
        buf << ',' << facts.unknown_cost_fields << ',' << facts.unknown_energy_fields
            << ',' << facts.unknown_hazard_reagents << ','
            << (facts.any_caution_hazard ? "true" : "false") << ','
            << hazard_join(ds, facts) << ',' << stereo_join(ds, *route) << '\n';
    }

    const std::string text = buf.str();
    if (!out_path.empty()) {
        std::ofstream f(out_path, std::ios::binary);
        if (!f) {
            std::cerr << "error: cannot open " << out_path << " for writing\n";
            return 2;
        }
        f << text;
    }
    std::cout << text;
    return 0;
}
