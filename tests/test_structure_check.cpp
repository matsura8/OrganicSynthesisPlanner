// Organic Synthesis Planner - OSP-UI-03 structure checks: correct number
// of bonds per atom (charge-adjusted valence), bond-graph sanity, and
// error messages that name the exact atom/bond location.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <string>
#include <vector>

#include "core/osp/structure_check.hpp"
#include "core/osp/workbench.hpp"

using namespace osp;

namespace {

Molecule mol(std::vector<std::pair<std::string, int>> atoms,
             std::vector<std::pair<std::pair<int, int>, BondOrder>> bonds) {
    Molecule m;
    m.id = "chk";
    m.name = "chk";
    m.stereo = StereoStatus::Absent;
    for (std::size_t i = 0; i < atoms.size(); ++i)
        m.atoms.push_back({atoms[i].first, static_cast<int>(i), false, {}, atoms[i].second, false});
    for (const auto& [ends, order] : bonds)
        m.bonds.push_back({ends.first, ends.second, order, BondStereo::None});
    return m;
}

const StructureIssue* find(const StructureCheck& c, const std::string& code) {
    for (const auto& i : c.issues)
        if (i.code == code) return &i;
    return nullptr;
}

}  // namespace

TEST_CASE(structure_valence_tables_adjust_for_charge) {
    CHECK(allowed_valences("C", 0) == std::vector<int>{4});
    CHECK(allowed_valences("C", 1) == std::vector<int>{3});
    CHECK(allowed_valences("C", -1) == std::vector<int>{3});
    CHECK(allowed_valences("N", 1) == std::vector<int>{4});
    CHECK(allowed_valences("O", -1) == std::vector<int>{1});
    CHECK(allowed_valences("B", -1) == std::vector<int>{4});
    CHECK(allowed_valences("Na", 1) == std::vector<int>{0});  // ion: no bonds
    CHECK((allowed_valences("S", 0) == std::vector<int>{2, 4, 6}));
    CHECK(neutral_valences("Xx").empty());
}

TEST_CASE(structure_valid_starters_have_no_errors) {
    for (const auto& e : make_synthetic_workbench_entries()) {
        const auto c = check_structure(e.molecule);
        CHECK(c.ok());
        CHECK_EQ(c.warnings, 0);
    }
    // Acetic acid heavy atoms imply 4 H (CH3 + OH).
    const auto acid = check_structure(mol({{"C", 0}, {"C", 0}, {"O", 0}, {"O", 0}},
                                          {{{0, 1}, BondOrder::Single},
                                           {{1, 2}, BondOrder::Double},
                                           {{1, 3}, BondOrder::Single}}));
    CHECK(acid.ok());
    CHECK_EQ(acid.implicit_hydrogens, 4);
}

TEST_CASE(structure_too_many_bonds_names_atom_bonds_and_limit) {
    // Pentavalent carbon: C0 bonded to four C plus a double bond to O.
    const auto c = check_structure(mol(
        {{"C", 0}, {"C", 0}, {"C", 0}, {"C", 0}, {"C", 0}, {"O", 0}},
        {{{0, 1}, BondOrder::Single}, {{0, 2}, BondOrder::Single},
         {{0, 3}, BondOrder::Single}, {{0, 4}, BondOrder::Single},
         {{0, 5}, BondOrder::Double}}));
    CHECK(!c.ok());
    const auto* i = find(c, "too-many-bonds");
    CHECK(i != nullptr);
    CHECK_EQ(i->atom, 0);
    CHECK_EQ(i->location, std::string("atom a0 (C)"));
    CHECK(i->message.find("bond order sum 6") != std::string::npos);
    CHECK(i->message.find("maximum of 4 for carbon") != std::string::npos);
    CHECK(i->message.find("b4 double to a5 (O)") != std::string::npos);

    // Neutral 4-bonded nitrogen is an error; N+ makes it valid.
    auto amm = mol({{"N", 0}, {"C", 0}, {"C", 0}, {"C", 0}, {"C", 0}},
                   {{{0, 1}, BondOrder::Single}, {{0, 2}, BondOrder::Single},
                    {{0, 3}, BondOrder::Single}, {{0, 4}, BondOrder::Single}});
    const auto bad = check_structure(amm);
    CHECK(!bad.ok());
    CHECK(find(bad, "too-many-bonds")->message.find("set a formal charge") != std::string::npos);
    amm.atoms[0].formal_charge = 1;
    CHECK(check_structure(amm).ok());

    // Oxygen with a double and a single bond (3 bonds) is over-bonded.
    const auto ox = check_structure(mol({{"C", 0}, {"O", 0}, {"C", 0}},
                                        {{{0, 1}, BondOrder::Double}, {{1, 2}, BondOrder::Single}}));
    CHECK_EQ(find(ox, "too-many-bonds")->atom, 1);
}

