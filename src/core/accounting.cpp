// Organic Synthesis Planner - batch utility and cost accounting implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/accounting.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace osp {
namespace {

TriValue<double> tri(double v, const char* source) {
    TriValue<double> t;
    t.value = v;
    t.source = source;
    return t;
}

TriValue<double> unk(const char* source) {
    TriValue<double> t;
    t.source = source;
    return t;
}

[[nodiscard]] std::string join_comma(const std::vector<std::string>& ids) {
    std::string out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) out += ", ";
        out += ids[i];
    }
    return out.empty() ? "(none)" : out;
}

void write_tri_csv(std::ostream& os, const TriValue<double>& v) {
    if (!v.known()) {
        os << "unknown";
        return;
    }
    os << std::fixed << std::setprecision(3) << *v.value;
}

[[nodiscard]] std::string csv_escape(const std::string& s) {
    // Assumptions/provenance may contain commas: quote when needed.
    if (s.find_first_of(",\"\n") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else if (c == '\n') out += ' ';
        else out += c;
    }
    out += '"';
    return out;
}

}  // namespace

std::string_view demo_accounting_provenance() noexcept {
    return "demo-accounting-v1: synthetic batch utility + yield-scaled cost "
           "accounting over low-risk educational fixtures - illustrative "
           "demo data, not real plant, catalog or thermochemistry values";
}

// ---------- units ----------

std::vector<std::string> supported_batch_energy_units() {
    return {"kJ", "J", "kWh", "kcal"};
}

bool is_supported_batch_energy_unit(std::string_view u) noexcept {
    return u == "kJ" || u == "J" || u == "kWh" || u == "kcal";
}

std::optional<double> convert_batch_energy_to_kj(
    double value, std::string_view from_units) noexcept {
    if (from_units == "kJ") return value;
    if (from_units == "J") return value * 0.001;
    if (from_units == "kWh") return value * 3600.0;
    if (from_units == "kcal") return value * 4.184;
    return std::nullopt;
}

std::vector<std::string> supported_power_units() { return {"kW", "W"}; }

bool is_supported_power_unit(std::string_view u) noexcept {
    return u == "kW" || u == "W";
}

std::optional<double> convert_power_to_kw(
    double value, std::string_view from_units) noexcept {
    if (from_units == "kW") return value;
    if (from_units == "W") return value * 0.001;
    return std::nullopt;
}

std::vector<std::string> supported_amount_units() {
    return {"mol", "mmol", "umol"};
}

bool is_supported_amount_unit(std::string_view u) noexcept {
    return u == "mol" || u == "mmol" || u == "umol";
}

std::optional<double> convert_amount_to_mol(
    double value, std::string_view from_units) noexcept {
    if (from_units == "mol") return value;
    if (from_units == "mmol") return value * 0.001;
    if (from_units == "umol") return value * 0.000001;
    return std::nullopt;
}

std::vector<std::string> supported_temp_units() { return {"C", "K"}; }

bool is_supported_temp_unit(std::string_view u) noexcept {
    return u == "C" || u == "K";
}

std::optional<double> convert_temp_to_c(
    double value, std::string_view from_units) noexcept {
    if (from_units == "C") return value;
    if (from_units == "K") return value - 273.15;
    return std::nullopt;
}

std::vector<std::string> supported_time_units() {
    return {"h", "min", "s"};
}

bool is_supported_time_unit(std::string_view u) noexcept {
    return u == "h" || u == "min" || u == "s";
}

std::optional<double> convert_time_to_h(
    double value, std::string_view from_units) noexcept {
    if (from_units == "h") return value;
    if (from_units == "min") return value / 60.0;
    if (from_units == "s") return value / 3600.0;
    return std::nullopt;
}

// ---------- energetics ----------

const EnergeticsRow* EnergeticsBoard::find_row(
    std::string_view template_id) const {
    for (const auto& r : rows)
        if (r.template_id == template_id) return &r;
    return nullptr;
}

bool EnergeticsBoard::scope_covered(std::string_view scope) const noexcept {
    for (const auto& s : covered_scopes)
        if (s == scope) return true;
    return false;
}

std::string_view demo_energetics_provenance() noexcept {
    return "demo-energetics-v1: synthetic per-template reaction enthalpies "
           "and activation barriers - illustrative demo values, not measured "
           "thermochemistry or computed barriers";
}

EnergeticsBoard make_demo_energetics_board() {
    EnergeticsBoard b;
    b.name = "demo-energetics-v1";
    b.provenance = std::string(demo_energetics_provenance());
    b.covered_scopes = {"acyl-transfer", "c-c-bond"};
    const char* src = "fixture:demo-energetics-v1";
    // Enthalpies match the legacy corpus energies so the split stays
    // consistent; barriers are new synthetic stand-ins (always >= 0).
    b.rows.push_back({"tpl-T1", tri(42.0, src), tri(85.0, src),
                      EvidenceKind::SyntheticFixture, Confidence::Medium,
                      "demo-energetics-v1",
                      "review:demo-energetics-v1#T1",
                      "demo note: endotherm stand-in; barrier never in duties"});
    b.rows.push_back({"tpl-T2", tri(88.0, src), tri(110.0, src),
                      EvidenceKind::SyntheticFixture, Confidence::Low,
                      "demo-energetics-v1",
                      "review:demo-energetics-v1#T2",
                      "demo note: caution-solvent route stand-in"});
    b.rows.push_back({"tpl-T3", tri(15.5, src), tri(60.0, src),
                      EvidenceKind::SyntheticFixture, Confidence::Medium,
                      "demo-energetics-v1",
                      "review:demo-energetics-v1#T3",
                      "demo note: room-temperature esterification stand-in"});
    // T4: record present but both values unknown (incomplete data path).
    b.rows.push_back({"tpl-T4", unk(src), unk(src),
                      EvidenceKind::SyntheticFixture, Confidence::Unknown,
                      "demo-energetics-v1",
                      "review:demo-energetics-v1#T4",
                      "demo note: enthalpy/barrier not curated"});
    // T6: blocked-feedstock homologation stand-in.
    b.rows.push_back({"tpl-T6", tri(30.0, src), tri(75.0, src),
                      EvidenceKind::SyntheticFixture, Confidence::Low,
                      "demo-energetics-v1",
                      "review:demo-energetics-v1#T6",
                      "demo note: dead-end branch stand-in"});
    // tpl-T5 (photoredox) out of scope on purpose: no row.
    return b;
}

std::vector<ValidationIssue> validate_energetics_board(
    const EnergeticsBoard& board) {
    std::vector<ValidationIssue> out;
    const std::string owner =
        board.name.empty() ? "<energetics>" : board.name;
    if (board.name.empty())
        out.push_back({owner, "energetics board name must be non-empty"});
    if (board.provenance.find("synthetic") == std::string::npos)
        out.push_back({owner, "provenance must state 'synthetic'"});
    if (board.covered_scopes.empty())
        out.push_back({owner, "covered_scopes must be non-empty"});
    std::vector<std::string> seen;
    for (const auto& r : board.rows) {
        if (r.template_id.empty()) {
            out.push_back({owner, "template_id must be non-empty"});
            continue;
        }
        if (std::find(seen.begin(), seen.end(), r.template_id) != seen.end())
            out.push_back({r.template_id, "duplicate energetics row"});
        else
            seen.push_back(r.template_id);
        if (r.barrier_kj_per_mol.known() && *r.barrier_kj_per_mol.value < 0.0)
            out.push_back(
                {r.template_id, "barrier_kj_per_mol must be >= 0 when known"});
        if (r.source.empty())
            out.push_back({r.template_id, "source must be non-empty"});
        if (r.citation.empty())
            out.push_back({r.template_id, "citation must be non-empty"});
    }
    return out;
}

