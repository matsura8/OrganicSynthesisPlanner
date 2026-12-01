#!/usr/bin/env python3
# Organic Synthesis Planner - rank the reactions two molecules can undergo by
# their computed chance of a high yield (OSP-RXN-02).
# SPDX-License-Identifier: Apache-2.0
"""Usage: assess.py "<reactant>.<reactant>[>><product>]" [--model NAME]
                    [--table training.json.gz] [--cache DIR] [--xtb PATH] [--json]

For every reaction class (amide coupling, Suzuki, SNAr C-N, Williamson,
N-alkylation) whose reacting sites match the reactants once, the class
template generates the product. Every molecule gets GFN2-xTB properties
(cached), the class model (fitted on the shipped training table of ORD
reactions with reported yields) gives the probability of a high yield
(>= 80 %), and the candidates are listed best first. With a product given,
only classes that form it are scored.

The probability is a ranking aid with modest power (test ROC AUC about 0.71,
see docs/REACTION-COMPUTE-MODEL.md), not a yield prediction.
"""
import argparse
import gzip
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from rdkit import Chem, RDLogger  # noqa: E402
from rdkit.Chem import AllChem  # noqa: E402

import compute  # noqa: E402
from classes import CLASSES, HIGH_YIELD, MAX_HEAVY_ATOMS  # noqa: E402
from features import descriptors  # noqa: E402
from iterate import feature_list, load_model  # noqa: E402

RDLogger.DisableLog("rdApp.*")
DEFAULT_MODEL = "v13_chem_v7gbm"
# Held-out test ROC AUC of the default model per class (docs/REACTION-COMPUTE-MODEL.md).
TEST_AUC = {"amide": 0.739, "suzuki": 0.713, "snar_cn": 0.747, "williamson": 0.745,
            "n_alkyl": 0.609}
SHOWN = [("dE_kj", "reaction energy (kJ/mol)"), ("gap", "LUMO(el) - HOMO(nu) (eV)"),
         ("fplus_el_rel", "site f+ / max f+ (electrophile)"),
         ("fminus_nu_rel", "site f- / max f- (nucleophile)"),
         ("el_xh", "other X-H groups, electrophile"), ("nu_xh", "other X-H groups, nucleophile")]


def find_table():
    for p in (os.path.join(HERE, "training.json.gz"),
              os.path.join(HERE, "..", "..", "data", "rxnmodel", "training.json.gz")):
        if os.path.exists(p):
            return os.path.abspath(p)
    return None


def canon(smiles):
    m = Chem.MolFromSmiles(smiles)
    return Chem.MolToSmiles(m) if m else None


def candidates(reactants, product=None):
    """(cls, el, nu, product) for every class whose sites match once."""
    out = []
    seen = set()
    mols = {s: Chem.MolFromSmiles(s) for s in reactants}
    for cls, spec in CLASSES.items():
        el_q, nu_q = Chem.MolFromSmarts(spec["el"]), Chem.MolFromSmarts(spec["nu"])
        rxn = AllChem.ReactionFromSmarts(spec["template"])
        for a in reactants:
            for b in reactants:
                if a == b and reactants.count(a) < 2:
                    continue
                ma, mb = mols[a], mols[b]
                if len(ma.GetSubstructMatches(el_q)) != 1 or len(mb.GetSubstructMatches(nu_q)) != 1:
                    continue
                for prods in rxn.RunReactants((ma, mb)):
                    p = prods[0]
                    try:
                        Chem.SanitizeMol(p)
                    except Exception:  # noqa: BLE001 - template produced nonsense
                        continue
                    ps = Chem.MolToSmiles(p)
                    if product and ps != product:
                        continue
                    key = (cls, a, b, ps)
                    if key not in seen:
                        seen.add(key)
                        out.append(key)
    return out


