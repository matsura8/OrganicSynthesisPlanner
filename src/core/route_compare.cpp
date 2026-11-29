// Organic Synthesis Planner - approved route search and comparison.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/route_compare.hpp"

#include <algorithm>
#include <iomanip>
#include <optional>
#include <set>
#include <sstream>

namespace osp {

std::string_view approved_route_provenance() noexcept {
    return "approved-route-v1: bounded search over reviewed synthetic demo "
           "corpus + inventory + scenario + board (low-risk educational "
           "fixtures, offline, CPU-only) - illustrative data, not real "
           "reaction recommendations";
}

Dataset make_approved_dataset() { return make_synthetic_dataset(); }
TemplateCorpus make_approved_corpus() { return make_demo_corpus(); }
Inventory make_approved_inventory() { return make_demo_inventory(); }
Scenario make_approved_scenario() { return make_demo_scenario(); }
AssessmentBoard make_approved_board() { return make_demo_assessment_board(); }
RetrievalIndex make_approved_retrieval_index() {
    return make_demo_retrieval_index();
}
GroupRegistry make_approved_group_registry() {
    return make_demo_group_registry();
}
ConditionsBoard make_approved_conditions_board() {
    return make_demo_conditions_board();
}
ByproductBoard make_approved_byproduct_board() {
    return make_demo_byproduct_board();
}
SeparationBoard make_approved_separation_board() {
    return make_demo_separation_board();
}
EnergeticsBoard make_approved_energetics_board() {
    return make_demo_energetics_board();
}
YieldBoard make_approved_yield_board() { return make_demo_yield_board(); }
SeparationEnergyBoard make_approved_separation_energy_board() {
    return make_demo_separation_energy_board();
}

std::vector<ValidationIssue> validate_approved_graph(
    const Dataset& ds, const TemplateCorpus& corpus, const Inventory& inv) {
    std::vector<ValidationIssue> out = validate_dataset(ds);
    for (const auto& i : validate_corpus(corpus, ds, &inv)) out.push_back(i);
    auto needs = [&](std::string_view prov, std::string_view token,
                     const std::string& owner) {
        if (prov.find(token) == std::string_view::npos)
            out.push_back({owner, "provenance must state '" +
                                        std::string(token) +
                                        "' for approved fixtures"});
    };
    needs(ds.provenance, "synthetic", ds.name.empty() ? "<dataset>" : ds.name);
    needs(corpus.provenance, "synthetic",
          corpus.name.empty() ? "<corpus>" : corpus.name);
    needs(corpus.provenance, "reviewed",
          corpus.name.empty() ? "<corpus>" : corpus.name);
    needs(inv.provenance, "synthetic", inv.name.empty() ? "<inventory>"
                                                        : inv.name);
    return out;
}

namespace {

[[nodiscard]] bool priced_buyable(const Inventory& inv,
                                  std::string_view target) noexcept {
    const InventoryItem* item = inv.find(target);
    return item != nullptr &&
           (item->status == StockStatus::InStock ||
            item->status == StockStatus::Orderable) &&
           item->cost_usd_per_mol.known();
}

[[nodiscard]] std::vector<const Template*> in_scope_producers(
    const TemplateCorpus& corpus, std::string_view target) {
    std::vector<const Template*> out;
    for (const auto& t : corpus.templates) {
        if (!corpus.scope_supported(t.scope)) continue;
        for (const auto& p : t.product_side)
            if (p == target) {
                out.push_back(&t);
                break;
            }
    }
    std::sort(out.begin(), out.end(),
              [](const Template* a, const Template* b) { return a->id < b->id; });
    return out;
}

[[nodiscard]] std::vector<const Template*> out_of_scope_producers(
    const TemplateCorpus& corpus, std::string_view target) {
    std::vector<const Template*> out;
    for (const auto& t : corpus.templates) {
        if (corpus.scope_supported(t.scope)) continue;
        for (const auto& p : t.product_side)
            if (p == target) {
                out.push_back(&t);
                break;
            }
    }
    std::sort(out.begin(), out.end(),
              [](const Template* a, const Template* b) { return a->id < b->id; });
    return out;
}

[[nodiscard]] std::string join_ids(const std::vector<std::string>& ids,
                                   std::string_view sep = ", ") {
    std::string out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) out += sep;
        out += ids[i];
    }
    return out;
}

}  // namespace

