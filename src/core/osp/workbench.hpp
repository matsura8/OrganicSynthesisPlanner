// Organic Synthesis Planner - molecule workbench contract (OSP-APP-02).
// SPDX-License-Identifier: Apache-2.0
//
// The workbench is the editing surface that ties the molecule contract
// (core/osp/molecule.hpp) to structure codecs and to the Qt drawing workflow.
// It keeps every limitation explicit:
//  * the core does NOT parse SMILES/MOL/SDF itself; a structure string is
//    only accepted when a StructureCodec (the RDKit adapter when compiled,
//    or the dependency-free fixture codec for curated educational examples)
//    decodes it into the structured Atom/Bond/StereoStatus model;
//  * when no codec is available, decoding and encoding report
//    CodecUnavailable rather than guessing;
//  * validation reuses validate_molecules() so unknown stereo, mixtures and
//    unknown fragment counts stay visible;
//  * CAS annotations (OSP-APP-02) attach an explicitly selected LookupRecord
//    to an entry with its cached/source choice and full resolution
//    provenance visible (see CasAnnotation); ambiguity, mixtures, salts and
//    unknown stereo in the annotation stay visible via cas_summary() and
//    validate();
//  * the Qt GUI, the CLI verbs and the CTest checks all drive the same
//    Workbench methods below, so GUI actions are exercised through normal
//    app paths without requiring a display.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/cas.hpp"
#include "core/osp/molecule.hpp"

namespace osp {

// Result of a structure-string decode attempt. Failure reasons are explicit;
// an unavailable codec is never reported as a parse error.
enum class DecodeStatus : std::uint8_t {
    Ok,               // decoded into a structured molecule
    CodecUnavailable, // no structure codec wired in (core-only build)
    Unparsable,       // codec present but the string is invalid for it
    OutOfScope,       // decodable but outside the supported chemistry scope
};

[[nodiscard]] constexpr std::string_view to_string(DecodeStatus s) noexcept {
    switch (s) {
        case DecodeStatus::Ok:               return "ok";
        case DecodeStatus::CodecUnavailable: return "codec-unavailable";
        case DecodeStatus::Unparsable:       return "unparsable";
        case DecodeStatus::OutOfScope:       return "out-of-scope";
    }
    return "invalid";
}

// Supported structure languages the workbench accepts as input. The core
// itself never parses any of them; the codec decides.
enum class StructureFormat : std::uint8_t {
    Smiles,
    Mol,
    Sdf,
};

[[nodiscard]] constexpr std::string_view to_string(StructureFormat f) noexcept {
    switch (f) {
        case StructureFormat::Smiles: return "smiles";
        case StructureFormat::Mol:    return "mol";
        case StructureFormat::Sdf:    return "sdf";
    }
    return "invalid";
}

[[nodiscard]] inline std::optional<StructureFormat> parse_structure_format(
    std::string_view name) noexcept {
    if (name == "smiles") return StructureFormat::Smiles;
    if (name == "mol") return StructureFormat::Mol;
    if (name == "sdf") return StructureFormat::Sdf;
    return std::nullopt;
}

// Injected structure decoder. Returns nullopt plus a status when the string
// cannot be turned into a structured molecule. Implementations must fill
// `stereo`, bonds and mixture fields explicitly (Unknown is a valid, honest
// answer; mixtures report fragment counts, never flatten).
using StructureCodec =
    std::function<std::optional<Molecule>(std::string_view structure,
                                          StructureFormat format,
                                          DecodeStatus& status)>;

// Injected structure encoder (molecule -> validated string). Returns nullopt
// when the molecule cannot be represented in `format`; `detail` always
// explains why (codec-unavailable, out-of-allowlist, or unsupported feature).
using StructureEncoder =
    std::function<std::optional<std::string>(const Molecule& molecule,
                                             StructureFormat format,
                                             std::string& detail)>;

// A matched decode/encode pair plus its provenance label.
struct CodecSet {
    StructureCodec decode;
    StructureEncoder encode;
    std::string provenance;
};

// Dependency-free fixture codec for curated low-risk educational examples
// (ethanol-like, acetic-acid-like, alanine-fragment-like, E/Z alkenes,
// ethanol/ethane mixture, Na+/Cl- salt, dummy-atom unknown). Always available,
// even in core-only builds. Recognises only its allowlist; everything else is
// Unparsable (format supported, content not in scope) with an explicit detail.
[[nodiscard]] StructureCodec make_fixture_decoder();
[[nodiscard]] StructureEncoder make_fixture_encoder();
[[nodiscard]] CodecSet make_fixture_codec_set();
[[nodiscard]] std::string_view fixture_codec_provenance() noexcept;

// Fixture structure strings (synthetic, Apache-2.0). Tests, the GUI examples
// menu and the CLI help share these so the allowlist is defined once.
[[nodiscard]] std::vector<std::string> fixture_example_smiles();
[[nodiscard]] std::string fixture_mol_ethanol();
[[nodiscard]] std::string fixture_mol_chiral_specified();
[[nodiscard]] std::string fixture_mol_chiral_unspecified();
[[nodiscard]] std::string fixture_mol_mixture();
[[nodiscard]] std::string fixture_sdf_two_records();

// Deterministic 2D schematic layout for the Qt drawing canvas (core-only, no
// Qt types). Grid placement by atom index; stable across runs and platforms.
// This is a schematic connectivity view, not a chemical 2D depiction.
struct Vec2 {
    double x{0.0};
    double y{0.0};
};
[[nodiscard]] std::vector<Vec2> compute_layout(const Molecule& m);

// Outcome of an encode -> re-decode round trip. `stable()` requires the
// stereo summary, mixture flags, fragment counts and atom/bond counts to
// survive; the encoded text is kept for display.
struct RoundTripReport {
    bool encode_ok{false};
    bool decode_ok{false};
    bool stereo_stable{false};
    bool mixture_stable{false};
    bool atoms_stable{false};
    StereoStatus first_stereo{StereoStatus::Unknown};
    StereoStatus second_stereo{StereoStatus::Unknown};
    bool first_mixture{false};
    bool second_mixture{false};
    std::size_t first_fragments{0};
    std::size_t second_fragments{0};
    std::size_t first_atoms{0};
    std::size_t second_atoms{0};
    std::size_t first_bonds{0};
    std::size_t second_bonds{0};
    std::string encoded_text;
    std::string detail;
    [[nodiscard]] bool stable() const noexcept {
        return encode_ok && decode_ok && stereo_stable && mixture_stable &&
               atoms_stable;
    }
};

// One CAS annotation attached to a workbench entry (OSP-APP-02). The record
// is always an explicitly selected candidate (never auto-picked when the
// resolution was ambiguous); chosen_source/from_cache/candidate_count and
// the full resolution provenance keep the cached/source choice visible.
struct CasAnnotation {
    LookupRecord record;
    LookupSource chosen_source{LookupSource::SyntheticFixture};
    bool from_cache{false};
    bool ambiguous{false};
    std::size_t candidate_count{1};
    std::string resolution_provenance;
    std::string query;
};

// One workbench entry: a molecule under edit plus its provenance label.
// `source` states where the structure came from (e.g.
// "fixture:synthetic-workbench-v1" or "codec:rdkit-adapter"); it is never
// implied. `cas` is empty until the user explicitly attaches a CAS record.
struct WorkbenchEntry {
    Molecule molecule;
    std::string source;
    std::string structure_text;      // last raw input, kept for display
    std::optional<StructureFormat> format;  // nullopt == curated, not decoded
    std::optional<CasAnnotation> cas;
};

// A workbench session: the entries under edit and the codecs in force.
// Codecs are optional; without them every decode/encode attempt reports
// CodecUnavailable and curated/manual entries remain usable.
class Workbench {
  public:
    explicit Workbench(StructureCodec codec = nullptr)
        : codec_(std::move(codec)) {}
    Workbench(StructureCodec codec, StructureEncoder encoder,
              std::string codec_provenance)
        : codec_(std::move(codec)),
          encoder_(std::move(encoder)),
          codec_provenance_(std::move(codec_provenance)) {}
    explicit Workbench(const CodecSet& codecs)
        : codec_(codecs.decode),
          encoder_(codecs.encode),
          codec_provenance_(codecs.provenance) {}

