// Organic Synthesis Planner - molecule workbench implementation (OSP-APP-01).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/workbench.hpp"
#include "core/osp/structure_check.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <unordered_set>
#include <utility>

namespace osp {
namespace {

constexpr const char* kWorkbenchProvenance =
    "synthetic-workbench-v1: curated illustrative editing-session data, "
    "not chemistry predictions or parsed real-world records";

constexpr const char* kFixtureProvenance =
    "codec:fixture-v1 (dependency-free curated educational allowlist; "
    "SMILES/MOL/SDF round trips for synthetic examples only, never general "
    "chemistry parsing)";

std::string normalize_newlines(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') continue;
        out.push_back(s[i]);
    }
    return out;
}

std::string trim_copy(std::string_view v) {
    std::size_t b = 0, e = v.size();
    while (b < e && (v[b] == ' ' || v[b] == '\t' || v[b] == '\n' ||
                     v[b] == '\r'))
        ++b;
    while (e > b && (v[e - 1] == ' ' || v[e - 1] == '\t' || v[e - 1] == '\n' ||
                     v[e - 1] == '\r'))
        --e;
    return std::string(v.substr(b, e - b));
}

std::string normalize_structure(std::string_view v) {
    return trim_copy(normalize_newlines(std::string(v)));
}

Atom make_atom(std::string element, int index, bool centre = false,
               std::string config = {}, int charge = 0,
               bool aromatic = false) {
    Atom a;
    a.element = std::move(element);
    a.index = index;
    a.is_stereocentre = centre;
    a.configuration = std::move(config);
    a.formal_charge = charge;
    a.is_aromatic = aromatic;
    return a;
}

Bond make_bond(int begin, int end, BondOrder order = BondOrder::Single,
               BondStereo stereo = BondStereo::None) {
    Bond b;
    b.begin = begin;
    b.end = end;
    b.order = order;
    b.stereo = stereo;
    return b;
}

// --- Fixture MOL/SDF blocks (synthetic, Apache-2.0) ------------------------
// Minimal V2000 records for the educational allowlist. Valid for RDKit's
// v2::FileParsers::MolFromMolBlock; the fixture codec matches them after newline/whitespace
// normalisation so Windows CRLF inputs still resolve.

std::string build_mol_ethanol() {
    return "synthetic ethanol-like (fixture, not real data)\n"
           "  OSP-FIXTURE-ETHANOL\n"
           "\n"
           "  3  2  0  0  0  0  0  0  0  0999 V2000\n"
           "    0.0000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    1.5000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    2.5000    0.0000    0.0000 O   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "  1  2  1  0  0  0  0\n"
           "  2  3  1  0  0  0  0\n"
           "M  END\n";
}

std::string build_mol_chiral_specified() {
    return "synthetic chiral specified-like (fixture, not real data)\n"
           "  OSP-FIXTURE-CHIRAL-SPEC\n"
           "\n"
           "  4  3  0  0  1  0  0  0  0  0999 V2000\n"
           "    0.0000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    1.5000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    2.0000    1.2000    0.0000 N   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    2.5000   -0.8000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "  1  2  1  0  0  0  0\n"
           "  2  3  1  1  0  0  0\n"
           "  2  4  1  0  0  0  0\n"
           "M  END\n";
}

std::string build_mol_chiral_unspecified() {
    return "synthetic chiral unspecified-like (fixture, not real data)\n"
           "  OSP-FIXTURE-CHIRAL-UNSPEC\n"
           "\n"
           "  4  3  0  0  0  0  0  0  0  0999 V2000\n"
           "    0.0000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    1.5000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    2.0000    1.2000    0.0000 N   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    2.5000   -0.8000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "  1  2  1  0  0  0  0\n"
           "  2  3  1  0  0  0  0\n"
           "  2  4  1  0  0  0  0\n"
           "M  END\n";
}

std::string build_mol_mixture() {
    return "synthetic mixture-like (fixture, ethanol + ethane fragments)\n"
           "  OSP-FIXTURE-MIXTURE\n"
           "\n"
           "  5  3  0  0  0  0  0  0  0  0999 V2000\n"
           "    0.0000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    1.5000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    2.5000    0.0000    0.0000 O   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    5.0000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "    6.5000    0.0000    0.0000 C   0  0  0  0  0  0  0  0  0  0  0  0\n"
           "  1  2  1  0  0  0  0\n"
           "  2  3  1  0  0  0  0\n"
           "  4  5  1  0  0  0  0\n"
           "M  END\n";
}

std::string build_sdf_two_records() {
    return build_mol_ethanol() + "$$$$\n" + build_mol_chiral_specified() +
           "$$$$\n";
}

// --- Fixture molecules (one per allowlist SMILES) --------------------------

Molecule fx_base(std::string id, std::string name, std::string smiles,
                 StereoStatus stereo) {
    Molecule m;
    m.id = std::move(id);
    m.name = std::move(name);
    m.smiles_hint = smiles;
    m.stereo = stereo;
    m.canonical_smiles = smiles;
    m.codec_provenance = kFixtureProvenance;
    return m;
}

Molecule fx_cco() {
    Molecule m = fx_base("fx-cco", "Fixture ethanol-like CCO", "CCO",
                         StereoStatus::Absent);
    m.atoms = {make_atom("C", 0), make_atom("C", 1), make_atom("O", 2)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2)};
    m.mol_block = build_mol_ethanol();
    return m;
}

