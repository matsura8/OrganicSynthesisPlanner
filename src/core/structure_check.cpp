// Organic Synthesis Planner - automatic structure checks (OSP-UI-03).
// SPDX-License-Identifier: Apache-2.0
//
// See structure_check.hpp for the rules. Valence data: common covalent
// valences of the main-group elements (IUPAC Recommendations / standard
// organic-chemistry convention, as used by SMILES "organic subset"
// implicit-hydrogen rules).
#include "core/osp/structure_check.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>

namespace osp {

namespace {

const std::map<std::string, std::vector<int>, std::less<>>& valence_table() {
    static const std::map<std::string, std::vector<int>, std::less<>> kV = {
        {"H", {1}},        {"B", {3}},        {"C", {4}},
        {"N", {3}},        {"O", {2}},        {"F", {1}},
        {"Si", {4}},       {"P", {3, 5}},     {"S", {2, 4, 6}},
        {"Cl", {1, 3, 5, 7}}, {"Br", {1, 3, 5, 7}}, {"I", {1, 3, 5, 7}},
        {"Se", {2, 4, 6}}, {"Li", {1}},       {"Na", {1}},
        {"K", {1}},        {"Mg", {2}},
    };
    return kV;
}

const std::map<std::string, std::string, std::less<>>& element_names() {
    static const std::map<std::string, std::string, std::less<>> kN = {
        {"H", "hydrogen"},   {"B", "boron"},     {"C", "carbon"},
        {"N", "nitrogen"},   {"O", "oxygen"},    {"F", "fluorine"},
        {"Si", "silicon"},   {"P", "phosphorus"}, {"S", "sulfur"},
        {"Cl", "chlorine"},  {"Br", "bromine"},  {"I", "iodine"},
        {"Se", "selenium"},  {"Li", "lithium"},  {"Na", "sodium"},
        {"K", "potassium"},  {"Mg", "magnesium"},
    };
    return kN;
}

std::string canonical(std::string_view e) {
    std::string s(e);
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 32);
    return s;
}

std::string element_name(const std::string& e) {
    const auto it = element_names().find(e);
    return it != element_names().end() ? it->second : e;
}

double order_value(BondOrder o) {
    switch (o) {
        case BondOrder::Double: return 2.0;
        case BondOrder::Triple: return 3.0;
        case BondOrder::Aromatic: return 1.5;
        default: return 1.0;
    }
}

std::string order_word(BondOrder o) {
    switch (o) {
        case BondOrder::Double: return "double";
        case BondOrder::Triple: return "triple";
        case BondOrder::Aromatic: return "aromatic";
        case BondOrder::Unknown: return "unknown-order";
        default: return "single";
    }
}

std::string fmt_sum(double v) {
    std::ostringstream os;
    if (std::fabs(v - std::round(v)) < 1e-9)
        os << static_cast<long long>(std::llround(v));
    else
        os << v;
    return os.str();
}

std::string charge_text(int c) {
    if (c == 0) return "";
    return c > 0 ? "+" + std::to_string(c) : std::to_string(c);
}

std::string join_valences(const std::vector<int>& v) {
    std::string s;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) s += i + 1 == v.size() ? " or " : ", ";
        s += std::to_string(v[i]);
    }
    return s;
}

}  // namespace

std::vector<int> neutral_valences(std::string_view element) {
    const auto it = valence_table().find(canonical(element));
    return it != valence_table().end() ? it->second : std::vector<int>{};
}

