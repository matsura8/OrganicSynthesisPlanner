// Organic Synthesis Planner - batch-level heat and energy implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/thermal.hpp"

#include <algorithm>
#include <set>

namespace osp {

std::string Scenario::describe() const {
    return "scenario[" + name + "] batch_mol=" + std::to_string(batch_mol) +
           " heat_up=" + std::to_string(heat_up_from_c) + "C->" +
           std::to_string(heat_up_to_c) + "C cp_j_per_mol_k=" +
           std::to_string(cp_j_per_mol_k) + " cooling_cop=" +
           std::to_string(cooling_cop) + " removal_loss_factor=" +
           std::to_string(removal_loss_factor) + " purification_stages=" +
           std::to_string(purification.size());
}

std::string_view demo_scenario_provenance() noexcept {
    return "demo-scenario-v1: synthetic batch/temperature/utility assumptions "
           "- illustrative process data, not real plant values";
}

Scenario make_demo_scenario() {
    Scenario s;
    s.name = "demo-scenario-v1";
    s.provenance = std::string(demo_scenario_provenance());
    s.batch_mol = 10.0;
    s.heat_up_from_c = 20.0;
    s.heat_up_to_c = 60.0;
    s.cp_j_per_mol_k = 150.0;
    s.cooling_cop = 2.0;
    s.steam_kj_per_kwh_equiv = 3600.0;
    s.removal_loss_factor = 1.10;
    // Demo purification stage: LC chosen for the demo routes.
    s.purification.push_back({"lc", TriValue<double>{900.0, "fixture:demo-scenario-v1"},
                              TriValue<double>{0.25, "fixture:demo-scenario-v1"},
                              "fixture:demo-scenario-v1"});
    return s;
}

ThermalReport compute_thermal(const SearchRoute& route, const TemplateCorpus& corpus,
                              const Scenario& scenario,
                              const std::vector<TriValue<double>>& step_enthalpy_override) {
    ThermalReport rep;
    rep.route_id = route.id;
    rep.scenario_name = scenario.name;

    const double dt = scenario.heat_up_to_c - scenario.heat_up_from_c;
    const double sensible_per_mol = scenario.cp_j_per_mol_k * dt / 1000.0;  // kJ/mol
    // Demo hold time for peak-cooling conversion: 1 hour = 3600 s.
    constexpr double hold_s = 3600.0;

    bool any_step_unknown = false;
    double sum_added = 0.0, sum_removed = 0.0, sum_peak_kw = 0.0;

    for (std::size_t step_idx = 0; step_idx < route.steps.size(); ++step_idx) {
        const auto& step = route.steps[step_idx];
        StepThermal st;
        st.step_key = step.template_id + "@" + std::to_string(step.depth);
        const Template* t = corpus.find_template(step.template_id);
        // Optional per-step override (scenario studies/tests), positional.
        const bool has_override = step_idx < step_enthalpy_override.size();
        const TriValue<double>* ent =
            has_override ? &step_enthalpy_override[step_idx]
                         : (t ? &t->energy_kj_per_mol : nullptr);
        const bool enthalpy_known = ent && ent->known();
        if (enthalpy_known) {
            st.molecular_enthalpy_kj_per_mol = TriValue<double>{
                *ent->value, ent->source};
        } else {
            st.molecular_enthalpy_kj_per_mol =
                TriValue<double>{std::nullopt, "no curated enthalpy"};
        }

        if (!enthalpy_known) {
            // Unknown enthalpy -> unknown duties for this step, never zero.
            st.heat_added_kj = TriValue<double>{std::nullopt, "unknown enthalpy"};
            st.heat_removed_kj = TriValue<double>{std::nullopt, "unknown enthalpy"};
            st.peak_cooling_kw = TriValue<double>{std::nullopt, "unknown enthalpy"};
            st.note = "template " + step.template_id +
                      " has no curated enthalpy - batch duties kept unknown";
            any_step_unknown = true;
            ++rep.unknown_fields;
            rep.notes.push_back(st.step_key + ": enthalpy unknown - heat added, "
                                "heat removed and peak cooling unknown");
        } else {
            const double dh = *ent->value;  // kJ/mol, demo signed (override-aware)
            const double batch_kj = dh * scenario.batch_mol;
            const double added = sensible_per_mol * scenario.batch_mol;
            st.heat_added_kj = TriValue<double>{added, "fixture:demo-scenario-v1"};
            if (batch_kj < 0.0) {
                const double removed = -batch_kj * scenario.removal_loss_factor;
                st.heat_removed_kj =
                    TriValue<double>{removed, "fixture:demo-scenario-v1"};
                st.peak_cooling_kw =
                    TriValue<double>{removed / hold_s, "fixture:demo-scenario-v1"};
                st.note = "exothermic demo step: heat removed includes "
                          "loss factor " + std::to_string(scenario.removal_loss_factor);
            } else {
                st.heat_removed_kj = TriValue<double>{0.0, "fixture:demo-scenario-v1"};
                st.peak_cooling_kw = TriValue<double>{0.0, "fixture:demo-scenario-v1"};
                st.note = "endothermic demo step: no cooling duty in demo model";
            }
            sum_added += added;
            sum_removed += *st.heat_removed_kj.value;
            sum_peak_kw += *st.peak_cooling_kw.value;
        }
        rep.steps.push_back(std::move(st));
    }

    // Route aggregates: unknown if any step unknown (never zero-filled).
    if (any_step_unknown) {
        rep.heat_added_kj = TriValue<double>{std::nullopt, "unknown step present"};
        rep.heat_removed_kj = TriValue<double>{std::nullopt, "unknown step present"};
        rep.peak_cooling_kw = TriValue<double>{std::nullopt, "unknown step present"};
        rep.notes.push_back("route aggregate unknown because at least one step "
                            "enthalpy is unknown - not zero-filled");
    } else {
        rep.heat_added_kj = TriValue<double>{sum_added, "fixture:demo-scenario-v1"};
        rep.heat_removed_kj = TriValue<double>{sum_removed, "fixture:demo-scenario-v1"};
        rep.peak_cooling_kw = TriValue<double>{sum_peak_kw, "fixture:demo-scenario-v1"};
    }

    // Purification: purchased electricity from the scenario's stages.
    bool puri_unknown = false;
    double puri_kwh = 0.0;
    for (const auto& p : scenario.purification) {
        if (p.electricity_kwh_per_batch.known())
            puri_kwh += *p.electricity_kwh_per_batch.value;
        else
            puri_unknown = true;
    }
    if (puri_unknown) {
        rep.purification_electricity_kwh =
            TriValue<double>{std::nullopt, "purification input unknown"};
        ++rep.unknown_fields;
        rep.notes.push_back("purification electricity unknown - kept explicit");
    } else {
        rep.purification_electricity_kwh =
            TriValue<double>{puri_kwh, "fixture:demo-scenario-v1"};
    }

    // Total energy: the batch-dependent process duties - sensible heat
    // added, heat removed (with losses) and purchased purification energy.
    // The molecular reaction enthalpy is deliberately NOT part of this
    // total: it is a molecular quantity kept separately per step (the
    // roadmap requires molecular enthalpy/barriers to stay separate from
    // batch duties). Electricity is converted with the scenario's demo
    // utility factor so totals stay comparable across routes.
    double puri_kj = 0.0;
    bool puri_duty_unknown = false;
    for (const auto& p : scenario.purification) {
        if (p.duty_kj_per_batch.known())
            puri_kj += *p.duty_kj_per_batch.value;
        else
            puri_duty_unknown = true;
    }
    if (any_step_unknown || puri_duty_unknown) {
        rep.total_energy_kj = TriValue<double>{std::nullopt, "component unknown"};
        if (!any_step_unknown) ++rep.unknown_fields;  // avoid double count
        rep.notes.push_back("total energy unknown - components not all known");
    } else {
        const double elec_kj = puri_kwh * scenario.steam_kj_per_kwh_equiv;
        rep.total_energy_kj = TriValue<double>{
            sum_added + sum_removed + puri_kj + elec_kj, "fixture:demo-scenario-v1"};
    }
    return rep;
}

EnergyRanking rank_routes_by_energy(const std::vector<ThermalReport>& reports) {
    EnergyRanking out;
    if (!reports.empty()) out.scenario_name = reports.front().scenario_name;
    for (const auto& r : reports) {
        EnergyRankedRoute e;
        e.route_id = r.route_id;
        e.total_energy_kj = r.total_energy_kj;
        e.unknown_fields = r.unknown_fields;
        out.ranked.push_back(std::move(e));
    }
    // Known totals first (ascending), unknown last; deterministic tie-break
    // on route id.
    std::stable_sort(out.ranked.begin(), out.ranked.end(),
                     [](const EnergyRankedRoute& a, const EnergyRankedRoute& b) {
                         const bool ka = a.total_energy_kj.known();
                         const bool kb = b.total_energy_kj.known();
                         if (ka != kb) return ka;      // known beats unknown
                         if (!ka) return a.route_id < b.route_id;
                         if (*a.total_energy_kj.value != *b.total_energy_kj.value)
                             return *a.total_energy_kj.value < *b.total_energy_kj.value;
                         return a.route_id < b.route_id;
                     });
    for (const auto& e : out.ranked)
        if (!e.total_energy_kj.known()) ++out.unknown_total_count;
    for (std::size_t i = 1; i < out.ranked.size(); ++i) {
        const auto& a = out.ranked[i - 1];
        const auto& b = out.ranked[i];
        if (a.total_energy_kj.known() && b.total_energy_kj.known() &&
            *a.total_energy_kj.value == *b.total_energy_kj.value)
            out.ties_present = true;
    }
    return out;
}

}  // namespace osp
