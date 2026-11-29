// Organic Synthesis Planner - synthetic CAS lookup fixtures (OSP-APP-02).
// SPDX-License-Identifier: Apache-2.0
//
// Every substance label, synonym and SMILES hint in this table is
// ILLUSTRATIVE SYNTHETIC DATA created for offline scaffolding and tests.
// The CAS *numbers* are real, well-known registry numbers (plus a few
// checksum-valid synthetic keys) so the checksum code is exercised against
// genuine check digits, but the labels attached to them are educational
// examples and must never be read as a live registry answer. Transports
// (DSSTox / PubChem / CAS Common Chemistry) stay offline behind test
// doubles; fixtures and the persistent local cache are the only offline
// sources.
#pragma once

#include <string>
#include <vector>

#include "core/osp/cas.hpp"

namespace osp {

// Provenance string shared by all synthetic CAS fixture records.
[[nodiscard]] std::string synthetic_cas_provenance();

// Builds the offline lookup table of explicitly labeled synthetic records.
//
// Coverage deliberately exercised by the fixture set:
//   * valid CAS numbers with distinct digit lengths (5- to 9-digit totals)
//     so segment-length handling is tested;
//   * records with MatchConfidence::Exact, NameMatch and Unknown so the
//     confidence states are testable and never defaulted;
//   * two records sharing the synonym "synthetic solvent isomer mix" so
//     ambiguous lookups are testable;
//   * a preferred-name prefix pair ("Synthetic Solvent Alpha" /
//     "Synthetic Solvent Beta" share the prefix "Synthetic Solvent") so
//     deterministic prefix ordering and prefix ambiguity are testable;
//   * a salt record (syn-cas-008, Na+/Cl- like, mixture with 2 fragments,
//     no separate component CAS) and a mixture record (syn-cas-009, 2
//     components with known CAS, not flattened) so salts/mixtures stay
//     visible and are never silently flattened;
//   * stereo coverage across Absent / Specified / Unspecified / Unknown so
//     unknown stereo stays a first-class value;
//   * every record's source_ref contains "synthetic" and its provenance
//     states the data is synthetic, not a registry result.
[[nodiscard]] LookupTable make_synthetic_cas_lookup_table();

}  // namespace osp
