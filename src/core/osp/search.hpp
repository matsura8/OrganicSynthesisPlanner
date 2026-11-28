// Organic Synthesis Planner - bounded route-graph search (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
//
// Retrosynthetic search over a curated low-risk demo corpus of reviewed
// reaction templates. The planner expands backwards from the target: a
// template whose product side matches the current molecule decomposes it
// into its named reactants. Expansion is strictly bounded (depth, node
// budget, branching) so results are deterministic and cheap, and every
// molecule that is not already in stock must be covered by an explicit
// inventory record. The planner never invents chemistry: only the reviewed
// templates in the corpus may fire, and unknown values stay unknown.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/ranking.hpp"
#include "core/osp/route.hpp"

namespace osp {

// ---------- reviewed template corpus ----------

// One curated reaction template. Sides are ordered molecule-id multisets;
// the planner treats ids as opaque (no real chemistry is parsed).
// `scope` names the supported-chemistry family the template was reviewed
// under; a template outside the configured scope never fires.
struct Template {
    std::string id;
    std::string name;
    std::string scope;                 // supported-chemistry family id
    std::vector<std::string> product_side;   // consumed when the template fires
    std::vector<std::string> reactant_side;  // what the decomposition needs
    std::vector<std::string> reagent_ids;
    TriValue<double> energy_kj_per_mol;      // synthetic reviewed fixture value
    std::string review_ref;            // e.g. "review:demo-template-board-v1#T1"
};

// The curated demo corpus: templates plus the scope families they belong to.
struct TemplateCorpus {
    std::string name;                  // e.g. "demo-corpus-v1"
    std::string provenance;            // always states: synthetic/reviewed demo data
    std::vector<std::string> supported_scopes;  // families enabled for planning
    // Families the demo board reviewed but deliberately keeps unsupported
    // (e.g. photoredox): templates in these scopes never fire and the search
    // reports out-of-scope, but the corpus still validates cleanly.
    std::vector<std::string> unsupported_scopes;
    std::vector<Template> templates;

    [[nodiscard]] const Template* find_template(std::string_view id) const;
    [[nodiscard]] bool scope_supported(std::string_view scope) const;
    [[nodiscard]] bool scope_declared(std::string_view scope) const;
};

// Corpus integrity check: duplicate ids, empty sides, unknown reagent
// references (against `ds`), templates whose scope is not declared, and
// molecule ids that exist neither in `ds` nor (when supplied) in `inventory`.
// ---------- inventory ----------

// Stock status of a molecule for planning purposes.
enum class StockStatus : std::uint8_t {
    InStock,        // available from the curated inventory
    Orderable,      // procurable, but only with an explicit catalog record
    NotAvailable,   // explicitly not available: blocks a branch
    Unknown,        // no inventory record: never assumed available
};

[[nodiscard]] constexpr std::string_view to_string(StockStatus s) noexcept {
    switch (s) {
        case StockStatus::InStock:      return "in-stock";
        case StockStatus::Orderable:    return "orderable";
        case StockStatus::NotAvailable: return "not-available";
        case StockStatus::Unknown:      return "inventory-unknown";
    }
    return "invalid";
}

// One inventory line. Cost/lead-time are TriValue: missing stays unknown.
struct InventoryItem {
    std::string molecule_id;
    StockStatus status{StockStatus::Unknown};
    TriValue<double> cost_usd_per_mol;   // synthetic fixture value
    TriValue<double> lead_time_days;     // synthetic fixture value
    std::string source;                  // provenance label
};

struct Inventory {
    std::string name;                    // e.g. "demo-inventory-v1"
    std::string provenance;
    std::vector<InventoryItem> items;