std::vector<int> allowed_valences(std::string_view element, int charge) {
    const std::string e = canonical(element);
    std::vector<int> base = neutral_valences(e);
    if (base.empty() || charge == 0) return base;
    int shift = 0;
    static const std::set<std::string, std::less<>> kGains = {
        "N", "P", "O", "S", "Se", "F", "Cl", "Br", "I"};
    if (kGains.count(e))
        shift = charge;  // N+ -> 4, O- -> 1
    else if (e == "C" || e == "Si")
        shift = -std::abs(charge);  // carbocation / carbanion -> 3
    else if (e == "B")
        shift = -charge;  // B- -> 4
    else if (e == "H")
        shift = -std::abs(charge);  // H+ / H- -> 0
    else
        shift = -charge;  // Na+ -> 0, Mg2+ -> 0
    std::vector<int> out;
    for (int v : base)
        if (v + shift >= 0) out.push_back(v + shift);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

StructureCheck check_structure(const Molecule& m) {
    StructureCheck out;
    auto add = [&](CheckSeverity sev, std::string code, int atom, int bond,
                   std::string location, std::string message) {
        if (sev == CheckSeverity::Error) ++out.errors;
        if (sev == CheckSeverity::Warning) ++out.warnings;
        out.issues.push_back({sev, std::move(code), atom, bond, std::move(location),
                              std::move(message)});
    };

    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < m.atoms.size(); ++i) {
        const int idx = m.atoms[i].index;
        if (!slot.emplace(idx, i).second)
            add(CheckSeverity::Error, "duplicate-atom-index", idx, -1,
                "atom a" + std::to_string(idx),
                "Atom index a" + std::to_string(idx) +
                    " is used by more than one atom; atom numbers must be unique.");
    }
    auto atom_label = [&](int idx) {
        const auto it = slot.find(idx);
        if (it == slot.end()) return "a" + std::to_string(idx) + " (missing)";
        const Atom& a = m.atoms[it->second];
        return "a" + std::to_string(idx) + " (" + a.element + charge_text(a.formal_charge) + ")";
    };

    // ---- bond graph checks ----
    std::vector<bool> usable(m.bonds.size(), true);
    std::set<std::pair<int, int>> seen_pairs;
    for (std::size_t bi = 0; bi < m.bonds.size(); ++bi) {
        const Bond& b = m.bonds[bi];
        const std::string where = "bond b" + std::to_string(bi);
        const bool has_a = slot.count(b.begin) > 0, has_b = slot.count(b.end) > 0;
        if (!has_a || !has_b) {
            usable[bi] = false;
            add(CheckSeverity::Error, "bond-missing-atom", -1, static_cast<int>(bi), where,
                "Bond b" + std::to_string(bi) + " connects " + atom_label(b.begin) +
                    " and " + atom_label(b.end) + ", but " +
                    (!has_a ? "a" + std::to_string(b.begin) : "a" + std::to_string(b.end)) +
                    " does not exist. Remove the bond or add the atom.");
            continue;
        }
        if (b.begin == b.end) {
            usable[bi] = false;
            add(CheckSeverity::Error, "self-bond", b.begin, static_cast<int>(bi), where,
                "Bond b" + std::to_string(bi) + " connects atom " + atom_label(b.begin) +
                    " to itself. Remove bond b" + std::to_string(bi) + ".");
            continue;
        }
        const auto key = std::minmax(b.begin, b.end);
        if (!seen_pairs.insert({key.first, key.second}).second) {
            usable[bi] = false;
            add(CheckSeverity::Error, "duplicate-bond", b.begin, static_cast<int>(bi), where,
                "Bond b" + std::to_string(bi) + " duplicates an earlier bond between " +
                    atom_label(b.begin) + " and " + atom_label(b.end) +
                    ". Use one bond with a higher order (double/triple) instead.");
            continue;
        }
        if (b.order == BondOrder::Unknown)
            add(CheckSeverity::Warning, "unknown-bond-order", -1, static_cast<int>(bi), where,
                "Bond b" + std::to_string(bi) + " between " + atom_label(b.begin) + " and " +
                    atom_label(b.end) + " has an unknown order; it is counted as single.");
    }

    // Adjacency over usable bonds.
    std::map<int, std::vector<std::size_t>> bonds_of;
    for (std::size_t bi = 0; bi < m.bonds.size(); ++bi) {
        if (!usable[bi]) continue;
        bonds_of[m.bonds[bi].begin].push_back(bi);
        bonds_of[m.bonds[bi].end].push_back(bi);
    }
    auto connected_without = [&](int from, int to, std::size_t skip) {
        std::set<int> seen = {from};
        std::vector<int> stack = {from};
        while (!stack.empty()) {
            const int u = stack.back();
            stack.pop_back();
            if (u == to) return true;
            for (std::size_t bi : bonds_of[u]) {
                if (bi == skip) continue;
                const Bond& b = m.bonds[bi];
                const int v = b.begin == u ? b.end : b.begin;
                if (seen.insert(v).second) stack.push_back(v);
            }
        }
        return false;
    };
    for (std::size_t bi = 0; bi < m.bonds.size(); ++bi) {
        const Bond& b = m.bonds[bi];
        if (!usable[bi] || b.order != BondOrder::Aromatic) continue;
        if (!connected_without(b.begin, b.end, bi))
            add(CheckSeverity::Error, "aromatic-bond-not-in-ring", -1, static_cast<int>(bi),
                "bond b" + std::to_string(bi),
                "Bond b" + std::to_string(bi) + " between " + atom_label(b.begin) + " and " +
                    atom_label(b.end) +
                    " is aromatic but not part of a ring. Aromatic bonds only occur in "
                    "rings; make it single or double, or close the ring.");
    }

    // ---- per-atom checks ----
    const bool mixture = m.mixture_known && m.is_mixture;
    for (std::size_t i = 0; i < m.atoms.size(); ++i) {
        const Atom& a = m.atoms[i];
        const std::string e = canonical(a.element);
        const std::string where = "atom a" + std::to_string(a.index) + " (" + a.element +
                                  charge_text(a.formal_charge) + ")";
        const auto& mine = bonds_of[a.index];
        auto cap = [](std::string t) {
            if (!t.empty() && t[0] >= 'a' && t[0] <= 'z') t[0] = static_cast<char>(t[0] - 32);
            return t;
        };

        double sum = 0.0;
        int aromatic_bonds = 0;
        std::string listing;
        for (std::size_t bi : mine) {
            const Bond& b = m.bonds[bi];
            sum += order_value(b.order);
            if (b.order == BondOrder::Aromatic) ++aromatic_bonds;
            const int other = b.begin == a.index ? b.end : b.begin;
            if (!listing.empty()) listing += ", ";
            listing += "b" + std::to_string(bi) + " " + order_word(b.order) + " to " +
                       atom_label(other);
        }

        if (std::abs(a.formal_charge) > 4)
            add(CheckSeverity::Warning, "implausible-charge", a.index, -1, where,
                cap(where) + " has formal charge " + charge_text(a.formal_charge) +
                    ", which is implausible for a molecule drawn here.");

        if (a.element == "*") {
            add(CheckSeverity::Warning, "dummy-atom", a.index, -1, where,
                cap(where) + " is a placeholder (*); its number of bonds is not checked.");
            continue;
        }
        const std::vector<int> allowed = allowed_valences(e, a.formal_charge);
        if (neutral_valences(e).empty()) {
            add(CheckSeverity::Error, "unknown-element", a.index, -1, where,
                cap(where) + ": element '" + a.element +
                    "' is not recognised, so its bonds cannot be checked. Use a standard "
                    "element symbol.");
            continue;
        }
        if (allowed.empty()) {
            if (!mine.empty() || sum > 0.0)
                add(CheckSeverity::Error, "too-many-bonds", a.index, -1, where,
                    "Too many bonds at " + where + ": " + element_name(e) + " with charge " +
                        charge_text(a.formal_charge) +
                        " forms no covalent bonds, but it has " + fmt_sum(sum) + " (" +
                        listing + "). Remove the bond(s) or change the charge.");
            continue;
        }

        if (a.is_aromatic && aromatic_bonds == 0)
            add(CheckSeverity::Warning, "aromatic-atom-without-ring", a.index, -1, where,
                cap(where) + " is marked aromatic but has no aromatic bonds.");
        if (aromatic_bonds == 1 || aromatic_bonds > 3)
            add(CheckSeverity::Error, "aromatic-bond-count", a.index, -1, where,
                cap(where) + " has " + std::to_string(aromatic_bonds) +
                    " aromatic bonds; an aromatic ring atom needs 2 (or 3 at a ring "
                    "fusion). Check the ring around a" + std::to_string(a.index) + ".");

        const int maxv = allowed.back();
        if (sum > maxv + 1e-9) {
            std::string limit = element_name(e);
            if (a.formal_charge != 0)
                limit += " with charge " + charge_text(a.formal_charge);
            add(CheckSeverity::Error, "too-many-bonds", a.index, -1, where,
                "Too many bonds at " + where + ": bond order sum " + fmt_sum(sum) + " (" +
                    listing + ") exceeds the maximum of " + std::to_string(maxv) + " for " +
                    limit +
                    (allowed.size() > 1 ? " (allowed: " + join_valences(allowed) + ")" : "") +
                    ". Remove a bond, lower a bond order or set a formal charge at a" +
                    std::to_string(a.index) + ".");
            continue;
        }
        // Fill up to the nearest allowed valence with implicit hydrogens.
        int target = maxv;
        for (int v : allowed)
            if (v + 1e-9 >= sum) {
                target = v;
                break;
            }
        const int implicit_h = static_cast<int>(std::floor(target - sum + 1e-9));
        out.implicit_hydrogens += implicit_h;
        if (implicit_h > 0) out.implicit_h_by_atom[a.index] = implicit_h;
        const std::vector<int> neutral = neutral_valences(e);
        if (a.formal_charge == 0 && target > neutral.front())
            add(CheckSeverity::Info, "expanded-valence", a.index, -1, where,
                cap(where) + " uses an expanded valence of " + std::to_string(target) +
                    " (" + listing + "); allowed for " + element_name(e) + ", but check it "
                    "is intended.");
        if (implicit_h > 0)
            add(CheckSeverity::Info, "implicit-hydrogens", a.index, -1, where,
                cap(where) + ": " + fmt_sum(sum) + " bond(s) drawn, " +
                    std::to_string(implicit_h) + " implicit H assumed to reach valence " +
                    std::to_string(target) + ".");

        if (mine.empty() && m.atoms.size() > 1 && !mixture)
            add(CheckSeverity::Warning, "unbonded-atom", a.index, -1, where,
                cap(where) + " is not bonded to any other atom. Draw a bond to it, "
                "remove it, or mark the molecule as a mixture if it is a separate "
                "component (e.g. a counter-ion).");
    }

    std::stable_sort(out.issues.begin(), out.issues.end(),
                     [](const StructureIssue& x, const StructureIssue& y) {
                         return static_cast<int>(x.severity) < static_cast<int>(y.severity);
                     });
    return out;
}