Molecule fx_acetic() {
    Molecule m = fx_base("fx-acetic", "Fixture acetic-acid-like", "CC(=O)O",
                         StereoStatus::Absent);
    m.atoms = {make_atom("C", 0), make_atom("C", 1), make_atom("O", 2),
               make_atom("O", 3)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2, BondOrder::Double),
               make_bond(1, 3)};
    return m;
}

Molecule fx_chiral_spec() {
    Molecule m = fx_base("fx-chiral-spec", "Fixture chiral specified",
                         "C[C@H](N)C", StereoStatus::Specified);
    m.atoms = {make_atom("C", 0), make_atom("C", 1, true, "@@"),
               make_atom("N", 2), make_atom("C", 3)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2, BondOrder::Single,
                                          BondStereo::Up),
               make_bond(1, 3)};
    m.mol_block = build_mol_chiral_specified();
    return m;
}

Molecule fx_chiral_spec_acid() {
    Molecule m = fx_base("fx-chiral-acid", "Fixture chiral specified acid",
                         "C[C@H](N)C(=O)O", StereoStatus::Specified);
    m.atoms = {make_atom("C", 0), make_atom("C", 1, true, "@@"),
               make_atom("N", 2), make_atom("C", 3), make_atom("O", 4),
               make_atom("O", 5)};
    m.bonds = {make_bond(0, 1),
               make_bond(1, 2, BondOrder::Single, BondStereo::Up),
               make_bond(1, 3), make_bond(3, 4, BondOrder::Double),
               make_bond(3, 5)};
    return m;
}

Molecule fx_chiral_unspec() {
    Molecule m = fx_base("fx-chiral-unspec", "Fixture chiral unspecified",
                         "CC(N)C", StereoStatus::Unspecified);
    m.atoms = {make_atom("C", 0), make_atom("C", 1, true),
               make_atom("N", 2), make_atom("C", 3)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2), make_bond(1, 3)};
    m.mol_block = build_mol_chiral_unspecified();
    return m;
}

Molecule fx_mixture() {
    Molecule m = fx_base("fx-mixture", "Fixture ethanol/ethane mixture",
                         "CCO.CC", StereoStatus::Absent);
    m.atoms = {make_atom("C", 0), make_atom("C", 1), make_atom("O", 2),
               make_atom("C", 3), make_atom("C", 4)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2), make_bond(3, 4)};
    m.is_mixture = true;
    m.fragment_count = 2;
    m.fragment_smiles = {"CCO", "CC"};
    m.mol_block = build_mol_mixture();
    return m;
}

Molecule fx_salt() {
    Molecule m = fx_base("fx-salt", "Fixture Na+/Cl- salt", "[Na+].[Cl-]",
                         StereoStatus::Absent);
    m.atoms = {make_atom("Na", 0, false, {}, 1),
               make_atom("Cl", 1, false, {}, -1)};
    m.is_mixture = true;
    m.fragment_count = 2;
    m.fragment_smiles = {"[Na+]", "[Cl-]"};
    return m;
}

Molecule fx_alkene_e() {
    Molecule m =
        fx_base("fx-alkene-e", "Fixture E-alkene", "C/C=C/C",
                StereoStatus::Specified);
    m.atoms = {make_atom("C", 0), make_atom("C", 1), make_atom("C", 2),
               make_atom("C", 3)};
    m.bonds = {make_bond(0, 1),
               make_bond(1, 2, BondOrder::Double, BondStereo::E),
               make_bond(2, 3)};
    return m;
}

Molecule fx_alkene_z() {
    Molecule m =
        fx_base("fx-alkene-z", "Fixture Z-alkene", "C/C=C\\C",
                StereoStatus::Specified);
    m.atoms = {make_atom("C", 0), make_atom("C", 1), make_atom("C", 2),
               make_atom("C", 3)};
    m.bonds = {make_bond(0, 1),
               make_bond(1, 2, BondOrder::Double, BondStereo::Z),
               make_bond(2, 3)};
    return m;
}

Molecule fx_dummy_unknown() {
    Molecule m = fx_base("fx-unknown", "Fixture dummy-atom unknown", "CC[*]C",
                         StereoStatus::Unknown);
    m.atoms = {make_atom("C", 0), make_atom("C", 1), make_atom("*", 2),
               make_atom("C", 3)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2), make_bond(2, 3)};
    return m;
}

