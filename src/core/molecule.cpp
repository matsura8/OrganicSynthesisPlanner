// Organic Synthesis Planner - molecule contract implementation (OSP-APP-01).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/molecule.hpp"

#include <unordered_set>
#include <vector>

namespace osp {

bool Molecule::stereo_contract_ok() const noexcept {
    switch (stereo) {
        case StereoStatus::Absent: {
            for (const auto& a : atoms) {
                if (a.is_stereocentre) return false;
                if (!a.configuration.empty()) return false;
                if (a.element == "*") return false;  // dummy forces Unknown
            }
            for (const auto& b : bonds)
                if (b.stereo != BondStereo::None) return false;
            return true;
        }
        case StereoStatus::Specified: {
            for (const auto& a : atoms) {
                if (a.is_stereocentre && a.configuration.empty()) return false;
                if (!a.is_stereocentre && !a.configuration.empty()) return false;
                if (a.element == "*") return false;
            }
            for (const auto& b : bonds) {
                if (b.stereo == BondStereo::Either ||
                    b.stereo == BondStereo::Unknown)
                    return false;
            }
            return stereocentre_count() > 0 || specified_bond_count() > 0;
        }
        case StereoStatus::Unspecified: {
            bool any_unspecified = false;
            for (const auto& a : atoms) {
                if (a.is_stereocentre && !a.configuration.empty()) return false;
                if (!a.is_stereocentre && !a.configuration.empty()) return false;
                if (a.element == "*") return false;
                if (a.is_stereocentre) any_unspecified = true;
            }
            for (const auto& b : bonds) {
                if (bond_stereo_is_specified(b.stereo)) return false;
                if (b.stereo == BondStereo::Unknown) return false;
                if (b.stereo == BondStereo::Either) any_unspecified = true;
            }
            return any_unspecified;
        }
        case StereoStatus::Unknown:
            return true;  // unknown makes no claim about the atoms/bonds
    }
    return false;
}

bool Molecule::bond_contract_ok() const noexcept {
    if (atoms.empty() && !bonds.empty()) return false;
    for (const auto& b : bonds) {
        if (b.begin < 0 || b.end < 0) return false;
        if (static_cast<std::size_t>(b.begin) >= atoms.size()) return false;
        if (static_cast<std::size_t>(b.end) >= atoms.size()) return false;
        if (b.begin == b.end) return false;
        // Specified E/Z requires a double bond; wedges require a single bond.
        if ((b.stereo == BondStereo::E || b.stereo == BondStereo::Z) &&
            b.order != BondOrder::Double && b.order != BondOrder::Aromatic)
            return false;
        if ((b.stereo == BondStereo::Up || b.stereo == BondStereo::Down) &&
            b.order != BondOrder::Single)
            return false;
    }
    return true;
}

bool Molecule::mixture_contract_ok() const noexcept {
    if (!mixture_known) {
        // Unknown fragment count: nothing may claim a mixture.
        return !is_mixture && fragment_count == 0 && fragment_smiles.empty();
    }
    if (fragment_count < 1) return false;
    if (is_mixture != (fragment_count > 1)) return false;
    if (!fragment_smiles.empty() && fragment_smiles.size() != fragment_count)
        return false;
    return true;
}

StereoStatus infer_stereo_status(const Molecule& m) noexcept {
    for (const auto& a : m.atoms)
        if (a.element == "*") return StereoStatus::Unknown;
    for (const auto& b : m.bonds)
        if (b.stereo == BondStereo::Unknown) return StereoStatus::Unknown;
    bool any_specified_centre = false, any_unspecified_centre = false;
    for (const auto& a : m.atoms) {
        if (!a.is_stereocentre) {
            if (!a.configuration.empty()) return StereoStatus::Unknown;
            continue;
        }
        if (a.configuration.empty())
            any_unspecified_centre = true;
        else
            any_specified_centre = true;
    }
    bool any_specified_bond = false, any_either_bond = false;
    for (const auto& b : m.bonds) {
        if (bond_stereo_is_specified(b.stereo))
            any_specified_bond = true;
        else if (b.stereo == BondStereo::Either)
            any_either_bond = true;
    }
    // Mixed specified + unspecified elements degrade to Unspecified: not
    // every element carries a configuration.
    if (any_unspecified_centre || any_either_bond) return StereoStatus::Unspecified;
    if (any_specified_centre || any_specified_bond) return StereoStatus::Specified;
    return StereoStatus::Absent;
}

std::size_t connected_fragment_count(const Molecule& m) noexcept {
    if (m.atoms.empty()) return 0;
    if (m.bonds.empty()) return 1;  // curated records predate explicit bonds
    const std::size_t n = m.atoms.size();
    std::vector<std::size_t> parent(n);
    for (std::size_t i = 0; i < n; ++i) parent[i] = i;
    auto find = [&](std::size_t x) {
        std::size_t r = x;
        while (parent[r] != r) r = parent[r];
        while (parent[x] != r) {
            const std::size_t nxt = parent[x];
            parent[x] = r;
            x = nxt;
        }
        return r;
    };
    for (const auto& b : m.bonds) {
        if (b.begin < 0 || b.end < 0) continue;
        const auto ub = static_cast<std::size_t>(b.begin);
        const auto ue = static_cast<std::size_t>(b.end);
        if (ub >= n || ue >= n || ub == ue) continue;
        parent[find(ub)] = find(ue);
    }
    std::size_t frags = 0;
    for (std::size_t i = 0; i < n; ++i)
        if (find(i) == i) ++frags;
    return frags;
}

std::vector<ValidationIssue> validate_molecules(const std::vector<Molecule>& molecules) {
    std::vector<ValidationIssue> issues;
    std::unordered_set<std::string> seen_ids;

    for (const auto& m : molecules) {
        auto issue = [&](std::string msg) { issues.push_back({m.id, std::move(msg)}); };

        if (m.id.empty()) issue("molecule id must not be empty");
        else if (!seen_ids.insert(m.id).second) issue("duplicate molecule id");

        if (m.name.empty()) issue("molecule name must not be empty");

        std::unordered_set<int> seen_index;
        for (const auto& a : m.atoms) {
            if (a.element.empty()) issue("atom with empty element symbol");
            if (a.index < 0 || static_cast<std::size_t>(a.index) >= m.atoms.size())
                issue("atom index out of range: " + std::to_string(a.index));
            else if (!seen_index.insert(a.index).second)
                issue("duplicate atom index: " + std::to_string(a.index));
        }

        if (!m.bond_contract_ok())
            issue("bond contract violated (bad indices, self-loop, or "
                  "stereo/order mismatch)");
        if (!m.mixture_contract_ok())
            issue("mixture contract violated (fragment count, mixture flag, "
                  "or per-fragment strings inconsistent)");

        if (!m.stereo_contract_ok())
            issue(std::string("stereo contract violated for status '") +
                  std::string(to_string(m.stereo)) + "'");

        if (m.stereo == StereoStatus::Unknown)
            issue("stereochemistry unknown (kept explicit, not defaulted)");
        if (m.mixture_known && m.is_mixture)
            issue("mixture with " + std::to_string(m.fragment_count) +
                  " fragments (kept explicit, never flattened)");
        if (!m.mixture_known)
            issue("fragment count unknown (kept explicit, not defaulted)");
    }
    return issues;
}

}  // namespace osp
