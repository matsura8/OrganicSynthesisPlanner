// Organic Synthesis Planner - molecule workbench checks (OSP-BUILD-02).
// SPDX-License-Identifier: Apache-2.0
#include <string>
#include <vector>

#include "core/osp/workbench.hpp"
#include "core/rdkit_adapter.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

// Test-only codec: recognises two SMILES and rejects everything else, so the
// codec seam, failure states and stereo mapping are all exercised without
// RDKit being present.
StructureCodec fake_codec() {
    return StructureCodec{
        [](std::string_view structure, StructureFormat format,
           DecodeStatus& status) -> std::optional<Molecule> {
            if (format != StructureFormat::Smiles) {
                status = DecodeStatus::OutOfScope;
                return std::nullopt;
            }
            const std::string s(structure);
            if (s == "CCO") {
                Molecule m;
                m.id = "decoded-cco";
                m.name = "Decoded CCO";
                m.smiles_hint = s;
                m.stereo = StereoStatus::Absent;
                m.atoms = {{"C", 0, false, {}}, {"C", 1, false, {}},
                           {"O", 2, false, {}}};
                status = DecodeStatus::Ok;
                return m;
            }
            if (s == "C[C@H](N)C") {
                Molecule m;
                m.id = "decoded-chiral";
                m.name = "Decoded chiral";
                m.smiles_hint = s;
                m.stereo = StereoStatus::Specified;
                m.atoms = {{"C", 0, false, {}},
                           {"C", 1, true, {"@@"}},
                           {"N", 2, false, {}}, {"C", 3, false, {}}};
                status = DecodeStatus::Ok;
                return m;
            }
            status = DecodeStatus::Unparsable;
            return std::nullopt;
        }};
}

}  // namespace

TEST_CASE(workbench_without_codec_reports_codec_unavailable) {
    Workbench wb;
    CHECK(!wb.codec_available());
    const DecodeStatus st =
        wb.add_from_structure("CCO", StructureFormat::Smiles, "test:manual");
    CHECK(st == DecodeStatus::CodecUnavailable);
    CHECK_EQ(wb.size(), 0u);  // nothing added on failure
}

TEST_CASE(workbench_decodes_with_injected_codec) {
    Workbench wb(fake_codec());
    CHECK(wb.codec_available());
    const DecodeStatus st =
        wb.add_from_structure("CCO", StructureFormat::Smiles, "test:codec");
    CHECK(st == DecodeStatus::Ok);
    CHECK_EQ(wb.size(), 1u);
    CHECK(wb.entries()[0].molecule.id == "decoded-cco");
    CHECK(wb.entries()[0].source == "test:codec");
    CHECK(wb.entries()[0].format.has_value());
    CHECK(*wb.entries()[0].format == StructureFormat::Smiles);
}

TEST_CASE(workbench_decode_failures_are_explicit) {
    Workbench wb(fake_codec());
    CHECK(wb.add_from_structure("xyz", StructureFormat::Smiles, "test:codec") ==
          DecodeStatus::Unparsable);
    CHECK(wb.add_from_structure("CCO", StructureFormat::Mol, "test:codec") ==
          DecodeStatus::OutOfScope);
    CHECK_EQ(wb.size(), 0u);
}

TEST_CASE(workbench_validation_keeps_unknown_stereo_visible) {
    Workbench wb;
    for (const auto& e : make_synthetic_workbench_entries())
        wb.add_curated(e.molecule, e.source);
    CHECK_EQ(wb.size(), 4u);

    const auto issues = wb.validate();
    bool unknown_reported = false, contract_ok = true;
    for (const auto& i : issues) {
        if (i.molecule_id == "wb-target" &&
            i.message.find("unknown") != std::string::npos)
            unknown_reported = true;
        if (i.message.find("stereo contract violated") != std::string::npos)
            contract_ok = false;
    }
    CHECK(unknown_reported);  // unknown stereo stays visible in the workbench
    CHECK(contract_ok);       // curated set satisfies the molecule contract
}