    // Returns nullptr when there is NO record (caller reports
    // inventory-unknown; absence is never treated as in-stock).
    [[nodiscard]] const InventoryItem* find(std::string_view molecule_id) const;
};

// Corpus integrity check (declared after Inventory so the optional
// inventory pointer resolves): duplicate ids, empty sides, unknown reagent
// references (against `ds`), templates whose scope is not declared, and
// molecule ids that exist neither in `ds` nor (when supplied) in `inventory`.
[[nodiscard]] std::vector<ValidationIssue> validate_corpus(
    const TemplateCorpus& corpus, const Dataset& ds,
    const Inventory* inventory = nullptr);

// ---------- search bounds and results ----------

struct SearchBounds {
    int max_depth{4};              // retrosynthesis chain length cap
    int max_expansions{200};       // total template firings allowed
    int max_frontier{64};          // pending-molecule queue cap
    int max_routes{16};            // distinct complete routes retained
};

// Why a search stopped expanding. Explicit so gaps are reportable.
enum class SearchStop : std::uint8_t {
    Complete,          // every leaf resolved against inventory
    DepthLimit,        // a branch hit max_depth unresolved
    ExpansionBudget,   // template-firing budget exhausted
    FrontierLimit,     // frontier queue overflowed
    DeadEnd,           // no template fires and leaf not in stock
    NotAvailable,      // leaf explicitly not available
    OutOfScope,        // only matching templates were outside supported scope
};

[[nodiscard]] constexpr std::string_view to_string(SearchStop s) noexcept {
    switch (s) {
        case SearchStop::Complete:        return "complete";
        case SearchStop::DepthLimit:      return "depth-limit";
        case SearchStop::ExpansionBudget: return "expansion-budget";
        case SearchStop::FrontierLimit:   return "frontier-limit";
        case SearchStop::DeadEnd:         return "dead-end";
        case SearchStop::NotAvailable:    return "not-available";
        case SearchStop::OutOfScope:      return "out-of-scope";
    }
    return "invalid";
}

// One template firing inside a found route (the retrosynthesis chain,
// reported forward: reactants -> product).
struct SearchStep {
    std::string template_id;
    std::string template_name;
    std::string scope;
    std::string review_ref;
    std::string product_molecule_id;
    std::vector<std::string> reactant_molecule_ids;
    std::vector<std::string> reagent_ids;
    int depth{0};
};

// A leaf molecule that the search could not resolve, with the reason.
struct UnresolvedLeaf {
    std::string molecule_id;
    SearchStop reason{SearchStop::DeadEnd};
    int depth{0};
};

// One distinct complete (or partially complete) candidate route found by
// the search. `complete` is true only when every leaf is covered by an
// explicit in-stock/orderable inventory record.
struct SearchRoute {
    std::string id;                       // deterministic, e.g. "srch-0"
    std::string target_molecule_id;
    std::vector<SearchStep> steps;        // ordered by depth (last step first)
    std::vector<std::string> leaf_molecule_ids;  // deduplicated, sorted
    bool complete{false};
    std::vector<UnresolvedLeaf> unresolved;
    int max_depth_reached{0};
    // Aggregated facts reuse the first-draft TriValue semantics.
    RouteFacts facts;
};

struct SearchOptions {
    Objective primary{Objective::ReagentCost};  // ranking mode applied to results
    bool prefer_safer_reagents{false};          // the preserved safer-reagents guard
};

struct SearchReport {
    std::string target_molecule_id;
    SearchBounds bounds;
    int expansions_used{0};
    int templates_considered{0};
    bool bounds_hit{false};                     // any bound stopped the search
    std::vector<SearchStop> stop_reasons;       // deduplicated, in first-use order
    std::vector<SearchRoute> routes;            // distinct, ranked best-first
    bool ties_present{false};
    int filtered_out_count{0};                  // removed by the safer guard
    NoRouteReason empty_reason{NoRouteReason::None};
    std::string provenance;                     // corpus + inventory provenance
};

// Deterministic retrosynthesis search over the curated corpus.
// Guarantees:
//  * only templates inside `corpus.supported_scopes` may fire (supported
//    chemistry scope enforced throughout);
//  * a molecule already used as an intermediate on the current branch is
//    never re-expanded (cycle guard);
//  * leaves resolve only through explicit inventory records;
//  * routes that differ only by step order are deduplicated (distinct
//    routes = different template-id multisets);
//  * the safer-reagents guard, when on, excludes routes touching caution
//    or unknown-hazard reagents and counts the exclusions;
//  * ranking reuses rank_routes semantics: all four objectives computed,
//    unknowns last, deterministic tie-break, ties reported.
[[nodiscard]] SearchReport search_routes(const Dataset& ds,
                                         const TemplateCorpus& corpus,
                                         const Inventory& inventory,
                                         std::string_view target_molecule_id,
                                         const SearchBounds& bounds,
                                         const SearchOptions& options);

// Convenience: convert a found search route into the first-draft Route/Step
// representation so existing ranking/printing applies. Steps get generated
// ids "<template-id>@<n>". The returned dataset is a fresh minimal world
// containing only what the route needs (plus referenced reagents).
[[nodiscard]] Dataset dataset_for_search_route(const Dataset& base,
                                               const TemplateCorpus& corpus,
                                               const SearchRoute& route);

}  // namespace osp
