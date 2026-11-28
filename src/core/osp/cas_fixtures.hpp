// Organic Synthesis Planner - synthetic CAS lookup fixtures (milestone 2).
// SPDX-License-Identifier: Apache-2.0
//
// Every substance label, synonym and SMILES hint in this table is
// ILLUSTRATIVE SYNTHETIC DATA created for offline scaffolding and tests.
// The CAS *numbers* are real, well-known registry numbers so the checksum
// code is exercised against genuine check digits, but the labels attached
// to them are educational examples and must never be read as a live
// registry answer. No CAS Common Chemistry, PubChem or DSSTox access
// happens in this milestone.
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
//   * valid CAS numbers with distinct digit lengths (5-, 6- and 7-digit
//     totals) so segment-length handling is tested;
//   * records with MatchConfidence::Exact, NameMatch and Unknown so the
//     tri-state confidence is testable and never defaulted;
//   * two records sharing the synonym "synthetic solvent isomer mix" so
//     ambiguous lookups are testable;
//   * a preferred-name prefix pair ("Synthetic Solvent Alpha" /
//     "Synthetic Solvent Beta" share the prefix "Synthetic Solvent") so
//     deterministic prefix ordering and prefix ambiguity are testable;
//   * every record's source_ref contains "synthetic" and its provenance
//     states the data is synthetic, not a registry result.
[[nodiscard]] LookupTable make_synthetic_cas_lookup_table();

}  // namespace osp
