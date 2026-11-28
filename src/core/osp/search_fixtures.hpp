// Organic Synthesis Planner - curated demo corpus, inventory and retrieval
// fixtures (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
//
// Every template, cost, energy, lead time and document record here is
// ILLUSTRATIVE SYNTHETIC data created for the bounded-search demo, with
// review references pointing at a synthetic demo template board. Nothing is
// a real reaction recommendation, price or literature result.
#pragma once

#include "core/osp/retrieval.hpp"
#include "core/osp/search.hpp"

namespace osp {

// Reviewed demo corpus over the first-draft synthetic molecules
// (mol-target, mol-intermediate, mol-sm-a, mol-sm-b). Two scope families:
// "acyl-transfer" and "c-c-bond". Includes one deliberately out-of-scope
// template and one route touching a caution reagent so the scope guard and
// the safer-reagents guard are both exercisable.
[[nodiscard]] TemplateCorpus make_demo_corpus();

// Matching demo inventory ("demo-inventory-v1"): mol-sm-a in stock,
// mol-sm-b orderable (cost known), mol-intermediate orderable (cost
// UNKNOWN on purpose), one molecule explicitly not-available.
[[nodiscard]] Inventory make_demo_inventory();

// Provenance labels (always state synthetic/reviewed demo data).
[[nodiscard]] std::string_view demo_corpus_provenance() noexcept;
[[nodiscard]] std::string_view demo_inventory_provenance() noexcept;

// Demo retrieval corpus: synthetic document records with explicit source
// and operation permission metadata (see retrieval.hpp).
[[nodiscard]] RetrievalIndex make_demo_retrieval_index();

}  // namespace osp