std::vector<StepEnergetics> assess_energetics(
    const SearchRoute& route, const EnergeticsBoard& board,
    const TemplateCorpus* corpus_fallback) {
    std::vector<StepEnergetics> out;
    for (const auto& step : route.steps) {
        const std::string key =
            step.template_id + "@" + std::to_string(step.depth);
        StepEnergetics e;
        e.step_key = key;
        e.template_id = step.template_id;
        const bool covered = board.scope_covered(step.scope);
        const EnergeticsRow* row = board.find_row(step.template_id);
        if (!covered) {
            e.enthalpy_kj_per_mol = unk("no curated energetics");
            e.barrier_kj_per_mol = unk("no curated energetics");
            e.source = "demo-energetics-v1";
            e.citation = "(scope not covered)";
            e.record_present = false;
            e.out_of_scope = true;
            e.note = "scope " + step.scope +
                     " not covered by energetics board - unknown, not guessed";
        } else if (row == nullptr) {
            // No board row: enthalpy may fall back to the legacy corpus
            // energy; barriers have no fallback and stay unknown.
            const Template* t = corpus_fallback
                                    ? corpus_fallback->find_template(
                                          step.template_id)
                                    : nullptr;
            if (t != nullptr && t->energy_kj_per_mol.known()) {
                e.enthalpy_kj_per_mol = TriValue<double>{
                    *t->energy_kj_per_mol.value,
                    t->energy_kj_per_mol.source};
            } else {
                e.enthalpy_kj_per_mol = unk("no curated energetics");
            }
            e.barrier_kj_per_mol = unk("no curated energetics");
            e.source = "demo-energetics-v1";
            e.citation = "(no curated row)";
            e.record_present = false;
            e.out_of_scope = false;
            e.note = "no curated energetics row for " + step.template_id +
                     " - barrier unknown; enthalpy from corpus fallback when "
                     "available";
        } else {
            e.enthalpy_kj_per_mol = row->enthalpy_kj_per_mol;
            // Board enthalpy unknown falls back to corpus energy so legacy
            // fixtures keep working; an explicitly known board value wins.
            if (!e.enthalpy_kj_per_mol.known() && corpus_fallback != nullptr) {
                const Template* t =
                    corpus_fallback->find_template(step.template_id);
                if (t != nullptr && t->energy_kj_per_mol.known()) {
                    e.enthalpy_kj_per_mol = TriValue<double>{
                        *t->energy_kj_per_mol.value,
                        t->energy_kj_per_mol.source};
                }
            }
            e.barrier_kj_per_mol = row->barrier_kj_per_mol;
            e.kind = row->kind;
            e.confidence = row->confidence;
            e.source = row->source;
            e.citation = row->citation;
            e.record_present = true;
            e.out_of_scope = false;
            e.note = row->note.empty() ? "energetics record present" : row->note;
        }
        out.push_back(std::move(e));
    }
    return out;
}

// ---------- yields ----------

const YieldRow* YieldBoard::find_row(std::string_view template_id) const {
    for (const auto& r : rows)
        if (r.template_id == template_id) return &r;
    return nullptr;
}

bool YieldBoard::scope_covered(std::string_view scope) const noexcept {
    for (const auto& s : covered_scopes)
        if (s == scope) return true;
    return false;
}

std::string_view demo_yield_provenance() noexcept {
    return "demo-yields-v1: synthetic per-template isolated yields "
           "(fraction 0-1) - illustrative demo values, not measured "
           "reaction outcomes";
}

YieldBoard make_demo_yield_board() {
    YieldBoard b;
    b.name = "demo-yields-v1";
    b.provenance = std::string(demo_yield_provenance());
    b.covered_scopes = {"acyl-transfer", "c-c-bond"};
    const char* src = "fixture:demo-yields-v1";
    b.rows.push_back({"tpl-T1", tri(0.85, src),
                      EvidenceKind::SyntheticFixture, Confidence::Medium,
                      "demo-yields-v1", "review:demo-yields-v1#T1",
                      "demo note: acylation stand-in yield"});
    b.rows.push_back({"tpl-T2", tri(0.78, src),
                      EvidenceKind::SyntheticFixture, Confidence::Low,
                      "demo-yields-v1", "review:demo-yields-v1#T2",
                      "demo note: caution-solvent coupling stand-in"});
    b.rows.push_back({"tpl-T3", tri(0.90, src),
                      EvidenceKind::SyntheticFixture, Confidence::Medium,
                      "demo-yields-v1", "review:demo-yields-v1#T3",
                      "demo note: esterification stand-in yield"});
    // T4: record present but yield unknown (incomplete-data path).
    b.rows.push_back({"tpl-T4", unk(src),
                      EvidenceKind::SyntheticFixture, Confidence::Unknown,
                      "demo-yields-v1", "review:demo-yields-v1#T4",
                      "demo note: yield not curated"});
    b.rows.push_back({"tpl-T6", tri(0.70, src),
                      EvidenceKind::SyntheticFixture, Confidence::Low,
                      "demo-yields-v1", "review:demo-yields-v1#T6",
                      "demo note: dead-end branch stand-in"});
    // tpl-T5 (photoredox) out of scope on purpose: no row.
    return b;
}

std::vector<ValidationIssue> validate_yield_board(const YieldBoard& board) {
    std::vector<ValidationIssue> out;
    const std::string owner = board.name.empty() ? "<yields>" : board.name;
    if (board.name.empty())
        out.push_back({owner, "yield board name must be non-empty"});
    if (board.provenance.find("synthetic") == std::string::npos)
        out.push_back({owner, "provenance must state 'synthetic'"});
    if (board.covered_scopes.empty())
        out.push_back({owner, "covered_scopes must be non-empty"});
    std::vector<std::string> seen;
    for (const auto& r : board.rows) {
        if (r.template_id.empty()) {
            out.push_back({owner, "template_id must be non-empty"});
            continue;
        }
        if (std::find(seen.begin(), seen.end(), r.template_id) != seen.end())
            out.push_back({r.template_id, "duplicate yield row"});
        else
            seen.push_back(r.template_id);
        if (r.yield_fraction.known()) {
            const double y = *r.yield_fraction.value;
            if (!(y > 0.0) || !(y <= 1.0))
                out.push_back({r.template_id,
                               "yield_fraction must be in (0, 1] when known"});
        }
        if (r.source.empty())
            out.push_back({r.template_id, "source must be non-empty"});
        if (r.citation.empty())
            out.push_back({r.template_id, "citation must be non-empty"});
    }
    return out;
}

