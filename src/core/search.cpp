// Organic Synthesis Planner - bounded route-graph search implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/search.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace osp {

const Template* TemplateCorpus::find_template(std::string_view id) const {
    for (const auto& t : templates)
        if (t.id == id) return &t;
    return nullptr;
}

bool TemplateCorpus::scope_supported(std::string_view scope) const {
    for (const auto& s : supported_scopes)
        if (s == scope) return true;
    return false;
}

bool TemplateCorpus::scope_declared(std::string_view scope) const {
    return scope_supported(scope) ||
           std::find(unsupported_scopes.begin(), unsupported_scopes.end(),
                     std::string(scope)) != unsupported_scopes.end();
}

const InventoryItem* Inventory::find(std::string_view molecule_id) const {
    for (const auto& it : items)
        if (it.molecule_id == molecule_id) return &it;
    return nullptr;
}

std::vector<ValidationIssue> validate_corpus(const TemplateCorpus& corpus,
                                             const Dataset& ds,
                                             const Inventory* inventory) {
    std::vector<ValidationIssue> issues;
    auto issue = [&](std::string id, std::string msg) {
        issues.push_back({std::move(id), std::move(msg)});
    };
    std::set<std::string> seen;
    for (const auto& t : corpus.templates) {
        if (!seen.insert(t.id).second)
            issue(t.id, "duplicate template id");
        if (t.product_side.empty() || t.reactant_side.empty())
            issue(t.id, "template has an empty reactant or product side");
        if (t.scope.empty())
            issue(t.id, "template has no supported-chemistry scope");
        else if (!corpus.scope_declared(t.scope))
            issue(t.id, "template scope '" + t.scope +
                            "' is declared in neither supported_scopes nor "
                            "unsupported_scopes");
        if (t.review_ref.empty())
            issue(t.id, "template has no review reference");
        for (const auto& rid : t.reagent_ids)
            if (!ds.find_reagent(rid))
                issue(t.id, "unknown reagent id '" + rid + "'");
        // Molecule ids must exist as curated records in `ds`, or - when an
        // inventory is supplied - as inventory lines (procureable feedstocks
        // may legitimately have no reaction-world molecule record).
        auto known_mol = [&](std::string_view mid) {
            if (ds.find_molecule(mid)) return true;
            return inventory && inventory->find(mid) != nullptr;
        };
        for (const auto& mid : t.product_side)
            if (!ds.find_molecule(mid))
                issue(t.id, "unknown molecule id '" + mid + "' on product side");
        for (const auto& mid : t.reactant_side)
            if (!known_mol(mid))
                issue(t.id, "unknown molecule id '" + mid +
                                "' on reactant side (no molecule record and no "
                                "inventory line)");
    }
    if (corpus.provenance.find("synthetic") == std::string::npos &&
        corpus.provenance.find("reviewed") == std::string::npos)
        issue(corpus.name, "corpus provenance must state synthetic/reviewed demo data");
    return issues;
}

namespace {

// Canonical key for a route: the multiset of fired template ids. Two
// branches that fire the same templates in a different order are the same
// distinct route.
std::string route_key(const std::vector<SearchStep>& steps) {
    std::vector<std::string> ids;
    for (const auto& s : steps) ids.push_back(s.template_id);
    std::sort(ids.begin(), ids.end());
    std::string key;
    for (const auto& id : ids) { key += id; key += '+'; }
    return key;
}

// Shared search budget across one top-level firing and its descendants.
struct Budget {
    const TemplateCorpus& corpus;
    const Inventory& inventory;
    const SearchBounds& bounds;
    int expansions{0};
    int considered{0};
    bool expansion_budget_hit{false};
    std::vector<SearchStop>& stops;