TEST_CASE(structure_bond_graph_errors_locate_the_bond) {
    auto m = mol({{"C", 0}, {"C", 0}}, {{{0, 1}, BondOrder::Single}});
    m.bonds.push_back({0, 1, BondOrder::Single, BondStereo::None});  // duplicate b1
    m.bonds.push_back({1, 1, BondOrder::Single, BondStereo::None});  // self b2
    m.bonds.push_back({0, 9, BondOrder::Single, BondStereo::None});  // missing b3
    const auto c = check_structure(m);
    CHECK_EQ(c.errors, 3);
    CHECK_EQ(find(c, "duplicate-bond")->bond, 1);
    CHECK_EQ(find(c, "self-bond")->bond, 2);
    const auto* miss = find(c, "bond-missing-atom");
    CHECK_EQ(miss->bond, 3);
    CHECK(miss->message.find("a9 does not exist") != std::string::npos);
    // Skipped bonds are not double-counted into valence errors.
    CHECK(find(c, "too-many-bonds") == nullptr);
}

TEST_CASE(structure_aromatic_rules) {
    std::vector<std::pair<std::pair<int, int>, BondOrder>> ring;
    for (int i = 0; i < 6; ++i) ring.push_back({{i, (i + 1) % 6}, BondOrder::Aromatic});
    const auto benzene = check_structure(
        mol({{"C", 0}, {"C", 0}, {"C", 0}, {"C", 0}, {"C", 0}, {"C", 0}}, ring));
    CHECK(benzene.ok());
    CHECK_EQ(benzene.implicit_hydrogens, 6);
    // An aromatic bond in a chain is flagged at that bond and both ends.
    const auto chain = check_structure(mol({{"C", 0}, {"C", 0}}, {{{0, 1}, BondOrder::Aromatic}}));
    CHECK_EQ(find(chain, "aromatic-bond-not-in-ring")->bond, 0);
    CHECK(find(chain, "aromatic-bond-count") != nullptr);
}

TEST_CASE(structure_unknown_dummy_unbonded_and_ions) {
    const auto unk = check_structure(mol({{"Xx", 0}}, {}));
    CHECK_EQ(find(unk, "unknown-element")->atom, 0);
    const auto dummy = check_structure(mol({{"*", 0}, {"C", 0}}, {{{0, 1}, BondOrder::Single}}));
    CHECK(dummy.ok());
    CHECK(find(dummy, "dummy-atom") != nullptr);
    // A stray atom is a warning unless the molecule is marked as a mixture.
    auto salt = mol({{"Na", 1}, {"Cl", -1}}, {});
    CHECK(check_structure(salt).ok());
    CHECK(find(check_structure(salt), "unbonded-atom") != nullptr);
    salt.mixture_known = true;
    salt.is_mixture = true;
    salt.fragment_count = 2;
    CHECK(find(check_structure(salt), "unbonded-atom") == nullptr);
    // Na+ bonded covalently is an error.
    const auto nab = check_structure(mol({{"Na", 1}, {"C", 0}}, {{{0, 1}, BondOrder::Single}}));
    CHECK_EQ(find(nab, "too-many-bonds")->atom, 0);
}

TEST_CASE(structure_errors_surface_in_workbench_validation) {
    Workbench wb;
    wb.add_empty("drawn", "Drawn", "test:drawing");
    CHECK(wb.add_atom_to_entry(0, "O", 0, false));
    CHECK(wb.add_atom_to_entry(0, "C", 0, false));
    CHECK(wb.add_atom_to_entry(0, "C", 0, false));
    CHECK(wb.add_atom_to_entry(0, "C", 0, false));
    CHECK(wb.add_bond_to_entry(0, 0, 1, BondOrder::Single, BondStereo::None));
    CHECK(wb.add_bond_to_entry(0, 0, 2, BondOrder::Single, BondStereo::None));
    CHECK(wb.add_bond_to_entry(0, 0, 3, BondOrder::Single, BondStereo::None));
    bool found = false;
    for (const auto& i : wb.validate())
        if (i.message.find("structure error: Too many bonds at atom a0 (O)") != std::string::npos)
            found = true;
    CHECK(found);
    CHECK(!format_structure_check(check_structure(wb.entries()[0].molecule)).empty());
}
