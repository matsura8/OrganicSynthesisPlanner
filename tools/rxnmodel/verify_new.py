#!/usr/bin/env python3
# Organic Synthesis Planner - check the shipped model on ORD reactions that
# are not in the training table at all (OSP-RXN-02).
# SPDX-License-Identifier: Apache-2.0
"""Usage: verify_new.py --db ord_reactions.sqlite --table training.json.gz
                        --cache DIR [--per-class 150] [--seed 99] [--model NAME]

Samples fresh reactions per class (same filters and yield mix as the
training sample, excluding every reaction already in the table), computes
them with GFN2-xTB, fits the model on the whole table as assess.py does, and
reports the same metrics as iterate.py.
"""
import argparse
import gzip
import json
import os
import random
import sqlite3
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import numpy as np  # noqa: E402
from rdkit import Chem  # noqa: E402

import compute  # noqa: E402
from assess import DEFAULT_MODEL, fit_models  # noqa: E402
from classes import CLASSES, HIGH_YIELD, LOW_YIELD  # noqa: E402
from features import descriptors  # noqa: E402
from iterate import metrics  # noqa: E402
from select_reactions import assign_roles, mol_ok  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--db", required=True)
    ap.add_argument("--table", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--per-class", type=int, default=150)
    ap.add_argument("--seed", type=int, default=99)
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--workers", type=int, default=10)
    ap.add_argument("--xtb", default=os.environ.get("OSP_XTB", "xtb"))
    args = ap.parse_args()
    with gzip.open(args.table, "rt") as f:
        table = json.load(f)
    known = {r["ord_reaction_db_id"] for r in table["reactions"]}
    con = sqlite3.connect(f"file:{args.db}?mode=ro", uri=True)
    bits = {n: b for b, n in con.execute("SELECT bit, name FROM functional_groups")}
    rng = random.Random(args.seed)
    fresh = []
    for cls, spec in CLASSES.items():
        gain = sum(1 << bits[n] for n in spec["gain"])
        loss = sum(1 << bits[n] for n in spec["loss"])
        rows = con.execute("SELECT id, reactants, product, yield FROM reactions WHERE fg_gain=?"
                           " AND fg_loss=? AND yield IS NOT NULL AND yield <= 100",
                           (gain, loss)).fetchall()
        rng.shuffle(rows)
        want = {"high": int(args.per_class * 0.4), "mid": int(args.per_class * 0.2)}
        want["low"] = args.per_class - want["high"] - want["mid"]
        got = {k: 0 for k in want}
        for rid, reactants, product, y in rows:
            if rid in known:
                continue
            band = "high" if y >= HIGH_YIELD else "low" if y < LOW_YIELD else "mid"
            if got[band] >= want[band]:
                if all(got[k] >= want[k] for k in want):
                    break
                continue
            roles = assign_roles(reactants.split("."), spec)
            pm = Chem.MolFromSmiles(product)
            if roles is None or not mol_ok(pm) or "." in product:
                continue
            got[band] += 1
            fresh.append({"cls": cls, "el": roles[0], "nu": roles[1],
                          "product": Chem.MolToSmiles(pm), "yield": y})
        print(f"{cls:11s} fresh {sum(got.values())}", flush=True)
    smiles = set()
    for r in fresh:
        smiles.update([r["el"], r["nu"], r["product"]])
    smiles.update(Chem.MolToSmiles(Chem.MolFromSmiles(c["leaving"])) for c in CLASSES.values())
    compute.XTB = args.xtb
    os.makedirs(args.cache, exist_ok=True)
    from multiprocessing import Pool
    with Pool(args.workers) as pool:
        for _ in pool.imap_unordered(compute.compute, [(s, args.cache) for s in smiles]):
            pass

    def load(s):
        p = compute.cache_path(args.cache, s)
        return json.load(open(p)) if os.path.exists(p) else None

    mod, fitted = fit_models(table, args.model, list(CLASSES))
    print(f"\nshipped model {args.model} ({mod.NAME}) on fresh ORD reactions")
    print(f"  {'class':11s} {'n':>4s} {'auc':>6s} {'top1/3':>7s} {'base':>6s} {'rho':>6s}")
    allm = []
    for cls in CLASSES:
        model, names, _, _ = fitted[cls]
        X, ys = [], []
        for r in fresh:
            if r["cls"] != cls:
                continue
            d = descriptors(r, load)
            if d.pop("_complete") != 1.0:
                continue
            X.append([d.get(k, float("nan")) for k in names])
            ys.append(r["yield"])
        m = metrics(model.predict_proba(X)[:, 1], ys)
        allm.append(m)
        print(f"  {cls:11s} {m['n']:4d} {m['auc']:6.3f} {m['prec_top']:7.3f} {m['base']:6.3f} {m['spearman']:6.3f}")
    mean = {k: float(np.mean([m[k] for m in allm])) for k in ("auc", "prec_top", "base", "spearman")}
    print(f"  {'MEAN':11s} {'':4s} {mean['auc']:6.3f} {mean['prec_top']:7.3f} {mean['base']:6.3f} {mean['spearman']:6.3f}")


if __name__ == "__main__":
    main()
