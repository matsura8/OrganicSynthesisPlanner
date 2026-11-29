// Organic Synthesis Planner - core molecule input contract (OSP-APP-01).
// SPDX-License-Identifier: Apache-2.0
//
// The molecule contract represents stereochemistry, bonds and mixtures
// explicitly. The core itself never parses SMILES/MOL/SDF; decoding and
// encoding are injected via the workbench StructureCodec/StructureEncoder
// seam (RDKit adapter when compiled, dependency-free fixture codec for
// curated educational examples otherwise).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace osp {

// Explicit stereochemistry status for one molecule. Unknown is a first-class
// value: it is never silently coerced to "no stereo" or "any stereo".
// Unspecified means stereogenic elements exist but carry no configuration;
// Unknown means the record cannot support even that determination (dummy
// atoms, conflicting/unknown bond marks, or failed perception).
enum class StereoStatus : std::uint8_t {
    Absent,        // structure is known to contain no stereochemistry
    Specified,     // every stereocentre/bond carries defined configuration
    Unspecified,   // stereogenic elements exist but configuration is not recorded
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

// Bond multiplicity as understood by the core. Unknown is explicit: the
// record states a connection whose order could not be determined.
enum class BondOrder : std::uint8_t {
    Single,
    Double,
    Triple,
    Aromatic,
    Unknown,
};

[[nodiscard]] constexpr std::string_view to_string(BondOrder o) noexcept {
    switch (o) {
        case BondOrder::Single:   return "single";
        case BondOrder::Double:   return "double";
        case BondOrder::Triple:   return "triple";
        case BondOrder::Aromatic: return "aromatic";
        case BondOrder::Unknown:  return "unknown";
    }
    return "invalid";
}

// Per-bond stereo annotation. Up/Down are tetrahedral wedges; E/Z are
// double-bond configurations; Either marks a stereogenic bond whose
// configuration is explicitly not recorded (MOL "either", SDF wiggly
// without an unknown flag); Unknown marks an explicitly unknown bond
// (conflicting marks, wiggly-unknown, or failed perception).
enum class BondStereo : std::uint8_t {
    None,
    Up,
    Down,
    E,
    Z,
    Either,
    Unknown,
};

[[nodiscard]] constexpr std::string_view to_string(BondStereo s) noexcept {
    switch (s) {
        case BondStereo::None:    return "none";
        case BondStereo::Up:      return "up";
        case BondStereo::Down:    return "down";
        case BondStereo::E:       return "E";
        case BondStereo::Z:       return "Z";
        case BondStereo::Either:  return "either";
        case BondStereo::Unknown: return "unknown";
    }
    return "invalid";
}

[[nodiscard]] constexpr bool bond_stereo_is_specified(BondStereo s) noexcept {
    return s == BondStereo::Up || s == BondStereo::Down ||
           s == BondStereo::E || s == BondStereo::Z;
}

// One named atom in the curated record. New fields carry defaults so existing
// aggregate initialisers (element, index, is_stereocentre, configuration)
// keep compiling unchanged.
struct Atom {
    std::string element;        // e.g. "C", "O", "N", "Na", "Cl", "*" for dummy
    int index{-1};              // molecule-local 0-based index
    bool is_stereocentre{false};
    std::string configuration;  // "@"/"@@" etc. when specified; empty otherwise
    int formal_charge{0};       // e.g. +1 for Na+, -1 for Cl-
    bool is_aromatic{false};    // lowercase SMILES atoms (best effort)
};

// One explicit connection between two atoms, addressed by Atom::index.
struct Bond {
    int begin{-1};
    int end{-1};
    BondOrder order{BondOrder::Single};
    BondStereo stereo{BondStereo::None};
};

// A molecule as understood by the core. `smiles_hint` stays a human-readable
// label only; validated structure strings travel through the codec seam and,
// when available, are cached in `canonical_smiles` / `mol_block` / `sdf_text`
// with `codec_provenance` naming the codec that produced them.
struct Molecule {
    std::string id;
    std::string name;
    std::string smiles_hint;
    StereoStatus stereo{StereoStatus::Unknown};
    std::vector<Atom> atoms;
    std::vector<Bond> bonds;

    // Mixture / multi-fragment state. `mixture_known == false` means the
    // fragment count could not be determined (fragment_count is 0 and
    // is_mixture is false in that case). Otherwise fragment_count >= 1 and
    // is_mixture == (fragment_count > 1). `fragment_smiles` is empty when
    // per-fragment strings are unavailable, else one entry per fragment.
    bool mixture_known{true};
    bool is_mixture{false};
    std::size_t fragment_count{1};
    std::vector<std::string> fragment_smiles;

    // Round-trip payloads filled by a codec; empty when unavailable.
    std::string canonical_smiles;
    std::string mol_block;
    std::string sdf_text;
    std::string codec_provenance;

    [[nodiscard]] std::size_t atom_count() const noexcept { return atoms.size(); }
    [[nodiscard]] std::size_t bond_count() const noexcept { return bonds.size(); }
    [[nodiscard]] std::size_t stereocentre_count() const noexcept {
        std::size_t n = 0;
        for (const auto& a : atoms)
            if (a.is_stereocentre) ++n;
        return n;
    }
    [[nodiscard]] std::size_t specified_bond_count() const noexcept {
        std::size_t n = 0;
        for (const auto& b : bonds)
            if (bond_stereo_is_specified(b.stereo)) ++n;
        return n;
    }
    // Consistency checks used by validation.
    [[nodiscard]] bool stereo_contract_ok() const noexcept;
    [[nodiscard]] bool bond_contract_ok() const noexcept;
    [[nodiscard]] bool mixture_contract_ok() const noexcept;
};

// Derives the stereo summary implied by explicit atom/bond annotations.
// Used by manual drawing edits (which set annotations explicitly) so the
// summary never has to be guessed: dummy atoms or Unknown bonds yield
// Unknown; Either bonds or unconfigured centres yield Unspecified; fully
// configured centres/bonds yield Specified; otherwise Absent.
[[nodiscard]] StereoStatus infer_stereo_status(const Molecule& m) noexcept;

// Counts connected fragments over atoms joined by bonds. Molecules without
// bonds report 1 when non-empty (curated records predate explicit bonds),
// 0 when empty. Used by manual edits; codec-decoded molecules keep the
// codec's fragment count instead.
[[nodiscard]] std::size_t connected_fragment_count(const Molecule& m) noexcept;

// Validation result for the molecule contract.
struct ValidationIssue {
    std::string molecule_id;
    std::string message;
};

// Validates every molecule in the set; returns one issue per problem found.
// Rules:
//  * id must be non-empty and unique;
//  * every atom index must be unique and within [0, atom_count);
//  * element symbols must be non-empty;
//  * bonds must reference valid distinct atom indices (see bond_contract_ok);
//  * mixture fields must be self-consistent (see mixture_contract_ok);
//  * stereo contract must hold (see Molecule::stereo_contract_ok);
//  * StereoStatus::Unknown is allowed but reported as an issue so callers can
//    keep unknown stereo visible instead of hiding it;
//  * mixtures report an informational issue naming the fragment count so
//    multi-component records stay visible (never silently flattened).
[[nodiscard]] std::vector<ValidationIssue> validate_molecules(
    const std::vector<Molecule>& molecules);

}  // namespace osp
