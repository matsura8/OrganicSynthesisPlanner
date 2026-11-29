// Organic Synthesis Planner - fixture/RDKit round-trip checks (OSP-APP-01).
// SPDX-License-Identifier: Apache-2.0
//
// Covers validated SMILES/MOL/SDF round trips that preserve explicit
// stereochemistry, mixtures/salts and the unknown-vs-unspecified stereo
// distinction. Fixture-codec checks run in every build (dependency-free);
// RDKit checks run only when the adapter was compiled in.
#include <string>
#include <vector>

#include "core/osp/workbench.hpp"
#include "core/rdkit_adapter.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

void check_fixture_decode(const std::string& smiles, StereoStatus stereo,
                           bool mixture, std::size_t frags,
                           std::size_t atoms, std::size_t bonds) {
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.add_from_structure(smiles, StructureFormat::Smiles,
                                "test:roundtrip") == DecodeStatus::Ok);
    const Molecule& m = wb.entries().front().molecule;
    CHECK(m.stereo == stereo);
    CHECK(m.mixture_known);
    CHECK_EQ(m.is_mixture, mixture);
    CHECK_EQ(m.fragment_count, frags);
    CHECK_EQ(m.atoms.size(), atoms);
    CHECK_EQ(m.bonds.size(), bonds);
    CHECK(m.stereo_contract_ok());
    CHECK(m.bond_contract_ok());
    CHECK(m.mixture_contract_ok());
}

}  // namespace

TEST_CASE(fixture_smiles_allowlist_preserves_stereo) {
    check_fixture_decode("CCO", StereoStatus::Absent, false, 1, 3, 2);
    check_fixture_decode("CC(=O)O", StereoStatus::Absent, false, 1, 4, 3);
    check_fixture_decode("C[C@H](N)C", StereoStatus::Specified, false, 1, 4,
                         3);
    check_fixture_decode("C[C@H](N)C(=O)O", StereoStatus::Specified, false, 1,
                         6, 5);
    check_fixture_decode("CC(N)C", StereoStatus::Unspecified, false, 1, 4, 3);
    check_fixture_decode("C/C=C/C", StereoStatus::Specified, false, 1, 4, 3);
    check_fixture_decode("C/C=C\\C", StereoStatus::Specified, false, 1, 4, 3);
}

TEST_CASE(fixture_smiles_preserves_mixtures_salts_and_unknown) {
    check_fixture_decode("CCO.CC", StereoStatus::Absent, true, 2, 5, 3);
    check_fixture_decode("[Na+].[Cl-]", StereoStatus::Absent, true, 2, 2, 0);
    check_fixture_decode("CC[*]C", StereoStatus::Unknown, false, 1, 4, 3);
    check_fixture_decode("CCO.C[C@H](N)C", StereoStatus::Specified, true, 2, 7,
                         5);
    check_fixture_decode("CC(N)C.CC[*]C", StereoStatus::Unknown, true, 2, 8,
                         6);
    // Salt charges are explicit.
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.add_from_structure("[Na+].[Cl-]", StructureFormat::Smiles,
                                "test:salt") == DecodeStatus::Ok);
    const Molecule& salt = wb.entries().front().molecule;
    CHECK_EQ(salt.atoms[0].formal_charge, 1);
    CHECK_EQ(salt.atoms[1].formal_charge, -1);
}

TEST_CASE(fixture_unknown_vs_unspecified_stays_distinct) {
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.add_from_structure("CC(N)C", StructureFormat::Smiles,
                                "test:unspec") == DecodeStatus::Ok);
    CHECK(wb.add_from_structure("CC[*]C", StructureFormat::Smiles,
                                "test:unknown") == DecodeStatus::Ok);
    CHECK(wb.entries()[0].molecule.stereo == StereoStatus::Unspecified);
    CHECK(wb.entries()[1].molecule.stereo == StereoStatus::Unknown);
    // Same-format round trips keep the distinction.
    const RoundTripReport ru = wb.round_trip_entry(0, StructureFormat::Smiles);
    const RoundTripReport rk = wb.round_trip_entry(1, StructureFormat::Smiles);
    CHECK(ru.stable());
    CHECK(rk.stable());
    CHECK(ru.first_stereo == StereoStatus::Unspecified);
    CHECK(rk.first_stereo == StereoStatus::Unknown);
}

