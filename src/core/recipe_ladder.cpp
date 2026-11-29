// Organic Synthesis Planner - recipe ladder implementation (OSP-CALIB-05).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/recipe_ladder.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace osp {
namespace {

void sig_field(std::string& out, std::string_view name, std::string_view v) {
    out += name;
    out += '=';
    out += std::to_string(v.size());
    out += ':';
    out += v;
    out += ';';
}

std::string lower_copy(std::string_view v) {
    std::string out;
    out.reserve(v.size());
    for (const char c : v)
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool contains_ci(std::string_view hay, std::string_view needle_lower) {
    return lower_copy(hay).find(needle_lower) != std::string::npos;
}

std::string format_double(double v) {
    std::ostringstream os;
    os << std::scientific << std::setprecision(17) << v;
    return os.str();
}

bool is_energy_units(std::string_view u) {
    return u == "kJ/mol" || u == "kcal/mol" || u == "J/mol" || u == "eV" ||
           u == "Hartree" || u == "hartree";
}

std::string group_for(HoldoutDimension dim, const GroupingKeys& g) {
    switch (dim) {
        case HoldoutDimension::Paper: return g.paper_id;
        case HoldoutDimension::PatentFamily: return g.patent_family_id;
        case HoldoutDimension::Scaffold: return g.scaffold_id;
    }
    return "";
}

std::uint64_t fnv1a64(std::string_view v) {
    std::uint64_t h = 14695981039346656037ULL;
    for (const auto c : v) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        h *= 1099511628211ULL;
    }
    return h;
}

const EngineStatus* find_engine(const std::vector<EngineStatus>& engines,
                               EngineKind kind) {
    for (const auto& e : engines)
        if (e.kind == kind) return &e;
    return nullptr;
}

bool engine_available(const std::vector<EngineStatus>& engines, EngineKind kind) {
    const auto* st = find_engine(engines, kind);
    return st != nullptr && st->availability == EngineAvailability::Available;
}

std::vector<const LadderRung*> ordered_rungs(const RecipeLadder& ladder) {
    std::vector<const LadderRung*> out;
    out.reserve(ladder.rungs.size());
    for (const auto& r : ladder.rungs) out.push_back(&r);
    std::sort(out.begin(), out.end(),
              [](const LadderRung* a, const LadderRung* b) {
                  if (a->cost_rank != b->cost_rank)
                      return a->cost_rank < b->cost_rank;
                  return a->rung_id < b->rung_id;
              });
    return out;
}

const LadderRung* rung_for_strategy(const RecipeLadder& ladder,
                                   LadderStrategy strategy) {
    switch (strategy) {
        case LadderStrategy::FixedSemiempirical:
            return ladder.find_by_kind(LadderRungKind::Semiempirical);
        case LadderStrategy::FixedDft:
            return ladder.find_by_kind(LadderRungKind::Dft);
        case LadderStrategy::FixedWavefunction:
            return ladder.find_by_kind(LadderRungKind::Wavefunction);
        case LadderStrategy::Selector:
            return nullptr;
    }
    return nullptr;
}

AbstainReason map_ladder_abstain(LadderAbstainReason r) {
    switch (r) {
        case LadderAbstainReason::InvalidInput:
            return AbstainReason::SchemaInvalid;
        case LadderAbstainReason::NoApplicableRung:
            return AbstainReason::RecipeMismatch;
        case LadderAbstainReason::EngineUnavailable:
        case LadderAbstainReason::UncertaintyTooHigh:
            return AbstainReason::ComputedValueUnknown;
        case LadderAbstainReason::NonConverged:
            return AbstainReason::NonConverged;
        case LadderAbstainReason::ReferenceMissing:
            return AbstainReason::ReferenceValueUnknown;
        case LadderAbstainReason::OutcomeOnly:
            return AbstainReason::MissingEvidence;
    }
    return AbstainReason::SchemaInvalid;
}

std::vector<std::string> split_lines_simple(std::string_view text) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            lines.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur.push_back(c);
        }
    }
    lines.push_back(cur);
    return lines;
}

std::string trim_simple(std::string_view v) {
    std::size_t b = 0;
    while (b < v.size() && (v[b] == ' ' || v[b] == '\t')) ++b;
    std::size_t e = v.size();
    while (e > b && (v[e - 1] == ' ' || v[e - 1] == '\t')) --e;
    return std::string(v.substr(b, e - b));
}

}  // namespace

// ---------- ladder lookup ----------

const LadderRung* RecipeLadder::find_rung(std::string_view id) const {
    for (const auto& r : rungs)
        if (r.rung_id == id) return &r;
    return nullptr;
}

const LadderRung* RecipeLadder::find_by_kind(LadderRungKind kind) const {
    for (const auto& r : rungs)
        if (r.kind == kind) return &r;
    return nullptr;
}

std::vector<RecipeIssue> validate_ladder(const RecipeLadder& ladder) {
    std::vector<RecipeIssue> issues;
    auto add = [&](std::string id, std::string field, std::string msg) {
        issues.push_back({std::move(id), std::move(field), std::move(msg)});
    };
    const std::string lid =
        ladder.name.empty() ? std::string("(ladder)") : ladder.name;
    if (ladder.name.empty())
        add(lid, "name", "ladder name must be non-empty");
    if (ladder.provenance.empty())
        add(lid, "provenance", "ladder provenance must be non-empty");
    if (ladder.rungs.size() != 3u)
        add(lid, "rungs", "ladder v1 must hold exactly 3 rungs (semi, dft, wf)");
    bool has_semi = false, has_dft = false, has_wf = false;
    for (std::size_t i = 0; i < ladder.rungs.size(); ++i) {
        const auto& r = ladder.rungs[i];
        const std::string rid =
            r.rung_id.empty() ? "(rung@" + std::to_string(i) + ")" : r.rung_id;
        for (std::size_t j = 0; j < i; ++j)
            if (!r.rung_id.empty() && ladder.rungs[j].rung_id == r.rung_id) {
                add(rid, "rung_id", "duplicate rung id '" + r.rung_id + "'");
                break;
            }
        if (r.rung_id.empty())
            add(rid, "rung_id", "rung id must be non-empty");
        if (r.kind == LadderRungKind::Semiempirical) has_semi = true;
        if (r.kind == LadderRungKind::Dft) has_dft = true;
        if (r.kind == LadderRungKind::Wavefunction) has_wf = true;
        for (const auto& ri : validate_recipe(r.recipe)) {
            // Re-attribute recipe issues to the rung for a stable report.
            issues.push_back({rid, "recipe." + ri.field, ri.message});
        }
        if (r.uncertainty_kj < 0.0 || !std::isfinite(r.uncertainty_kj))
            add(rid, "uncertainty_kj", "rung uncertainty must be >= 0");
        if (r.cost_weight < 0.0 || !std::isfinite(r.cost_weight))
            add(rid, "cost_weight", "rung cost weight must be >= 0");
        if (r.wall_seconds_estimate < 0.0 ||
            !std::isfinite(r.wall_seconds_estimate))
            add(rid, "wall_seconds_estimate",
                "rung wall estimate must be >= 0");
        if (r.provenance.empty())
            add(rid, "provenance", "rung provenance must be non-empty");
        const auto& d = r.applicability;
        if (d.max_atoms < 1 || d.max_atoms > 20)
            add(rid, "applicability.max_atoms",
                "max_atoms must be within [1, 20]");
        if (d.allowed_elements.empty())
            add(rid, "applicability.allowed_elements",
                "allowed elements must be non-empty");
        for (const auto& el : d.allowed_elements)
            if (!is_allowlisted_xyz_element(el))
                add(rid, "applicability.allowed_elements",
                    "element '" + el + "' not allowlisted (H, C, N, O only)");
        if (d.min_charge < -5 || d.max_charge > 5 || d.min_charge > d.max_charge)
            add(rid, "applicability.charge",
                "charge range must satisfy [-5,5] and min <= max");
        if (d.min_multiplicity < 1 || d.max_multiplicity > 5 ||
            d.min_multiplicity > d.max_multiplicity)
            add(rid, "applicability.multiplicity",
                "multiplicity range must satisfy [1,5] and min <= max");
    }
    if (!has_semi) add(lid, "rungs", "ladder must hold a semiempirical rung");
    if (!has_dft) add(lid, "rungs", "ladder must hold a dft rung");
    if (!has_wf) add(lid, "rungs", "ladder must hold a wavefunction rung");
    // Cost ranks must be strictly increasing in rung order (cheapest first).
    for (std::size_t i = 1; i < ladder.rungs.size(); ++i)
        if (ladder.rungs[i].cost_rank <= ladder.rungs[i - 1].cost_rank) {
            add(lid, "cost_rank",
                "rung cost ranks must be strictly increasing in rung order");
            break;
        }
    return issues;
}