std::vector<StepYield> assess_yields(const SearchRoute& route,
                                     const YieldBoard& board) {
    std::vector<StepYield> out;
    for (const auto& step : route.steps) {
        const std::string key =
            step.template_id + "@" + std::to_string(step.depth);
        StepYield y;
        y.step_key = key;
        y.template_id = step.template_id;
        const bool covered = board.scope_covered(step.scope);
        const YieldRow* row = board.find_row(step.template_id);
        if (!covered) {
            y.yield_fraction = unk("no curated yield");
            y.source = "demo-yields-v1";
            y.citation = "(scope not covered)";
            y.record_present = false;
            y.out_of_scope = true;
            y.note = "scope " + step.scope +
                     " not covered by yield board - unknown, not guessed";
        } else if (row == nullptr) {
            y.yield_fraction = unk("no curated yield");
            y.source = "demo-yields-v1";
            y.citation = "(no curated row)";
            y.record_present = false;
            y.out_of_scope = false;
            y.note = "no curated yield row for " + step.template_id +
                     " - unknown, not guessed";
        } else {
            y.yield_fraction = row->yield_fraction;
            y.kind = row->kind;
            y.confidence = row->confidence;
            y.source = row->source;
            y.citation = row->citation;
            y.record_present = true;
            y.out_of_scope = false;
            y.note = row->note.empty() ? "yield record present" : row->note;
        }
        out.push_back(std::move(y));
    }
    return out;
}

// ---------- separation energies ----------

const SeparationEnergyRow* SeparationEnergyBoard::find_row(
    std::string_view technique) const {
    for (const auto& r : rows)
        if (r.technique == technique) return &r;
    return nullptr;
}

std::string_view demo_separation_energy_provenance() noexcept {
    return "demo-separation-energy-v1: synthetic per-technique purification "
           "duties (LC + distillation) - illustrative demo utilities, not "
           "real plant energy";
}

SeparationEnergyBoard make_demo_separation_energy_board() {
    SeparationEnergyBoard b;
    b.name = "demo-separation-energy-v1";
    b.provenance = std::string(demo_separation_energy_provenance());
    const char* src = "fixture:demo-separation-energy-v1";
    // LC matches the legacy scenario stage so comparisons stay readable;
    // distillation is a second synthetic stand-in.
    b.rows.push_back({"lc", tri(900.0, src), tri(0.25, src), src,
                      "demo note: LC stand-in matches demo-scenario-v1"});
    b.rows.push_back({"distillation", tri(1200.0, src), tri(0.10, src), src,
                      "demo note: distillation stand-in (higher duty, lower "
                      "electricity)"});
    return b;
}

std::vector<ValidationIssue> validate_separation_energy_board(
    const SeparationEnergyBoard& board) {
    std::vector<ValidationIssue> out;
    const std::string owner =
        board.name.empty() ? "<separation-energy>" : board.name;
    if (board.name.empty())
        out.push_back({owner, "separation-energy board name must be non-empty"});
    if (board.provenance.find("synthetic") == std::string::npos)
        out.push_back({owner, "provenance must state 'synthetic'"});
    std::vector<std::string> seen;
    for (const auto& r : board.rows) {
        if (r.technique != "lc" && r.technique != "distillation")
            out.push_back({r.technique.empty() ? owner : r.technique,
                           "technique must be 'lc' or 'distillation'"});
        if (std::find(seen.begin(), seen.end(), r.technique) != seen.end())
            out.push_back({r.technique, "duplicate separation-energy row"});
        else
            seen.push_back(r.technique);
        if (r.duty_kj_per_batch.known() && *r.duty_kj_per_batch.value < 0.0)
            out.push_back({r.technique, "duty_kj_per_batch must be >= 0"});
        if (r.electricity_kwh_per_batch.known() &&
            *r.electricity_kwh_per_batch.value < 0.0)
            out.push_back(
                {r.technique, "electricity_kwh_per_batch must be >= 0"});
        if (r.source.empty())
            out.push_back({r.technique, "source must be non-empty"});
    }
    return out;
}

// ---------- material balances ----------

MaterialBalance compute_material_balance(const SearchRoute& route,
                                         const YieldBoard& board,
                                         double target_mol) {
    MaterialBalance m;
    m.route_id = route.id;
    m.target_mol = target_mol;
    m.provenance = std::string(demo_accounting_provenance()) + " | yields: " +
                   board.name;

    if (!(target_mol > 0.0) || !std::isfinite(target_mol)) {
        m.overall_yield = unk("non-positive target scale");
        m.total_feedstock_mol = unk("non-positive target scale");
        m.unknown_fields = 1;
        m.notes.push_back("target_mol must be > 0 (got " +
                          std::to_string(target_mol) +
                          ") - requirements kept unknown");
        return m;
    }

    // Per-step yields in route order.
    const std::vector<StepYield> yields = assess_yields(route, board);

    // Molecules produced by the route (for leaf detection).
    std::set<std::string> produced;
    for (const auto& s : route.steps)
        if (!s.product_molecule_id.empty())
            produced.insert(s.product_molecule_id);

    // Required moles per molecule, backwards from the target. Unknown is
    // sticky: once a molecule requirement is unknown, every upstream
    // consumer of it stays unknown.
    std::map<std::string, TriValue<double>> required;
    required[route.target_molecule_id] =
        tri(target_mol, "accounting:target-scale");

    // Process steps final-first (depth ascending: depth 0 is the final step
    // producing the target in the search enumerator).
    std::vector<std::size_t> order(route.steps.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a,
                                                     std::size_t b) {
        return route.steps[a].depth < route.steps[b].depth;
    });

    std::map<std::size_t, StepMaterial> by_index;
    bool any_yield_unknown = false;
    double yield_product = 1.0;

    for (std::size_t idx : order) {
        const auto& step = route.steps[idx];
        const auto& y = yields[idx];
        StepMaterial sm;
        sm.step_key = step.template_id + "@" + std::to_string(step.depth);
        sm.template_id = step.template_id;
        sm.reactant_ids = step.reactant_molecule_ids;
        sm.product_id = step.product_molecule_id;
        sm.yield_fraction = y.yield_fraction;
        sm.record_present = y.record_present;
        sm.out_of_scope = y.out_of_scope;

        const auto need_it = required.find(step.product_molecule_id);
        const bool need_known =
            need_it != required.end() && need_it->second.known();
        if (!need_known) {
            sm.product_mol = unk("unknown downstream requirement");
            sm.reactant_mol_each = unk("unknown downstream requirement");
            sm.note = "product " + step.product_molecule_id +
                      " requirement unknown - step requirements unknown";
            ++m.unknown_fields;
            m.notes.push_back(sm.step_key + ": downstream requirement unknown");
        } else {
            sm.product_mol = need_it->second;
            if (!y.yield_fraction.known()) {
                sm.reactant_mol_each = unk("unknown yield");
                sm.note = "yield unknown for " + step.template_id +
                          " - reactant requirements unknown";
                any_yield_unknown = true;
                ++m.unknown_fields;
                m.notes.push_back(sm.step_key + ": yield unknown");
            } else {
                const double yv = *y.yield_fraction.value;
                if (!(yv > 0.0) || !(yv <= 1.0) || !std::isfinite(yv)) {
                    sm.reactant_mol_each = unk("invalid yield");
                    sm.note = "yield out of (0, 1] for " + step.template_id +
                              " - requirements unknown, not clamped";
                    any_yield_unknown = true;
                    ++m.unknown_fields;
                    m.notes.push_back(sm.step_key + ": invalid yield");
                } else {
                    const double react = *sm.product_mol.value / yv;
                    sm.reactant_mol_each =
                        tri(react, "accounting:material-balance");
                    sm.note = "1:1 stoichiometry per reactant; yield " +
                              std::to_string(yv);
                    yield_product *= yv;
                }
            }
        }
        // Accumulate per-reactant requirements (sum; unknown is sticky).
        for (const auto& rid : step.reactant_molecule_ids) {
            auto it = required.find(rid);
            if (!sm.reactant_mol_each.known()) {
                required[rid] = unk("unknown step requirement");
            } else if (it == required.end() || !it->second.known()) {
                if (it != required.end() && !it->second.known()) {
                    // Already unknown: stays unknown.
                } else {
                    required[rid] = sm.reactant_mol_each;
                }
            } else {
                required[rid] = tri(
                    *it->second.value + *sm.reactant_mol_each.value,
                    "accounting:material-balance");
            }
        }
        by_index[idx] = std::move(sm);
    }

    // Emit steps in route order (as searched) for stable display.
    for (std::size_t i = 0; i < route.steps.size(); ++i)
        m.steps.push_back(std::move(by_index[i]));

    // Per-molecule table, sorted by id.
    bool any_mol_unknown = false;
    for (const auto& [mid, req] : required) {
        MoleculeRequirement mr;
        mr.molecule_id = mid;
        mr.required_mol = req;
        mr.is_leaf = produced.find(mid) == produced.end();
        if (!req.known()) any_mol_unknown = true;
        m.molecules.push_back(std::move(mr));
    }
    std::sort(m.molecules.begin(), m.molecules.end(),
              [](const MoleculeRequirement& a, const MoleculeRequirement& b) {
                  return a.molecule_id < b.molecule_id;
              });

    if (route.steps.empty()) {
        // Zero-step procurement: the target itself is the feedstock.
        m.overall_yield = tri(1.0, "accounting:procurement");
        m.total_feedstock_mol = tri(target_mol, "accounting:target-scale");
    } else if (any_yield_unknown) {
        m.overall_yield = unk("unknown step yield present");
        m.notes.push_back(
            "overall yield unknown because at least one step yield is unknown");
    } else {
        m.overall_yield = tri(yield_product, "accounting:material-balance");
    }

    // Feedstock total: sum over leaf requirements; unknown if any unknown.
    if (route.steps.empty()) {
        // Already set above.
    } else if (any_mol_unknown) {
        bool leaf_unknown = false;
        double sum = 0.0;
        for (const auto& mr : m.molecules) {
            if (!mr.is_leaf) continue;
            if (!mr.required_mol.known())
                leaf_unknown = true;
            else
                sum += *mr.required_mol.value;
        }
        if (leaf_unknown) {
            m.total_feedstock_mol = unk("unknown leaf requirement");
            ++m.unknown_fields;
        } else {
            m.total_feedstock_mol =
                tri(sum, "accounting:material-balance");
        }
    } else {
        double sum = 0.0;
        for (const auto& mr : m.molecules)
            if (mr.is_leaf) sum += *mr.required_mol.value;
        m.total_feedstock_mol = tri(sum, "accounting:material-balance");
    }
    if (m.notes.empty())
        m.notes.push_back("material balance complete at " +
                          std::to_string(target_mol) + " mol target");
    return m;
}