std::vector<std::string> list_supported_targets(
    const Dataset& ds, const TemplateCorpus& corpus, const Inventory& inv) {
    std::vector<std::string> out;
    for (const auto& m : ds.molecules)
        if (is_target_supported(ds, corpus, inv, m.id)) out.push_back(m.id);
    return out;
}

bool is_target_supported(const Dataset& ds, const TemplateCorpus& corpus,
                         const Inventory& inv,
                         std::string_view target) noexcept {
    if (ds.find_molecule(target) == nullptr) return false;
    if (priced_buyable(inv, target)) return true;
    return !in_scope_producers(corpus, target).empty();
}

std::string support_detail(const Dataset& ds, const TemplateCorpus& corpus,
                           const Inventory& inv, std::string_view target) {
    if (ds.find_molecule(target) == nullptr) {
        std::string s = "unsupported-target: '" + std::string(target) +
                        "' is not a curated molecule record (approved "
                        "fixtures only, no invented chemistry). Supported: ";
        const auto supported = list_supported_targets(ds, corpus, inv);
        s += supported.empty() ? "(none)" : join_ids(supported);
        return s;
    }
    const bool buyable = priced_buyable(inv, target);
    const auto in_scope = in_scope_producers(corpus, target);
    if (buyable || !in_scope.empty()) {
        std::string s = "supported: '" + std::string(target) + "'";
        if (buyable) {
            const InventoryItem* item = inv.find(target);
            s += " buyable (" + std::string(to_string(item->status)) +
                 ", priced)";
        }
        if (!in_scope.empty()) {
            s += buyable ? " + synthesis via " : " synthesis via ";
            for (std::size_t i = 0; i < in_scope.size(); ++i) {
                if (i > 0) s += ", ";
                s += in_scope[i]->id + " (" + in_scope[i]->scope + ")";
            }
        }
        return s;
    }
    const auto oos = out_of_scope_producers(corpus, target);
    if (!oos.empty()) {
        std::string s = "out-of-scope: only ";
        for (std::size_t i = 0; i < oos.size(); ++i) {
            if (i > 0) s += ", ";
            s += oos[i]->id + " (" + oos[i]->scope + ")";
        }
        s += " produce '" + std::string(target) + "'; supported scopes: ";
        s += join_ids(corpus.supported_scopes);
        return s;
    }
    return "unsupported-target: '" + std::string(target) +
           "' has no priced inventory record and no template produces it";
}

namespace {

[[nodiscard]] std::string stops_joined(
    const std::vector<SearchStop>& stops) {
    if (stops.empty()) return "(none)";
    std::string s;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        if (i > 0) s += ", ";
        s += std::string(to_string(stops[i]));
    }
    return s;
}

}  // namespace

RouteComparison compare_routes(std::string_view target_molecule_id,
                               const SearchBounds& bounds,
                               const SearchOptions& options) {
    const Dataset ds = make_approved_dataset();
    const TemplateCorpus corpus = make_approved_corpus();
    const Inventory inv = make_approved_inventory();
    const Scenario scenario = make_approved_scenario();
    const AssessmentBoard board = make_approved_board();
    const RetrievalIndex retrieval = make_approved_retrieval_index();
    return compare_routes(ds, corpus, inv, scenario, board, retrieval,
                          target_molecule_id, bounds, options);
}