TEST_CASE(fixture_smiles_round_trips_are_stable) {
    Workbench wb(make_fixture_codec_set());
    for (const auto& s : fixture_example_smiles()) {
        wb.clear();
        CHECK(wb.add_from_structure(s, StructureFormat::Smiles,
                                    "test:rt") == DecodeStatus::Ok);
        const RoundTripReport rep =
            wb.round_trip_entry(0, StructureFormat::Smiles);
        if (!rep.stable())
            throw ::testfw::Failure("unstable SMILES round trip for " + s +
                                    ": " + rep.detail);
    }
}

TEST_CASE(fixture_mol_and_sdf_round_trips_are_stable) {
    Workbench wb(make_fixture_codec_set());
    const std::vector<std::string> mols = {
        fixture_mol_ethanol(), fixture_mol_chiral_specified(),
        fixture_mol_chiral_unspecified(), fixture_mol_mixture()};
    const std::vector<StereoStatus> want = {
        StereoStatus::Absent, StereoStatus::Specified,
        StereoStatus::Unspecified, StereoStatus::Absent};
    for (std::size_t i = 0; i < mols.size(); ++i) {
        wb.clear();
        CHECK(wb.add_from_structure(mols[i], StructureFormat::Mol,
                                    "test:mol") == DecodeStatus::Ok);
        CHECK(wb.entries().front().molecule.stereo == want[i]);
        const RoundTripReport rep =
            wb.round_trip_entry(0, StructureFormat::Mol);
        if (!rep.stable())
            throw ::testfw::Failure("unstable MOL round trip: " + rep.detail);
        // MOL -> SMILES cross-format works for mapped fixtures.
        std::string detail;
        const auto smiles =
            wb.encode_entry(0, StructureFormat::Smiles, detail);
        CHECK(smiles.has_value());
    }
    wb.clear();
    CHECK(wb.add_from_structure(fixture_sdf_two_records(), StructureFormat::Sdf,
                                "test:sdf") == DecodeStatus::Ok);
    const Molecule& sdf = wb.entries().front().molecule;
    CHECK(sdf.is_mixture);
    CHECK_EQ(sdf.fragment_count, 2u);
    CHECK(sdf.stereo == StereoStatus::Specified);
    const RoundTripReport sdf_rep =
        wb.round_trip_entry(0, StructureFormat::Sdf);
    CHECK(sdf_rep.stable());
}

TEST_CASE(fixture_out_of_allowlist_is_explicit) {
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.add_from_structure("c1ccccc1", StructureFormat::Smiles,
                                "test:ooo") == DecodeStatus::Unparsable);
    CHECK(wb.add_from_structure("not a mol block", StructureFormat::Mol,
                                "test:ooo") == DecodeStatus::Unparsable);
    CHECK(wb.add_from_structure("not sdf", StructureFormat::Sdf,
                                "test:ooo") == DecodeStatus::Unparsable);
    CHECK_EQ(wb.size(), 0u);
    // Hand-drawn molecules without a fixture mapping fail encoding openly.
    wb.add_empty("draw-1", "Draw 1", "test:draw");
    CHECK(wb.add_atom_to_entry(0, "C"));
    std::string detail;
    CHECK(!wb.encode_entry(0, StructureFormat::Smiles, detail).has_value());
    CHECK(detail.find("fixture") != std::string::npos);
    const RoundTripReport rep =
        wb.round_trip_entry(0, StructureFormat::Smiles);
    CHECK(!rep.stable());
    CHECK(!rep.encode_ok);
}

TEST_CASE(fixture_codec_provenance_is_labelled) {
    const auto prov = fixture_codec_provenance();
    CHECK(prov.find("fixture") != std::string_view::npos);
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.codec_provenance().find("fixture") != std::string::npos);
    CHECK(wb.add_from_structure("CCO", StructureFormat::Smiles,
                                "test:prov") == DecodeStatus::Ok);
    CHECK(wb.entries()
              .front()
              .molecule.codec_provenance.find("fixture") != std::string::npos);
}

