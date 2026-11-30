// Organic Synthesis Planner - OSP-UI-02 geometry optimisation checks:
// reference bond lengths, hybridisation angles and a deterministic,
// converging optimiser for drawn (heavy-atom) molecules.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <cmath>
#include <string>
#include <vector>

#include "core/osp/geometry.hpp"
#include "core/osp/workbench.hpp"

using namespace osp;

namespace {

Molecule chain(std::vector<std::string> elements,
               std::vector<std::pair<std::pair<int, int>, BondOrder>> bonds) {
    Molecule m;
    m.id = "geo";
    m.name = "geo";
    m.stereo = StereoStatus::Absent;
    for (std::size_t i = 0; i < elements.size(); ++i)
        m.atoms.push_back({elements[i], static_cast<int>(i), false, {}, 0, false});
    for (const auto& [ends, order] : bonds)
        m.bonds.push_back({ends.first, ends.second, order, BondStereo::None});
    return m;
}

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

const GeometryAngle* find_angle(const GeometryResult& g, int a, int centre, int c) {
    for (const auto& x : g.angles)
        if (x.centre == centre &&
            ((x.a == a && x.c == c) || (x.a == c && x.c == a)))
            return &x;
    return nullptr;
}

}  // namespace

TEST_CASE(geometry_reference_bond_lengths_follow_order_and_table) {
    std::string src;
    CHECK(near(reference_bond_length("C", "C", BondOrder::Single, &src), 1.54, 1e-9));
    CHECK(src == "table C-C");
    CHECK(near(reference_bond_length("C", "C", BondOrder::Double), 1.34, 1e-9));
    CHECK(near(reference_bond_length("C", "C", BondOrder::Triple), 1.20, 1e-9));
    CHECK(near(reference_bond_length("O", "C", BondOrder::Double), 1.21, 1e-9));
    CHECK(near(reference_bond_length("Cl", "C", BondOrder::Single), 1.77, 1e-9));
    // Not tabulated: covalent radii (Si 1.11 + O 0.66) with no correction.
    CHECK(near(reference_bond_length("Si", "O", BondOrder::Single, &src), 1.77, 1e-9));
    CHECK(src == "covalent radii");
    // Unknown elements fall back explicitly.
    (void)reference_bond_length("Xx", "C", BondOrder::Single, &src);
    CHECK(src.find("unknown element") != std::string::npos);
    CHECK(near(ideal_angle_degrees("sp"), 180.0, 1e-9));
    CHECK(near(ideal_angle_degrees("sp2"), 120.0, 1e-9));
    CHECK(near(ideal_angle_degrees("sp3"), 109.47, 0.01));
}

TEST_CASE(geometry_ethane_and_ethene_bond_lengths) {
    const auto ethane = optimize_geometry(chain({"C", "C"}, {{{0, 1}, BondOrder::Single}}));
    CHECK(ethane.ok);
    CHECK(ethane.converged);
    CHECK(near(ethane.bonds.at(0).length, 1.54, 0.01));
    const auto ethene = optimize_geometry(chain({"C", "C"}, {{{0, 1}, BondOrder::Double}}));
    CHECK(near(ethene.bonds.at(0).length, 1.34, 0.01));
}

TEST_CASE(geometry_propane_is_tetrahedral_and_acetic_acid_trigonal) {
    const auto propane = optimize_geometry(chain(
        {"C", "C", "C"}, {{{0, 1}, BondOrder::Single}, {{1, 2}, BondOrder::Single}}));
    CHECK(propane.ok);
    CHECK_EQ(propane.atoms.at(1).hybridization, std::string("sp3"));
    const auto* ccc = find_angle(propane, 0, 1, 2);
    CHECK(ccc != nullptr);
    CHECK(near(ccc->degrees, 109.47, 1.0));

    // Acetic acid heavy atoms: C0-C1, C1=O2, C1-O3 (the wb-sm-a starter).
    const auto acid = optimize_geometry(chain(
        {"C", "C", "O", "O"},
        {{{0, 1}, BondOrder::Single}, {{1, 2}, BondOrder::Double}, {{1, 3}, BondOrder::Single}}));
    CHECK(acid.converged);
    CHECK_EQ(acid.atoms.at(1).hybridization, std::string("sp2"));
    CHECK(near(acid.bonds.at(1).length, 1.21, 0.02));  // C=O
    CHECK(near(acid.bonds.at(2).length, 1.43, 0.02));  // C-O
    double sum = 0.0;
    for (const auto& a : acid.angles) {
        CHECK(near(a.degrees, 120.0, 2.0));
        sum += a.degrees;
    }
    CHECK(near(sum, 360.0, 1.0));  // planar sp2 centre
    CHECK(acid.rms_angle_error < 2.0);
}

