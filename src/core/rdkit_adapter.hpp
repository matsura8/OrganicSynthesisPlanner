// Organic Synthesis Planner - RDKit structure-codec adapter (OSP-BUILD-02).
// SPDX-License-Identifier: Apache-2.0
//
// This is the seam between the workbench StructureCodec interface and the
// RDKit C++ library. It is compiled ONLY when OSP_WITH_RDKIT=ON and RDKit
// was found at configure time; the core stays dependency-free otherwise.
// The adapter never invents stereochemistry: RDKit's stereo perception
// result maps explicitly onto StereoStatus, and a molecule RDKit cannot
// classify reports Unknown.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "core/osp/workbench.hpp"

namespace osp {

// Builds a StructureCodec backed by RDKit. Returns nullopt when this binary
// was built without the RDKit adapter (OSP_WITH_RDKIT=OFF), so callers keep
// working offline and can report the gap explicitly.
[[nodiscard]] std::optional<StructureCodec> make_rdkit_codec();

// True when this build actually contains the RDKit adapter.
[[nodiscard]] bool rdkit_adapter_built() noexcept;

// Human-readable adapter provenance, e.g. "rdkit-adapter:compiled" or
// "rdkit-adapter:not-compiled (core-only build)".
[[nodiscard]] std::string_view rdkit_adapter_provenance() noexcept;

}  // namespace osp