    [[nodiscard]] bool codec_available() const noexcept {
        return static_cast<bool>(codec_);
    }
    [[nodiscard]] bool encoder_available() const noexcept {
        return static_cast<bool>(encoder_);
    }
    [[nodiscard]] const std::string& codec_provenance() const noexcept {
        return codec_provenance_;
    }
    void set_codecs(StructureCodec codec, StructureEncoder encoder,
                    std::string provenance) {
        codec_ = std::move(codec);
        encoder_ = std::move(encoder);
        codec_provenance_ = std::move(provenance);
    }

    // Adds a curated (already-structured) entry. The source label should be
    // non-empty: provenance is never implied (empty sources are flagged by
    // validate() rather than rejected here, so the GUI can show the issue).
    void add_curated(Molecule m, std::string source);

    // Adds an empty drawing canvas (no atoms, Absent stereo, single
    // fragment). The GUI's manual drawing workflow starts here.
    void add_empty(std::string id, std::string name, std::string source);

    // Attempts to decode `structure` with the injected codec and adds the
    // resulting entry. On failure nothing is added and the failure status is
    // returned so the UI can show why. Decoded molecules with empty ids get
    // a generated unique id (entry-N); names default to "Entry N".
    DecodeStatus add_from_structure(std::string_view structure,
                                    StructureFormat format,
                                    std::string source);

    // Re-decodes `structure` and replaces the entry at `index`, keeping its
    // id and name (identity is stable across edits). On failure the entry is
    // left unchanged and the failure status is returned.
    DecodeStatus update_from_structure(std::size_t index,
                                       std::string_view structure,
                                       StructureFormat format,
                                       std::string source);