TEST_CASE(geometry_carbon_dioxide_is_linear) {
    const auto co2 = optimize_geometry(chain(
        {"O", "C", "O"}, {{{0, 1}, BondOrder::Double}, {{1, 2}, BondOrder::Double}}));
    CHECK_EQ(co2.atoms.at(1).hybridization, std::string("sp"));
    const auto* oco = find_angle(co2, 0, 1, 2);
    CHECK(oco != nullptr);
    CHECK(oco->degrees > 177.0);
    CHECK(near(co2.bonds.at(0).length, 1.21, 0.02));
}

TEST_CASE(geometry_is_deterministic_and_projects_to_2d) {
    Workbench wb;
    for (const auto& e : make_synthetic_workbench_entries()) wb.add_curated(e.molecule, e.source);
    for (const auto& e : wb.entries()) {
        const auto a = optimize_geometry(e.molecule);
        const auto b = optimize_geometry(e.molecule);
        CHECK(a.ok);
        CHECK_EQ(a.layout2d.size(), e.molecule.atoms.size());
        CHECK_EQ(a.bonds.size(), e.molecule.bonds.size());
        for (std::size_t i = 0; i < a.atoms.size(); ++i) {
            CHECK(std::isfinite(a.atoms[i].x) && std::isfinite(a.atoms[i].z));
            CHECK(a.atoms[i].x == b.atoms[i].x);  // bit-identical rerun
        }
        CHECK(a.rms_bond_error < 0.05);
        CHECK(!format_geometry(a).empty());
    }
}

TEST_CASE(geometry_edge_cases_are_explicit) {
    Molecule empty;
    const auto e = optimize_geometry(empty);
    CHECK(!e.ok);
    CHECK(e.detail.find("no atoms") != std::string::npos);

    // Disconnected fragments (a salt) stay apart; no NaN.
    const auto salt = optimize_geometry(chain({"Na", "Cl"}, {}));
    CHECK(salt.ok);
    const double dx = salt.atoms[0].x - salt.atoms[1].x;
    const double dy = salt.atoms[0].y - salt.atoms[1].y;
    const double dz = salt.atoms[0].z - salt.atoms[1].z;
    CHECK(std::sqrt(dx * dx + dy * dy + dz * dz) >= 3.4);

    // A bond to a missing atom is skipped and noted, not guessed.
    Molecule bad = chain({"C", "C"}, {{{0, 1}, BondOrder::Single}});
    bad.bonds.push_back({0, 7, BondOrder::Single, BondStereo::None});
    const auto g = optimize_geometry(bad);
    CHECK(g.ok);
    CHECK_EQ(g.bonds.size(), 1u);
    CHECK(!g.notes.empty());
    CHECK(std::string(geometry_provenance()).find("not a quantum") != std::string::npos);
}

TEST_CASE(geometry_nitrile_is_linear_and_converges) {
    const auto nitrile = optimize_geometry(chain(
        {"C", "C", "N"}, {{{0, 1}, BondOrder::Single}, {{1, 2}, BondOrder::Triple}}));
    CHECK(nitrile.converged);
    const auto* ccn = find_angle(nitrile, 0, 1, 2);
    CHECK(ccn != nullptr);
    CHECK(ccn->degrees > 179.5);
    CHECK(near(nitrile.bonds.at(1).length, 1.16, 0.01));
}

TEST_CASE(geometry_benzene_ring_is_planar_hexagon_and_converges) {
    std::vector<std::pair<std::pair<int, int>, BondOrder>> ring;
    for (int i = 0; i < 6; ++i) ring.push_back({{i, (i + 1) % 6}, BondOrder::Aromatic});
    const auto benzene = optimize_geometry(chain({"C", "C", "C", "C", "C", "C"}, ring));
    CHECK(benzene.converged);
    for (const auto& b : benzene.bonds) CHECK(near(b.length, 1.40, 0.01));
    for (const auto& a : benzene.angles) CHECK(near(a.degrees, 120.0, 1.0));
}