// ---------- scaled costs ----------

CostReport compute_scaled_costs(const SearchRoute& route, const Dataset& ds,
                                const Inventory& inv,
                                const MaterialBalance& material) {
    CostReport c;
    c.route_id = route.id;
    c.target_mol = material.target_mol;
    c.provenance = std::string(demo_accounting_provenance()) +
                   " | material: " + material.provenance;

    // Index material steps by key for required moles.
    std::map<std::string, TriValue<double>> need_by_step;
    for (const auto& sm : material.steps)
        need_by_step[sm.step_key] = sm.product_mol;
    std::map<std::string, TriValue<double>> need_by_molecule;
    for (const auto& mr : material.molecules)
        need_by_molecule[mr.molecule_id] = mr.required_mol;

    bool any_reagent_unknown = false;
    double reagent_sum = 0.0;

    for (const auto& step : route.steps) {
        const std::string key =
            step.template_id + "@" + std::to_string(step.depth);
        StepCost sc;
        sc.step_key = key;
        sc.template_id = step.template_id;
        sc.reagent_ids = step.reagent_ids;
        const auto need_it = need_by_step.find(key);
        sc.required_mol = (need_it == need_by_step.end())
                              ? unk("no material record")
                              : need_it->second;
        if (!sc.required_mol.known()) {
            sc.step_reagent_cost_usd = unk("unknown required moles");
            sc.note = "required moles unknown - reagent cost unknown";
            any_reagent_unknown = true;
            ++c.unknown_fields;
            c.notes.push_back(key + ": reagent cost unknown (moles unknown)");
        } else if (step.reagent_ids.empty()) {
            sc.step_reagent_cost_usd =
                tri(0.0, "accounting:no-reagents");
            sc.note = "no reagents for this step";
        } else {
            bool step_unknown = false;
            double step_sum = 0.0;
            std::vector<std::string> missing;
            for (const auto& rid : step.reagent_ids) {
                const Reagent* re = ds.find_reagent(rid);
                if (re == nullptr) {
                    step_unknown = true;
                    missing.push_back(rid + ":missing-record");
                    continue;
                }
                if (!re->cost_usd_per_mol.known()) {
                    step_unknown = true;
                    missing.push_back(rid + ":cost-unknown");
                    continue;
                }
                step_sum += *re->cost_usd_per_mol.value * *sc.required_mol.value;
            }
            if (step_unknown) {
                sc.step_reagent_cost_usd = unk("unknown reagent cost");
                sc.note = "unknown reagent cost for " + join_comma(missing);
                any_reagent_unknown = true;
                ++c.unknown_fields;
                c.notes.push_back(key + ": reagent cost unknown");
            } else {
                sc.step_reagent_cost_usd =
                    tri(step_sum, "accounting:scaled-cost");
                sc.note = "1 mol reagent per mol product at " +
                          std::to_string(*sc.required_mol.value) + " mol";
                reagent_sum += step_sum;
            }
        }
        c.steps.push_back(std::move(sc));
    }

    // Leaf feedstock costs from the inventory, scaled by required moles.
    bool any_leaf_unknown = false;
    double leaf_sum = 0.0;
    std::set<std::string> produced;
    for (const auto& s : route.steps)
        if (!s.product_molecule_id.empty())
            produced.insert(s.product_molecule_id);
    // Zero-step procurement: the target itself is the purchased leaf.
    std::vector<std::string> leaf_ids = route.leaf_molecule_ids;
    if (route.steps.empty())
        leaf_ids = {route.target_molecule_id};
    std::sort(leaf_ids.begin(), leaf_ids.end());
    leaf_ids.erase(std::unique(leaf_ids.begin(), leaf_ids.end()),
                   leaf_ids.end());

    for (const auto& leaf : leaf_ids) {
        LeafCost lc;
        lc.molecule_id = leaf;
        const auto need_it = need_by_molecule.find(leaf);
        // Fall back to the target scale for procurement leaves whose
        // material table carries the target itself (zero-step routes).
        if (need_it != need_by_molecule.end()) {
            lc.required_mol = need_it->second;
        } else if (route.steps.empty() && leaf == route.target_molecule_id) {
            lc.required_mol =
                tri(material.target_mol, "accounting:target-scale");
        } else {
            lc.required_mol = unk("no material record");
        }
        const InventoryItem* item = inv.find(leaf);
        if (item == nullptr) {
            lc.cost_usd = unk("no inventory record");
            lc.source = "no inventory record";
            lc.required_mol = lc.required_mol.known()
                                  ? lc.required_mol
                                  : unk("no inventory record");
            any_leaf_unknown = true;
            ++c.unknown_fields;
            c.notes.push_back(leaf + ": no inventory record");
        } else {
            lc.source = item->source;
            if (!lc.required_mol.known()) {
                lc.cost_usd = unk("unknown required moles");
                any_leaf_unknown = true;
                ++c.unknown_fields;
                c.notes.push_back(leaf + ": feedstock cost unknown (moles)");
            } else if (!item->cost_usd_per_mol.known()) {
                lc.cost_usd = unk("unknown catalog cost");
                any_leaf_unknown = true;
                ++c.unknown_fields;
                c.notes.push_back(leaf + ": feedstock cost unknown (price)");
            } else {
                lc.cost_usd = tri(*item->cost_usd_per_mol.value *
                                      *lc.required_mol.value,
                                  "accounting:scaled-cost");
                leaf_sum += *lc.cost_usd.value;
            }
        }
        c.leaves.push_back(std::move(lc));
    }
    (void)produced;

    if (route.steps.empty()) {
        c.total_reagent_cost_usd = tri(0.0, "accounting:procurement");
    } else if (any_reagent_unknown) {
        c.total_reagent_cost_usd = unk("unknown step reagent cost");
        ++c.unknown_fields;
    } else {
        c.total_reagent_cost_usd = tri(reagent_sum, "accounting:scaled-cost");
    }
    if (any_leaf_unknown) {
        c.total_feedstock_cost_usd = unk("unknown leaf cost");
    } else {
        c.total_feedstock_cost_usd = tri(leaf_sum, "accounting:scaled-cost");
    }
    if (c.total_reagent_cost_usd.known() &&
        c.total_feedstock_cost_usd.known()) {
        c.total_cost_usd = tri(*c.total_reagent_cost_usd.value +
                                   *c.total_feedstock_cost_usd.value,
                               "accounting:scaled-cost");
    } else {
        c.total_cost_usd = unk("component unknown");
        c.notes.push_back("total scaled cost unknown - components not all known");
    }
    if (c.notes.empty())
        c.notes.push_back("scaled costs complete at " +
                          std::to_string(c.target_mol) + " mol target");
    return c;
}