// ---------- descriptors ----------

MoleculeDescriptors describe_molecule(std::string_view xyz, int charge,
                                     int multiplicity) {
    MoleculeDescriptors d;
    d.charge = charge;
    d.multiplicity = multiplicity;
    const auto issues = validate_xyz(xyz);
    if (!issues.empty()) {
        d.xyz_valid = false;
        d.xyz_detail = issues.front().field + ": " + issues.front().message;
        return d;
    }
    const auto lines = split_lines_simple(xyz);
    std::vector<std::string> els;
    for (std::size_t i = 2; i < lines.size(); ++i) {
        if (i == lines.size() - 1 && trim_simple(lines[i]).empty()) continue;
        std::istringstream is(lines[i]);
        std::string el;
        is >> el;
        if (!el.empty()) els.push_back(el);
    }
    d.elements = els;
    d.num_atoms = static_cast<int>(els.size());
    d.heavy_atom_count = 0;
    d.has_heteroatom = false;
    for (const auto& el : els) {
        if (el != "H") ++d.heavy_atom_count;
        if (el == "N" || el == "O") d.has_heteroatom = true;
    }
    d.xyz_valid = true;
    d.xyz_detail = "ok";
    return d;
}

bool rung_applicable(const LadderRung& rung,
                    const MoleculeDescriptors& desc, std::string& reason) {
    if (!desc.xyz_valid) {
        reason = "invalid XYZ (" + desc.xyz_detail + ")";
        return false;
    }
    const auto& d = rung.applicability;
    if (desc.num_atoms > d.max_atoms) {
        reason = "atom count " + std::to_string(desc.num_atoms) +
                 " exceeds max " + std::to_string(d.max_atoms);
        return false;
    }
    for (const auto& el : desc.elements) {
        bool ok = false;
        for (const auto& a : d.allowed_elements)
            if (el == a) ok = true;
        if (!ok) {
            reason = "element '" + el + "' outside rung domain";
            return false;
        }
    }
    if (desc.charge < d.min_charge || desc.charge > d.max_charge) {
        reason = "charge " + std::to_string(desc.charge) + " outside [" +
                 std::to_string(d.min_charge) + ", " +
                 std::to_string(d.max_charge) + "]";
        return false;
    }
    if (desc.multiplicity < d.min_multiplicity ||
        desc.multiplicity > d.max_multiplicity) {
        reason = "multiplicity " + std::to_string(desc.multiplicity) +
                 " outside [" + std::to_string(d.min_multiplicity) + ", " +
                 std::to_string(d.max_multiplicity) + "]";
        return false;
    }
    reason.clear();
    return true;
}

// ---------- selector ----------

std::string_view selector_provenance() noexcept {
    return "ladder-selector-v1: interpretable cheapest-first rules "
           "(applicability, semi multiplicity cap, spin/SCF escalation, "
           "engine availability, fixed uncertainty cap); versioned settings, "
           "no fitting, SYNTHETIC fixtures only";
}

SelectorSettings make_selector_settings_v1() {
    SelectorSettings s;
    s.name = "ladder-selector-v1";
    s.version = "1.0.0";
    s.max_uncertainty_kj = 10.0;
    s.require_engine_available = true;
    s.allow_escalation = true;
    s.max_multiplicity_for_semi = 2;
    s.escalate_on_spin_contamination = true;
    s.escalate_on_scf_failure = true;
    s.provenance = std::string(selector_provenance());
    return s;
}

RungDecision decide_rung(const RecipeLadder& ladder, std::string_view case_id,
                         const MoleculeDescriptors& desc,
                         const LadderObservation& obs,
                         const std::vector<EngineStatus>& engines,
                         const SelectorSettings& settings) {
    RungDecision dec;
    dec.case_id = std::string(case_id);
    dec.provenance = ladder.name + " + " + settings.name + " " +
                     settings.version;
    auto abstain = [&](LadderAbstainReason r, std::string note) {
        dec.abstained = true;
        dec.abstain_reason = r;
        dec.selected_rung_id.clear();
        dec.reasons.push_back(std::move(note));
        return dec;
    };
    if (!desc.xyz_valid)
        return abstain(LadderAbstainReason::InvalidInput,
                       "invalid XYZ for case '" + dec.case_id +
                           "': " + desc.xyz_detail);
    if (desc.charge < -5 || desc.charge > 5 ||
        desc.multiplicity < 1 || desc.multiplicity > 5)
        return abstain(LadderAbstainReason::InvalidInput,
                       "charge/multiplicity outside typed range [-5,5]/[1,5]");
    auto ordered = ordered_rungs(ladder);
    if (ordered.empty())
        return abstain(LadderAbstainReason::NoApplicableRung,
                       "ladder holds no rungs");
    std::vector<const LadderRung*> candidates = ordered;
    if (!settings.allow_escalation && !candidates.empty())
        candidates = {candidates.front()};
    bool any_domain_ok = false;
    bool any_available_ok = false;
    for (const auto* rung : candidates) {
        std::string why;
        if (!rung_applicable(*rung, desc, why)) {
            dec.reasons.push_back("rung '" + rung->rung_id + "' inapplicable: " +
                                  why);
            continue;
        }
        if (rung->kind == LadderRungKind::Semiempirical &&
            desc.multiplicity > settings.max_multiplicity_for_semi) {
            dec.reasons.push_back("rung '" + rung->rung_id +
                                  "' skipped: multiplicity " +
                                  std::to_string(desc.multiplicity) +
                                  " exceeds semi cap " +
                                  std::to_string(settings.max_multiplicity_for_semi));
            continue;
        }
        if (rung->kind == LadderRungKind::Semiempirical &&
            settings.escalate_on_spin_contamination && obs.spin_contaminated) {
            dec.reasons.push_back("rung '" + rung->rung_id +
                                  "' skipped: spin contamination suspected");
            continue;
        }
        if (rung->kind == LadderRungKind::Semiempirical &&
            settings.escalate_on_scf_failure && !obs.scf_converged) {
            dec.reasons.push_back("rung '" + rung->rung_id +
                                  "' skipped: SCF failure on cheaper rung");
            continue;
        }
        any_domain_ok = true;
        if (settings.require_engine_available &&
            !engine_available(engines, rung->engine)) {
            dec.reasons.push_back("rung '" + rung->rung_id +
                                  "' skipped: engine '" +
                                  std::string(to_string(rung->engine)) +
                                  "' not Available");
            continue;
        }
        any_available_ok = true;
        if (rung->uncertainty_kj > settings.max_uncertainty_kj) {
            dec.reasons.push_back("rung '" + rung->rung_id +
                                  "' skipped: fixed uncertainty " +
                                  std::to_string(rung->uncertainty_kj) +
                                  " kJ/mol exceeds cap " +
                                  std::to_string(settings.max_uncertainty_kj));
            continue;
        }
        dec.abstained = false;
        dec.selected_rung_id = rung->rung_id;
        dec.reasons.push_back("selected rung '" + rung->rung_id + "' (" +
                              std::string(to_string(rung->kind)) + ")");
        return dec;
    }
    if (!settings.allow_escalation && !ordered.empty() && !any_domain_ok &&
        candidates.size() == 1u) {
        // Single-rung attempt already logged the gate; attribute precisely.
        const std::string& last = dec.reasons.back();
        if (last.find("not Available") != std::string::npos)
            return abstain(LadderAbstainReason::EngineUnavailable,
                           "cheapest rung unavailable and escalation disabled");
        if (last.find("exceeds cap") != std::string::npos)
            return abstain(LadderAbstainReason::UncertaintyTooHigh,
                           "cheapest rung exceeds uncertainty cap");
        return abstain(LadderAbstainReason::NoApplicableRung,
                       "cheapest rung inapplicable and escalation disabled");
    }
    if (any_domain_ok && !any_available_ok)
        return abstain(LadderAbstainReason::EngineUnavailable,
                       "every applicable rung's engine is not Available");
    if (any_domain_ok && any_available_ok)
        return abstain(LadderAbstainReason::UncertaintyTooHigh,
                       "every available rung exceeds the uncertainty cap");
    return abstain(LadderAbstainReason::NoApplicableRung,
                   "no rung covers this molecule under " + settings.name);
}

