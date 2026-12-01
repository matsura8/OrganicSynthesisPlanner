#!/usr/bin/env python3
# Organic Synthesis Planner - export the computed training table that
# assess.py fits its models on (OSP-RXN-02). SPDX-License-Identifier: Apache-2.0
"""Usage: export_table.py --data DIR --out training.json.gz

One record per reaction with complete descriptors: class, SMILES of the
electrophile, nucleophile and product, reported yield, split and every
descriptor. Reaction data: Open Reaction Database, CC BY-SA 4.0.
"""
import argparse
import gzip
import json
import math

from iterate import load_rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    rows = load_rows(args.data)
    out = []
    for r, d in rows:
        rec = {k: r[k] for k in ("cls", "el", "nu", "product", "yield", "split")}
        rec["ord_reaction_db_id"] = r["id"]
        rec["d"] = {k: (round(v, 6) if isinstance(v, float) and not math.isnan(v) else None)
                    for k, v in d.items()}
        out.append(rec)
    doc = {"what": "OSP-RXN-02 training table: GFN2-xTB and structure descriptors of "
                   "ORD reactions with reported yields",
           "source": "Open Reaction Database (ord-data), CC BY-SA 4.0",
           "high_yield_pct": 80.0, "reactions": out}
    with gzip.open(args.out, "wt", compresslevel=9) as f:
        json.dump(doc, f, separators=(",", ":"))
    print(f"wrote {len(out)} reactions to {args.out}")


if __name__ == "__main__":
    main()