TEST_CASE(workbench_validation_requires_source_labels) {
    Workbench wb;
    Molecule m;
    m.id = "x1";
    m.name = "X1";
    m.stereo = StereoStatus::Absent;
    m.atoms = {{"C", 0, false, {}}};
    wb.add_curated(m, "");  // missing provenance
    const auto issues = wb.validate();
    bool found = false;
    for (const auto& i : issues)
        if (i.message.find("no source label") != std::string::npos) found = true;
    CHECK(found);
}

TEST_CASE(workbench_synthetic_provenance_is_labelled) {
    const auto prov = synthetic_workbench_provenance();
    CHECK(prov.find("synthetic") != std::string_view::npos);
}

TEST_CASE(rdkit_adapter_reports_build_state_explicitly) {
    // Core-only builds must say so and offer no codec, rather than pretend.
    const bool built = rdkit_adapter_built();
    const auto codec = make_rdkit_codec();
    const auto encoder = make_rdkit_encoder();
    const auto set = make_rdkit_codec_set();
    CHECK_EQ(built, static_cast<bool>(codec));
    CHECK_EQ(built, static_cast<bool>(encoder));
    CHECK_EQ(built, static_cast<bool>(set));
    if (codec) {
        Workbench native(*codec);
        CHECK(native.add_from_structure("CCO", StructureFormat::Smiles, "test:rdkit") ==
              DecodeStatus::Ok);
        CHECK_EQ(native.entries().size(), 1u);
        CHECK_EQ(native.entries()[0].molecule.atoms.size(), 3u);
    }
    const auto prov = rdkit_adapter_provenance();
    if (!built) {
        CHECK(prov.find("not-compiled") != std::string_view::npos);
    } else {
        CHECK(prov.find("compiled") != std::string_view::npos);
    }
}

TEST_CASE(workbench_editing_workflow_matches_gui_actions) {
    // Same method sequence the Qt workbench drives: add -> update ->
    // duplicate -> rename/reidentify -> remove. All through normal app paths.
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.codec_available());
    CHECK(wb.encoder_available());
    CHECK(wb.add_from_structure("CCO", StructureFormat::Smiles, "test:gui") ==
          DecodeStatus::Ok);
    CHECK_EQ(wb.size(), 1u);
    const std::string first_id = wb.entries()[0].molecule.id;
    // Update keeps identity while replacing chemistry.
    CHECK(wb.update_from_structure(0, "C[C@H](N)C", StructureFormat::Smiles,
                                   "test:gui-edit") == DecodeStatus::Ok);
    CHECK(wb.entries()[0].molecule.id == first_id);
    CHECK(wb.entries()[0].molecule.stereo == StereoStatus::Specified);
    // Failed updates leave the entry unchanged.
    CHECK(wb.update_from_structure(0, "not-a-fixture", StructureFormat::Smiles,
                                   "test:gui") == DecodeStatus::Unparsable);
    CHECK(wb.entries()[0].molecule.stereo == StereoStatus::Specified);
    CHECK(wb.entries()[0].molecule.id == first_id);
    // Duplicate / rename / reidentify / find / remove.
    CHECK(wb.duplicate_entry(0, "dup-1"));
    CHECK_EQ(wb.size(), 2u);
    CHECK(!wb.duplicate_entry(0, ""));  // empty ids rejected
    CHECK(!wb.duplicate_entry(9, "x"));  // out of range
    CHECK(wb.rename_entry(1, "Renamed"));
    CHECK(wb.entries()[1].molecule.name == "Renamed");
    CHECK(!wb.rename_entry(1, ""));
    CHECK(wb.reidentify_entry(1, "dup-2"));
    CHECK(wb.find_by_id("dup-2").has_value());
    CHECK(*wb.find_by_id("dup-2") == 1u);
    CHECK(!wb.find_by_id("missing").has_value());
    CHECK(wb.remove_entry(1));
    CHECK_EQ(wb.size(), 1u);
    CHECK(!wb.remove_entry(5));
    wb.clear();
    CHECK_EQ(wb.size(), 0u);
}

TEST_CASE(workbench_generates_ids_for_empty_decodes) {
    StructureCodec empty_id = StructureCodec{
        [](std::string_view, StructureFormat, DecodeStatus& status) {
            Molecule m;
            m.name = "";
            m.stereo = StereoStatus::Absent;
            m.atoms = {{"C", 0, false, {}}};
            status = DecodeStatus::Ok;
            return std::optional<Molecule>(m);
        }};
    Workbench wb(empty_id);
    CHECK(wb.add_from_structure("x", StructureFormat::Smiles, "test:gen") ==
          DecodeStatus::Ok);
    CHECK(!wb.entries()[0].molecule.id.empty());
    CHECK(!wb.entries()[0].molecule.name.empty());
}

