// Organic Synthesis Planner - automatic geometry optimisation for drawn
// molecules (OSP-UI-02).
// SPDX-License-Identifier: Apache-2.0
//
// Turns a connectivity graph (atoms + bonds, as drawn on the workbench
// canvas) into a 3D geometry with realistic bond lengths and angles:
//
//  * Target bond lengths come from a reference table of typical covalent
//    bond lengths by element pair and bond order (gas-phase / crystal
//    averages, e.g. C-C 1.54, C=C 1.34, C=O 1.21 A). Pairs not in the table
//    fall back to the sum of covalent radii (Cordero et al. 2008) with the
//    Pauling bond-order correction d(n) = d(1) - 0.60 log10(n).
//  * Target angles come from each centre atom's hybridisation, inferred
//    from its bonds: sp (a triple bond or two double bonds) 180 deg, sp2
//    (a double or aromatic bond) 120 deg, otherwise sp3 109.47 deg.
//  * A small force field (harmonic bond stretch, cosine-harmonic angle
//    bend, sp2 planarity, soft steric repulsion between atoms three or
//    more bonds apart and between fragments) is minimised from the 2D
//    drawing coordinates with a deterministic start, so the same drawing
//    always gives the same geometry.
//
// Heavy-atom graphs are treated as drawn: implicit hydrogens are not added.
// The result is an estimate for display and teaching - not a quantum-
// chemical optimisation - and says so in its provenance.
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/molecule.hpp"
#include "core/osp/workbench.hpp"

namespace osp {

struct GeometryAtom {
    int index{-1};
    std::string element;
    std::string hybridization;  // "sp", "sp2", "sp3" or "-" (no neighbours)
    double x{0.0}, y{0.0}, z{0.0};  // Angstrom
};

struct GeometryBond {
    int begin{-1};
    int end{-1};
    BondOrder order{BondOrder::Single};
    double length{0.0};       // optimised, Angstrom
    double ideal{0.0};        // reference target, Angstrom
    std::string source;       // "table C=O" or "covalent radii"
};

struct GeometryAngle {
    int a{-1};
    int centre{-1};
    int c{-1};
    double degrees{0.0};      // optimised
    double ideal{0.0};        // hybridisation target
};

struct GeometryResult {
    bool ok{false};
    std::string detail;               // explanation when !ok or for notes
    std::vector<GeometryAtom> atoms;  // same order as Molecule::atoms
    std::vector<GeometryBond> bonds;  // same order as Molecule::bonds
    std::vector<GeometryAngle> angles;
    std::vector<Vec2> layout2d;       // best-plane projection (Angstrom)
    double energy{0.0};
    int iterations{0};
    bool converged{false};
    double rms_bond_error{0.0};       // Angstrom, vs. reference targets
    double rms_angle_error{0.0};      // degrees, vs. hybridisation targets
    std::vector<std::string> notes;   // e.g. fallback data used
};

// Reference bond length (Angstrom) for an element pair and bond order.
// `source` (optional) receives "table X-Y" or "covalent radii".
[[nodiscard]] double reference_bond_length(std::string_view a, std::string_view b,
                                           BondOrder order,
                                           std::string* source = nullptr);

// Ideal bond angle (degrees) for a hybridisation label.
[[nodiscard]] double ideal_angle_degrees(std::string_view hybridization) noexcept;

// Hybridisation of one atom from its bonds (see header comment).
[[nodiscard]] std::string infer_hybridization(const Molecule& m, int atom_index);

// Optimise the geometry of a drawn molecule. Empty molecules return ok=false
// with an explicit detail; bonds that reference missing atoms are skipped
// and noted. Deterministic.
[[nodiscard]] GeometryResult optimize_geometry(const Molecule& m);

// OSP-ENGINE-02: measure externally produced coordinates (e.g. an xtb
// optimisation) for `m`: bond lengths vs reference targets, angles vs
// hybridisation targets, rms deviations and the 2D projection. `xyz` holds
// one point per atom in Molecule::atoms order; a size mismatch gives
// ok=false.
[[nodiscard]] GeometryResult measure_geometry(const Molecule& m,
                                              const std::vector<std::array<double, 3>>& xyz);

// ---------- conformer starts (OSP-ENGINE-03) ----------

// A rotatable bond: single, not in a ring, both ends bonded to something
// else, and the moving side is not a symmetric X-H3 top (rotating a methyl
// gives the same shape). `moving` lists the atom slots on the `end` side.
struct Rotor {
    int bond{-1};           // position in Molecule::bonds
    int begin{-1};          // Atom::index, fixed side
    int end{-1};            // Atom::index, moving side
    std::vector<std::size_t> moving;  // atom slots rotated with `end`
    int steps{3};           // 3 (120 deg) or 6 (60 deg) for single-H rotors
};
[[nodiscard]] std::vector<Rotor> find_rotors(const Molecule& m);

// OSP-ENGINE-04: a flexible ring and its pucker patterns. A ring is
// flexible when it has 5-8 atoms and no aromatic bond. Each pattern gives
// a target out-of-plane offset (Angstrom, along the ring's mean-plane
// normal) per ring atom; pattern 0 is "keep the current shape". Exocyclic
// atoms are carried with the ring atom they hang from, so substituents
// stay on their face: flipping a chair swaps axial and equatorial without
// changing configuration.
struct RingPucker {
    std::vector<std::size_t> ring;                 // atom slots, cyclic order
    std::vector<std::vector<std::size_t>> carried;  // per ring atom: moved with it
    std::vector<std::vector<double>> patterns;      // [0] empty = keep
    std::vector<std::string> names;                 // e.g. "chair", "boat 1/4"
};
// Smallest ring through every bond (deduplicated), atom slots in order.
[[nodiscard]] std::vector<std::vector<std::size_t>> find_rings(const Molecule& m,
                                                               std::size_t max_size = 8);
[[nodiscard]] std::vector<RingPucker> find_flexible_rings(const Molecule& m);

// Starting geometries for a conformer search: the base geometry first,
// then ring puckers combined with rotor rotations (all combinations when
// they fit within `max_starts`, otherwise every single change first and a
// deterministic sample of mixtures). Starts with a severe clash
// (non-bonded atoms closer than 0.7 A) are dropped.
[[nodiscard]] std::vector<std::vector<std::array<double, 3>>> conformer_starts(
    const Molecule& m, const std::vector<std::array<double, 3>>& base, int max_starts,
    std::vector<Rotor>* rotors_out = nullptr, std::vector<RingPucker>* rings_out = nullptr);

// XYZ document (Angstrom) for a geometry result, in atom order.
[[nodiscard]] std::string geometry_to_xyz(const GeometryResult& g, std::string_view comment);

// OSP-ENGINE-04: run the same force field from supplied coordinates (one
// point per atom). No torsion terms, so conformational features of the
// start (ring pucker, rotamers) survive while bonds and angles relax.
[[nodiscard]] GeometryResult relax_geometry(const Molecule& m,
                                            const std::vector<std::array<double, 3>>& start);

// Multi-line, human-readable summary (bond lengths and angles).
[[nodiscard]] std::string format_geometry(const GeometryResult& g);

[[nodiscard]] std::string_view geometry_provenance() noexcept;

}  // namespace osp
