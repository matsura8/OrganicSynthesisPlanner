// Organic Synthesis Planner - molecule contract implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/molecule.hpp"

#include <unordered_set>

namespace osp {

bool Molecule::stereo_contract_ok() const noexcept {
    switch (stereo) {
        case StereoStatus::Absent:
            // No stereocentres may be flagged at all.
            for (const auto& a : atoms)
                if (a.is_stereocentre) return false;
            return true;
        case StereoStatus::Specified:
            for (const auto& a : atoms) {
                if (a.is_stereocentre && a.configuration.empty()) return false;
                if (!a.is_stereocentre && !a.configuration.empty()) return false;
            }
            return stereocentre_count() > 0;
        case StereoStatus::Unspecified:
            for (const auto& a : atoms)
                if (a.is_stereocentre && !a.configuration.empty()) return false;
            return stereocentre_count() > 0;
        case StereoStatus::Unknown:
            return true;  // unknown makes no claim about the atoms
    }
    return false;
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

        if (!m.stereo_contract_ok())
            issue(std::string("stereo contract violated for status '") +
                  std::string(to_string(m.stereo)) + "'");

        if (m.stereo == StereoStatus::Unknown)
            issue("stereochemistry unknown (kept explicit, not defaulted)");
    }
    return issues;
}

}  // namespace osp
