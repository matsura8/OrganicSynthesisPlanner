# Organic Synthesis Planner - reference mechanisms and the M1 benchmark set
# (OSP-MECH-01). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Benchmark reactions and what the textbooks say about them.

References come from the Strata chemistry search (LAN only, no credentials):
POST {"query": ..., "limit": N} to OSP_STRATA_SEARCH. Each expectation names
the query that finds its passage and the source it must come from; the
benchmark re-runs the query and records the citation (title, page, URL,
licence). Textbook text is CC BY-NC-SA: it is cited, never copied into OSP.

Expectations are the statements the texts make in words: orderings of
reactivity and the type of mechanism. Absolute barriers are not taken from
the search (its index splits tables, so the numbers are not retrievable).
"""
import json
import os
import urllib.request

SEARCH = os.environ.get("OSP_STRATA_SEARCH", "")

DMA, PHENOL, MEA = "CNC", "Oc1ccccc1", "CN"
NO2 = "[N+](=O)[O-]"

REACTIONS = {
    # id: (class, electrophile, partner)
    "sn2_me": ("n_alkyl", "CBr", DMA),
    "sn2_et": ("n_alkyl", "CCBr", DMA),
    "sn2_ipr": ("n_alkyl", "CC(C)Br", DMA),
    "sn2_neo": ("n_alkyl", "CC(C)(C)CBr", DMA),
    "wil_me": ("williamson", "CBr", PHENOL),
    "wil_et": ("williamson", "CCBr", PHENOL),
    "wil_ipr": ("williamson", "CC(C)Br", PHENOL),
    "snar_h": ("snar_cn", "Clc1ccccc1", DMA),
    "snar_m": ("snar_cn", f"Clc1cccc(c1){NO2}", DMA),
    "snar_o": ("snar_cn", f"Clc1ccccc1{NO2}", DMA),
    "snar_p": ("snar_cn", f"Clc1ccc(cc1){NO2}", DMA),
    "snar_op": ("snar_cn", f"Clc1ccc(cc1{NO2}){NO2}", DMA),
    "amide_ac": ("amide", "CC(=O)O", MEA),
    "amide_bz": ("amide", "OC(=O)c1ccccc1", MEA),
    "oa_h": ("suzuki", "Brc1ccccc1", None),
    "oa_ome": ("suzuki", "COc1ccc(Br)cc1", None),
    "oa_no2": ("suzuki", f"Brc1ccc(cc1){NO2}", None),
}

# kind "order": barrier(a) < barrier(b) for each pair.
# kind "mechanism": verdict starts with "concerted" or "stepwise".
EXPECT = [
    {"id": "sn2_sterics", "kind": "order",
     "pairs": [("sn2_me", "sn2_et"), ("sn2_et", "sn2_ipr"), ("sn2_et", "sn2_neo")],
     "claim": "SN2: methyl > primary > secondary; neopentyl strongly hindered",
     "query": "Steric Effects in the SN2 Reaction methyl primary secondary neopentyl",
     "source": "McMurry - Ch 11"},
    {"id": "wil_sterics", "kind": "order",
     "pairs": [("wil_me", "wil_et"), ("wil_et", "wil_ipr")],
     "claim": "Same steric order for phenoxide (Williamson is SN2)",
     "query": "Steric Effects in the SN2 Reaction methyl primary secondary neopentyl",
     "source": "McMurry - Ch 11"},
    {"id": "sn2_concerted", "kind": "mechanism", "reactions": ["sn2_me", "sn2_et", "wil_me"],
     "verdict": "concerted",
     "claim": "SN2 takes place in a single step, without intermediates",
     "query": "essential feature of the SN2 mechanism single step without intermediates",
     "source": "McMurry - Ch 11"},
    {"id": "snar_activation", "kind": "order",
     "pairs": [("snar_p", "snar_m"), ("snar_o", "snar_m"), ("snar_p", "snar_h"),
               ("snar_op", "snar_p")],
     "claim": "SNAr needs an ortho/para electron-withdrawing group; meta gives no help",
     "query": "nucleophilic aromatic substitution ortho para nitro meta no resonance stabilization",
     "source": "McMurry - Ch 16"},
    {"id": "snar_stepwise", "kind": "mechanism", "reactions": ["snar_p", "snar_op"],
     "verdict": "stepwise",
     "claim": "SNAr occurs in two steps through a resonance-stabilised anion intermediate",
     "query": "Mechanism of nucleophilic aromatic substitution two steps carbanion intermediate",
     "source": "McMurry - Ch 16"},
    {"id": "amide_tetrahedral", "kind": "mechanism", "reactions": ["amide_ac", "amide_bz"],
     "verdict": "stepwise",
     "claim": "Amide formation from an acid derivative goes through a tetrahedral intermediate",
     "query": "mechanism of amide formation nucleophilic acyl substitution tetrahedral intermediate",
     "source": "McMurry - Ch 21"},
    {"id": "oa_concerted", "kind": "mechanism", "reactions": ["oa_h", "oa_ome", "oa_no2"],
     "verdict": "concerted",
     "claim": "Oxidative addition of ArBr to Pd(0) is a concerted three-centre step",
     "query": "Suzuki coupling oxidative addition palladium mechanism",
     "source": None},   # not covered by the indexed textbooks (2026-12-01)
]


def search(query, limit=3, timeout=60):
    req = urllib.request.Request(SEARCH, data=json.dumps({"query": query, "limit": limit}).encode(),
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.load(r)


_CITED = {}


def cite(expect):
    """Re-run the expectation's query; return the first hit from the named
    source as a citation, or a note saying why there is none."""
    if expect["id"] not in _CITED:
        _CITED[expect["id"]] = _cite(expect)
    return _CITED[expect["id"]]


def _cite(expect):
    try:
        hits = search(expect["query"], limit=5)["chemistry_texts"]["hits"]
    except Exception as e:  # noqa: BLE001 - offline is reported, not fatal
        return {"status": "search unavailable", "error": f"{type(e).__name__}: {e}"[:200]}
    for h in hits:
        if expect["source"] and h["title"].startswith(expect["source"]):
            return {"status": "found", "title": h["title"], "pdf_page": h["pdf_page"],
                    "source_url": h["source_url"], "license": h["license"],
                    "semantic_score": round(h["semantic_score"], 3)}
    return {"status": "no reference in the knowledge base",
            "best_hit": hits[0]["title"] if hits else None}