RouteComparison compare_routes(
    const Dataset& ds, const TemplateCorpus& corpus, const Inventory& inv,
    const Scenario& scenario, const AssessmentBoard& board,
    const RetrievalIndex& retrieval, std::string_view target_molecule_id,
    const SearchBounds& bounds, const SearchOptions& options) {
    RouteComparison out;
    out.target_molecule_id = std::string(target_molecule_id);
    out.scenario = scenario;
    const GroupRegistry step_groups = make_approved_group_registry();
    const ConditionsBoard step_conds = make_approved_conditions_board();
    const ByproductBoard step_bys = make_approved_byproduct_board();
    const SeparationBoard step_seps = make_approved_separation_board();
    const EnergeticsBoard energetics = make_approved_energetics_board();
    const YieldBoard yields = make_approved_yield_board();
    const SeparationEnergyBoard sep_energy =
        make_approved_separation_energy_board();
    out.provenance = std::string(approved_route_provenance()) +
                     " | dataset: " + ds.name + " | corpus: " + corpus.name +
                     " | inventory: " + inv.name +
                     " | scenario: " + scenario.name +
                     " | board: " + board.name + " | groups: " +
                     step_groups.name + " | conditions: " + step_conds.name +
                     " | byproducts: " + step_bys.name +
                     " | separation: " + step_seps.name +
                     " | energetics: " + energetics.name +
                     " | yields: " + yields.name +
                     " | sep-energy: " + sep_energy.name +
                     " | retrieval: " + retrieval.name;

    const std::string approved_prov = std::string(approved_route_provenance());

    // Bounded search first so stop reasons and budgets are reportable even
    // when the target is unsupported (the search itself never invents
    // chemistry: out-of-scope templates never fire).
    out.search = search_routes(ds, corpus, inv, target_molecule_id, bounds,
                               options);

    if (!is_target_supported(ds, corpus, inv, target_molecule_id)) {
        const auto oos = out_of_scope_producers(corpus, target_molecule_id);
        out.abstention.abstained = true;
        out.abstention.provenance = approved_prov;
        if (!oos.empty() &&
            ds.find_molecule(target_molecule_id) != nullptr) {
            out.abstention.reason = RouteAbstainReason::OutOfScope;
            out.abstention.message =
                support_detail(ds, corpus, inv, target_molecule_id) +
                "; search stops: " + stops_joined(out.search.stop_reasons) +
                " (no ranking presented; pick a supported target)";
        } else {
            out.abstention.reason = RouteAbstainReason::UnsupportedTarget;
            out.abstention.message =
                support_detail(ds, corpus, inv, target_molecule_id) +
                "; search stops: " + stops_joined(out.search.stop_reasons) +
                " (no ranking presented; approved fixtures only)";
        }
        out.evidence = build_evidence(out.search, corpus, retrieval);
        return out;
    }

    if (out.search.routes.empty()) {
        // Supported target but no routes: explicit empty (guard exclusion,
        // dead ends or bounds), not an abstention. The caller reports
        // SearchReport::empty_reason, stop_reasons and bounds.
        out.abstention.abstained = false;
        out.abstention.reason = RouteAbstainReason::None;
        out.abstention.provenance = approved_prov;
        out.evidence = build_evidence(out.search, corpus, retrieval);
        return out;
    }

    // Evidence completeness per route: every fired template must carry a
    // review reference. Assessment unknowns stay visible via the board but
    // never abstain on their own.
    std::vector<bool> complete_flags;
    complete_flags.reserve(out.search.routes.size());
    for (const auto& r : out.search.routes) {
        bool complete = true;
        std::vector<std::string> missing;
        for (const auto& s : r.steps) {
            const Template* t = corpus.find_template(s.template_id);
            if (t == nullptr || t->review_ref.empty()) {
                complete = false;
                missing.push_back(s.template_id);
            }
        }
        std::sort(missing.begin(), missing.end());
        missing.erase(std::unique(missing.begin(), missing.end()),
                      missing.end());
        complete_flags.push_back(complete);
        (void)missing;
    }

    const bool any_complete =
        std::any_of(complete_flags.begin(), complete_flags.end(),
                    [](bool b) { return b; });
    if (!any_complete) {
        std::set<std::string> missing;
        for (const auto& r : out.search.routes)
            for (const auto& s : r.steps) {
                const Template* t = corpus.find_template(s.template_id);
                if (t == nullptr || t->review_ref.empty())
                    missing.insert(s.template_id);
            }
        std::string list;
        for (const auto& id : missing) {
            if (!list.empty()) list += ", ";
            list += id;
        }
        out.abstention.abstained = true;
        out.abstention.reason = RouteAbstainReason::MissingEvidence;
        out.abstention.provenance = approved_prov;
        out.abstention.message =
            "missing-evidence: no route carries complete review evidence; "
            "templates without review_ref: " +
            (list.empty() ? "(unknown template)" : list) +
            " (no ranking presented; review evidence required)";
        out.evidence = build_evidence(out.search, corpus, retrieval);
        return out;
    }

    out.abstention.abstained = false;
    out.abstention.reason = RouteAbstainReason::None;
    out.abstention.provenance = approved_prov;

    out.compared.reserve(out.search.routes.size());
    std::vector<EvidenceRecord> all_ass_ev;
    std::vector<EvidenceRecord> all_step_ev;
    for (std::size_t ri = 0; ri < out.search.routes.size(); ++ri) {
        const SearchRoute& r = out.search.routes[ri];
        ComparedRoute cr;
        cr.route = r;
        cr.thermal = compute_thermal(r, corpus, scenario);
        cr.assessments = assess_route(r, board);
        cr.step_evidence = assess_route_evidence(
            r, cr.assessments, step_groups, step_conds, step_bys, step_seps);
        cr.accounting = compute_route_accounting(
            r, ds, corpus, inv, energetics, yields, step_conds, step_seps,
            sep_energy, scenario, scenario.batch_mol);
        cr.uncertainty = build_uncertainty(out.search, r);
        cr.safer_eligible = !r.facts.any_caution_hazard &&
                            r.facts.unknown_hazard_reagents == 0;
        cr.safer_detail = format_safer(ds, r.facts);
        for (const auto& leaf : r.leaf_molecule_ids) {
            InventoryLineView view;
            view.molecule_id = leaf;
            const InventoryItem* item = inv.find(leaf);
            if (item != nullptr) {
                view.status = item->status;
                view.cost_usd_per_mol = item->cost_usd_per_mol;
                view.lead_time_days = item->lead_time_days;
                view.source = item->source;
            } else {
                view.status = StockStatus::Unknown;
                view.cost_usd_per_mol = TriValue<double>{
                    std::nullopt, "no inventory record"};
                view.lead_time_days = TriValue<double>{
                    std::nullopt, "no inventory record"};
                view.source = "no inventory record";
            }
            cr.inventory_lines.push_back(std::move(view));
        }
        cr.evidence_complete = complete_flags[ri];
        if (cr.evidence_complete) {
            cr.evidence_note = "all " + std::to_string(r.steps.size()) +
                               " step(s) carry review refs";
        } else {
            std::set<std::string> missing;
            for (const auto& s : r.steps) {
                const Template* t = corpus.find_template(s.template_id);
                if (t == nullptr || t->review_ref.empty())
                    missing.insert(s.template_id);
            }
            std::string list;
            for (const auto& id : missing) {
                if (!list.empty()) list += ", ";
                list += id;
            }
            cr.evidence_note = "missing review for: " + list +
                               " (kept visible, route still shown)";
        }
        const std::vector<EvidenceRecord> per =
            assessment_evidence(cr.assessments, board, retrieval);
        for (const auto& e : per) all_ass_ev.push_back(e);
        const std::vector<EvidenceRecord> sper =
            step_evidence_records(cr.step_evidence, retrieval);
        for (const auto& e : sper) all_step_ev.push_back(e);
        out.compared.push_back(std::move(cr));
    }
    // Global deterministic ids for the concatenated assessment evidence.
    for (std::size_t i = 0; i < all_ass_ev.size(); ++i)
        all_ass_ev[i].id = "assev-" + std::to_string(i);
    out.assessment_evidence = std::move(all_ass_ev);
    for (std::size_t i = 0; i < all_step_ev.size(); ++i)
        all_step_ev[i].id = "stepev-" + std::to_string(i);
    out.step_evidence_records = std::move(all_step_ev);
    out.evidence = build_evidence(out.search, corpus, retrieval);
    return out;
}