RungDecision decide_fixed_rung(const RecipeLadder& ladder,
                              LadderStrategy strategy,
                              std::string_view case_id,
                              const MoleculeDescriptors& desc,
                              const std::vector<EngineStatus>& engines,
                              const SelectorSettings& settings) {
    RungDecision dec;
    dec.case_id = std::string(case_id);
    dec.provenance = ladder.name + " + " + std::string(to_string(strategy));
    auto abstain = [&](LadderAbstainReason r, std::string note) {
        dec.abstained = true;
        dec.abstain_reason = r;
        dec.selected_rung_id.clear();
        dec.reasons.push_back(std::move(note));
        return dec;
    };
    if (strategy == LadderStrategy::Selector)
        return abstain(LadderAbstainReason::InvalidInput,
                       "decide_fixed_rung called with Selector strategy");
    if (!desc.xyz_valid)
        return abstain(LadderAbstainReason::InvalidInput,
                       "invalid XYZ for case '" + dec.case_id +
                           "': " + desc.xyz_detail);
    if (desc.charge < -5 || desc.charge > 5 ||
        desc.multiplicity < 1 || desc.multiplicity > 5)
        return abstain(LadderAbstainReason::InvalidInput,
                       "charge/multiplicity outside typed range [-5,5]/[1,5]");
    const auto* rung = rung_for_strategy(ladder, strategy);
    if (rung == nullptr)
        return abstain(LadderAbstainReason::NoApplicableRung,
                       "ladder holds no rung for strategy '" +
                           std::string(to_string(strategy)) + "'");
    std::string why;
    if (!rung_applicable(*rung, desc, why))
        return abstain(LadderAbstainReason::NoApplicableRung,
                       "pinned rung '" + rung->rung_id +
                           "' inapplicable: " + why + " (no escalation)");
    if (settings.require_engine_available &&
        !engine_available(engines, rung->engine))
        return abstain(LadderAbstainReason::EngineUnavailable,
                       "pinned rung '" + rung->rung_id + "' engine '" +
                           std::string(to_string(rung->engine)) +
                           "' not Available (no escalation)");
    if (rung->uncertainty_kj > settings.max_uncertainty_kj)
        return abstain(LadderAbstainReason::UncertaintyTooHigh,
                       "pinned rung '" + rung->rung_id + "' exceeds cap");
    dec.abstained = false;
    dec.selected_rung_id = rung->rung_id;
    dec.reasons.push_back("pinned rung '" + rung->rung_id + "' (" +
                          std::string(to_string(strategy)) + ")");
    return dec;
}

// ---------- benchmark lookup ----------

const LadderComputedValue* LadderCase::find_computed(
    std::string_view rung_id) const {
    for (const auto& c : computed)
        if (c.rung_id == rung_id) return &c;
    return nullptr;
}

const LadderCase* LadderBenchmarkSet::find(std::string_view id) const {
    for (const auto& c : cases)
        if (c.case_id == id) return &c;
    return nullptr;
}

std::vector<EvalIssue> validate_ladder_benchmark_set(
    const LadderBenchmarkSet& set) {
    std::vector<EvalIssue> issues;
    const std::string slabel =
        set.name.empty() ? std::string("(ladder-set)") : set.name;
    auto add = [&](std::string id, std::string field, std::string msg) {
        issues.push_back({std::move(id), std::move(field), std::move(msg)});
    };
    if (set.name.empty()) add(slabel, "name", "set name must be non-empty");
    if (set.provenance.empty())
        add(slabel, "provenance", "set provenance must be non-empty");
    for (std::size_t i = 0; i < set.cases.size(); ++i) {
        const auto& c = set.cases[i];
        const std::string id = c.case_id.empty()
                                   ? "(case@" + std::to_string(i) + ")"
                                   : c.case_id;
        for (std::size_t j = 0; j < i; ++j)
            if (!c.case_id.empty() && set.cases[j].case_id == c.case_id) {
                add(id, "case_id", "duplicate case id '" + c.case_id + "'");
                break;
            }
        if (c.case_id.empty())
            add(id, "case_id", "case id must be non-empty");
        if (c.species_id.empty())
            add(id, "species_id", "species id must be non-empty");
        if (c.xyz.empty())
            add(id, "xyz", "XYZ document must be non-empty");
        else {
            const auto xyz_issues = validate_xyz(c.xyz);
            for (const auto& xi : xyz_issues)
                add(id, "xyz." + xi.field, xi.message);
        }
        if (c.charge < -5 || c.charge > 5)
            add(id, "charge", "charge must be within [-5, 5]");
        if (c.multiplicity < 1 || c.multiplicity > 5)
            add(id, "multiplicity",
                "spin multiplicity must be within [1, 5]");
        if (c.charge_spin != format_charge_spin(c.charge, c.multiplicity))
            add(id, "charge_spin",
                "charge_spin must equal format_charge_spin(charge, "
                "multiplicity), e.g. '0 / singlet'");
        if (c.groups.scaffold_id.empty())
            add(id, "groups.scaffold_id",
                "scaffold id must be non-empty (scaffold holdout needs it)");
        if (c.reference_method.empty())
            add(id, "reference_method",
                "reference method must be non-empty");
        else if (contains_ci(c.reference_method, "yield"))
            add(id, "reference_method",
                "energy reference with a yield-derived method: must not "
                "infer energy from yield");
        if (c.reference_citation.empty())
            add(id, "reference_citation", "reference citation must be non-empty");
        if (c.provenance.empty())
            add(id, "provenance", "case provenance must be non-empty");
        if (c.reference_energy_kj.known()) {
            if (!is_energy_units(c.reference_units))
                add(id, "reference_units",
                    "energy references must use energy units (got '" +
                        c.reference_units + "')");
        } else {
            if (!c.reference_units.empty() &&
                !is_energy_units(c.reference_units))
                add(id, "reference_units",
                    "energy records must use energy units (got '" +
                        c.reference_units + "')");
            if (c.outcome.label.empty())
                add(id, "reference_energy_kj",
                    "an unknown energy reference needs an outcome label "
                    "(outcome-only case) or a stated reference");
        }
        if (c.reference_uncertainty_kj.known() &&
            *c.reference_uncertainty_kj.value < 0.0)
            add(id, "reference_uncertainty_kj", "uncertainty must be >= 0");
        // Computed values: unique rung ids, convergence/unknown discipline.
        for (std::size_t k = 0; k < c.computed.size(); ++k) {
            const auto& v = c.computed[k];
            for (std::size_t m = 0; m < k; ++m)
                if (c.computed[m].rung_id == v.rung_id) {
                    add(id, "computed.rung_id",
                        "duplicate computed rung id '" + v.rung_id + "'");
                    break;
                }
            if (v.rung_id.empty())
                add(id, "computed.rung_id",
                    "computed rung id must be non-empty");
            if (v.uncertainty_kj.known() && *v.uncertainty_kj.value < 0.0)
                add(id, "computed.uncertainty_kj", "uncertainty must be >= 0");
            if (v.wall_seconds < 0.0 || !std::isfinite(v.wall_seconds))
                add(id, "computed.wall_seconds",
                    "wall seconds must be >= 0");
            if (v.energy_kj.known()) {
                if (v.convergence != "scf-converged" &&
                    v.convergence != "converged")
                    add(id, "computed.convergence",
                        "a known computed energy must record a converged "
                        "state (got '" +
                            v.convergence + "')");
            } else if (v.failure_detail.empty()) {
                add(id, "computed.failure_detail",
                    "an unknown computed energy must state why it is unknown");
            }
        }
        // Outcome labels: kept separate, never energy-shaped.
        const auto& o = c.outcome;
        if (o.label.empty()) {
            if (o.value.known())
                add(id, "outcome.value",
                    "an empty outcome label must not carry a numeric value");
            if (!o.units.empty())
                add(id, "outcome.units",
                    "an empty outcome label must not carry units");
        } else if (o.measurement == MeasurementType::ProductOutcome) {
            if (o.value.known())
                add(id, "outcome.value",
                    "product-outcome records must not carry a numeric value");
            if (!o.units.empty())
                add(id, "outcome.units",
                    "product-outcome records must not carry numeric units");
        } else if (!is_outcome_measurement(o.measurement)) {
            add(id, "outcome.measurement",
                "ladder outcome labels must use outcome measurements "
                "(product/yield/conversion/selectivity)");
        } else if (o.value.known()) {
            if (o.units != "percent" && o.units != "fraction")
                add(id, "outcome.units",
                    "outcome values must use 'percent' or 'fraction' (got '" +
                        o.units + "')");
            else if (o.units == "percent" &&
                     (*o.value.value < 0.0 || *o.value.value > 100.0))
                add(id, "outcome.value",
                    "percent outcome must lie in [0, 100]");
            else if (o.units == "fraction" &&
                     (*o.value.value < 0.0 || *o.value.value > 1.0))
                add(id, "outcome.value",
                    "fraction outcome must lie in [0, 1]");
            if (is_energy_units(o.units))
                add(id, "outcome.units",
                    "outcome records must not carry energy units");
            if (o.assay.empty())
                add(id, "outcome.assay",
                    "a numeric outcome label must state its assay");
        }
    }
    return issues;
}

