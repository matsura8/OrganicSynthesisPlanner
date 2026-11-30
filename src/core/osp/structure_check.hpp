// Organic Synthesis Planner - automatic structure checks for drawn
// molecules (OSP-UI-03).
// SPDX-License-Identifier: Apache-2.0
//
// Checks that every atom carries a chemically sensible number of bonds and
// that the bond graph itself is well formed, and reports each problem with
// its exact location (atom a<N> / bond b<N>, element and neighbours).
//
// Valence model (heavy-atom drawings, hydrogens implicit unless drawn):
//  * Each atom's bond-order sum (single 1, double 2, triple 3, aromatic
//    1.5) is compared with the allowed valences of its element, adjusted
//    for formal charge: N/P/O/S/Se/halogens gain one bond per positive
//    charge and lose one per negative charge (N+ -> 4, O- -> 1); C/Si lose
//    one per unit of charge either way (C+ and C- -> 3); B gains one per
//    negative charge (B- -> 4); alkali/alkaline-earth metals lose one per
//    positive charge (Na+ -> 0).
//  * A sum above the largest allowed valence is an error (too many bonds).
//  * A sum below the nearest allowed valence is filled with implicit
//    hydrogens and reported as information, e.g. "a0 (C): 3 implicit H".
//  * Elements with several valences (P 3/5, S 2/4/6, Cl/Br/I 1/3/5/7)
//    accept any of them; the expanded forms are noted.
//
// Graph checks: bonds to missing atoms, bonds from an atom to itself,
// duplicate bonds between the same two atoms, aromatic bonds outside a
// ring, aromatic atoms with an impossible number of aromatic bonds,
// unknown elements, dummy atoms (valence not checked), implausible
// formal charges and unbonded atoms in a molecule not marked as a mixture.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/molecule.hpp"

namespace osp {

enum class CheckSeverity : std::uint8_t { Error, Warning, Info };

[[nodiscard]] constexpr std::string_view to_string(CheckSeverity s) noexcept {
    switch (s) {
        case CheckSeverity::Error: return "error";
        case CheckSeverity::Warning: return "warning";
        case CheckSeverity::Info: return "info";
    }
    return "invalid";
}

struct StructureIssue {
    CheckSeverity severity{CheckSeverity::Error};
    std::string code;      // stable id, e.g. "too-many-bonds"
    int atom{-1};          // Atom::index the issue is located at, or -1
    int bond{-1};          // position in Molecule::bonds, or -1
    std::string location;  // human-readable, e.g. "atom a3 (C)"
    std::string message;   // full description incl. location and fix hint
};

struct StructureCheck {
    std::vector<StructureIssue> issues;
    int errors{0};
    int warnings{0};
    int implicit_hydrogens{0};  // total implicit H assumed
    std::map<int, int> implicit_h_by_atom;  // Atom::index -> implicit H count

    [[nodiscard]] bool ok() const noexcept { return errors == 0; }
};

// Allowed valences of a neutral element (empty when unknown).
[[nodiscard]] std::vector<int> neutral_valences(std::string_view element);

// Allowed valences after the formal-charge adjustment described above.
[[nodiscard]] std::vector<int> allowed_valences(std::string_view element, int charge);

// Run every check on one molecule. Deterministic; never throws.
[[nodiscard]] StructureCheck check_structure(const Molecule& m);

// OSP-ENGINE-02: copy of `m` with every implicit hydrogen from `check`
// added as an explicit H atom (new indices after the largest existing one)
// joined by a single bond. Heavy atoms keep their order and indices.
[[nodiscard]] Molecule with_explicit_hydrogens(const Molecule& m, const StructureCheck& check);

// One line per issue, errors first (for CLI/status output).
[[nodiscard]] std::string format_structure_check(const StructureCheck& c);

[[nodiscard]] std::string_view structure_check_provenance() noexcept;

}  // namespace osp