TEST_CASE(workbench_manual_drawing_updates_stereo_and_mixtures) {
    Workbench wb(make_fixture_codec_set());
    wb.add_empty("draw-1", "Drawing 1", "test:draw");
    CHECK_EQ(wb.size(), 1u);
    CHECK(wb.entries()[0].molecule.stereo == StereoStatus::Absent);
    // C-C-N-C skeleton with a wedge: Specified.
    CHECK(wb.add_atom_to_entry(0, "C"));
    CHECK(wb.add_atom_to_entry(0, "C"));
    CHECK(wb.add_atom_to_entry(0, "N"));
    CHECK(wb.add_atom_to_entry(0, "C"));
    CHECK(!wb.add_atom_to_entry(0, ""));
    CHECK(wb.add_bond_to_entry(0, 0, 1, BondOrder::Single));
    CHECK(wb.add_bond_to_entry(0, 1, 2, BondOrder::Single, BondStereo::Up));
    CHECK(wb.add_bond_to_entry(0, 1, 3, BondOrder::Single));
    CHECK(!wb.add_bond_to_entry(0, 0, 1, BondOrder::Single));  // duplicate
    CHECK(!wb.add_bond_to_entry(0, 0, 9, BondOrder::Single));  // bad index
    CHECK(wb.set_atom_stereo(0, 1, true, "@@"));
    CHECK(wb.entries()[0].molecule.stereo == StereoStatus::Specified);
    CHECK(wb.set_atom_stereo(0, 1, true, ""));  // drop config -> Unspecified
    CHECK(wb.entries()[0].molecule.stereo == StereoStatus::Unspecified);
    CHECK(wb.set_bond_stereo(0, 1, BondStereo::None));
    // Disconnected island forms a mixture once bonds exist.
    CHECK(wb.add_atom_to_entry(0, "C"));
    CHECK(wb.add_atom_to_entry(0, "C"));
    CHECK(wb.add_bond_to_entry(0, 4, 5, BondOrder::Single));
    CHECK(wb.entries()[0].molecule.is_mixture);
    CHECK_EQ(wb.entries()[0].molecule.fragment_count, 2u);
    // Bond removal and atom removal keep indices dense.
    CHECK(wb.remove_bond_from_entry(0, 3));
    CHECK(!wb.remove_bond_from_entry(0, 99));
    CHECK(wb.remove_atom_from_entry(0, 5));
    CHECK(!wb.remove_atom_from_entry(0, 99));
    for (const auto& a : wb.entries()[0].molecule.atoms)
        CHECK(a.index >= 0 &&
              static_cast<std::size_t>(a.index) <
                  wb.entries()[0].molecule.atoms.size());
    // Bond-less salt drawings are marked explicitly, never guessed.
    Workbench salts;
    salts.add_empty("salt-1", "Salt 1", "test:draw");
    CHECK(salts.add_atom_to_entry(0, "Na", 1));
    CHECK(salts.add_atom_to_entry(0, "Cl", -1));
    CHECK(!salts.entries()[0].molecule.is_mixture);  // kept until marked
    CHECK(salts.set_entry_mixture(0, 2));
    CHECK(salts.entries()[0].molecule.is_mixture);
    CHECK(!salts.set_entry_mixture(0, 0));
    CHECK(!salts.set_entry_mixture(9, 2));
}

TEST_CASE(workbench_layout_is_deterministic) {
    Workbench wb(make_fixture_codec_set());
    CHECK(wb.add_from_structure("CCO", StructureFormat::Smiles, "test:layout") ==
          DecodeStatus::Ok);
    const auto a = compute_layout(wb.entries()[0].molecule);
    const auto b = compute_layout(wb.entries()[0].molecule);
    CHECK_EQ(a.size(), 3u);
    CHECK_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].x == b[i].x);
        CHECK(a[i].y == b[i].y);
    }
    Molecule empty;
    CHECK(compute_layout(empty).empty());
}