Molecule fx_mixture_spec() {
    Molecule m = fx_base("fx-mixture-spec", "Fixture mixture specified",
                         "CCO.C[C@H](N)C", StereoStatus::Specified);
    m.atoms = {make_atom("C", 0), make_atom("C", 1), make_atom("O", 2),
               make_atom("C", 3), make_atom("C", 4, true, "@@"),
               make_atom("N", 5), make_atom("C", 6)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2), make_bond(3, 4),
               make_bond(4, 5, BondOrder::Single, BondStereo::Up),
               make_bond(4, 6)};
    m.is_mixture = true;
    m.fragment_count = 2;
    m.fragment_smiles = {"CCO", "C[C@H](N)C"};
    m.sdf_text = build_sdf_two_records();
    return m;
}

Molecule fx_mixture_unknown() {
    Molecule m = fx_base("fx-mixture-unknown", "Fixture mixture unknown",
                         "CC(N)C.CC[*]C", StereoStatus::Unknown);
    m.atoms = {make_atom("C", 0), make_atom("C", 1, true), make_atom("N", 2),
               make_atom("C", 3), make_atom("C", 4), make_atom("C", 5),
               make_atom("*", 6), make_atom("C", 7)};
    m.bonds = {make_bond(0, 1), make_bond(1, 2), make_bond(1, 3),
               make_bond(4, 5), make_bond(5, 6), make_bond(6, 7)};
    m.is_mixture = true;
    m.fragment_count = 2;
    m.fragment_smiles = {"CC(N)C", "CC[*]C"};
    return m;
}

}  // namespace

std::vector<std::string> fixture_example_smiles() {
    return {"CCO",
            "CC(=O)O",
            "C[C@H](N)C",
            "C[C@H](N)C(=O)O",
            "CC(N)C",
            "CCO.CC",
            "[Na+].[Cl-]",
            "C/C=C/C",
            "C/C=C\\C",
            "CC[*]C",
            "CCO.C[C@H](N)C",
            "CC(N)C.CC[*]C"};
}

std::string fixture_mol_ethanol() { return build_mol_ethanol(); }
std::string fixture_mol_chiral_specified() {
    return build_mol_chiral_specified();
}
std::string fixture_mol_chiral_unspecified() {
    return build_mol_chiral_unspecified();
}
std::string fixture_mol_mixture() { return build_mol_mixture(); }
std::string fixture_sdf_two_records() { return build_sdf_two_records(); }

std::string_view fixture_codec_provenance() noexcept {
    return kFixtureProvenance;
}

std::vector<Vec2> compute_layout(const Molecule& m) {
    std::vector<Vec2> out;
    out.reserve(m.atoms.size());
    if (m.atoms.empty()) return out;
    const std::size_t n = m.atoms.size();
    std::size_t cols =
        static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(n))));
    if (cols == 0) cols = 1;
    constexpr double kStep = 1.0;
    for (std::size_t i = 0; i < n; ++i) {
        Vec2 p;
        p.x = static_cast<double>(i % cols) * kStep;
        p.y = static_cast<double>(i / cols) * kStep;
        out.push_back(p);
    }
    return out;
}

StructureCodec make_fixture_decoder() {
    return StructureCodec{[](std::string_view structure, StructureFormat format,
                             DecodeStatus& status) -> std::optional<Molecule> {
        const std::string norm = normalize_structure(structure);
        if (norm.empty()) {
            status = DecodeStatus::Unparsable;
            return std::nullopt;
        }
        if (format == StructureFormat::Smiles) {
            if (norm == "CCO") {
                status = DecodeStatus::Ok;
                return fx_cco();
            }
            if (norm == "CC(=O)O") {
                status = DecodeStatus::Ok;
                return fx_acetic();
            }
            if (norm == "C[C@H](N)C") {
                status = DecodeStatus::Ok;
                return fx_chiral_spec();
            }
            if (norm == "C[C@H](N)C(=O)O") {
                status = DecodeStatus::Ok;
                return fx_chiral_spec_acid();
            }
            if (norm == "CC(N)C") {
                status = DecodeStatus::Ok;
                return fx_chiral_unspec();
            }
            if (norm == "CCO.CC") {
                status = DecodeStatus::Ok;
                return fx_mixture();
            }
            if (norm == "[Na+].[Cl-]") {
                status = DecodeStatus::Ok;
                return fx_salt();
            }
            if (norm == "C/C=C/C") {
                status = DecodeStatus::Ok;
                return fx_alkene_e();
            }
            if (norm == "C/C=C\\C") {
                status = DecodeStatus::Ok;
                return fx_alkene_z();
            }
            if (norm == "CC[*]C") {
                status = DecodeStatus::Ok;
                return fx_dummy_unknown();
            }
            if (norm == "CCO.C[C@H](N)C") {
                status = DecodeStatus::Ok;
                return fx_mixture_spec();
            }
            if (norm == "CC(N)C.CC[*]C") {
                status = DecodeStatus::Ok;
                return fx_mixture_unknown();
            }
            status = DecodeStatus::Unparsable;
            return std::nullopt;
        }
        if (format == StructureFormat::Mol) {
            if (norm == normalize_structure(build_mol_ethanol())) {
                status = DecodeStatus::Ok;
                return fx_cco();
            }
            if (norm == normalize_structure(build_mol_chiral_specified())) {
                status = DecodeStatus::Ok;
                return fx_chiral_spec();
            }
            if (norm == normalize_structure(build_mol_chiral_unspecified())) {
                status = DecodeStatus::Ok;
                return fx_chiral_unspec();
            }
            if (norm == normalize_structure(build_mol_mixture())) {
                status = DecodeStatus::Ok;
                return fx_mixture();
            }
            status = DecodeStatus::Unparsable;
            return std::nullopt;
        }
        // SDF: exactly the curated two-record fixture.
        if (norm == normalize_structure(build_sdf_two_records())) {
            status = DecodeStatus::Ok;
            return fx_mixture_spec();
        }
        status = DecodeStatus::Unparsable;
        return std::nullopt;
    }};
}

