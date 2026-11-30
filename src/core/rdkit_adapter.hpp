// Organic Synthesis Planner - RDKit structure-codec adapter (OSP-APP-01).
// SPDX-License-Identifier: Apache-2.0
//
// This is the seam between the workbench StructureCodec/StructureEncoder
// interfaces and the RDKit C++ library. The RDKit code path is compiled ONLY
// when OSP_WITH_RDKIT=ON and RDKit was found at configure time; the core
// stays dependency-free otherwise. The adapter never invents stereochemistry:
// RDKit's stereo perception maps explicitly onto StereoStatus (Absent /
// Specified / Unspecified / Unknown), mixtures report fragment counts, and a
// molecule RDKit cannot classify reports Unknown.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <optional>
#include <string>
#include <string_view>

#include "core/osp/workbench.hpp"

namespace osp {

// Builds a StructureCodec backed by RDKit (SMILES + MOL + SDF decoding with
// validated sanitisation, explicit stereo and mixture handling). Returns
// nullopt when this binary was built without the RDKit adapter
// (OSP_WITH_RDKIT=OFF), so callers keep working offline and can report the
// gap explicitly.
[[nodiscard]] std::optional<StructureCodec> make_rdkit_codec();

// Builds a StructureEncoder backed by RDKit (molecule -> validated SMILES /
// MOL / SDF). Returns nullopt when built without the RDKit adapter. The
// encoder rebuilds an RDKit molecule from explicit atoms/bonds/charges and
// stereo annotations, sanitises it, and serialises; anything it cannot
// represent fails with an explicit detail string, never a guess.
[[nodiscard]] std::optional<StructureEncoder> make_rdkit_encoder();

// Builds the matched RDKit decode/encode pair. Returns nullopt when built
// without the RDKit adapter.
[[nodiscard]] std::optional<CodecSet> make_rdkit_codec_set();

// True when this build actually contains the RDKit adapter.
[[nodiscard]] bool rdkit_adapter_built() noexcept;

// OSP-RXN-01: canonical SMILES (atom maps removed) and SMARTS match counts
// for reaction-database lookups. nullopt in core-only builds or when the
// SMILES does not parse; a SMARTS that does not parse counts as -1.
[[nodiscard]] std::optional<std::string> rdkit_canonical_smiles(std::string_view smiles);
[[nodiscard]] std::optional<std::vector<int>> rdkit_substructure_counts(
    std::string_view smiles, const std::vector<std::string>& smarts);

// OSP-RXN-02: apply a one-reactant reaction SMARTS (e.g. a retro-template
// "product pattern>>precursor.precursor") to a molecule. Each outcome is the
// sorted list of canonical SMILES of the products (ORD-compatible
// canonicalization); outcomes that fail sanitization are dropped and
// duplicates removed. nullopt in core-only builds, for an unparsable SMILES
// or SMARTS, or when the reaction does not have exactly one reactant template.
[[nodiscard]] std::optional<std::vector<std::vector<std::string>>> rdkit_run_reaction(
    std::string_view smiles, std::string_view reaction_smarts, std::size_t max_outcomes = 20);

// Human-readable adapter provenance, e.g. "rdkit-adapter:compiled ..." or
// "rdkit-adapter:not-compiled (core-only build)".
[[nodiscard]] std::string_view rdkit_adapter_provenance() noexcept;

}  // namespace osp
