// Organic Synthesis Planner - multi-step routes from ORD precedents
// (OSP-RXN-02).
// SPDX-License-Identifier: Apache-2.0
//
// Retrosynthesis over the ORD reaction database:
//
//  * Literature steps: reactions in ORD whose main product is exactly the
//    molecule (canonical SMILES); their reactants become the precursors.
//  * Template steps: for molecules ORD never makes, a small curated set of
//    retro-templates (amide coupling, Suzuki coupling, nitro reduction, SNAr,
//    reductive amination, ...) proposes disconnections with RDKit. Each
//    template carries the ORD evidence for its functional-group change
//    (reaction count, median yield) and is scored lower than a literature
//    step for the same molecule.
//  * A route stops at building blocks: molecules ORD uses as a reactant in at
//    least `building_block_min_uses` reactions (likely purchasable or easy to
//    make), or small molecules (few heavy atoms).
//
// The search is best-first over partial routes (cost = sum of -log step
// confidence plus a per-open-molecule estimate), bounded by depth, expansions
// and time. A route's score is the product of its step confidences - a
// ranking aid, not a probability of success. Literature routes are
// precedents, not guarantees; template steps are proposals.
#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "reactions/osp/reaction_db.hpp"

namespace osp {

struct RetroTemplateInfo {
    std::string id;       // "amide-acid"
    std::string name;     // "amide coupling (acid + amine)"
    std::string smarts;   // retro reaction SMARTS: product pattern >> precursors
    std::string change;   // forward change, e.g. "carboxylic acid -> amide"
    ChangeEvidence evidence;
};

// The curated retro-templates with their ORD evidence (one index scan each).
[[nodiscard]] std::vector<RetroTemplateInfo> retro_templates(const ReactionDb& db);

enum class RouteStepKind { Literature, Template };

struct RouteStep {
    RouteStepKind kind{RouteStepKind::Literature};
    std::string product;                  // canonical SMILES
    std::vector<std::string> precursors;  // canonical SMILES
    std::optional<ReactionRecord> precedent;  // literature step
    std::string template_id;              // template step
    std::string template_name;
    ChangeEvidence evidence;              // template step
    double confidence{0.0};               // 0..1 ranking weight
    int depth{1};                         // 1 = makes the target
};

struct StartingMaterial {
    std::string smiles;
    MoleculeUsage usage;  // ORD usage counts (0/0 when unknown)
    bool small{false};    // accepted because of its size
};

struct PrecedentRoute {
    std::vector<RouteStep> steps;  // synthesis order: deepest step first
    std::vector<StartingMaterial> starting_materials;
    std::vector<std::string> unsolved;  // open molecules (incomplete routes)
    double score{0.0};
    bool complete{false};
    int literature_steps{0};
    int template_steps{0};
    int longest_linear{0};
};

struct PrecedentRouteOptions {
    int max_depth{4};
    std::size_t max_routes{10};
    std::size_t max_expansions{600};
    std::int64_t building_block_min_uses{5};
    int small_molecule_heavy_atoms{6};
    std::size_t literature_per_molecule{6};
    bool use_templates{true};
    std::int64_t template_min_evidence{50};
    std::size_t template_outcomes{3};
    double time_limit_ms{30000.0};
};

struct PrecedentRouteResult {
    std::string target;  // canonical SMILES (or the input when RDKit is absent)
    bool target_parsed{false};
    std::optional<MoleculeUsage> target_usage;
    std::vector<PrecedentRoute> routes;  // complete first, best score first
    std::size_t expansions{0};
    std::size_t molecules_expanded{0};
    double milliseconds{0.0};
    bool templates_available{false};
    bool molecule_index{false};
    bool stopped_early{false};  // expansion/time limit or cancel
    std::string note;
};

[[nodiscard]] PrecedentRouteResult search_precedent_routes(
    const ReactionDb& db, std::string_view smiles, const PrecedentRouteOptions& options = {},
    const std::atomic<bool>* cancel = nullptr);

// Heavy (non-hydrogen) atoms in a SMILES string, without RDKit.
[[nodiscard]] int smiles_heavy_atom_count(std::string_view smiles) noexcept;

// Multi-line text of one route (CLI, clipboard).
[[nodiscard]] std::string format_precedent_route(const PrecedentRoute& route, std::size_t rank);

[[nodiscard]] std::string_view precedent_routes_provenance() noexcept;

}  // namespace osp