StructureEncoder make_fixture_encoder() {
    return StructureEncoder{[](const Molecule& m, StructureFormat format,
                               std::string& detail) -> std::optional<std::string> {
        const std::string canon = trim_copy(m.canonical_smiles);
        const std::string hint = trim_copy(m.smiles_hint);
        const std::string key = !canon.empty() ? canon : hint;
        if (format == StructureFormat::Smiles) {
            if (!canon.empty()) {
                detail = "fixture-v1 smiles round trip";
                return canon;
            }
            // Hand-drawn molecules without a codec payload cannot be
            // represented by the allowlist encoder.
            detail =
                "fixture encoder supports only curated educational examples; "
                "this molecule has no canonical SMILES payload (hand-drawn or "
                "RDKit-decoded without a fixture mapping)";
            return std::nullopt;
        }
        if (format == StructureFormat::Mol) {
            if (!trim_copy(m.mol_block).empty()) {
                detail = "fixture-v1 mol round trip";
                return m.mol_block;
            }
            detail = "fixture-v1 mol round trip (mapped)";
            if (key == "CCO") return build_mol_ethanol();
            if (key == "C[C@H](N)C") return build_mol_chiral_specified();
            if (key == "CC(N)C") return build_mol_chiral_unspecified();
            if (key == "CCO.CC") return build_mol_mixture();
            detail =
                "fixture encoder has no MOL block for this molecule "
                "(allowlist covers ethanol-like, chiral specified/unspecified "
                "and the ethanol/ethane mixture only)";
            return std::nullopt;
        }
        // SDF
        if (!trim_copy(m.sdf_text).empty()) {
            detail = "fixture-v1 sdf round trip";
            return m.sdf_text;
        }
        if (key == "CCO.C[C@H](N)C") {
            detail = "fixture-v1 sdf round trip (mapped)";
            return build_sdf_two_records();
        }
        detail =
            "fixture encoder has no SDF record for this molecule (allowlist "
            "covers the curated ethanol + chiral two-record fixture only)";
        return std::nullopt;
    }};
}

CodecSet make_fixture_codec_set() {
    CodecSet set;
    set.decode = make_fixture_decoder();
    set.encode = make_fixture_encoder();
    set.provenance = std::string(kFixtureProvenance);
    return set;
}

bool Workbench::id_in_use(std::string_view id) const {
    for (const auto& e : entries_)
        if (e.molecule.id == id) return true;
    return false;
}

std::string Workbench::generate_id() {
    for (;;) {
        std::string cand = "entry-" + std::to_string(next_generated_id_++);
        if (!id_in_use(cand)) return cand;
    }
}

void Workbench::add_curated(Molecule m, std::string source) {
    WorkbenchEntry e;
    e.molecule = std::move(m);
    e.source = std::move(source);
    e.structure_text = e.molecule.smiles_hint;
    entries_.push_back(std::move(e));
}

void Workbench::add_empty(std::string id, std::string name,
                          std::string source) {
    Molecule m;
    m.id = std::move(id);
    m.name = std::move(name);
    m.stereo = StereoStatus::Absent;
    m.mixture_known = true;
    m.is_mixture = false;
    m.fragment_count = 1;
    WorkbenchEntry e;
    e.molecule = std::move(m);
    e.source = std::move(source);
    entries_.push_back(std::move(e));
}

DecodeStatus Workbench::add_from_structure(std::string_view structure,
                                           StructureFormat format,
                                           std::string source) {
    if (!codec_) return DecodeStatus::CodecUnavailable;
    DecodeStatus status = DecodeStatus::Ok;
    std::optional<Molecule> decoded = codec_(structure, format, status);
    if (!decoded || status != DecodeStatus::Ok)
        return status == DecodeStatus::Ok ? DecodeStatus::Unparsable : status;

    WorkbenchEntry e;
    e.molecule = std::move(*decoded);
    if (e.molecule.id.empty()) e.molecule.id = generate_id();
    if (e.molecule.name.empty())
        e.molecule.name = "Entry " + e.molecule.id;
    e.source = std::move(source);
    e.structure_text = std::string(structure);
    e.format = format;
    entries_.push_back(std::move(e));
    return DecodeStatus::Ok;
}

