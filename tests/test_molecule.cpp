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