// ---------- utilities ----------

namespace {

int separation_tier(SeparationVerdict v) noexcept {
    switch (v) {
        case SeparationVerdict::Feasible: return 0;
        case SeparationVerdict::Limited: return 1;
        default: return 2;  // infeasible / unsupported / unknown: not viable
    }
}

}  // namespace

UtilityReport compute_utility(
    const SearchRoute& route, const TemplateCorpus& corpus,
    const EnergeticsBoard& energetics, const YieldBoard& yields,
    const ConditionsBoard& conditions, const SeparationBoard& separation,
    const SeparationEnergyBoard& sep_energy, const Scenario& scenario,
    double target_mol) {
    UtilityReport u;
    u.route_id = route.id;
    u.scenario_name = scenario.name;
    u.target_mol = target_mol;
    u.provenance = std::string(demo_accounting_provenance()) +
                   " | energetics: " + energetics.name +
                   " | yields: " + yields.name + " | scenario: " +
                   scenario.name;

    u.assumptions.push_back("stoichiometry 1:1 per reactant (material balance)");
    u.assumptions.push_back("reagents 1 mol per mol step product (costs)");
    u.assumptions.push_back("cp=" + std::to_string(scenario.cp_j_per_mol_k) +
                            " J/mol/K constant; heat_up=" +
                            std::to_string(scenario.heat_up_from_c) + "C->" +
                            std::to_string(scenario.heat_up_to_c) + "C");
    u.assumptions.push_back("removal loss factor=" +
                            std::to_string(scenario.removal_loss_factor));
    u.assumptions.push_back("chiller COP=" +
                            std::to_string(scenario.cooling_cop) +
                            " (cooling kWh = removed kJ / COP / 3600)");
    u.assumptions.push_back(
        "hold time from conditions time_h when known and > 0, else 1 h demo "
        "default");
    u.assumptions.push_back(
        "one purification per reaction step; feasible beats limited; "
        "infeasible/unsupported/unknown never viable; ties break on lower "
        "kJ-equivalent then lc");
    u.assumptions.push_back(
        "per-step separation scales linearly with required mol relative to "
        "scenario batch_mol=" + std::to_string(scenario.batch_mol));
    u.assumptions.push_back(
        "molecular barriers and enthalpies are reported per step and NEVER "
        "enter batch duties or totals; only the exothermic enthalpy part "
        "sizes heat removal");
    u.assumptions.push_back("units: kJ/mol molecular; kJ/kWh batch; kW peak; "
                            "USD costs; mol amounts; C temperatures; h times");

    // Legacy unscaled duties for compatibility and cross-checks.
    u.base_thermal = compute_thermal(route, corpus, scenario);

    if (!(target_mol > 0.0) || !std::isfinite(target_mol)) {
        u.heat_added_kj = unk("non-positive target scale");
        u.heat_removed_kj = unk("non-positive target scale");
        u.peak_cooling_kw = unk("non-positive target scale");
        u.cooling_electricity_kwh = unk("non-positive target scale");
        u.separation_kj = unk("non-positive target scale");
        u.separation_kwh = unk("non-positive target scale");
        u.total_energy_kj = unk("non-positive target scale");
        u.total_purchased_kwh = unk("non-positive target scale");
        u.unknown_fields = 1;
        u.notes.push_back("target_mol must be > 0 - utilities kept unknown");
        return u;
    }

    const MaterialBalance material =
        compute_material_balance(route, yields, target_mol);
    const std::vector<StepEnergetics> energ =
        assess_energetics(route, energetics, &corpus);
    const std::vector<StepConditions> conds =
        assess_conditions(route, conditions);
    const std::vector<SeparationAssessment> seps =
        assess_separation(route, separation);

    std::map<std::string, TriValue<double>> need_by_step;
    for (const auto& sm : material.steps)
        need_by_step[sm.step_key] = sm.product_mol;

    const double dt = scenario.heat_up_to_c - scenario.heat_up_from_c;
    const double sensible_per_mol =
        scenario.cp_j_per_mol_k * dt / 1000.0;  // kJ/mol
    const bool cop_ok =
        std::isfinite(scenario.cooling_cop) && scenario.cooling_cop > 0.0;
    const bool batch_ok =
        std::isfinite(scenario.batch_mol) && scenario.batch_mol > 0.0;

    bool any_heat_unknown = false;
    bool any_sep_unknown = false;
    bool any_cool_unknown = false;
    double sum_added = 0.0, sum_removed = 0.0, sum_peak = 0.0;
    double sum_cool_kwh = 0.0, sum_sep_kj = 0.0, sum_sep_kwh = 0.0;

    for (std::size_t i = 0; i < route.steps.size(); ++i) {
        const auto& step = route.steps[i];
        StepUtility su;
        su.step_key = step.template_id + "@" + std::to_string(step.depth);
        su.template_id = step.template_id;
        su.enthalpy_kj_per_mol = energ[i].enthalpy_kj_per_mol;
        su.barrier_kj_per_mol = energ[i].barrier_kj_per_mol;
        const auto need_it = need_by_step.find(su.step_key);
        su.required_mol = (need_it == need_by_step.end())
                              ? unk("no material record")
                              : need_it->second;

        const bool enth_known = su.enthalpy_kj_per_mol.known();
        const bool mol_known = su.required_mol.known();

        if (!enth_known || !mol_known) {
            su.heat_added_kj = unk("unknown enthalpy or moles");
            su.heat_removed_kj = unk("unknown enthalpy or moles");
            su.peak_cooling_kw = unk("unknown enthalpy or moles");
            su.cooling_electricity_kwh = unk("unknown enthalpy or moles");
            su.note = "enthalpy or required moles unknown - heat duties "
                      "unknown (barrier kept separate, never used)";
            any_heat_unknown = true;
            any_cool_unknown = true;
            ++u.unknown_fields;
            u.notes.push_back(su.step_key + ": heat duties unknown");
        } else {
            const double dh = *su.enthalpy_kj_per_mol.value;
            const double mol = *su.required_mol.value;
            const double added = sensible_per_mol * mol;
            su.heat_added_kj = tri(added, "accounting:utility");
            const double batch_kj = dh * mol;
            double removed = 0.0;
            if (batch_kj < 0.0) {
                removed = -batch_kj * scenario.removal_loss_factor;
                su.heat_removed_kj = tri(removed, "accounting:utility");
                su.note = "exothermic: removal includes loss factor " +
                          std::to_string(scenario.removal_loss_factor);
            } else {
                su.heat_removed_kj = tri(0.0, "accounting:utility");
                su.note = "endothermic: no cooling duty in demo model";
            }
            // Hold time: conditions time_h when known and positive, else 1 h.
            double hold_h = 1.0;
            bool hold_from_board = false;
            if (i < conds.size() && conds[i].time_h.known() &&
                *conds[i].time_h.value > 0.0 &&
                std::isfinite(*conds[i].time_h.value)) {
                hold_h = *conds[i].time_h.value;
                hold_from_board = true;
            }
            const double hold_s = hold_h * 3600.0;
            su.peak_cooling_kw = tri(removed / hold_s, "accounting:utility");
            if (!hold_from_board)
                su.note += "; hold 1 h demo default (conditions time unknown)";
            else
                su.note += "; hold " + std::to_string(hold_h) + " h (conditions)";
            if (!cop_ok) {
                su.cooling_electricity_kwh = unk("invalid COP");
                any_cool_unknown = true;
                ++u.unknown_fields;
                u.notes.push_back(su.step_key + ": cooling electricity unknown "
                                                 "(COP invalid)");
            } else {
                su.cooling_electricity_kwh =
                    tri(removed / scenario.cooling_cop / 3600.0,
                        "accounting:utility");
            }
            sum_added += added;
            sum_removed += removed;
            sum_peak += removed / hold_s;
            if (cop_ok) sum_cool_kwh += removed / scenario.cooling_cop / 3600.0;
        }

        // Per-step separation choice by verdict tier then energy.
        SeparationVerdict lc_v = SeparationVerdict::Unknown;
        SeparationVerdict dt_v = SeparationVerdict::Unknown;
        if (i < seps.size()) {
            lc_v = seps[i].lc;
            dt_v = seps[i].distillation;
        }
        const int lc_tier = separation_tier(lc_v);
        const int dt_tier = separation_tier(dt_v);
        std::string choice = "none";
        if (lc_tier < 2 || dt_tier < 2) {
            if (lc_tier < dt_tier) {
                choice = "lc";
            } else if (dt_tier < lc_tier) {
                choice = "distillation";
            } else {
                // Same tier: lower kJ-equivalent wins; lc breaks ties.
                const SeparationEnergyRow* lc_row =
                    sep_energy.find_row("lc");
                const SeparationEnergyRow* dt_row =
                    sep_energy.find_row("distillation");
                const bool lc_known =
                    lc_row != nullptr &&
                    lc_row->duty_kj_per_batch.known() &&
                    lc_row->electricity_kwh_per_batch.known();
                const bool dt_known =
                    dt_row != nullptr &&
                    dt_row->duty_kj_per_batch.known() &&
                    dt_row->electricity_kwh_per_batch.known();
                if (lc_known && dt_known) {
                    const double lc_tot =
                        *lc_row->duty_kj_per_batch.value +
                        *lc_row->electricity_kwh_per_batch.value * 3600.0;
                    const double dt_tot =
                        *dt_row->duty_kj_per_batch.value +
                        *dt_row->electricity_kwh_per_batch.value * 3600.0;
                    choice = (dt_tot < lc_tot) ? "distillation" : "lc";
                } else if (lc_known) {
                    choice = "lc";
                } else if (dt_known) {
                    choice = "distillation";
                } else {
                    choice = "none";
                }
            }
        }
        su.separation_technique = choice;
        if (choice == "none") {
            su.separation_kj = unk("no viable separation");
            su.separation_kwh = unk("no viable separation");
            su.note += "; separation: no viable technique (lc=" +
                       std::string(to_string(lc_v)) + ", distillation=" +
                       std::string(to_string(dt_v)) + ") - energy unknown";
            any_sep_unknown = true;
            ++u.unknown_fields;
            u.notes.push_back(su.step_key + ": separation energy unknown");
        } else {
            const SeparationEnergyRow* erow = sep_energy.find_row(choice);
            if (erow == nullptr || !erow->duty_kj_per_batch.known() ||
                !erow->electricity_kwh_per_batch.known() || !mol_known ||
                !batch_ok) {
                su.separation_kj = unk("unknown separation duty or moles");
                su.separation_kwh = unk("unknown separation duty or moles");
                su.note += "; separation " + choice +
                           ": duty or scale unknown - energy unknown";
                any_sep_unknown = true;
                ++u.unknown_fields;
                u.notes.push_back(su.step_key + ": separation energy unknown");
            } else {
                const double scale = *su.required_mol.value / scenario.batch_mol;
                const double skj = *erow->duty_kj_per_batch.value * scale;
                const double skwh =
                    *erow->electricity_kwh_per_batch.value * scale;
                su.separation_kj = tri(skj, "accounting:separation");
                su.separation_kwh = tri(skwh, "accounting:separation");
                su.note += "; separation " + choice + " (lc=" +
                           std::string(to_string(lc_v)) + ", distillation=" +
                           std::string(to_string(dt_v)) + ")";
                sum_sep_kj += skj;
                sum_sep_kwh += skwh;
            }
        }
        u.steps.push_back(std::move(su));
    }

    if (route.steps.empty()) {
        u.heat_added_kj = tri(0.0, "accounting:procurement");
        u.heat_removed_kj = tri(0.0, "accounting:procurement");
        u.peak_cooling_kw = tri(0.0, "accounting:procurement");
        u.cooling_electricity_kwh = tri(0.0, "accounting:procurement");
        u.separation_kj = tri(0.0, "accounting:procurement");
        u.separation_kwh = tri(0.0, "accounting:procurement");
        u.total_energy_kj = tri(0.0, "accounting:procurement");
        u.total_purchased_kwh = tri(0.0, "accounting:procurement");
        u.notes.push_back("procurement route: no reaction heat or separation");
    } else {
        if (any_heat_unknown) {
            u.heat_added_kj = unk("unknown step present");
            u.heat_removed_kj = unk("unknown step present");
            u.peak_cooling_kw = unk("unknown step present");
            u.notes.push_back("route heat aggregates unknown - not zero-filled");
        } else {
            u.heat_added_kj = tri(sum_added, "accounting:utility");
            u.heat_removed_kj = tri(sum_removed, "accounting:utility");
            u.peak_cooling_kw = tri(sum_peak, "accounting:utility");
        }
        if (any_cool_unknown || any_heat_unknown) {
            u.cooling_electricity_kwh = unk("component unknown");
            if (!any_heat_unknown) ++u.unknown_fields;
        } else {
            u.cooling_electricity_kwh =
                tri(sum_cool_kwh, "accounting:utility");
        }
        if (any_sep_unknown) {
            u.separation_kj = unk("unknown step present");
            u.separation_kwh = unk("unknown step present");
            u.notes.push_back(
                "route separation aggregates unknown - not zero-filled");
        } else {
            u.separation_kj = tri(sum_sep_kj, "accounting:separation");
            u.separation_kwh = tri(sum_sep_kwh, "accounting:separation");
        }
        if (any_heat_unknown || any_sep_unknown || any_cool_unknown) {
            u.total_energy_kj = unk("component unknown");
            u.total_purchased_kwh = unk("component unknown");
            u.notes.push_back("total energy unknown - components not all known");
        } else {
            const double elec_kj =
                (sum_cool_kwh + sum_sep_kwh) * 3600.0;
            u.total_energy_kj = tri(sum_added + sum_removed + sum_sep_kj +
                                        elec_kj,
                                    "accounting:utility");
            u.total_purchased_kwh =
                tri(sum_cool_kwh + sum_sep_kwh, "accounting:utility");
        }
    }
    return u;
}