DecodeStatus Workbench::update_from_structure(std::size_t index,
                                             std::string_view structure,
                                             StructureFormat format,
                                             std::string source) {
    if (index >= entries_.size()) return DecodeStatus::Unparsable;
    if (!codec_) return DecodeStatus::CodecUnavailable;
    DecodeStatus status = DecodeStatus::Ok;
    std::optional<Molecule> decoded = codec_(structure, format, status);
    if (!decoded || status != DecodeStatus::Ok)
        return status == DecodeStatus::Ok ? DecodeStatus::Unparsable : status;
    WorkbenchEntry& e = entries_[index];
    const std::string keep_id = e.molecule.id;
    const std::string keep_name = e.molecule.name;
    e.molecule = std::move(*decoded);
    e.molecule.id = keep_id;
    e.molecule.name = keep_name;
    e.source = std::move(source);
    e.structure_text = std::string(structure);
    e.format = format;
    return DecodeStatus::Ok;
}

bool Workbench::remove_entry(std::size_t index) {
    if (index >= entries_.size()) return false;
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

void Workbench::clear() { entries_.clear(); }

bool Workbench::duplicate_entry(std::size_t index, std::string new_id) {
    if (index >= entries_.size()) return false;
    if (new_id.empty()) return false;
    WorkbenchEntry copy = entries_[index];
    copy.molecule.id = std::move(new_id);
    entries_.push_back(std::move(copy));
    return true;
}

bool Workbench::rename_entry(std::size_t index, std::string new_name) {
    if (index >= entries_.size()) return false;
    if (new_name.empty()) return false;
    entries_[index].molecule.name = std::move(new_name);
    return true;
}

bool Workbench::reidentify_entry(std::size_t index, std::string new_id) {
    if (index >= entries_.size()) return false;
    if (new_id.empty()) return false;
    entries_[index].molecule.id = std::move(new_id);
    return true;
}

std::optional<std::size_t> Workbench::find_by_id(std::string_view id) const {
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].molecule.id == id) return i;
    return std::nullopt;
}

std::optional<std::string> Workbench::encode_entry(
    std::size_t index, StructureFormat format, std::string& detail) const {
    if (index >= entries_.size()) {
        detail = "entry index out of range (nothing encoded)";
        return std::nullopt;
    }
    if (!encoder_) {
        detail =
            "codec-unavailable: no structure encoder wired in (core-only "
            "build)";
        return std::nullopt;
    }
    return encoder_(entries_[index].molecule, format, detail);
}

RoundTripReport Workbench::round_trip_entry(std::size_t index,
                                            StructureFormat format) const {
    RoundTripReport rep;
    if (index >= entries_.size()) {
        rep.detail = "entry index out of range (no round trip attempted)";
        return rep;
    }
    const Molecule& first = entries_[index].molecule;
    rep.first_stereo = first.stereo;
    rep.first_mixture = first.is_mixture;
    rep.first_fragments = first.mixture_known ? first.fragment_count : 0;
    rep.first_atoms = first.atoms.size();
    rep.first_bonds = first.bonds.size();
    if (!encoder_ || !codec_) {
        rep.detail =
            "codec-unavailable: round trips need both a decoder and an "
            "encoder (core-only build)";
        return rep;
    }
    std::string enc_detail;
    std::optional<std::string> encoded =
        encoder_(first, format, enc_detail);
    if (!encoded) {
        rep.detail = "encode failed: " + enc_detail;
        return rep;
    }
    rep.encode_ok = true;
    rep.encoded_text = *encoded;
    DecodeStatus st = DecodeStatus::Ok;
    std::optional<Molecule> second = codec_(*encoded, format, st);
    if (!second || st != DecodeStatus::Ok) {
        rep.detail = "re-decode failed (" + std::string(to_string(st)) +
                     "): " + enc_detail;
        return rep;
    }
    rep.decode_ok = true;
    rep.second_stereo = second->stereo;
    rep.second_mixture = second->is_mixture;
    rep.second_fragments =
        second->mixture_known ? second->fragment_count : 0;
    rep.second_atoms = second->atoms.size();
    rep.second_bonds = second->bonds.size();
    rep.stereo_stable = (rep.first_stereo == rep.second_stereo);
    rep.mixture_stable =
        (rep.first_mixture == rep.second_mixture) &&
        (rep.first_fragments == rep.second_fragments) &&
        (first.mixture_known == second->mixture_known);
    rep.atoms_stable = (rep.first_atoms == rep.second_atoms) &&
                       (rep.first_bonds == rep.second_bonds);
    if (rep.stable()) {
        rep.detail = "round trip stable (" + std::string(to_string(format)) +
                     ", stereo=" + std::string(to_string(rep.first_stereo)) +
                     ", fragments=" + std::to_string(rep.first_fragments) +
                     "): " + enc_detail;
    } else {
        rep.detail = "round trip UNSTABLE (" + std::string(to_string(format)) +
                     "): stereo " + std::string(to_string(rep.first_stereo)) +
                     " -> " + std::string(to_string(rep.second_stereo)) +
                     ", mixture " + (rep.first_mixture ? "yes" : "no") + "/" +
                     std::to_string(rep.first_fragments) + " -> " +
                     (rep.second_mixture ? "yes" : "no") + "/" +
                     std::to_string(rep.second_fragments) + ", atoms " +
                     std::to_string(rep.first_atoms) + " -> " +
                     std::to_string(rep.second_atoms) + ", bonds " +
                     std::to_string(rep.first_bonds) + " -> " +
                     std::to_string(rep.second_bonds);
    }
    return rep;
}