// ---------- fixtures ----------

std::string_view ladder_provenance() noexcept {
    return "recipe-ladder-v1: semiempirical xTB/gfn2, DFT CP2K/B3LYP/def2-SVP "
           "and matched wavefunction Psi4/mp2/cc-pvdz rungs; gas-phase "
           "CPU-only single points, SYNTHETIC illustrative costs and "
           "uncertainties, never real predictions";
}

std::string_view ladder_benchmark_provenance() noexcept {
    return "ladder-benchmark-v1: SYNTHETIC allowlisted molecular cases only "
           "(H2, H2O, CH4 XYZ, H/C/N/O); illustrative relative energies and "
           "outcome labels, never real measurements or predictions";
}

RecipeLadder make_recipe_ladder_v1() {
    RecipeLadder ladder;
    ladder.name = "recipe-ladder-v1";
    ladder.provenance = std::string(ladder_provenance());
    const std::string h2o = benchmark_xyz_h2o();

    XtbConfig xtb;
    xtb.method = "gfn2";
    xtb.charge = 0;
    xtb.spin_multiplicity = 1;
    xtb.solvent = "gas";
    xtb.xyz = h2o;
    xtb.species_id = "bench-h2o";
    xtb.request_id = "ladder-xtb-recipe";
    CalculationRecipe semi = xtb_config_recipe(xtb);
    semi.id = "ladder-xtb-gfn2-v1";
    semi.version = "1.0.0";
    semi.provenance = ladder.provenance;

    Cp2kConfig cp2k;
    cp2k.functional = "B3LYP";
    cp2k.basis = "def2-SVP";
    cp2k.dispersion = "none";
    cp2k.solvent = "gas";
    cp2k.charge = 0;
    cp2k.spin_multiplicity = 1;
    cp2k.xyz = h2o;
    cp2k.species_id = "bench-h2o";
    cp2k.request_id = "ladder-cp2k-recipe";
    CalculationRecipe dft = cp2k_config_recipe(cp2k);
    dft.id = "ladder-cp2k-b3lyp-v1";
    dft.version = "1.0.0";
    dft.provenance = ladder.provenance;

    Psi4Config psi4;
    psi4.method = "mp2";
    psi4.basis = "cc-pvdz";
    psi4.charge = 0;
    psi4.spin_multiplicity = 1;
    psi4.xyz = h2o;
    psi4.species_id = "bench-h2o";
    psi4.request_id = "ladder-psi4-recipe";
    CalculationRecipe wf = psi4_config_recipe(psi4);
    wf.id = "ladder-psi4-mp2-v1";
    wf.version = "1.0.0";
    wf.provenance = ladder.provenance;

    LadderRung r0;
    r0.rung_id = semi.id;
    r0.kind = LadderRungKind::Semiempirical;
    r0.recipe = std::move(semi);
    r0.engine = EngineKind::Xtb;
    r0.applicability.max_atoms = 20;
    r0.applicability.allowed_elements = {"H", "C", "N", "O"};
    r0.applicability.min_charge = -1;
    r0.applicability.max_charge = 1;
    r0.applicability.min_multiplicity = 1;
    r0.applicability.max_multiplicity = 2;
    r0.applicability.gas_only = true;
    r0.uncertainty_kj = 8.0;
    r0.cost_rank = 0;
    r0.cost_weight = 1.0;
    r0.wall_seconds_estimate = 0.5;
    r0.provenance = ladder.provenance;

    LadderRung r1;
    r1.rung_id = dft.id;
    r1.kind = LadderRungKind::Dft;
    r1.recipe = std::move(dft);
    r1.engine = EngineKind::Cp2k;
    r1.applicability.max_atoms = 20;
    r1.applicability.allowed_elements = {"H", "C", "N", "O"};
    r1.applicability.min_charge = -2;
    r1.applicability.max_charge = 2;
    r1.applicability.min_multiplicity = 1;
    r1.applicability.max_multiplicity = 3;
    r1.applicability.gas_only = true;
    r1.uncertainty_kj = 4.0;
    r1.cost_rank = 1;
    r1.cost_weight = 10.0;
    r1.wall_seconds_estimate = 5.0;
    r1.provenance = ladder.provenance;

    LadderRung r2;
    r2.rung_id = wf.id;
    r2.kind = LadderRungKind::Wavefunction;
    r2.recipe = std::move(wf);
    r2.engine = EngineKind::Psi4;
    r2.applicability.max_atoms = 10;
    r2.applicability.allowed_elements = {"H", "C", "N", "O"};
    r2.applicability.min_charge = -1;
    r2.applicability.max_charge = 1;
    r2.applicability.min_multiplicity = 1;
    r2.applicability.max_multiplicity = 2;
    r2.applicability.gas_only = true;
    r2.uncertainty_kj = 2.0;
    r2.cost_rank = 2;
    r2.cost_weight = 100.0;
    r2.wall_seconds_estimate = 30.0;
    r2.provenance = ladder.provenance;

    ladder.rungs = {std::move(r0), std::move(r1), std::move(r2)};
    return ladder;
}

namespace {

LadderComputedValue computed_known(std::string rung_id, double energy,
                                   double unc, double wall) {
    LadderComputedValue v;
    v.rung_id = std::move(rung_id);
    v.energy_kj = TriValue<double>{energy, "fixture:ladder-benchmark-v1"};
    v.convergence = "scf-converged";
    v.uncertainty_kj = TriValue<double>{unc, "fixture:engine-stated"};
    v.wall_seconds = wall;
    return v;
}

LadderComputedValue computed_failed(std::string rung_id,
                                    std::string detail) {
    LadderComputedValue v;
    v.rung_id = std::move(rung_id);
    v.convergence = "not-converged";
    v.failure_detail = std::move(detail);
    return v;
}

OutcomeLabel outcome_numeric(std::string label, MeasurementType m, double v,
                             std::string units, std::string assay) {
    OutcomeLabel o;
    o.label = std::move(label);
    o.measurement = m;
    o.value = TriValue<double>{v, "fixture:ladder-benchmark-v1"};
    o.units = std::move(units);
    o.assay = std::move(assay);
    return o;
}

LadderCase base_case(std::string case_id, std::string species, std::string xyz,
                     int charge, int mult, double ref, double ref_unc,
                     GroupingKeys groups) {
    LadderCase c;
    c.case_id = std::move(case_id);
    c.species_id = std::move(species);
    c.xyz = std::move(xyz);
    c.charge = charge;
    c.multiplicity = mult;
    c.charge_spin = format_charge_spin(charge, mult);
    c.groups = std::move(groups);
    c.reference_energy_kj =
        TriValue<double>{ref, "fixture:ladder-benchmark-v1"};
    c.reference_units = "kJ/mol";
    c.reference_uncertainty_kj =
        TriValue<double>{ref_unc, "fixture:stated"};
    c.reference_method = "DLPNO-CCSD(T)/CBS(synthetic demo)";
    c.reference_citation = "synthetic demo high-level reference (fixture)";
    c.provenance = std::string(ladder_benchmark_provenance());
    return c;
}

GroupingKeys groups3(std::string paper, std::string family,
                     std::string scaffold) {
    GroupingKeys g;
    g.paper_id = std::move(paper);
    g.patent_family_id = std::move(family);
    g.scaffold_id = std::move(scaffold);
    return g;
}

}  // namespace