    [[nodiscard]] const std::vector<WorkbenchEntry>& entries() const noexcept {
        return entries_;
    }
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

    // Editing workflow used by the Qt GUI, the CLI and the tests alike.
    // Out-of-range indices return false and change nothing.
    bool remove_entry(std::size_t index);
    void clear();
    bool duplicate_entry(std::size_t index, std::string new_id);
    bool rename_entry(std::size_t index, std::string new_name);
    bool reidentify_entry(std::size_t index, std::string new_id);
    [[nodiscard]] std::optional<std::size_t> find_by_id(
        std::string_view id) const;

    // Encodes one entry via the injected encoder. Without an encoder, or
    // when the molecule cannot be represented, returns nullopt with `detail`
    // explaining why.
    [[nodiscard]] std::optional<std::string> encode_entry(
        std::size_t index, StructureFormat format, std::string& detail) const;

    // Encodes one entry and immediately re-decodes the result, comparing
    // stereo, mixture and atom/bond counts. Never mutates the session.
    [[nodiscard]] RoundTripReport round_trip_entry(
        std::size_t index, StructureFormat format) const;

    // Manual drawing primitives. Each mutates the entry's molecule, clears
    // stale codec payloads, refreshes the stereo summary from explicit
    // annotations (infer_stereo_status) and, when bonds exist, refreshes the
    // fragment count from connectivity. Out-of-range targets return false.
    bool add_atom_to_entry(std::size_t index, std::string element,
                           int formal_charge = 0, bool is_aromatic = false);
    bool remove_atom_from_entry(std::size_t index, int atom_index);
    bool add_bond_to_entry(std::size_t index, int begin, int end,
                           BondOrder order,
                           BondStereo stereo = BondStereo::None);
    bool remove_bond_from_entry(std::size_t index, std::size_t bond_index);
    bool set_atom_stereo(std::size_t index, int atom_index, bool is_centre,
                         std::string configuration);
    bool set_bond_stereo(std::size_t index, std::size_t bond_index,
                         BondStereo stereo);
    bool set_atom_charge(std::size_t index, int atom_index, int charge);
    // Explicitly marks a bond-less drawing (salts, single-atom ions) as a
    // mixture with `fragment_count` fragments. Bond-less drawings otherwise
    // keep their existing fragment count so curated bond-less records stay
    // single-fragment.
    bool set_entry_mixture(std::size_t index, std::size_t fragment_count);

    // CAS annotation workflow (OSP-APP-02, same methods in GUI/CLI/tests).
    // Attaches an explicitly selected record; out-of-range indices return
    // false and change nothing. candidate_count is the total the resolver
    // returned (1 when unambiguous); ambiguous resolutions must pass
    // candidate_count > 1 so the explicit choice stays visible.
    bool attach_cas_record(std::size_t index, LookupRecord record,
                           LookupSource chosen_source, bool from_cache,
                           bool ambiguous, std::size_t candidate_count,
                           std::string resolution_provenance,
                           std::string query);
    bool clear_cas_annotation(std::size_t index);
    // Human-readable one-line summary for display: "no CAS annotation" when
    // empty, else the CAS, name, cached/source choice, confidence,
    // substance summary, ambiguity and query. Full provenance lives in the
    // annotation itself (see validate() for provenance gaps).
    [[nodiscard]] std::string cas_summary(std::size_t index) const;
    // Short source label for display: e.g. "synthetic-fixture (fixture)",
    // "local-cache (cached)", "dsstox (transport)", or "(none)".
    [[nodiscard]] std::string cas_source_label(std::size_t index) const;

    // Workbench-level validation: every molecule must pass the molecule
    // contract (validate_molecules), sources must be labelled, and ids must
    // be unique across the session. Issues keep the molecule contract's
    // unknown-stereo and mixture reporting intact. CAS annotations add:
    // every attached record must pass validate_lookup_record, the
    // resolution provenance must be non-empty, ambiguous annotations must
    // record candidate_count > 1, and mixture/salt/unknown-stereo in the
    // annotation is reported so it stays visible (never flattened).
    [[nodiscard]] std::vector<ValidationIssue> validate() const;

  private:
    StructureCodec codec_;
    StructureEncoder encoder_;
    std::string codec_provenance_ =
        "codec:unavailable (core-only build; structure decoding unavailable, "
        "codec-unavailable is reported instead of guessing)";
    std::vector<WorkbenchEntry> entries_;
    std::size_t next_generated_id_{1};

    void refresh_manual_entry(WorkbenchEntry& e);
    [[nodiscard]] bool id_in_use(std::string_view id) const;
    std::string generate_id();
};

// Curated synthetic workbench starter set (fixture data only, clearly
// labelled). Mirrors the molecule coverage of make_synthetic_dataset():
// specified / unspecified / absent / unknown stereo each appear once.
[[nodiscard]] std::vector<WorkbenchEntry> make_synthetic_workbench_entries();

// Provenance label for the synthetic workbench starter set.
[[nodiscard]] std::string_view synthetic_workbench_provenance() noexcept;

}  // namespace osp