void Workbench::refresh_manual_entry(WorkbenchEntry& e) {
    Molecule& m = e.molecule;
    m.stereo = infer_stereo_status(m);
    if (!m.bonds.empty()) {
        const std::size_t frags = connected_fragment_count(m);
        m.mixture_known = true;
        m.fragment_count = frags == 0 ? 1 : frags;
        m.is_mixture = m.fragment_count > 1;
        m.fragment_smiles.clear();
    }
    m.canonical_smiles.clear();
    m.mol_block.clear();
    m.sdf_text.clear();
    m.codec_provenance = "manual:drawing (hand-edited; codec payloads cleared)";
}

bool Workbench::add_atom_to_entry(std::size_t index, std::string element,
                                  int formal_charge, bool is_aromatic) {
    if (index >= entries_.size()) return false;
    if (trim_copy(element).empty()) return false;
    WorkbenchEntry& e = entries_[index];
    Atom a;
    a.element = std::move(element);
    a.index = static_cast<int>(e.molecule.atoms.size());
    a.formal_charge = formal_charge;
    a.is_aromatic = is_aromatic;
    e.molecule.atoms.push_back(std::move(a));
    refresh_manual_entry(e);
    return true;
}

bool Workbench::remove_atom_from_entry(std::size_t index, int atom_index) {
    if (index >= entries_.size()) return false;
    WorkbenchEntry& e = entries_[index];
    Molecule& m = e.molecule;
    auto it = std::find_if(m.atoms.begin(), m.atoms.end(),
                           [&](const Atom& a) { return a.index == atom_index; });
    if (it == m.atoms.end()) return false;
    m.atoms.erase(it);
    std::vector<Bond> kept;
    kept.reserve(m.bonds.size());
    for (const auto& b : m.bonds) {
        if (b.begin == atom_index || b.end == atom_index) continue;
        kept.push_back(b);
    }
    std::sort(m.atoms.begin(), m.atoms.end(),
              [](const Atom& a, const Atom& b) { return a.index < b.index; });
    // Remap surviving old indices to dense 0..n-1 so bonds stay valid.
    std::vector<int> old_ids;
    old_ids.reserve(m.atoms.size());
    for (const auto& a : m.atoms) old_ids.push_back(a.index);
    for (std::size_t i = 0; i < m.atoms.size(); ++i)
        m.atoms[i].index = static_cast<int>(i);
    for (auto& b : kept) {
        auto remap = [&](int old) {
            for (std::size_t i = 0; i < old_ids.size(); ++i)
                if (old_ids[i] == old) return static_cast<int>(i);
            return -1;
        };
        b.begin = remap(b.begin);
        b.end = remap(b.end);
    }
    kept.erase(std::remove_if(kept.begin(), kept.end(),
                              [](const Bond& b) {
                                  return b.begin < 0 || b.end < 0;
                              }),
               kept.end());
    m.bonds = std::move(kept);
    refresh_manual_entry(e);
    return true;
}

bool Workbench::add_bond_to_entry(std::size_t index, int begin, int end,
                                  BondOrder order, BondStereo stereo) {
    if (index >= entries_.size()) return false;
    WorkbenchEntry& e = entries_[index];
    Molecule& m = e.molecule;
    auto has = [&](int idx) {
        for (const auto& a : m.atoms)
            if (a.index == idx) return true;
        return false;
    };
    if (!has(begin) || !has(end) || begin == end) return false;
    for (const auto& b : m.bonds) {
        if ((b.begin == begin && b.end == end) ||
            (b.begin == end && b.end == begin))
            return false;
    }
    Bond b;
    b.begin = begin;
    b.end = end;
    b.order = order;
    b.stereo = stereo;
    m.bonds.push_back(b);
    refresh_manual_entry(e);
    return true;
}

bool Workbench::remove_bond_from_entry(std::size_t index,
                                       std::size_t bond_index) {
    if (index >= entries_.size()) return false;
    WorkbenchEntry& e = entries_[index];
    if (bond_index >= e.molecule.bonds.size()) return false;
    e.molecule.bonds.erase(e.molecule.bonds.begin() +
                           static_cast<std::ptrdiff_t>(bond_index));
    refresh_manual_entry(e);
    return true;
}

bool Workbench::set_atom_stereo(std::size_t index, int atom_index,
                                bool is_centre, std::string configuration) {
    if (index >= entries_.size()) return false;
    WorkbenchEntry& e = entries_[index];
    for (auto& a : e.molecule.atoms) {
        if (a.index != atom_index) continue;
        a.is_stereocentre = is_centre;
        a.configuration = std::move(configuration);
        refresh_manual_entry(e);
        return true;
    }
    return false;
}

