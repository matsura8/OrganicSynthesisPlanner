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
    CHECK_EQ(built, static_cast<bool>(codec));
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