def fit_models(table, model_name, classes):
    mod = load_model(model_name)
    rows = table["reactions"]
    fitted = {}
    for cls in classes:
        names = feature_list(mod, cls)
        sub = [r for r in rows if r["cls"] == cls]
        X = [[(r["d"].get(n) if r["d"].get(n) is not None else math.nan) for n in names] for r in sub]
        y = [int(r["yield"] >= HIGH_YIELD) for r in sub]
        fitted[cls] = (mod.make().fit(X, y), names, sum(y) / len(y), len(y))
    return mod, fitted


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("reaction")
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--table", default=None)
    ap.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".cache", "osp", "rxnmodel"))
    ap.add_argument("--xtb", default=os.environ.get("OSP_XTB", "xtb"))
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    left, _, right = args.reaction.partition(">>")
    reactants = [canon(s) for s in left.split(".") if s.strip()]
    product = canon(right) if right.strip() else None
    if None in reactants or (right.strip() and product is None) or len(reactants) < 2:
        sys.exit("give at least two reactants as SMILES, e.g. 'CC(=O)O.NCc1ccccc1' "
                 "(optionally '>>product')")
    for s in reactants:
        if Chem.MolFromSmiles(s).GetNumHeavyAtoms() > MAX_HEAVY_ATOMS:
            print(f"note: {s} has more than {MAX_HEAVY_ATOMS} heavy atoms, beyond the "
                  "training range", file=sys.stderr)
    table_path = args.table or find_table()
    if not table_path:
        sys.exit("training table not found (training.json.gz)")
    with gzip.open(table_path, "rt") as f:
        table = json.load(f)

    cands = candidates(reactants, product)
    if not cands:
        msg = ("none of the five reaction classes (amide coupling, Suzuki, SNAr C-N, "
               "Williamson ether, N-alkylation) applies to these molecules"
               + (" or forms that product" if product else ""))
        print(json.dumps({"candidates": [], "note": msg}) if args.json else msg)
        return
    compute.XTB = args.xtb
    os.makedirs(args.cache, exist_ok=True)
    need = set()
    for cls, el, nu, p in cands:
        need.update([el, nu, p, canon(CLASSES[cls]["leaving"])])
    for s in sorted(need, key=len):
        smi, status = compute.compute((s, args.cache))
        if status not in ("ok", "cached"):
            print(f"xtb failed for {smi}: {status}", file=sys.stderr)

    def load(s):
        p = compute.cache_path(args.cache, s)
        return json.load(open(p)) if os.path.exists(p) else None

    mod, fitted = fit_models(table, args.model, sorted({c[0] for c in cands}))
    results = []
    for cls, el, nu, p in cands:
        d = descriptors({"cls": cls, "el": el, "nu": nu, "product": p}, load)
        res = {"class": cls, "label": CLASSES[cls]["label"], "electrophile": el,
               "nucleophile": nu, "product": p}
        if d.pop("_complete") != 1.0:
            res["error"] = "xtb results incomplete"
            results.append(res)
            continue
        model, names, base, n = fitted[cls]
        prob = float(model.predict_proba([[d.get(k, math.nan) for k in names]])[0][1])
        res.update({"p_high_yield": round(prob, 3), "class_base_rate": round(base, 3),
                    "class_examples": n, "class_test_auc": TEST_AUC.get(cls),
                    "descriptors": {k: (None if d.get(k) != d.get(k) else round(d[k], 3))
                                    for k, _ in SHOWN}})
        results.append(res)
    results.sort(key=lambda r: -r.get("p_high_yield", -1))
    if args.json:
        print(json.dumps({"model": args.model, "candidates": results}, indent=1))
        return
    print(f"{len(results)} candidate reaction(s), best first (model {args.model}: "
          f"{mod.NAME})")
    for i, r in enumerate(results, 1):
        print(f"\n{i}. {r['label']}")
        print(f"   {r['electrophile']} + {r['nucleophile']} -> {r['product']}")
        if "error" in r:
            print(f"   {r['error']}")
            continue
        print(f"   P(yield >= {HIGH_YIELD:.0f} %) = {r['p_high_yield']:.2f}   (class average "
              f"{r['class_base_rate']:.2f} over {r['class_examples']} ORD reactions; "
              f"model test AUC {r['class_test_auc']})")
        for k, label in SHOWN:
            v = r["descriptors"][k]
            print(f"   {label:34s} {'n/a' if v is None else v}")


if __name__ == "__main__":
    main()