TEST_CASE(rdkit_smiles_mol_sdf_round_trips_when_built) {
    if (!rdkit_adapter_built()) return;  // core-only build: nothing to check
    auto set = make_rdkit_codec_set();
    CHECK(set.has_value());
    Workbench wb(*set);
    // SMILES incl. E/Z, mixtures, salts and dummy-unknown.
    const std::vector<std::string> smiles = {
        "CCO", "CC(=O)O", "C[C@H](N)C(=O)O", "CC(N)C(=O)O", "CCO.CC", "[Na+].[Cl-]",
        "C/C=C/C", "C/C=C\\C", "CC[*]C"};
    for (const auto& s : smiles) {
        wb.clear();
        const DecodeStatus st = wb.add_from_structure(
            s, StructureFormat::Smiles, "test:rdkit");
        if (st != DecodeStatus::Ok)
            throw ::testfw::Failure("RDKit rejected SMILES " + s);
        const RoundTripReport rep =
            wb.round_trip_entry(0, StructureFormat::Smiles);
        if (!rep.stable())
            throw ::testfw::Failure("unstable RDKit SMILES round trip for " +
                                    s + ": " + rep.detail);
        if (s == "C/C=C/C" || s == "C/C=C\\C") {
            DecodeStatus decoded_status = DecodeStatus::Ok;
            const auto decoded = set->decode(rep.encoded_text, StructureFormat::Smiles,
                                              decoded_status);
            CHECK(decoded.has_value());
            CHECK(decoded->canonical_smiles == wb.entries()[0].molecule.canonical_smiles);
        }
    }
    // Unspecified vs unknown stay distinct under RDKit too.
    wb.clear();
    CHECK(wb.add_from_structure("CC(N)C(=O)O", StructureFormat::Smiles,
                                "test:rdkit") == DecodeStatus::Ok);
    CHECK(wb.add_from_structure("CC[*]C", StructureFormat::Smiles,
                                "test:rdkit") == DecodeStatus::Ok);
    CHECK(wb.entries()[0].molecule.stereo == StereoStatus::Unspecified);
    CHECK(wb.entries()[1].molecule.stereo == StereoStatus::Unknown);
    // MOL/SDF fixtures decode natively and round-trip.
    const std::vector<std::string> mols = {
        fixture_mol_ethanol(), fixture_mol_chiral_specified(),
        fixture_mol_chiral_unspecified(), fixture_mol_mixture()};
    for (const auto& mol : mols) {
        wb.clear();
        CHECK(wb.add_from_structure(mol, StructureFormat::Mol,
                                    "test:rdkit") == DecodeStatus::Ok);
        const RoundTripReport rep = wb.round_trip_entry(0, StructureFormat::Mol);
        if (!rep.stable())
            throw ::testfw::Failure("unstable RDKit MOL round trip: " +
                                    rep.detail);
    }
    wb.clear();
    CHECK(wb.add_from_structure(fixture_sdf_two_records(), StructureFormat::Sdf,
                                "test:rdkit") == DecodeStatus::Ok);
    CHECK(wb.entries().front().molecule.is_mixture);
    const RoundTripReport sdf_rep =
        wb.round_trip_entry(0, StructureFormat::Sdf);
    CHECK(sdf_rep.stable());
    // Hand-drawn molecules encode via the RDKit rebuild path.
    wb.clear();
    wb.add_empty("rdkit-draw", "RDKit draw", "test:rdkit");
    CHECK(wb.add_atom_to_entry(0, "C"));
    CHECK(wb.add_atom_to_entry(0, "C"));
    CHECK(wb.add_atom_to_entry(0, "O"));
    CHECK(wb.add_bond_to_entry(0, 0, 1, BondOrder::Single));
    CHECK(wb.add_bond_to_entry(0, 1, 2, BondOrder::Single));
    std::string detail;
    const auto encoded =
        wb.encode_entry(0, StructureFormat::Smiles, detail);
    CHECK(encoded.has_value());
    const RoundTripReport draw_rep =
        wb.round_trip_entry(0, StructureFormat::Smiles);
    CHECK(draw_rep.stable());
}