LadderBenchmarkSet make_ladder_benchmark_set_v1() {
    LadderBenchmarkSet set;
    set.name = "ladder-benchmark-v1";
    set.provenance = std::string(ladder_benchmark_provenance());
    const std::string h2 = benchmark_xyz_h2();
    const std::string h2o = benchmark_xyz_h2o();
    const std::string ch4 = benchmark_xyz_ch4();
    const std::string semi = "ladder-xtb-gfn2-v1";
    const std::string dft = "ladder-cp2k-b3lyp-v1";
    const std::string wf = "ladder-psi4-mp2-v1";

    // Case 1: H2O, all rungs agree (semi delta 2.0, dft 0.5, wf -0.1).
    auto c1 = base_case("ladder-h2o-a", "bench-h2o-a", h2o, 0, 1, -32.0, 1.0,
                        groups3("PAPER-SYN-001", "FAM-SYN-A", "SCAF-H2O-01"));
    c1.computed = {computed_known(semi, -30.0, 1.5, 0.5),
                   computed_known(dft, -31.5, 1.0, 5.0),
                   computed_known(wf, -32.1, 0.5, 30.0)};
    c1.outcome = outcome_numeric("high-yield", MeasurementType::YieldOutcome,
                                 78.0, "percent", "HPLC-yield");
    set.cases.push_back(std::move(c1));

    // Case 2: H2O, semi SCF fails -> fixed semi abstains, selector escalates.
    auto c2 = base_case("ladder-h2o-b", "bench-h2o-b", h2o, 0, 1, -31.5, 1.0,
                        groups3("PAPER-SYN-001", "FAM-SYN-A", "SCAF-H2O-01"));
    c2.computed = {computed_failed(
                       semi, "SCF did not converge within 200 cycles (synthetic)"),
                   computed_known(dft, -30.0, 1.0, 5.0),
                   computed_known(wf, -31.6, 0.5, 30.0)};
    c2.outcome = outcome_numeric("high-yield", MeasurementType::YieldOutcome,
                                 80.0, "percent", "HPLC-yield");
    set.cases.push_back(std::move(c2));

    // Case 3: H2, all rungs agree.
    auto c3 = base_case("ladder-h2-a", "bench-h2-a", h2, 0, 1, -15.0, 0.8,
                        groups3("PAPER-SYN-002", "FAM-SYN-B", "SCAF-H2-01"));
    c3.computed = {computed_known(semi, -14.0, 1.5, 0.4),
                   computed_known(dft, -15.2, 1.0, 4.0),
                   computed_known(wf, -15.0, 0.5, 25.0)};
    c3.outcome = outcome_numeric("converted", MeasurementType::ConversionOutcome,
                                 0.82, "fraction", "GC-conversion");
    set.cases.push_back(std::move(c3));

    // Case 4: CH4, semi marginal (delta 7.0 vs band 6.7), dft/wf agree.
    auto c4 = base_case("ladder-ch4-a", "bench-ch4-a", ch4, 0, 1, -45.0, 1.2,
                        groups3("PAPER-SYN-002", "FAM-SYN-B", "SCAF-CH4-01"));
    c4.computed = {computed_known(semi, -38.0, 1.5, 0.6),
                   computed_known(dft, -44.0, 1.0, 6.0),
                   computed_known(wf, -45.1, 0.5, 35.0)};
    c4.outcome = outcome_numeric("selective",
                                 MeasurementType::SelectivityOutcome, 91.0,
                                 "percent", "HPLC-selectivity");
    set.cases.push_back(std::move(c4));

    // Case 5: H2O triplet (synthetic open-shell demo). Semi and wf domains
    // cap at doublet; only DFT covers multiplicity 3, so the selector must
    // pick DFT while fixed semi/wf abstain as inapplicable.
    auto c5 = base_case("ladder-h2o-triplet", "bench-h2o-triplet", h2o, 0, 3,
                        -28.0, 1.0,
                        groups3("PAPER-SYN-003", "FAM-SYN-C", "SCAF-H2O-01"));
    c5.computed = {computed_known(semi, -25.0, 1.5, 0.5),
                   computed_known(dft, -27.5, 1.0, 5.0),
                   computed_known(wf, -27.9, 0.5, 30.0)};
    // Energy-only case: no outcome label.
    set.cases.push_back(std::move(c5));

    // Case 6: CH4 cation doublet, all rungs agree; product-only outcome.
    auto c6 = base_case("ladder-ch4-cation", "bench-ch4-cation", ch4, 1, 2,
                        -40.0, 1.0,
                        groups3("PAPER-SYN-003", "FAM-SYN-C", "SCAF-CH4-01"));
    c6.computed = {computed_known(semi, -39.0, 1.5, 0.6),
                   computed_known(dft, -40.2, 1.0, 6.0),
                   computed_known(wf, -40.0, 0.5, 35.0)};
    c6.outcome.label = "syn-cation-product (synthetic demo)";
    c6.outcome.measurement = MeasurementType::ProductOutcome;
    c6.outcome.assay = "LCMS-product-confirmation";
    set.cases.push_back(std::move(c6));

    return set;
}

// ---------- scoring ----------

namespace {

ComparisonResult abstain_comparison(std::string_view case_id,
                                    std::string_view species,
                                    LadderAbstainReason ladder_reason,
                                    const std::vector<std::string>& notes,
                                    std::string_view ladder_name,
                                    std::string_view set_name) {
    ComparisonResult r;
    r.value_id = std::string(case_id);
    r.species_id = std::string(species);
    r.quantity = "single-point-energy";
    r.verdict = CalibrationVerdict::Abstain;
    r.abstain_reason = map_ladder_abstain(ladder_reason);
    r.provenance.calibration_set_name = std::string(ladder_name);
    r.provenance.evidence_registry_name = std::string(set_name) + "-refs";
    r.provenance.reference_kind =
        ladder_reason == LadderAbstainReason::OutcomeOnly ? "missing" : "ladder";
    for (const auto& n : notes) r.notes.push_back(n);
    return r;
}

// Selection gates shared by the SCF-escalation loop (domain + semi rules +
// availability + uncertainty cap). Returns true when the rung may be tried.
bool rung_selectable(const LadderRung& rung, const MoleculeDescriptors& desc,
                     const LadderObservation& obs,
                     const std::vector<EngineStatus>& engines,
                     const SelectorSettings& settings, std::string& why) {
    if (!rung_applicable(rung, desc, why)) return false;
    if (rung.kind == LadderRungKind::Semiempirical &&
        desc.multiplicity > settings.max_multiplicity_for_semi) {
        why = "multiplicity exceeds semi cap";
        return false;
    }
    if (rung.kind == LadderRungKind::Semiempirical &&
        settings.escalate_on_spin_contamination && obs.spin_contaminated) {
        why = "spin contamination suspected";
        return false;
    }
    if (rung.kind == LadderRungKind::Semiempirical &&
        settings.escalate_on_scf_failure && !obs.scf_converged) {
        why = "SCF failure on cheaper rung";
        return false;
    }
    if (settings.require_engine_available &&
        !engine_available(engines, rung.engine)) {
        why = "engine not Available";
        return false;
    }
    if (rung.uncertainty_kj > settings.max_uncertainty_kj) {
        why = "exceeds uncertainty cap";
        return false;
    }
    why.clear();
    return true;
}

}  // namespace

