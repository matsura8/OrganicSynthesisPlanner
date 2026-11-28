// Organic Synthesis Planner - molecule workbench contract (OSP-BUILD-02).
// SPDX-License-Identifier: Apache-2.0
//
// The workbench is the editing surface that ties the molecule contract
// (core/osp/molecule.hpp) to candidate structure sources. It keeps every
// limitation of the first-draft core explicit:
//  * the core does NOT parse SMILES/MOL/SDF itself; a structure string is
//    only accepted when a StructureCodec (an injected RDKit adapter in a
//    later milestone, or a curated fixture codec in tests) decodes it into
//    the structured Atom/StereoStatus model;
//  * when no codec is available, decoding reports CodecUnavailable rather
//    than guessing, and the molecule keeps StereoStatus::Unknown;
//  * validation reuses validate_molecules() so unknown stereo stays visible.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

// Injected structure decoder. Returns nullopt plus a status when the string
// cannot be turned into a structured molecule. Implementations must fill
// `stereo` explicitly (Unknown is a valid, honest answer).
using StructureCodec =
    std::function<std::optional<Molecule>(std::string_view structure,
                                          StructureFormat format,
                                          DecodeStatus& status)>;

// One workbench entry: a molecule under edit plus its provenance label.
// `source` states where the structure came from (e.g.
// "fixture:synthetic-workbench-v1" or "codec:rdkit-adapter"); it is never
// implied.
struct WorkbenchEntry {
    Molecule molecule;
    std::string source;
    std::string structure_text;      // last raw input, kept for display
    std::optional<StructureFormat> format;  // nullopt == curated, not decoded
};

// A workbench session: the entries under edit and the codec in force.
// The codec is optional; without it every decode attempt reports
// CodecUnavailable and curated entries remain usable.
class Workbench {
  public:
    explicit Workbench(StructureCodec codec = nullptr)
        : codec_(std::move(codec)) {}

    [[nodiscard]] bool codec_available() const noexcept {
        return static_cast<bool>(codec_);
    }

    // Adds a curated (already-structured) entry. The source label must be
    // non-empty: provenance is never implied.
    void add_curated(Molecule m, std::string source);

    // Attempts to decode `structure` with the injected codec and adds the
    // resulting entry. On failure nothing is added and the failure status is
    // returned so the UI can show why.
    DecodeStatus add_from_structure(std::string_view structure,
                                    StructureFormat format,
                                    std::string source);

    [[nodiscard]] const std::vector<WorkbenchEntry>& entries() const noexcept {
        return entries_;
    }
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

    // Workbench-level validation: every molecule must pass the molecule
    // contract (validate_molecules), sources must be labelled, and ids must
    // be unique across the session. Issues keep the molecule contract's
    // unknown-stereo reporting intact.
    [[nodiscard]] std::vector<ValidationIssue> validate() const;

  private:
    StructureCodec codec_;
    std::vector<WorkbenchEntry> entries_;
};

// Curated synthetic workbench starter set (fixture data only, clearly
// labelled). Mirrors the molecule coverage of make_synthetic_dataset():
// specified / unspecified / absent / unknown stereo each appear once.
[[nodiscard]] std::vector<WorkbenchEntry> make_synthetic_workbench_entries();

// Provenance label for the synthetic workbench starter set.
[[nodiscard]] std::string_view synthetic_workbench_provenance() noexcept;

}  // namespace osp
