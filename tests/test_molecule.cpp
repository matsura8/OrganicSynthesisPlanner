// SPDX-License-Identifier: Apache-2.0
#include "core/osp/molecule.hpp"
#include "test_framework.hpp"

using namespace osp;

static Molecule base_ok() {
    Molecule m;
    m.id = "m1";
    m.name = "M1";
    m.smiles_hint = "CC";
    m.stereo = StereoStatus::Absent;
    m.atoms = {{"C", 0, false, {}}, {"C", 1, false, {}}};
    return m;
}

TEST_CASE(stereo_contract_absent_ok) {
    Molecule m = base_ok();
    CHECK(m.stereo_contract_ok());
}

TEST_CASE(stereo_contract_specified_requires_configuration_on_each_centre) {
    Molecule m = base_ok();
    m.stereo = StereoStatus::Specified;
    m.atoms[0].is_stereocentre = true;   // no configuration -> violation
    m.atoms[1].is_stereocentre = true;
    m.atoms[1].configuration = "@@";
    CHECK(!m.stereo_contract_ok());
    m.atoms[0].configuration = "@";
    CHECK(m.stereo_contract_ok());
}

TEST_CASE(stereo_contract_unspecified_forbids_configuration) {
    Molecule m = base_ok();
    m.stereo = StereoStatus::Unspecified;
    m.atoms[0].is_stereocentre = true;
    CHECK(m.stereo_contract_ok());
    m.atoms[0].configuration = "@";
    CHECK(!m.stereo_contract_ok());
}

TEST_CASE(stereo_unknown_is_allowed_and_reported) {
    Molecule m = base_ok();
    m.stereo = StereoStatus::Unknown;
    CHECK(m.stereo_contract_ok());
    const auto issues = validate_molecules({m});
    bool found = false;
    for (const auto& i : issues)
        if (i.message.find("unknown") != std::string::npos) found = true;
    CHECK(found);  // unknown stereo stays visible, never hidden
}

TEST_CASE(validate_flags_duplicate_ids_and_bad_atom_indices) {
    std::vector<Molecule> v;
    v.push_back(base_ok());
    Molecule dup = base_ok();
    v.push_back(dup);  // same id
    Molecule bad = base_ok();
    bad.id = "m2";
    bad.atoms[1].index = 0;  // duplicate of atom[0].index, still in range
    v.push_back(bad);
    const auto issues = validate_molecules(v);
    bool dup_id = false, dup_index = false;
    for (const auto& i : issues) {
        if (i.message == "duplicate molecule id") dup_id = true;
        if (i.message == "duplicate atom index: 0") dup_index = true;
    }
    CHECK(dup_id);
    CHECK(dup_index);
}

TEST_CASE(to_string_and_known_helpers) {
    CHECK(to_string(StereoStatus::Unknown) == "unknown");
    CHECK(stereo_is_known(StereoStatus::Specified));
    CHECK(!stereo_is_known(StereoStatus::Unknown));
}

TEST_CASE(bond_contract_checks_indices_and_stereo_order) {
    Molecule m = base_ok();
    CHECK(m.bond_contract_ok());
    m.bonds.push_back({0, 1, BondOrder::Single, BondStereo::None});
    CHECK(m.bond_contract_ok());
    // E on a single bond violates the order/stereo rule.
    m.bonds.front().stereo = BondStereo::E;
    CHECK(!m.bond_contract_ok());
    m.bonds.front().stereo = BondStereo::None;
    m.bonds.front().order = BondOrder::Double;
    CHECK(m.bond_contract_ok());
    // Self-loop and out-of-range indices are violations.
    m.bonds.push_back({1, 1, BondOrder::Single, BondStereo::None});
    CHECK(!m.bond_contract_ok());
    m.bonds.pop_back();
    m.bonds.push_back({0, 7, BondOrder::Single, BondStereo::None});
    CHECK(!m.bond_contract_ok());
}