    void note(SearchStop s) {
        if (std::find(stops.begin(), stops.end(), s) == stops.end())
            stops.push_back(s);
    }
};

// Recursively decompose `molecule_id` backwards. Enumerates ALL viable
// decompositions (each a fired-step chain plus its unresolved leaves) so
// distinct alternatives surface; first-wins deduplication downstream keeps
// determinism. `products_on_path` holds molecule ids already produced on
// this branch (cycle guard). Templates are tried in sorted-id order.
//
// Procurement semantics (documented, deterministic):
//  * depth 0 (the requested molecule itself) with an explicit
//    InStock/Orderable record is TERMINAL: procurement satisfies the
//    request outright, no template fires;
//  * a deeper reactant with an explicit InStock/Orderable record is a
//    procurement LEAF: it terminates this branch (the route buys it) and
//    its synthesis alternatives are NOT explored here, so a buyable
//    feedstock is never decomposed into an unavailable one;
//  * NotAvailable or no-record molecules must be synthesised or become
//    unresolved leaves; unknown cost stays unknown via the stock reagent.
void expand(Budget& bud, const std::string& molecule_id, int depth,
            std::set<std::string>& products_on_path,
            std::vector<std::pair<std::vector<SearchStep>,
                                  std::vector<UnresolvedLeaf>>>& out,
            int& max_depth) {
    max_depth = std::max(max_depth, depth);

    const InventoryItem* item = bud.inventory.find(molecule_id);
    const bool available =
        item && (item->status == StockStatus::InStock ||
                 item->status == StockStatus::Orderable);
    if (available && item->cost_usd_per_mol.known()) {
        out.push_back({{}, {}});
        return;
    }

    // Collect in-scope templates producing this molecule (deterministic).
    std::vector<const Template*> matches;
    bool saw_out_of_scope = false;
    for (const auto& t : bud.corpus.templates) {
        bool produces = false;
        for (const auto& p : t.product_side)
            if (p == molecule_id) { produces = true; break; }
        if (!produces) continue;
        ++bud.considered;
        if (!bud.corpus.scope_supported(t.scope)) {
            saw_out_of_scope = true;
            continue;
        }
        matches.push_back(&t);
    }
    std::sort(matches.begin(), matches.end(),
              [](const Template* a, const Template* b) { return a->id < b->id; });

    // Depth cap: unresolved at the cap is an explicit depth-limit leaf
    // (a procureable molecule falls back to buying instead).
    if (depth >= bud.bounds.max_depth) {
        if (available) {
            out.push_back({{}, {}});
            return;
        }
        bud.note(SearchStop::DepthLimit);
        out.push_back({{}, {{molecule_id, SearchStop::DepthLimit, depth}}});
        return;
    }

    if (matches.empty()) {
        if (available) {
            out.push_back({{}, {}});  // no producer: buy it, cost unknown
            return;
        }
        bud.note(saw_out_of_scope ? SearchStop::OutOfScope : SearchStop::DeadEnd);
        out.push_back({{}, {{molecule_id,
                             saw_out_of_scope ? SearchStop::OutOfScope
                                              : SearchStop::DeadEnd,
                             depth}}});
        return;
    }

    // Cycle guard: this molecule is already produced upstream on the path.
    // A procureable one falls back to buying; otherwise re-expansion
    // cannot terminate.
    if (products_on_path.count(molecule_id)) {
        if (available) {
            out.push_back({{}, {}});
            return;
        }
        bud.note(SearchStop::DeadEnd);
        out.push_back({{}, {{molecule_id, SearchStop::DeadEnd, depth}}});
        return;
    }

    products_on_path.insert(molecule_id);
    for (const Template* t : matches) {
        if (bud.expansions >= bud.bounds.max_expansions) {
            bud.expansion_budget_hit = true;
            bud.note(SearchStop::ExpansionBudget);
            break;
        }
        ++bud.expansions;

        SearchStep step;
        step.template_id = t->id;
        step.template_name = t->name;
        step.scope = t->scope;
        step.review_ref = t->review_ref;
        step.product_molecule_id = molecule_id;
        step.reactant_molecule_ids = t->reactant_side;
        step.reagent_ids = t->reagent_ids;
        step.depth = depth;

        // Decompose every reactant; combine across per-reactant
        // alternatives (bounded by the shared expansion budget).
        std::vector<std::pair<std::vector<SearchStep>,
                              std::vector<UnresolvedLeaf>>> combos;
        combos.push_back({{step}, {}});
        bool stopped = false;
        for (const auto& child_id : t->reactant_side) {
            if (stopped) break;
            std::vector<std::pair<std::vector<SearchStep>,
                                  std::vector<UnresolvedLeaf>>> child_opts;
            expand(bud, child_id, depth + 1, products_on_path, child_opts,
                   max_depth);
            if (child_opts.empty()) { stopped = true; break; }
            std::vector<std::pair<std::vector<SearchStep>,
                                  std::vector<UnresolvedLeaf>>> merged;
            for (const auto& base : combos) {
                for (const auto& opt : child_opts) {
                    auto next = base;
                    for (const auto& st2 : opt.first) next.first.push_back(st2);
                    for (const auto& lf : opt.second) next.second.push_back(lf);
                    merged.push_back(std::move(next));
                }
            }
            combos = std::move(merged);
            if (bud.expansion_budget_hit) { stopped = true; break; }
        }
        for (auto& c : combos) out.push_back(std::move(c));
    }
    if (out.empty() && available)
        out.push_back({{}, {}});
    products_on_path.erase(molecule_id);
}

}  // namespace