std::string format_money(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << *v.value << " USD";
    return os.str();
}

std::string format_energy_per_mol(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(1);
    os << *v.value << " kJ/mol";
    return os.str();
}

std::string format_energy_kj(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << *v.value << " kJ";
    return os.str();
}

std::string format_power_kw(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(4);
    os << *v.value << " kW";
    return os.str();
}

std::string format_kwh(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << *v.value << " kWh";
    return os.str();
}

std::string format_inventory_line(const InventoryLineView& line) {
    std::ostringstream os;
    os << line.molecule_id << " [" << to_string(line.status) << "] cost=";
    if (line.cost_usd_per_mol.known()) {
        os.setf(std::ios::fixed);
        os.precision(2);
        os << *line.cost_usd_per_mol.value << " USD ("
           << line.cost_usd_per_mol.source << ")";
    } else {
        os << "<unknown> (" << line.cost_usd_per_mol.source << ")";
    }
    os << " lead=";
    if (line.lead_time_days.known()) {
        std::ostringstream lead;
        lead.setf(std::ios::fixed);
        lead.precision(2);
        lead << *line.lead_time_days.value;
        os << lead.str() << " d (" << line.lead_time_days.source << ")";
    } else {
        os << "<unknown> (" << line.lead_time_days.source << ")";
    }
    return os.str();
}