TEST_CASE(stereo_contract_covers_bond_stereo) {
    Molecule m = base_ok();
    // E/Z bonds make a Specified molecule even without centres.
    m.bonds.push_back({0, 1, BondOrder::Double, BondStereo::E});
    m.stereo = StereoStatus::Specified;
    CHECK(m.stereo_contract_ok());
    m.stereo = StereoStatus::Absent;
    CHECK(!m.stereo_contract_ok());
    // Either bonds force Unspecified.
    m.bonds.front().stereo = BondStereo::Either;
    m.stereo = StereoStatus::Unspecified;
    CHECK(m.stereo_contract_ok());
    m.stereo = StereoStatus::Specified;
    CHECK(!m.stereo_contract_ok());
    // Unknown bonds force Unknown.
    m.bonds.front().stereo = BondStereo::Unknown;
    m.stereo = StereoStatus::Unknown;
    CHECK(m.stereo_contract_ok());
    m.stereo = StereoStatus::Unspecified;
    CHECK(!m.stereo_contract_ok());
    // Dummy atoms force Unknown.
    Molecule d = base_ok();
    d.atoms[0].element = "*";
    d.stereo = StereoStatus::Absent;
    CHECK(!d.stereo_contract_ok());
    d.stereo = StereoStatus::Unknown;
    CHECK(d.stereo_contract_ok());
}

TEST_CASE(mixture_contract_requires_consistent_flags) {
    Molecule m = base_ok();
    CHECK(m.mixture_contract_ok());
    m.is_mixture = true;
    m.fragment_count = 2;
    m.fragment_smiles = {"CCO", "CC"};
    CHECK(m.mixture_contract_ok());
    // Flag/count mismatch.
    m.is_mixture = false;
    CHECK(!m.mixture_contract_ok());
    m.is_mixture = true;
    // Per-fragment strings must match the count when present.
    m.fragment_smiles = {"CCO"};
    CHECK(!m.mixture_contract_ok());
    m.fragment_smiles = {"CCO", "CC"};
    CHECK(m.mixture_contract_ok());
    // Unknown fragment counts use 0 + no mixture claim.
    m.mixture_known = false;
    m.is_mixture = false;
    m.fragment_count = 0;
    m.fragment_smiles.clear();
    CHECK(m.mixture_contract_ok());
    m.is_mixture = true;
    CHECK(!m.mixture_contract_ok());
}

TEST_CASE(infer_and_fragments_derive_from_annotations) {
    Molecule m = base_ok();
    CHECK(infer_stereo_status(m) == StereoStatus::Absent);
    m.atoms[0].is_stereocentre = true;
    CHECK(infer_stereo_status(m) == StereoStatus::Unspecified);
    m.atoms[0].configuration = "@";
    CHECK(infer_stereo_status(m) == StereoStatus::Specified);
    m.bonds.push_back({0, 1, BondOrder::Single, BondStereo::None});
    CHECK(connected_fragment_count(m) == 1u);
    // Disconnected second fragment.
    m.atoms.push_back({"C", 2, false, {}});
    m.atoms.push_back({"C", 3, false, {}});
    m.bonds.push_back({2, 3, BondOrder::Single, BondStereo::None});
    CHECK(connected_fragment_count(m) == 2u);
    // Bond-less curated records stay single-fragment.
    Molecule curated = base_ok();
    curated.atoms.push_back({"O", 2, false, {}});
    CHECK(connected_fragment_count(curated) == 1u);
}

TEST_CASE(validate_reports_mixtures_and_unknown_fragments) {
    Molecule mix = base_ok();
    mix.id = "mix1";
    mix.is_mixture = true;
    mix.fragment_count = 2;
    mix.fragment_smiles = {"CCO", "CC"};
    Molecule unfrag = base_ok();
    unfrag.id = "uf1";
    unfrag.mixture_known = false;
    unfrag.fragment_count = 0;
    const auto issues = validate_molecules({mix, unfrag});
    bool mix_seen = false, unfrag_seen = false;
    for (const auto& i : issues) {
        if (i.molecule_id == "mix1" &&
            i.message.find("mixture with 2 fragments") != std::string::npos)
            mix_seen = true;
        if (i.molecule_id == "uf1" &&
            i.message.find("fragment count unknown") != std::string::npos)
            unfrag_seen = true;
    }
    CHECK(mix_seen);
    CHECK(unfrag_seen);
}