LadderCaseScore score_case(const RecipeLadder& ladder,
                           const LadderBenchmarkSet& set,
                           std::string_view case_id, LadderStrategy strategy,
                           const std::vector<EngineStatus>& engines,
                           const SelectorSettings& selector,
                           const TolerancePolicy& tolerance,
                           const LadderObservation& obs) {
    LadderCaseScore score;
    score.case_id = std::string(case_id);
    score.strategy = std::string(to_string(strategy));
    score.provenance = ladder.name + " vs " + set.name + " strategy=" +
                       score.strategy + " selector=" + selector.name + " " +
                       selector.version + " tolerance=" + tolerance.name;
    const auto* c = set.find(case_id);
    if (c == nullptr) {
        score.decision.case_id = score.case_id;
        score.decision.abstained = true;
        score.decision.abstain_reason = LadderAbstainReason::InvalidInput;
        score.decision.reasons.push_back("case id not found in benchmark set");
        score.comparison =
            abstain_comparison(case_id, "", LadderAbstainReason::InvalidInput,
                               score.decision.reasons, ladder.name, set.name);
        return score;
    }
    const MoleculeDescriptors desc =
        describe_molecule(c->xyz, c->charge, c->multiplicity);
    RungDecision dec;
    if (strategy == LadderStrategy::Selector)
        dec = decide_rung(ladder, c->case_id, desc, obs, engines, selector);
    else
        dec = decide_fixed_rung(ladder, strategy, c->case_id, desc, engines,
                                selector);
    score.decision = dec;
    if (dec.abstained) {
        // OutcomeOnly needs the reference check below even when selection
        // abstained for another reason: an energy-missing case with an
        // outcome label reports OutcomeOnly, not the selection reason.
        if (!c->reference_energy_kj.known() && !c->outcome.label.empty()) {
            score.decision.abstained = true;
            score.decision.abstain_reason = LadderAbstainReason::OutcomeOnly;
            score.decision.reasons.push_back(
                "case carries only an outcome label, no energy reference");
        }
        score.comparison = abstain_comparison(
            c->case_id, c->species_id, score.decision.abstain_reason,
            score.decision.reasons, ladder.name, set.name);
        return score;
    }
    // Selector SCF-escalation loop: a selected rung with no trusted converged
    // number is skipped for the next selectable rung with a converged number
    // (allow_escalation only). Fixed baselines never escalate.
    std::string selected = dec.selected_rung_id;
    if (strategy == LadderStrategy::Selector && selector.allow_escalation) {
        const auto* cur = c->find_computed(selected);
        const bool cur_ok = cur != nullptr && cur->energy_kj.known() &&
                            (cur->convergence == "scf-converged" ||
                             cur->convergence == "converged");
        if (!cur_ok) {
            auto ordered = ordered_rungs(ladder);
            std::size_t start = ordered.size();
            for (std::size_t i = 0; i < ordered.size(); ++i)
                if (ordered[i]->rung_id == selected) start = i + 1;
            bool rescued = false;
            for (std::size_t i = start; i < ordered.size(); ++i) {
                std::string why;
                if (!rung_selectable(*ordered[i], desc, obs, engines, selector,
                                     why)) {
                    score.decision.reasons.push_back(
                        "escalation skips rung '" + ordered[i]->rung_id +
                        "': " + why);
                    continue;
                }
                const auto* cand = c->find_computed(ordered[i]->rung_id);
                const bool cand_ok =
                    cand != nullptr && cand->energy_kj.known() &&
                    (cand->convergence == "scf-converged" ||
                     cand->convergence == "converged");
                if (!cand_ok) {
                    score.decision.reasons.push_back(
                        "escalation skips rung '" + ordered[i]->rung_id +
                        "': no trusted converged number");
                    continue;
                }
                score.decision.reasons.push_back(
                    "rung '" + selected +
                    "' has no trusted converged number; escalated to '" +
                    ordered[i]->rung_id + "'");
                selected = ordered[i]->rung_id;
                rescued = true;
                break;
            }
            if (!rescued) {
                score.decision.abstained = true;
                score.decision.abstain_reason =
                    LadderAbstainReason::NonConverged;
                score.decision.reasons.push_back(
                    "no selectable rung carries a trusted converged number");
                score.decision.selected_rung_id = selected;
                score.comparison = abstain_comparison(
                    c->case_id, c->species_id,
                    LadderAbstainReason::NonConverged, score.decision.reasons,
                    ladder.name, set.name);
                return score;
            }
            score.decision.selected_rung_id = selected;
        }
    }
    const auto* rung = ladder.find_rung(selected);
    const auto* comp = c->find_computed(selected);
    if (rung == nullptr || comp == nullptr || !comp->energy_kj.known() ||
        (comp->convergence != "scf-converged" &&
         comp->convergence != "converged")) {
        score.decision.abstained = true;
        score.decision.abstain_reason = LadderAbstainReason::NonConverged;
        score.decision.reasons.push_back("selected rung '" + selected +
                                         "' has no trusted converged number");
        score.comparison = abstain_comparison(
            c->case_id, c->species_id, LadderAbstainReason::NonConverged,
            score.decision.reasons, ladder.name, set.name);
        return score;
    }
    if (!c->reference_energy_kj.known()) {
        const auto reason = !c->outcome.label.empty()
                                ? LadderAbstainReason::OutcomeOnly
                                : LadderAbstainReason::ReferenceMissing;
        score.decision.abstained = true;
        score.decision.abstain_reason = reason;
        score.decision.reasons.push_back(
            reason == LadderAbstainReason::OutcomeOnly
                ? "case carries only an outcome label, no energy reference"
                : "no known energy reference to score against");
        score.comparison = abstain_comparison(c->case_id, c->species_id, reason,
                                              score.decision.reasons,
                                              ladder.name, set.name);
        return score;
    }
    // Numeric path: one-value CalibrationSet + one-observation registry so
    // the verified comparator owns verdicts, bands and uncertainty capping.
    // Quantity and units are fixed to the ladder energy contract; outcome
    // labels are never consulted here.
    CalibrationSet cal;
    cal.name = ladder.name;
    cal.provenance = ladder.provenance;
    for (const auto& r : ladder.rungs) cal.recipes.push_back(r.recipe);
    RecipeValue val;
    val.value_id = c->case_id + "::" + rung->rung_id;
    val.recipe_id = rung->recipe.id;
    val.species_id = c->species_id;
    val.quantity = "single-point-energy";
    val.value = comp->energy_kj;
    val.units = "kJ/mol";
    val.convergence_state = comp->convergence;
    val.uncertainty_kj = comp->uncertainty_kj;
    val.uncertainty_note = comp->uncertainty_kj.known()
                               ? "engine-stated half-width (synthetic)"
                               : "";
    cal.values.push_back(std::move(val));
    EvidenceRegistry ev;
    ev.name = set.name + "-refs";
    ev.provenance = set.provenance;
    ReferenceObservation ref;
    ref.obs_id = c->case_id + "-ref";
    ref.kind = EvidenceKind::NumericalReference;
    ref.species_id = c->species_id;
    ref.quantity = "single-point-energy";
    ref.value = c->reference_energy_kj;
    ref.units = c->reference_units;
    ref.uncertainty = c->reference_uncertainty_kj;
    ref.citation = c->reference_citation;
    ref.confidence = Confidence::High;
    ref.reference_method = c->reference_method;
    ev.observations.push_back(std::move(ref));
    score.comparison = compare_value(cal, ev, tolerance, c->case_id + "::" + rung->rung_id);
    // Attribute the ladder case id (compare_value echoes the value id).
    score.comparison.value_id = c->case_id;
    if (score.comparison.delta.known()) {
        score.scored = true;
        score.abs_error_kj = TriValue<double>{
            std::abs(*score.comparison.delta.value),
            "derived:abs-delta"};
        score.cost_weight = rung->cost_weight;
        if (comp->uncertainty_kj.known())
            score.scored_uncertainty_kj = comp->uncertainty_kj;
        else
            score.scored_uncertainty_kj = TriValue<double>{
                rung->uncertainty_kj, "ladder:fixed-rung-half-width"};
    } else {
        score.decision.abstained = true;
        // Keep the comparator's abstention visible; the ladder reason stays
        // informative (e.g. units mismatch surfaces as NoApplicableRung only
        // when the comparator abstained for units).
        if (score.comparison.abstain_reason == AbstainReason::UnitsMismatch)
            score.decision.abstain_reason =
                LadderAbstainReason::NoApplicableRung;
        else if (score.comparison.abstain_reason ==
                 AbstainReason::NonConverged)
            score.decision.abstain_reason = LadderAbstainReason::NonConverged;
        else if (score.comparison.abstain_reason ==
                 AbstainReason::ComputedValueUnknown)
            score.decision.abstain_reason = LadderAbstainReason::NonConverged;
        score.decision.reasons.push_back(
            "comparator abstained: " +
            std::string(to_string(score.comparison.abstain_reason)));
    }
    return score;
}