SearchReport search_routes(const Dataset& ds, const TemplateCorpus& corpus,
                           const Inventory& inventory,
                           std::string_view target_molecule_id,
                           const SearchBounds& bounds,
                           const SearchOptions& options) {
    SearchReport rep;
    rep.target_molecule_id = target_molecule_id;
    rep.bounds = bounds;
    rep.provenance = corpus.provenance + " | inventory: " + inventory.provenance;

    const Molecule* target = ds.find_molecule(target_molecule_id);
    if (!target) {
        rep.empty_reason = NoRouteReason::NoCandidateRoutes;
        return rep;
    }

    // A buyable target short-circuits to procurement (terminal leaf): no
    // template fires for it. Otherwise enumerate top-level templates.
    const InventoryItem* target_item = inventory.find(target_molecule_id);
    // Same price-aware predicate as expand(): a target short-circuits to
    // the zero-step procurement route only with an explicit PRICED
    // InStock/Orderable line; an unpriced target must be synthesised.
    const bool target_buyable =
        target_item && (target_item->status == StockStatus::InStock ||
                        target_item->status == StockStatus::Orderable) &&
        target_item->cost_usd_per_mol.known();

    std::map<std::string, SearchRoute> distinct;  // key -> first route

    // Direct procurement of the target itself is a zero-step route.
    // Synthesis alternatives are enumerated in addition (the expand()
    // root short-circuit only applies to reactants below the root).
    if (target_buyable) {
        SearchRoute buy;
        buy.target_molecule_id = std::string(target_molecule_id);
        buy.leaf_molecule_ids = {std::string(target_molecule_id)};
        buy.complete = true;
        distinct.emplace("BUY:" + std::string(target_molecule_id),
                         std::move(buy));
    }

    // Enumerate top-level templates producing the target, deterministic.
    std::vector<const Template*> tops;
    std::vector<SearchStop> stops;
    int considered = 0;
    {
        for (const auto& t : corpus.templates) {
            bool produces = false;
            for (const auto& p : t.product_side)
                if (p == target_molecule_id) { produces = true; break; }
            if (!produces) continue;
            ++considered;
            if (!corpus.scope_supported(t.scope)) {
                if (std::find(stops.begin(), stops.end(), SearchStop::OutOfScope)
                        == stops.end())
                    stops.push_back(SearchStop::OutOfScope);
                continue;
            }
            tops.push_back(&t);
        }
    }
    if (target_buyable) tops.clear();
    std::sort(tops.begin(), tops.end(),
              [](const Template* a, const Template* b) { return a->id < b->id; });

    // Each top-level firing gets its own bounded run so alternatives stay
    // distinct; the expansion budget is shared across the whole search.
    Budget shared_root{corpus, inventory, bounds, 0, 0, false, stops};
    int route_max_depth = 0;

    for (const Template* t : tops) {
        if (shared_root.expansions >= bounds.max_expansions) {
            shared_root.expansion_budget_hit = true;
            if (std::find(stops.begin(), stops.end(), SearchStop::ExpansionBudget)
                    == stops.end())
                stops.push_back(SearchStop::ExpansionBudget);
            break;
        }
        ++shared_root.expansions;

        SearchStep step;
        step.template_id = t->id;
        step.template_name = t->name;
        step.scope = t->scope;
        step.review_ref = t->review_ref;
        step.product_molecule_id = std::string(target_molecule_id);
        step.reactant_molecule_ids = t->reactant_side;
        step.reagent_ids = t->reagent_ids;
        step.depth = 0;

        std::set<std::string> products{std::string(target_molecule_id)};
        std::vector<std::pair<std::vector<SearchStep>,
                              std::vector<UnresolvedLeaf>>> opts;
        opts.push_back({{step}, {}});
        bool stopped = false;
        for (const auto& child_id : t->reactant_side) {
            if (stopped) break;
            std::vector<std::pair<std::vector<SearchStep>,
                                  std::vector<UnresolvedLeaf>>> child_opts;
            expand(shared_root, child_id, 1, products, child_opts,
                   route_max_depth);
            if (child_opts.empty()) { stopped = true; break; }
            std::vector<std::pair<std::vector<SearchStep>,
                                  std::vector<UnresolvedLeaf>>> merged;
            for (const auto& base : opts) {
                for (const auto& opt : child_opts) {
                    auto next = base;
                    for (const auto& st2 : opt.first) next.first.push_back(st2);
                    for (const auto& lf : opt.second) next.second.push_back(lf);
                    merged.push_back(std::move(next));
                }
            }
            opts = std::move(merged);
            if (shared_root.expansion_budget_hit) { stopped = true; break; }
        }

        for (auto& chain_leaves : opts) {
            SearchRoute route;
            route.target_molecule_id = std::string(target_molecule_id);
            route.steps = chain_leaves.first;
            route.max_depth_reached = route_max_depth;
            route.unresolved = chain_leaves.second;
            std::set<std::string> produced;
            for (const auto& s2 : route.steps) produced.insert(s2.product_molecule_id);
            std::set<std::string> leaf_set;
            for (const auto& s2 : route.steps)
                for (const auto& r : s2.reactant_molecule_ids)
                    if (!produced.count(r)) leaf_set.insert(r);
            route.leaf_molecule_ids.assign(leaf_set.begin(), leaf_set.end());
            route.complete = route.unresolved.empty();

            if (!route.complete &&
                std::any_of(route.unresolved.begin(), route.unresolved.end(),
                            [](const UnresolvedLeaf& leaf) {
                                return leaf.reason != SearchStop::DepthLimit;
                            })) continue;
            std::string key = route_key(route.steps);
            if (!distinct.count(key))
                distinct.emplace(std::move(key), std::move(route));
        }
        route_max_depth = 0;
    }

    rep.expansions_used = shared_root.expansions;
    rep.templates_considered = considered + shared_root.considered;
    rep.bounds_hit = !stops.empty();

    // Assign deterministic ids first (distinct map order: sorted key, so
    // stable), then decide the kept set.
    {
        int seq = 0;
        for (auto& [key, r] : distinct) r.id = "srch-" + std::to_string(seq++);
    }

    // Safer-reagents guard (preserved): exclude routes whose reagents flag
    // caution or unknown hazard, using the first-draft hazard vocabulary,
    // and count exclusions. Computed BEFORE the ranking dataset so the
    // dataset contains only kept routes and rank_routes' own filtered
    // accounting stays zero (no double counting).
    std::set<std::string> kept_ids;
    for (auto& [key, r] : distinct) {
        bool flagged = false;
        for (const auto& s2 : r.steps)
            for (const auto& rid : s2.reagent_ids) {
                const Reagent* re = ds.find_reagent(rid);
                if (!re || re->hazard == HazardStatus::ScreenedCaution ||
                    re->hazard == HazardStatus::Unknown)
                    flagged = true;
            }
        if (options.prefer_safer_reagents && flagged) {
            ++rep.filtered_out_count;
            continue;
        }
        kept_ids.insert(r.id);
    }

    // Build the ranking dataset from the KEPT routes only (search routes ->
    // first-draft Route/Step records plus stock procurement steps and
    // reagents), so the first-draft ranking engine applies unchanged.
    Dataset rank_ds;
    rank_ds.name = "search-ranking-v1";
    rank_ds.provenance = rep.provenance;
    rank_ds.molecules = ds.molecules;
    for (auto& [key, r] : distinct) {
        if (!kept_ids.count(r.id)) continue;
        Route rt;
        rt.id = r.id;
        rt.name = "Searched route " + r.id;
        rt.target_molecule_id = r.target_molecule_id;
        for (size_t i = 0; i < r.steps.size(); ++i) {
            const SearchStep& s = r.steps[i];
            const Template* t = corpus.find_template(s.template_id);
            Step gen;
            gen.id = r.id + "@" + s.template_id + "@" + std::to_string(i);
            gen.name = s.template_name;
            gen.reactant_ids = s.reactant_molecule_ids;
            gen.product_ids = {s.product_molecule_id};
            gen.reagent_ids = s.reagent_ids;
            gen.energy_kj_per_mol = t ? t->energy_kj_per_mol
                                      : TriValue<double>{{}, "fixture:unknown"};
            rt.step_ids.push_back(gen.id);
            rank_ds.steps.push_back(std::move(gen));
        }
        for (const auto& leaf : r.leaf_molecule_ids) {
            const InventoryItem* item = inventory.find(leaf);
            if (!item) continue;
            Step leaf_step;
            leaf_step.id = "stock@" + r.id + "@" + leaf;
            leaf_step.name = "Procure " + leaf;
            leaf_step.reactant_ids = {};
            leaf_step.product_ids = {leaf};
            leaf_step.energy_kj_per_mol = TriValue<double>{0.0, "procurement:outside-reaction-energy"};
            const std::string leaf_re = "stock-" + leaf;
            leaf_step.reagent_ids = {leaf_re};
            if (!rank_ds.find_reagent(leaf_re)) {
                Reagent re;
                re.id = leaf_re;
                re.name = "Stock " + leaf;
                if (item->cost_usd_per_mol.known()) {
                    re.cost_usd_per_mol.value = *item->cost_usd_per_mol.value;
                    re.cost_usd_per_mol.source = item->source;
                } else {
                    re.cost_usd_per_mol.source = item->source;
                }
                // Procurement line, not a chemistry reagent: hazard record
                // is a handled-materials statement, kept explicit.
                re.hazard = HazardStatus::ScreenedSafer;
                rank_ds.reagents.push_back(std::move(re));
            }
            rt.step_ids.push_back(leaf_step.id);
            rank_ds.steps.push_back(std::move(leaf_step));
        }
        for (const auto& s : r.steps)
            for (const auto& rid : s.reagent_ids)
                if (!rank_ds.find_reagent(rid))
                    if (const Reagent* re = ds.find_reagent(rid))
                        rank_ds.reagents.push_back(*re);
        rank_ds.routes.push_back(std::move(rt));
    }

    std::vector<SearchRoute> kept;
    for (auto& [key, r] : distinct)
        if (kept_ids.count(r.id)) kept.push_back(std::move(r));

    // Final ordering: rank the kept routes under the selected objective
    // (guard already applied, so filter off here).
    RankingRequest req;
    req.primary = options.primary;
    req.prefer_safer_reagents = false;
    RankingResult rr = rank_routes(rank_ds, target_molecule_id, req);
    std::vector<RankedRoute> rr_kept;
    for (const auto& ranked : rr.ranked)
        if (kept_ids.count(ranked.route_id)) rr_kept.push_back(ranked);
    rr.ranked = std::move(rr_kept);
    rep.ties_present = rr.ties_present;

    std::map<std::string, SearchRoute*> by_id;
    for (auto& r : kept) by_id[r.id] = &r;
    for (const auto& ranked : rr.ranked) {
        auto it = by_id.find(ranked.route_id);
        if (it == by_id.end()) continue;
        SearchRoute out = *it->second;
        out.facts = ranked.facts;
        rep.routes.push_back(std::move(out));
    }

    if (static_cast<int>(rep.routes.size()) > bounds.max_routes) {
        rep.bounds_hit = true;
        if (std::find(stops.begin(), stops.end(), SearchStop::FrontierLimit)
                == stops.end())
            stops.push_back(SearchStop::FrontierLimit);
        rep.routes.resize(static_cast<size_t>(bounds.max_routes));
    }

    rep.stop_reasons = stops;
    if (rep.routes.empty()) {
        rep.empty_reason = (rep.filtered_out_count > 0)
                               ? NoRouteReason::FilteredOut
                               : NoRouteReason::NoCandidateRoutes;
    }
    return rep;
}