// ---------- aggregate ----------

RouteAccounting compute_route_accounting(
    const SearchRoute& route, const Dataset& ds, const TemplateCorpus& corpus,
    const Inventory& inv, const EnergeticsBoard& energetics,
    const YieldBoard& yields, const ConditionsBoard& conditions,
    const SeparationBoard& separation, const SeparationEnergyBoard& sep_energy,
    const Scenario& scenario, double target_mol) {
    RouteAccounting a;
    a.route_id = route.id;
    a.target_mol = target_mol;
    a.material = compute_material_balance(route, yields, target_mol);
    a.costs = compute_scaled_costs(route, ds, inv, a.material);
    a.utility = compute_utility(route, corpus, energetics, yields, conditions,
                                separation, sep_energy, scenario, target_mol);
    a.energetics = assess_energetics(route, energetics, &corpus);
    a.assumptions = a.utility.assumptions;
    a.provenance = std::string(demo_accounting_provenance()) +
                   " | route: " + route.id + " | target_mol=" +
                   std::to_string(target_mol);
    return a;
}

bool accounting_complete(const RouteAccounting& a) noexcept {
    return a.material.total_feedstock_mol.known() &&
           a.material.overall_yield.known() && a.costs.total_cost_usd.known() &&
           a.utility.total_energy_kj.known() &&
           a.utility.total_purchased_kwh.known();
}