// ---------- grouped holdout splits ----------

EvalSplit make_ladder_holdout_split(const LadderBenchmarkSet& set,
                                    const SplitPolicy& policy) {
    EvalSplit split;
    split.dimension = policy.dimension;
    split.name = std::string(to_string(policy.dimension)) + "-holdout-v1";
    std::vector<std::string> ids;
    ids.reserve(set.cases.size());
    for (const auto& c : set.cases) ids.push_back(c.case_id);
    std::sort(ids.begin(), ids.end());
    if (!(policy.holdout_fraction > 0.0 && policy.holdout_fraction < 1.0)) {
        split.train_ids = ids;
        split.notes.push_back("holdout fraction " +
                              std::to_string(policy.holdout_fraction) +
                              " is outside (0, 1): no holdout assigned");
        std::ostringstream prov;
        prov << "eval-split " << split.name << " over " << set.name
             << ": invalid fraction, all " << ids.size() << " in train";
        split.provenance = prov.str();
        return split;
    }
    std::map<std::string, std::string> id_to_group;
    std::set<std::string> group_set;
    for (const auto& c : set.cases) {
        const std::string g = group_for(policy.dimension, c.groups);
        id_to_group[c.case_id] = g;
        if (!g.empty()) group_set.insert(g);
    }
    std::vector<std::string> grps(group_set.begin(), group_set.end());
    if (grps.size() < 2) {
        split.train_ids = ids;
        split.notes.push_back("fewer than two non-empty groups for dimension '" +
                              std::string(to_string(policy.dimension)) +
                              "': no holdout assigned");
        std::ostringstream prov;
        prov << "eval-split " << split.name << " over " << set.name
             << ": single-group, all " << ids.size() << " in train";
        split.provenance = prov.str();
        return split;
    }
    struct Hashed {
        std::uint64_t hash;
        std::string group;
    };
    std::vector<Hashed> hashed;
    hashed.reserve(grps.size());
    for (const auto& g : grps) {
        const std::string pre =
            policy.salt + "|" + std::string(to_string(policy.dimension)) + "|" + g;
        hashed.push_back({fnv1a64(pre), g});
    }
    std::sort(hashed.begin(), hashed.end(),
              [](const Hashed& a, const Hashed& b) {
                  if (a.hash != b.hash) return a.hash < b.hash;
                  return a.group < b.group;
              });
    std::size_t n_hold = static_cast<std::size_t>(
        std::ceil(static_cast<double>(grps.size()) * policy.holdout_fraction));
    if (n_hold < 1) n_hold = 1;
    if (n_hold > grps.size() - 1) n_hold = grps.size() - 1;
    std::set<std::string> held_set;
    for (std::size_t i = 0; i < n_hold; ++i) held_set.insert(hashed[i].group);
    split.heldout_groups.assign(held_set.begin(), held_set.end());
    for (const auto& id : ids) {
        const std::string& g = id_to_group[id];
        if (g.empty()) {
            split.train_ids.push_back(id);
            split.notes.push_back("record '" + id +
                                  "' has an empty group for dimension '" +
                                  std::string(to_string(policy.dimension)) +
                                  "': kept in train");
        } else if (held_set.count(g) > 0) {
            split.heldout_ids.push_back(id);
        } else {
            split.train_ids.push_back(id);
        }
    }
    std::ostringstream prov;
    prov << "eval-split " << split.name << " over " << set.name
         << ": salt=" << policy.salt << " fraction=" << policy.holdout_fraction
         << " groups=" << grps.size()
         << " heldout-groups=" << split.heldout_groups.size()
         << " train=" << split.train_ids.size()
         << " heldout=" << split.heldout_ids.size();
    split.provenance = prov.str();
    return split;
}

std::vector<LeakageIssue> check_ladder_split_leakage(
    const LadderBenchmarkSet& set, const EvalSplit& split) {
    std::vector<LeakageIssue> issues;
    std::map<std::string, std::string> id_to_group;
    for (const auto& c : set.cases)
        id_to_group[c.case_id] = group_for(split.dimension, c.groups);
    std::set<std::string> train_set(split.train_ids.begin(),
                                    split.train_ids.end());
    std::set<std::string> held_set(split.heldout_ids.begin(),
                                   split.heldout_ids.end());
    if (train_set.size() != split.train_ids.size()) {
        LeakageIssue li;
        li.split_name = split.name;
        li.detail = "train ids contain duplicates";
        issues.push_back(std::move(li));
    }
    if (held_set.size() != split.heldout_ids.size()) {
        LeakageIssue li;
        li.split_name = split.name;
        li.detail = "heldout ids contain duplicates";
        issues.push_back(std::move(li));
    }
    for (const auto& id : split.train_ids) {
        if (id_to_group.count(id) == 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail = "train id '" + id + "' is not in the source records";
            li.train_ids.push_back(id);
            issues.push_back(std::move(li));
        }
        if (held_set.count(id) > 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail = "record '" + id + "' appears on both sides of the split";
            li.train_ids.push_back(id);
            li.heldout_ids.push_back(id);
            issues.push_back(std::move(li));
        }
    }
    for (const auto& id : split.heldout_ids)
        if (id_to_group.count(id) == 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail = "heldout id '" + id + "' is not in the source records";
            li.heldout_ids.push_back(id);
            issues.push_back(std::move(li));
        }
    for (const auto& kv : id_to_group)
        if (train_set.count(kv.first) == 0 && held_set.count(kv.first) == 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail = "record '" + kv.first + "' is on neither side of the split";
            issues.push_back(std::move(li));
        }
    std::map<std::string, std::vector<std::string>> train_groups;
    std::map<std::string, std::vector<std::string>> held_groups;
    for (const auto& id : split.train_ids) {
        auto it = id_to_group.find(id);
        if (it != id_to_group.end() && !it->second.empty())
            train_groups[it->second].push_back(id);
    }
    for (const auto& id : split.heldout_ids) {
        auto it = id_to_group.find(id);
        if (it != id_to_group.end() && !it->second.empty())
            held_groups[it->second].push_back(id);
    }
    for (const auto& kv : held_groups)
        if (train_groups.count(kv.first) > 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.group_value = kv.first;
            li.detail = "group '" + kv.first + "' for dimension '" +
                        std::string(to_string(split.dimension)) +
                        "' appears on both sides of the split";
            li.train_ids = train_groups[kv.first];
            li.heldout_ids = kv.second;
            std::sort(li.train_ids.begin(), li.train_ids.end());
            std::sort(li.heldout_ids.begin(), li.heldout_ids.end());
            issues.push_back(std::move(li));
        }
    std::set<std::string> actual;
    for (const auto& kv : held_groups) actual.insert(kv.first);
    std::set<std::string> recorded(split.heldout_groups.begin(),
                                   split.heldout_groups.end());
    if (actual != recorded) {
        LeakageIssue li;
        li.split_name = split.name;
        li.detail =
            "recorded heldout groups do not match the groups actually held out";
        issues.push_back(std::move(li));
    }
    return issues;
}

