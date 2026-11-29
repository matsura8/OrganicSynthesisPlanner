// Organic Synthesis Planner - curated demo corpus / inventory / retrieval
// fixtures implementation (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
//
// SYNTHETIC demo data only: reviewed-template stand-ins over the
// first-draft synthetic molecules, an inventory with explicit unknowns,
// and permission-labelled synthetic evidence documents.
#include "core/osp/search_fixtures.hpp"

#include <utility>

namespace osp {

std::string_view demo_corpus_provenance() noexcept {
    return "demo-corpus-v1: reviewed synthetic demo templates "
           "(review board: demo-template-board-v1) - illustrative data, "
           "not real reaction recommendations";
}

std::string_view demo_inventory_provenance() noexcept {
    return "demo-inventory-v1: synthetic stock/price/lead-time fixtures, "
           "not real catalog data";
}

TemplateCorpus make_demo_corpus() {
    TemplateCorpus c;
    c.name = "demo-corpus-v1";
    c.provenance = std::string(demo_corpus_provenance());
    c.supported_scopes = {"acyl-transfer", "c-c-bond"};
    c.unsupported_scopes = {"photoredox"};  // reviewed, deliberately out of demo scope

    auto tri = [](double v) {
        TriValue<double> t;
        t.value = v;
        t.source = "fixture:demo-template-board-v1";
        return t;
    };
    auto unk = [] {
        TriValue<double> t;
        t.source = "fixture:demo-template-board-v1";
        return t;
    };

    // T1: mol-target <- mol-intermediate + mol-sm-b (acyl-transfer).
    c.templates.push_back({"tpl-T1", "Demo acylation to target", "acyl-transfer",
                           {"mol-target"}, {"mol-intermediate", "mol-sm-b"},
                           {"rg-cat-cheap"}, tri(42.0),
                           "review:demo-template-board-v1#T1"});
    // T2: mol-target <- mol-intermediate + mol-sm-b via a caution reagent
    // (c-c-bond family) - exercises the safer-reagents guard.
    c.templates.push_back({"tpl-T2", "Demo coupling to target (caution solvent)",
                           "c-c-bond", {"mol-target"},
                           {"mol-intermediate", "mol-sm-b"},
                           {"rg-solvent-caution"}, tri(88.0),
                           "review:demo-template-board-v1#T2"});
    // T3: mol-intermediate <- mol-sm-a (acyl-transfer).
    c.templates.push_back({"tpl-T3", "Demo esterification to intermediate",
                           "acyl-transfer", {"mol-intermediate"}, {"mol-sm-a"},
                           {"rg-cat-cheap"}, tri(15.5),
                           "review:demo-template-board-v1#T3"});
    // T4: mol-intermediate <- mol-sm-a, energy UNKNOWN on purpose.
    c.templates.push_back({"tpl-T4", "Demo alternative esterification (energy unknown)",
                           "acyl-transfer", {"mol-intermediate"}, {"mol-sm-a"},
                           {"rg-base-unknown-hazard"}, unk(),
                           "review:demo-template-board-v1#T4"});
    // T5: out-of-scope family - must never fire while scope is enforced.
    c.templates.push_back({"tpl-T5", "Demo photochemistry (out of demo scope)",
                           "photoredox", {"mol-target"}, {"mol-sm-a"},
                           {"rg-cat-cheap"}, tri(5.0),
                           "review:demo-template-board-v1#T5"});
    // T6: dead-end producer of mol-sm-b from an unobtainable molecule.
    c.templates.push_back({"tpl-T6", "Demo homologation to SM B (blocked feedstock)",
                           "c-c-bond", {"mol-sm-b"}, {"mol-blocked"},
                           {"rg-cat-cheap"}, tri(30.0),
                           "review:demo-template-board-v1#T6"});
    return c;
}

Inventory make_demo_inventory() {
    Inventory inv;
    inv.name = "demo-inventory-v1";
    inv.provenance = std::string(demo_inventory_provenance());
    auto tri = [](double v) {
        TriValue<double> t;
        t.value = v;
        t.source = "fixture:demo-inventory-v1";
        return t;
    };
    auto unk = [] {
        TriValue<double> t;
        t.source = "fixture:demo-inventory-v1";
        return t;
    };
    inv.items.push_back({"mol-sm-a", StockStatus::InStock, tri(1.20), tri(0.0),
                         "fixture:demo-inventory-v1"});
    inv.items.push_back({"mol-sm-b", StockStatus::Orderable, tri(3.75), tri(2.0),
                         "fixture:demo-inventory-v1"});
    // Explicit unknown cost on an orderable line: stays unknown, never 0.
    inv.items.push_back({"mol-intermediate", StockStatus::Orderable, unk(), tri(1.0),
                         "fixture:demo-inventory-v1"});
    inv.items.push_back({"mol-blocked", StockStatus::NotAvailable, unk(), unk(),
                         "fixture:demo-inventory-v1"});
    // mol-target deliberately has NO record: inventory-unknown.
    return inv;
}

RetrievalIndex make_demo_retrieval_index() {
    RetrievalIndex idx;
    idx.name = "demo-retrieval-v1";
    idx.provenance = std::string(demo_retrieval_provenance());

    // Permission table (synthetic terms references). OSP-APP-03 keeps this
    // legacy demo unversioned (no review/attribution enforcement) but opts
    // the two indexable sources into local retrieval so the pinned
    // baselines (3 indexed docs) hold under the index+retrieval gate.
    {
        SourcePermissions ord;
        ord.allow_index = true;
        ord.allow_display = true;
        ord.allow_quote = true;
        ord.terms_ref = "terms:demo-ord-cc-by-4.0";
        ord.allow_local_retrieval = true;
        idx.permissions.emplace_back("ord-snapshot-v1", std::move(ord));
        SourcePermissions lowe;
        lowe.allow_index = true;
        lowe.allow_display = true;
        lowe.allow_quote = false;
        lowe.terms_ref = "terms:demo-lowe-index-display-only";
        lowe.allow_local_retrieval = true;
        idx.permissions.emplace_back("lowe-v1", std::move(lowe));
        SourcePermissions restricted;
        restricted.allow_index = false;
        restricted.allow_display = false;
        restricted.allow_quote = false;
        restricted.terms_ref = "terms:demo-restricted-no-index";
        restricted.allow_local_retrieval = false;
        idx.permissions.emplace_back("restricted-lit-v1",
                                     std::move(restricted));
    }
    // "unknown-lit-v1" intentionally has NO permission record.

    idx.docs.push_back({"doc-ord-0", "ord-snapshot-v1",
                        "Demo esterification evidence record",
                        "Synthetic esterification of acetic acid derivative "
                        "with methanol under acid catalysis, demo yield 82 percent.",
                        "demo-citation: ORD synthetic record 0"});
    idx.docs.push_back({"doc-ord-1", "ord-snapshot-v1",
                        "Demo coupling evidence record",
                        "Synthetic coupling reaction forming the target ester, "
                        "demo conversion 91 percent.",
                        "demo-citation: ORD synthetic record 1"});
    idx.docs.push_back({"doc-lowe-0", "lowe-v1",
                        "Demo named-reaction note (no quoting permitted)",
                        "Demo acylation scope note covering activated esters.",
                        "demo-citation: Lowe synthetic note 0"});
    idx.docs.push_back({"doc-lit-0", "restricted-lit-v1",
                        "Restricted demo article (indexing denied)",
                        "Esterification under coupling conditions in restricted demo literature.",
                        "demo-citation: Restricted synthetic article 0"});
    idx.docs.push_back({"doc-unk-0", "unknown-lit-v1",
                        "Unknown-permission demo article",
                        "Esterification conditions from an unlicensed demo source.",
                        "demo-citation: Unknown synthetic article 0"});
    return idx;
}

}  // namespace osp