// ---------- presentation ----------

std::string format_amount_mol(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(3);
    os << *v.value << " mol";
    return os.str();
}

std::string format_yield(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(1);
    os << *v.value * 100.0 << " %";
    return os.str();
}

std::string format_energetics(const StepEnergetics& e) {
    std::ostringstream os;
    os << e.step_key << " enthalpy=";
    if (e.enthalpy_kj_per_mol.known()) {
        os.setf(std::ios::fixed);
        os.precision(1);
        os << *e.enthalpy_kj_per_mol.value << " kJ/mol";
    } else {
        os << "<unknown>";
    }
    os << " barrier=";
    if (e.barrier_kj_per_mol.known()) {
        std::ostringstream b;
        b.setf(std::ios::fixed);
        b.precision(1);
        b << *e.barrier_kj_per_mol.value;
        os << b.str() << " kJ/mol";
    } else {
        os << "<unknown>";
    }
    os << " (molecular, separate from utilities)";
    return os.str();
}

std::string format_material(const MaterialBalance& m) {
    std::ostringstream os;
    os << "yield=" << format_yield(m.overall_yield)
       << " feedstock=" << format_amount_mol(m.total_feedstock_mol)
       << " (target=" << m.target_mol << " mol unknowns=" << m.unknown_fields
       << ")";
    return os.str();
}

std::string format_scaled_cost(const CostReport& c) {
    std::ostringstream os;
    os << "total=";
    if (c.total_cost_usd.known()) {
        os.setf(std::ios::fixed);
        os.precision(2);
        os << *c.total_cost_usd.value << " USD";
    } else {
        os << "<unknown>";
    }
    os << " reagents=";
    if (c.total_reagent_cost_usd.known()) {
        std::ostringstream r;
        r.setf(std::ios::fixed);
        r.precision(2);
        r << *c.total_reagent_cost_usd.value;
        os << r.str() << " USD";
    } else {
        os << "<unknown>";
    }
    os << " feedstock=";
    if (c.total_feedstock_cost_usd.known()) {
        std::ostringstream f;
        f.setf(std::ios::fixed);
        f.precision(2);
        f << *c.total_feedstock_cost_usd.value;
        os << f.str() << " USD";
    } else {
        os << "<unknown>";
    }
    os << " (target=" << c.target_mol << " mol)";
    return os.str();
}

std::string format_utility(const UtilityReport& u) {
    std::ostringstream os;
    os << "total=";
    if (u.total_energy_kj.known()) {
        os.setf(std::ios::fixed);
        os.precision(2);
        os << *u.total_energy_kj.value << " kJ";
    } else {
        os << "<unknown>";
    }
    os << " added=";
    if (u.heat_added_kj.known()) {
        std::ostringstream a;
        a.setf(std::ios::fixed);
        a.precision(2);
        a << *u.heat_added_kj.value;
        os << a.str() << " kJ";
    } else {
        os << "<unknown>";
    }
    os << " removed=";
    if (u.heat_removed_kj.known()) {
        std::ostringstream r;
        r.setf(std::ios::fixed);
        r.precision(2);
        r << *u.heat_removed_kj.value;
        os << r.str() << " kJ";
    } else {
        os << "<unknown>";
    }
    os << " peak=";
    if (u.peak_cooling_kw.known()) {
        std::ostringstream p;
        p.setf(std::ios::fixed);
        p.precision(4);
        p << *u.peak_cooling_kw.value;
        os << p.str() << " kW";
    } else {
        os << "<unknown>";
    }
    os << " sep=";
    if (u.separation_kj.known()) {
        std::ostringstream s;
        s.setf(std::ios::fixed);
        s.precision(2);
        s << *u.separation_kj.value;
        os << s.str() << " kJ";
    } else {
        os << "<unknown>";
    }
    os << " purchased=";
    if (u.total_purchased_kwh.known()) {
        std::ostringstream e;
        e.setf(std::ios::fixed);
        e.precision(3);
        e << *u.total_purchased_kwh.value;
        os << e.str() << " kWh";
    } else {
        os << "<unknown>";
    }
    os << " (scenario=" << u.scenario_name << " unknowns=" << u.unknown_fields
       << ")";
    return os.str();
}