// ---------- holdout metrics ----------

LadderHoldoutMetrics score_holdout(const RecipeLadder& ladder,
                                   const LadderBenchmarkSet& set,
                                   const EvalSplit& split,
                                   LadderStrategy strategy,
                                   const std::vector<EngineStatus>& engines,
                                   const SelectorSettings& selector,
                                   const TolerancePolicy& tolerance) {
    LadderHoldoutMetrics m;
    m.strategy = std::string(to_string(strategy));
    m.split_name = split.name;
    m.dimension = split.dimension;
    m.heldout_groups = split.heldout_groups;
    m.engine_availability = engines;
    double sum_abs = 0.0;
    double max_abs = 0.0;
    double sum_cost = 0.0;
    double sum_unc = 0.0;
    int n_unc = 0;
    std::set<std::string> labels;
    for (const auto& id : split.heldout_ids) {
        ++m.n_total;
        const auto* c = set.find(id);
        if (c != nullptr && !c->outcome.label.empty()) {
            ++m.n_outcome_labelled;
            labels.insert(c->outcome.label);
        }
        const LadderCaseScore s = score_case(ladder, set, id, strategy, engines,
                                             selector, tolerance);
        if (!s.scored) {
            ++m.n_abstained;
            if (s.decision.abstain_reason ==
                LadderAbstainReason::EngineUnavailable)
                ++m.n_abstain_engine_unavailable;
            if (s.decision.abstain_reason ==
                LadderAbstainReason::NoApplicableRung)
                ++m.n_abstain_no_applicable;
            continue;
        }
        ++m.n_scored;
        switch (s.comparison.verdict) {
            case CalibrationVerdict::Agreement: ++m.n_agreement; break;
            case CalibrationVerdict::Marginal: ++m.n_marginal; break;
            case CalibrationVerdict::Disagreement: ++m.n_disagreement; break;
            case CalibrationVerdict::Abstain: break;
        }
        const double ae = *s.abs_error_kj.value;
        sum_abs += ae;
        if (m.n_scored == 1 || ae > max_abs) max_abs = ae;
        sum_cost += s.cost_weight;
        if (s.scored_uncertainty_kj.known()) {
            sum_unc += *s.scored_uncertainty_kj.value;
            ++n_unc;
        }
    }
    if (m.n_scored > 0) {
        m.mae_kj = TriValue<double>{sum_abs / m.n_scored, "derived:mae-kj"};
        m.max_abs_error_kj =
            TriValue<double>{max_abs, "derived:max-abs-error-kj"};
        m.mean_cost =
            TriValue<double>{sum_cost / m.n_scored, "derived:mean-cost"};
    }
    if (n_unc > 0)
        m.mean_uncertainty_kj =
            TriValue<double>{sum_unc / n_unc, "derived:mean-uncertainty-kj"};
    m.outcome_labels.assign(labels.begin(), labels.end());
    std::ostringstream prov;
    prov << "ladder-holdout " << ladder.name << " vs " << set.name << " split="
         << split.name << " strategy=" << m.strategy
         << " selector=" << selector.name << " " << selector.version
         << " tolerance=" << tolerance.name
         << " engines=[" << ladder_engine_summary(engines) << "] "
         << "SYNTHETIC illustrative metrics, never real predictions";
    m.provenance = prov.str();
    return m;
}

std::vector<LadderHoldoutMetrics> compare_strategies(
    const RecipeLadder& ladder, const LadderBenchmarkSet& set,
    const EvalSplit& split, const std::vector<EngineStatus>& engines,
    const SelectorSettings& selector, const TolerancePolicy& tolerance) {
    std::vector<LadderHoldoutMetrics> out;
    for (LadderStrategy s : {LadderStrategy::FixedSemiempirical,
                             LadderStrategy::FixedDft,
                             LadderStrategy::FixedWavefunction,
                             LadderStrategy::Selector})
        out.push_back(
            score_holdout(ladder, set, split, s, engines, selector, tolerance));
    return out;
}

// ---------- digests ----------

std::string ladder_benchmark_digest(const LadderBenchmarkSet& set) {
    std::vector<const LadderCase*> sorted;
    sorted.reserve(set.cases.size());
    for (const auto& c : set.cases) sorted.push_back(&c);
    std::sort(sorted.begin(), sorted.end(),
              [](const LadderCase* a, const LadderCase* b) {
                  return a->case_id < b->case_id;
              });
    std::string d;
    sig_field(d, "name", set.name);
    d += "n=" + std::to_string(sorted.size()) + ";";
    for (const auto* c : sorted) {
        sig_field(d, "id", c->case_id);
        sig_field(d, "species", c->species_id);
        sig_field(d, "xyz", c->xyz);
        sig_field(d, "charge_spin", c->charge_spin);
        sig_field(d, "paper", c->groups.paper_id);
        sig_field(d, "family", c->groups.patent_family_id);
        sig_field(d, "scaffold", c->groups.scaffold_id);
        if (c->reference_energy_kj.known())
            sig_field(d, "ref", format_double(*c->reference_energy_kj.value));
        else
            d += "ref=unknown;";
        sig_field(d, "ref_units", c->reference_units);
        if (c->reference_uncertainty_kj.known())
            sig_field(d, "ref_unc",
                      format_double(*c->reference_uncertainty_kj.value));
        else
            d += "ref_unc=unknown;";
        sig_field(d, "ref_method", c->reference_method);
        sig_field(d, "ref_cite", c->reference_citation);
        std::vector<const LadderComputedValue*> comp;
        comp.reserve(c->computed.size());
        for (const auto& v : c->computed) comp.push_back(&v);
        std::sort(comp.begin(), comp.end(),
                  [](const LadderComputedValue* a,
                     const LadderComputedValue* b) {
                      return a->rung_id < b->rung_id;
                  });
        for (const auto* v : comp) {
            sig_field(d, "rung", v->rung_id);
            if (v->energy_kj.known())
                sig_field(d, "e", format_double(*v->energy_kj.value));
            else
                d += "e=unknown;";
            sig_field(d, "conv", v->convergence);
            if (v->uncertainty_kj.known())
                sig_field(d, "unc", format_double(*v->uncertainty_kj.value));
            else
                d += "unc=unknown;";
            sig_field(d, "wall", format_double(v->wall_seconds));
            sig_field(d, "fail", v->failure_detail);
        }
        sig_field(d, "out_label", c->outcome.label);
        d += "out_m=";
        d += to_string(c->outcome.measurement);
        d += ';';
        if (c->outcome.value.known())
            sig_field(d, "out_v", format_double(*c->outcome.value.value));
        else
            d += "out_v=unknown;";
        sig_field(d, "out_units", c->outcome.units);
        sig_field(d, "out_assay", c->outcome.assay);
    }
    return d;
}

std::string ladder_engine_summary(const std::vector<EngineStatus>& engines) {
    if (engines.empty()) return "no engines probed";
    std::vector<std::string> avail, missing, unprobed, failed;
    for (const auto& e : engines) {
        const std::string name{to_string(e.kind)};
        switch (e.availability) {
            case EngineAvailability::Available:
                avail.push_back(e.version.empty() ? name
                                                  : name + "@" + e.version);
                break;
            case EngineAvailability::NotInstalled:
                missing.push_back(name);
                break;
            case EngineAvailability::NotProbed:
                unprobed.push_back(name);
                break;
            case EngineAvailability::ProbeFailed:
                failed.push_back(name);
                break;
        }
    }
    auto join = [](const std::vector<std::string>& v) {
        std::string s;
        for (std::size_t i = 0; i < v.size(); ++i) {
            if (i > 0) s += ", ";
            s += v[i];
        }
        return s;
    };
    std::string out;
    bool first = true;
    auto part = [&](std::string_view label,
                    const std::vector<std::string>& v) {
        if (v.empty()) return;
        if (!first) out += "; ";
        first = false;
        out += label;
        out += ": ";
        out += join(v);
    };
    part("available", avail);
    part("not-installed", missing);
    part("not-probed", unprobed);
    part("probe-failed", failed);
    if (out.empty()) return "no engines probed";
    return out;
}

}  // namespace osp