Dataset dataset_for_search_route(const Dataset& base, const TemplateCorpus& corpus,
                                 const SearchRoute& route) {
    Dataset ds;
    ds.name = "search-route-" + route.id;
    ds.provenance = corpus.provenance;
    std::set<std::string> used_mols;
    for (const auto& s : route.steps) {
        used_mols.insert(s.product_molecule_id);
        for (const auto& r : s.reactant_molecule_ids) used_mols.insert(r);
    }
    for (const auto& m : base.molecules)
        if (used_mols.count(m.id)) {
            ds.molecules.push_back(m);
            used_mols.erase(m.id);
        }
    // Inventory-only leaves (no curated molecule record) get a clearly
    // labelled placeholder molecule so the converted dataset validates;
    // the placeholder is a data-model record, not a chemistry claim.
    for (const auto& mid : used_mols) {
        Molecule ph;
        ph.id = mid;
        ph.name = "Inventory-only molecule " + mid + " (placeholder record)";
        ph.stereo = StereoStatus::Unknown;  // never assumed
        ds.molecules.push_back(std::move(ph));
    }
    int n = 0;
    for (const auto& s : route.steps) {
        const Template* t = corpus.find_template(s.template_id);
        Step gen;
        gen.id = s.template_id + "@" + std::to_string(n++);
        gen.name = s.template_name;
        gen.reactant_ids = s.reactant_molecule_ids;
        gen.product_ids = {s.product_molecule_id};
        gen.reagent_ids = s.reagent_ids;
        gen.energy_kj_per_mol = t ? t->energy_kj_per_mol
                                  : TriValue<double>{{}, "fixture:unknown"};
        for (const auto& rid : s.reagent_ids)
            if (const Reagent* re = base.find_reagent(rid))
                if (!ds.find_reagent(rid)) ds.reagents.push_back(*re);
        ds.steps.push_back(std::move(gen));
    }
    Route rt;
    rt.id = route.id;
    rt.name = "Searched route " + route.id;
    rt.target_molecule_id = route.target_molecule_id;
    for (const auto& s : ds.steps) rt.step_ids.push_back(s.id);
    ds.routes.push_back(std::move(rt));
    return ds;
}

}  // namespace osp