bool Workbench::set_bond_stereo(std::size_t index, std::size_t bond_index,
                                BondStereo stereo) {
    if (index >= entries_.size()) return false;
    WorkbenchEntry& e = entries_[index];
    if (bond_index >= e.molecule.bonds.size()) return false;
    e.molecule.bonds[bond_index].stereo = stereo;
    refresh_manual_entry(e);
    return true;
}

bool Workbench::set_atom_charge(std::size_t index, int atom_index, int charge) {
    if (index >= entries_.size()) return false;
    WorkbenchEntry& e = entries_[index];
    for (auto& a : e.molecule.atoms) {
        if (a.index != atom_index) continue;
        a.formal_charge = charge;
        refresh_manual_entry(e);
        return true;
    }
    return false;
}

bool Workbench::set_entry_mixture(std::size_t index,
                                  std::size_t fragment_count) {
    if (index >= entries_.size()) return false;
    if (fragment_count < 1) return false;
    WorkbenchEntry& e = entries_[index];
    Molecule& m = e.molecule;
    m.mixture_known = true;
    m.fragment_count = fragment_count;
    m.is_mixture = fragment_count > 1;
    m.fragment_smiles.clear();
    m.canonical_smiles.clear();
    m.mol_block.clear();
    m.sdf_text.clear();
    m.codec_provenance = "manual:drawing (mixture marked by hand)";
    return true;
}

bool Workbench::attach_cas_record(std::size_t index, LookupRecord record,
                                     LookupSource chosen_source, bool from_cache,
                                     bool ambiguous,
                                     std::size_t candidate_count,
                                     std::string resolution_provenance,
                                     std::string query) {
    if (index >= entries_.size()) return false;
    CasAnnotation ann;
    ann.record = std::move(record);
    ann.chosen_source = chosen_source;
    ann.from_cache = from_cache;
    ann.ambiguous = ambiguous;
    ann.candidate_count =
        candidate_count == 0 ? 1 : candidate_count;
    ann.resolution_provenance = std::move(resolution_provenance);
    ann.query = std::move(query);
    entries_[index].cas = std::move(ann);
    return true;
}

bool Workbench::clear_cas_annotation(std::size_t index) {
    if (index >= entries_.size()) return false;
    entries_[index].cas.reset();
    return true;
}

std::string Workbench::cas_source_label(std::size_t index) const {
    if (index >= entries_.size()) return "(none)";
    const auto& opt = entries_[index].cas;
    if (!opt) return "(none)";
    std::string out = std::string(to_string(opt->chosen_source));
    if (opt->chosen_source == LookupSource::LocalCache || opt->from_cache) {
        out += " (cached)";
    } else if (opt->chosen_source == LookupSource::SyntheticFixture) {
        out += " (fixture)";
    } else if (opt->chosen_source == LookupSource::UserEntered) {
        out += " (user)";
    } else {
        out += " (transport)";
    }
    return out;
}

std::string Workbench::cas_summary(std::size_t index) const {
    if (index >= entries_.size()) return "no CAS annotation (bad index)";
    const auto& opt = entries_[index].cas;
    if (!opt) return "no CAS annotation";
    const CasAnnotation& ann = *opt;
    std::string out = "CAS " + ann.record.cas.dotted() + " '" +
                      ann.record.preferred_name + "' via " +
                      cas_source_label(index) + ", confidence=" +
                      std::string(to_string(ann.record.confidence)) + ", " +
                      substance_summary(ann.record);
    if (ann.ambiguous) {
        out += ", ambiguous (" + std::to_string(ann.candidate_count) +
               " candidates, explicit choice)";
    }
    if (!ann.query.empty()) out += ", query='" + ann.query + "'";
    if (!ann.record.source_ref.empty())
        out += ", ref=" + ann.record.source_ref;
    return out;
}

