// Organic Synthesis Planner - core molecule input contract (first draft).
// SPDX-License-Identifier: Apache-2.0
//
// The molecule contract represents stereochemistry explicitly. Real SMILES /
// MOL / SDF parsing is intentionally left to a future RDKit adapter; this
// milestone only consumes structured, curated fixture records.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace osp {

// Explicit stereochemistry status for one molecule. Unknown is a first-class
// value: it is never silently coerced to "no stereo" or "any stereo".
enum class StereoStatus : std::uint8_t {
    Absent,        // structure is known to contain no stereochemistry
    Specified,     // every stereocentre/bond carries defined configuration
    Unspecified,   // stereocentres exist but configuration is not recorded
    Unknown,       // cannot be determined from the available record
};

[[nodiscard]] constexpr std::string_view to_string(StereoStatus s) noexcept {
    switch (s) {
        case StereoStatus::Absent:      return "absent";
        case StereoStatus::Specified:   return "specified";
        case StereoStatus::Unspecified: return "unspecified";
        case StereoStatus::Unknown:     return "unknown";
    }
    return "invalid";
}

[[nodiscard]] constexpr bool stereo_is_known(StereoStatus s) noexcept {
    return s == StereoStatus::Absent || s == StereoStatus::Specified ||
           s == StereoStatus::Unspecified;
}

// One named atom in the curated fixture record.
struct Atom {
    std::string element;      // e.g. "C", "O", "N"
    int index{-1};            // fixture-local 0-based index
    bool is_stereocentre{false};
    std::string configuration; // "@"/"@@" etc. when specified; empty otherwise
};

// A molecule as understood by the first-draft core. `smiles_hint` is a human
// readable label only; the core never parses it (that is the RDKit adapter's
// job in a later milestone).
struct Molecule {
    std::string id;
    std::string name;
    std::string smiles_hint;
    StereoStatus stereo{StereoStatus::Unknown};
    std::vector<Atom> atoms;

    [[nodiscard]] std::size_t atom_count() const noexcept { return atoms.size(); }
    [[nodiscard]] std::size_t stereocentre_count() const noexcept {
        std::size_t n = 0;
        for (const auto& a : atoms)
            if (a.is_stereocentre) ++n;
        return n;
    }
    // Consistency check used by validation: a specified molecule must have a
    // configuration on every stereocentre; an unspecified one must have none.
    [[nodiscard]] bool stereo_contract_ok() const noexcept;
};

// Validation result for the molecule contract.
struct ValidationIssue {
    std::string molecule_id;
    std::string message;
};

// Validates every molecule in the set; returns one issue per problem found.
// Rules (first draft):
//  * id must be non-empty and unique;
//  * every atom index must be unique and within [0, atom_count);
//  * element symbols must be non-empty;
//  * stereo contract must hold (see Molecule::stereo_contract_ok);
//  * StereoStatus::Unknown is allowed but reported as an issue so callers can
//    keep unknown stereo visible instead of hiding it.
[[nodiscard]] std::vector<ValidationIssue> validate_molecules(
    const std::vector<Molecule>& molecules);

}  // namespace osp