Molecule with_explicit_hydrogens(const Molecule& m, const StructureCheck& check) {
    Molecule out = m;
    int next = -1;
    for (const auto& a : m.atoms) next = std::max(next, a.index);
    for (const auto& a : m.atoms) {
        const auto it = check.implicit_h_by_atom.find(a.index);
        if (it == check.implicit_h_by_atom.end()) continue;
        for (int k = 0; k < it->second; ++k) {
            Atom h;
            h.element = "H";
            h.index = ++next;
            out.atoms.push_back(h);
            out.bonds.push_back({a.index, h.index, BondOrder::Single, BondStereo::None});
        }
    }
    return out;
}

std::string format_structure_check(const StructureCheck& c) {
    std::ostringstream os;
    os << "structure check: " << (c.ok() ? "OK" : "PROBLEMS FOUND") << " (" << c.errors
       << " error(s), " << c.warnings << " warning(s), " << c.implicit_hydrogens
       << " implicit H)\n";
    for (const auto& i : c.issues)
        os << "  [" << to_string(i.severity) << "] " << i.message << "\n";
    return os.str();
}

std::string_view structure_check_provenance() noexcept {
    return "osp-structure-check-v1 (OSP-UI-03): bond-order sums vs common "
           "covalent valences (charge-adjusted, implicit H fill), plus bond "
           "graph checks (missing atoms, self/duplicate bonds, aromatic rings)";
}

}  // namespace osp