std::string format_safer(const Dataset& ds, const RouteFacts& facts) {
    if (!facts.any_caution_hazard && facts.unknown_hazard_reagents == 0)
        return "eligible (all screened-safer)";
    std::vector<std::string> caution, unknown;
    for (const auto& rid : facts.reagent_ids) {
        const Reagent* re = ds.find_reagent(rid);
        if (re == nullptr) {
            unknown.push_back(rid + ":missing-record");
            continue;
        }
        if (re->hazard == HazardStatus::ScreenedCaution)
            caution.push_back(rid);
        else if (re->hazard == HazardStatus::Unknown)
            unknown.push_back(rid);
    }
    std::ostringstream os;
    os << "ineligible:";
    bool first = true;
    if (!caution.empty()) {
        os << " caution[";
        for (std::size_t i = 0; i < caution.size(); ++i) {
            if (i > 0) os << ",";
            os << caution[i];
        }
        os << "]";
        first = false;
    }
    if (!unknown.empty()) {
        if (!first) os << " +";
        os << " unknown[";
        for (std::size_t i = 0; i < unknown.size(); ++i) {
            if (i > 0) os << ",";
            os << unknown[i];
        }
        os << "] (not assumed safe)";
    }
    return os.str();
}

std::string format_thermal(const ThermalReport& rep) {
    std::ostringstream os;
    os << "total=" << format_energy_kj(rep.total_energy_kj)
       << " added=" << format_energy_kj(rep.heat_added_kj)
       << " removed=" << format_energy_kj(rep.heat_removed_kj)
       << " peak=" << format_power_kw(rep.peak_cooling_kw)
       << " puri=" << format_kwh(rep.purification_electricity_kwh)
       << " (scenario=" << rep.scenario_name
       << " unknowns=" << rep.unknown_fields << ")";
    return os.str();
}

std::string format_abstention(const RouteAbstention& ab) {
    if (!ab.abstained) return "OK (no abstention)";
    return "ABSTAIN (" + std::string(to_string(ab.reason)) + "): " + ab.message;
}

std::string format_compared_route(const Dataset& ds, const ComparedRoute& cr) {
    std::ostringstream os;
    os << cr.route.id << " steps=" << cr.route.facts.step_count
       << " cost=" << format_money(cr.route.facts.total_cost_usd)
       << " energy=" << format_energy_per_mol(cr.route.facts.total_energy_kj)
       << " thermal=" << format_energy_kj(cr.thermal.total_energy_kj)
       << " safer=" << format_safer(ds, cr.route.facts)
       << " evidence=" << (cr.evidence_complete ? "complete" : "INCOMPLETE")
       << " leaves=" << cr.route.leaf_molecule_ids.size();
    return os.str();
}

}  // namespace osp