std::vector<ValidationIssue> Workbench::validate() const {
    std::vector<ValidationIssue> issues;

    std::vector<Molecule> molecules;
    molecules.reserve(entries_.size());
    for (const auto& e : entries_) molecules.push_back(e.molecule);

    for (const auto& i : validate_molecules(molecules)) issues.push_back(i);

    // OSP-UI-03: bond-count and bond-graph problems are validation issues
    // (errors and warnings; implicit-H information is not).
    for (const auto& e : entries_) {
        for (const auto& si : check_structure(e.molecule).issues) {
            if (si.severity == CheckSeverity::Info) continue;
            issues.push_back({e.molecule.id,
                              std::string(si.severity == CheckSeverity::Error
                                              ? "structure error: "
                                              : "structure warning: ") +
                                  si.message});
        }
    }

    std::unordered_set<std::string> seen_entry_ids;
    for (const auto& e : entries_) {
        if (e.source.empty())
            issues.push_back({e.molecule.id,
                              "workbench entry has no source label "
                              "(provenance is never implied)"});
        if (!e.molecule.id.empty() &&
            !seen_entry_ids.insert(e.molecule.id).second)
            issues.push_back({e.molecule.id,
                              "duplicate molecule id in workbench session"});
        if (!e.cas) continue;
        const CasAnnotation& ann = *e.cas;
        for (const auto& msg : validate_lookup_record(ann.record)) {
            issues.push_back({e.molecule.id,
                              "CAS annotation invalid: " + msg});
        }
        if (ann.resolution_provenance.empty()) {
            issues.push_back({e.molecule.id,
                              "CAS annotation has no resolution provenance "
                              "(cached/source choice is never implied)"});
        }
        if (ann.ambiguous && ann.candidate_count < 2) {
            issues.push_back(
                {e.molecule.id,
                 "CAS annotation marked ambiguous but candidate_count=" +
                     std::to_string(ann.candidate_count) +
                     " (ambiguous choices must record >1)"});
        }
        if (!ann.ambiguous && ann.candidate_count > 1) {
            issues.push_back(
                {e.molecule.id,
                 "CAS annotation has candidate_count=" +
                     std::to_string(ann.candidate_count) +
                     " but ambiguous=false (counts must agree)"});
        }
        if (ann.record.is_mixture) {
            issues.push_back(
                {e.molecule.id,
                 "CAS annotation is a mixture with " +
                     std::to_string(ann.record.fragment_count) +
                     " fragments (not flattened; " +
                     substance_summary(ann.record) + ")"});
        } else if (!ann.record.mixture_known) {
            issues.push_back({e.molecule.id,
                              "CAS annotation mixture state is unknown "
                              "(fragment count not determined)"});
        }
        if (ann.record.is_salt) {
            issues.push_back({e.molecule.id,
                              "CAS annotation is a salt (kept explicit)"});
        }
        if (ann.record.stereo == StereoStatus::Unknown) {
            issues.push_back({e.molecule.id,
                              "CAS annotation stereo is unknown (kept "
                              "explicit, never coerced)"});
        }
        if (ann.ambiguous) {
            issues.push_back(
                {e.molecule.id,
                 "CAS resolution was ambiguous (" +
                     std::to_string(ann.candidate_count) +
                     " candidates, explicit choice recorded)"});
        }
    }
    return issues;
}

std::vector<WorkbenchEntry> make_synthetic_workbench_entries() {
    auto curated = [](std::string id, std::string name, std::string smiles,
                      StereoStatus stereo, std::vector<Atom> atoms,
                      std::vector<Bond> bonds = {}) {
        Molecule m;
        m.id = std::move(id);
        m.name = std::move(name);
        m.smiles_hint = std::move(smiles);
        m.stereo = stereo;
        m.atoms = std::move(atoms);
        m.bonds = std::move(bonds);
        WorkbenchEntry e;
        e.molecule = std::move(m);
        e.source = "fixture:synthetic-workbench-v1";
        e.structure_text = e.molecule.smiles_hint;
        return e;
    };

    // Atoms and bonds mirror each entry's SMILES label so the starters are
    // single connected components (fragments=1) and encode/round-trip back
    // to the labelled structure instead of disconnected atoms.
    using BO = BondOrder;
    auto b = [](int from, int to, BondOrder order = BondOrder::Single) {
        return Bond{from, to, order, BondStereo::None};
    };
    return {
        curated("wb-sm-a", "Workbench SM A", "CC(=O)O", StereoStatus::Absent,
                {{"C", 0, false, {}}, {"C", 1, false, {}},
                 {"O", 2, false, {}}, {"O", 3, false, {}}},
                {b(0, 1), b(1, 2, BO::Double), b(1, 3)}),
        curated("wb-sm-b", "Workbench SM B (stereo specified)",
                "C[C@H](N)C(=O)O", StereoStatus::Specified,
                {{"C", 0, false, {}}, {"C", 1, true, {"@@"}}, {"N", 2, false, {}},
                 {"C", 3, false, {}}, {"O", 4, false, {}}, {"O", 5, false, {}}},
                {b(0, 1), b(1, 2), b(1, 3), b(3, 4, BO::Double), b(3, 5)}),
        curated("wb-intermediate", "Workbench Intermediate", "CC(=O)OC",
                StereoStatus::Unspecified,
                {{"C", 0, false, {}}, {"C", 1, false, {}}, {"O", 2, false, {}},
                 {"O", 3, false, {}}, {"C", 4, true, {}}},
                {b(0, 1), b(1, 2, BO::Double), b(1, 3), b(3, 4)}),
        curated("wb-target", "Workbench Target (stereo unknown)", "CC(C)OC(=O)C",
                StereoStatus::Unknown,
                {{"C", 0, false, {}}, {"C", 1, true, {}}, {"C", 2, false, {}},
                 {"O", 3, false, {}}, {"C", 4, false, {}}, {"O", 5, false, {}},
                 {"C", 6, false, {}}},
                {b(0, 1), b(1, 2), b(1, 3), b(3, 4), b(4, 5, BO::Double),
                 b(4, 6)}),
    };
}

std::string_view synthetic_workbench_provenance() noexcept {
    return kWorkbenchProvenance;
}

}  // namespace osp
