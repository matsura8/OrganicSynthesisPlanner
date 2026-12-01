#!/usr/bin/env python3
# Organic Synthesis Planner - sample yield-labelled reactions per class from
# the ORD reaction database and split them into train/validation/test
# (OSP-RXN-02). SPDX-License-Identifier: Apache-2.0
"""Usage: select_reactions.py --db ord_reactions.sqlite --out reactions.json
          [--per-class 320] [--seed 7]

Each kept reaction has exactly two reactants (one matching the class's
electrophile SMARTS once, the other its nucleophile SMARTS once), allowed
elements only, at most MAX_HEAVY_ATOMS heavy atoms per molecule, and a
reported yield. The sample is stratified by yield: 40 % high (>= 80 %),
20 % medium, 40 % low (< 50 %). The split is fixed by the seed.
"""
import argparse
import json
import random
import sqlite3

from rdkit import Chem, RDLogger

from classes import ALLOWED_ELEMENTS, CLASSES, HIGH_YIELD, LOW_YIELD, MAX_HEAVY_ATOMS

RDLogger.DisableLog("rdApp.*")


def mol_ok(m):
    return (m is not None and m.GetNumHeavyAtoms() <= MAX_HEAVY_ATOMS
            and all(a.GetSymbol() in ALLOWED_ELEMENTS for a in m.GetAtoms())
            and Chem.GetFormalCharge(m) == 0)


def assign_roles(reactants, spec):
    """(el_smiles, nu_smiles) when one reactant matches the electrophile once
    and the other the nucleophile once, else None."""
    if len(reactants) != 2:
        return None
    mols = [Chem.MolFromSmiles(s) for s in reactants]
    if not all(mol_ok(m) for m in mols):
        return None
    el_q, nu_q = Chem.MolFromSmarts(spec["el"]), Chem.MolFromSmarts(spec["nu"])
    for a, b in ((0, 1), (1, 0)):
        if (len(mols[a].GetSubstructMatches(el_q)) == 1 and
                len(mols[b].GetSubstructMatches(nu_q)) == 1 and
                not mols[a].HasSubstructMatch(nu_q)):
            return Chem.MolToSmiles(mols[a]), Chem.MolToSmiles(mols[b])
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--db", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--per-class", type=int, default=320)
    ap.add_argument("--seed", type=int, default=7)
    args = ap.parse_args()
    con = sqlite3.connect(f"file:{args.db}?mode=ro", uri=True)
    bits = {n: b for b, n in con.execute("SELECT bit, name FROM functional_groups")}
    rng = random.Random(args.seed)
    out = []
    for cls, spec in CLASSES.items():
        gain = sum(1 << bits[n] for n in spec["gain"])
        loss = sum(1 << bits[n] for n in spec["loss"])
        rows = con.execute(
            "SELECT id, reactants, product, yield, temp_c, agents FROM reactions"
            " WHERE fg_gain = ? AND fg_loss = ? AND yield IS NOT NULL AND yield <= 100",
            (gain, loss)).fetchall()
        rng.shuffle(rows)
        want = {"high": int(args.per_class * 0.4), "mid": int(args.per_class * 0.2)}
        want["low"] = args.per_class - want["high"] - want["mid"]
        got = {"high": [], "mid": [], "low": []}
        for rid, reactants, product, y, temp, agents in rows:
            band = "high" if y >= HIGH_YIELD else "low" if y < LOW_YIELD else "mid"
            if len(got[band]) >= want[band]:
                if all(len(got[k]) >= want[k] for k in want):
                    break
                continue
            roles = assign_roles(reactants.split("."), spec)
            pm = Chem.MolFromSmiles(product)
            if roles is None or not mol_ok(pm) or "." in product:
                continue
            got[band].append({"id": rid, "cls": cls, "el": roles[0], "nu": roles[1],
                              "product": Chem.MolToSmiles(pm), "yield": y, "temp_c": temp,
                              "agents": agents or ""})
        picked = got["high"] + got["mid"] + got["low"]
        rng.shuffle(picked)
        n = len(picked)
        for i, r in enumerate(picked):
            r["split"] = "train" if i < 0.6 * n else "val" if i < 0.8 * n else "test"
        print(f"{cls:11s} candidates {len(rows):6d}  kept high {len(got['high'])} "
              f"mid {len(got['mid'])} low {len(got['low'])}")
        out += picked
    with open(args.out, "w") as f:
        json.dump({"source": "ORD reaction database (CC BY-SA 4.0)", "seed": args.seed,
                   "reactions": out}, f, indent=1)
    print(f"wrote {len(out)} reactions to {args.out}")


if __name__ == "__main__":
    main()