std::string format_accounting(const RouteAccounting& a) {
    std::ostringstream os;
    os << a.route_id << " target=" << a.target_mol << " mol "
       << format_material(a.material) << " | " << format_scaled_cost(a.costs)
       << " | " << format_utility(a.utility);
    return os.str();
}

std::string format_assumptions(const std::vector<std::string>& assumptions) {
    if (assumptions.empty()) return "(no assumptions recorded)";
    std::ostringstream os;
    for (std::size_t i = 0; i < assumptions.size(); ++i) {
        if (i > 0) os << "; ";
        os << "[" << (i + 1) << "] " << assumptions[i];
    }
    return os.str();
}

// ---------- exports ----------

std::string accounting_csv_header() {
    return "route_id,target_mol,overall_yield,total_feedstock_mol,"
           "total_reagent_cost_usd,total_feedstock_cost_usd,"
           "total_scaled_cost_usd,heat_added_kj,heat_removed_kj,"
           "peak_cooling_kw,cooling_electricity_kwh,separation_kj,"
           "separation_kwh,total_energy_kj,total_purchased_kwh,"
           "unknown_fields,complete";
}

std::string accounting_step_csv_header() {
    return "route_id,step_key,template_id,yield_fraction,required_mol,"
           "enthalpy_kj_per_mol,barrier_kj_per_mol,heat_added_kj,"
           "heat_removed_kj,peak_cooling_kw,cooling_electricity_kwh,"
           "separation_technique,separation_kj,separation_kwh,"
           "step_reagent_cost_usd";
}

std::string export_accounting_csv(const std::vector<RouteAccounting>& rows,
                                  const std::string& provenance,
                                  const Scenario& scenario) {
    std::vector<const RouteAccounting*> sorted;
    for (const auto& r : rows) sorted.push_back(&r);
    std::sort(sorted.begin(), sorted.end(),
              [](const RouteAccounting* a, const RouteAccounting* b) {
                  return a->route_id < b->route_id;
              });
    std::ostringstream buf;
    buf << "# OrganicSynthesisPlanner accounting-export v1\n";
    buf << "# provenance=" << csv_escape(provenance) << "\n";
    buf << "# scenario=" << csv_escape(scenario.name) << " batch_mol="
        << scenario.batch_mol << "\n";
    buf << "# units: mol; yield fraction 0-1; USD; kJ; kW; kWh\n";
    if (!sorted.empty())
        buf << "# assumptions="
            << csv_escape(format_assumptions(sorted.front()->assumptions))
            << "\n";
    buf << accounting_csv_header() << "\n";
    for (const auto* r : sorted) {
        buf << r->route_id << ',' << std::fixed << std::setprecision(3)
            << r->target_mol << ',';
        buf.unsetf(std::ios::floatfield);
        write_tri_csv(buf, r->material.overall_yield);
        buf << ',';
        write_tri_csv(buf, r->material.total_feedstock_mol);
        buf << ',';
        write_tri_csv(buf, r->costs.total_reagent_cost_usd);
        buf << ',';
        write_tri_csv(buf, r->costs.total_feedstock_cost_usd);
        buf << ',';
        write_tri_csv(buf, r->costs.total_cost_usd);
        buf << ',';
        write_tri_csv(buf, r->utility.heat_added_kj);
        buf << ',';
        write_tri_csv(buf, r->utility.heat_removed_kj);
        buf << ',';
        write_tri_csv(buf, r->utility.peak_cooling_kw);
        buf << ',';
        write_tri_csv(buf, r->utility.cooling_electricity_kwh);
        buf << ',';
        write_tri_csv(buf, r->utility.separation_kj);
        buf << ',';
        write_tri_csv(buf, r->utility.separation_kwh);
        buf << ',';
        write_tri_csv(buf, r->utility.total_energy_kj);
        buf << ',';
        write_tri_csv(buf, r->utility.total_purchased_kwh);
        buf << ',' << (r->material.unknown_fields + r->costs.unknown_fields +
                       r->utility.unknown_fields)
            << ',' << (accounting_complete(*r) ? "true" : "false") << '\n';
    }
    return buf.str();
}

std::string export_step_accounting_csv(
    const std::vector<RouteAccounting>& rows, const std::string& provenance,
    const Scenario& scenario) {
    struct StepRow {
        std::string route_id;
        StepUtility util;
        TriValue<double> yield_fraction;
        TriValue<double> step_cost;
    };
    std::vector<StepRow> flat;
    for (const auto& r : rows) {
        std::map<std::string, TriValue<double>> yield_by_step;
        for (const auto& sm : r.material.steps)
            yield_by_step[sm.step_key] = sm.yield_fraction;
        std::map<std::string, TriValue<double>> cost_by_step;
        for (const auto& sc : r.costs.steps)
            cost_by_step[sc.step_key] = sc.step_reagent_cost_usd;
        for (const auto& su : r.utility.steps) {
            StepRow sr;
            sr.route_id = r.route_id;
            sr.util = su;
            const auto yit = yield_by_step.find(su.step_key);
            sr.yield_fraction = (yit == yield_by_step.end())
                                    ? TriValue<double>{std::nullopt, "missing"}
                                    : yit->second;
            const auto cit = cost_by_step.find(su.step_key);
            sr.step_cost = (cit == cost_by_step.end())
                               ? TriValue<double>{std::nullopt, "missing"}
                               : cit->second;
            flat.push_back(std::move(sr));
        }
    }
    std::sort(flat.begin(), flat.end(), [](const StepRow& a, const StepRow& b) {
        if (a.route_id != b.route_id) return a.route_id < b.route_id;
        return a.util.step_key < b.util.step_key;
    });
    std::ostringstream buf;
    buf << "# OrganicSynthesisPlanner step-accounting-export v1\n";
    buf << "# provenance=" << csv_escape(provenance) << "\n";
    buf << "# scenario=" << csv_escape(scenario.name) << "\n";
    buf << "# units: mol; kJ/mol molecular (separate); kJ/kW/kWh batch; USD\n";
    buf << accounting_step_csv_header() << "\n";
    for (const auto& sr : flat) {
        buf << sr.route_id << ',' << sr.util.step_key << ','
            << sr.util.template_id << ',';
        write_tri_csv(buf, sr.yield_fraction);
        buf << ',';
        write_tri_csv(buf, sr.util.required_mol);
        buf << ',';
        write_tri_csv(buf, sr.util.enthalpy_kj_per_mol);
        buf << ',';
        write_tri_csv(buf, sr.util.barrier_kj_per_mol);
        buf << ',';
        write_tri_csv(buf, sr.util.heat_added_kj);
        buf << ',';
        write_tri_csv(buf, sr.util.heat_removed_kj);
        buf << ',';
        write_tri_csv(buf, sr.util.peak_cooling_kw);
        buf << ',';
        write_tri_csv(buf, sr.util.cooling_electricity_kwh);
        buf << ',' << sr.util.separation_technique << ',';
        write_tri_csv(buf, sr.util.separation_kj);
        buf << ',';
        write_tri_csv(buf, sr.util.separation_kwh);
        buf << ',';
        write_tri_csv(buf, sr.step_cost);
        buf << '\n';
    }
    return buf.str();
}

}  // namespace osp
