#!/usr/bin/env python3
# Organic Synthesis Planner - fit and score customisable yield models on the
# computed descriptors (OSP-RXN-02). SPDX-License-Identifier: Apache-2.0
"""Usage: iterate.py --data DIR model [model ...] [--final] [--log FILE]

A model is a Python file models/<name>.py defining:

  NAME      one-line description
  FEATURES  descriptor names (see features.GROUPS), or a callable
            FEATURES(cls) -> list for class-specific choices
  make()    returns an unfitted scikit-learn estimator with predict_proba
  SCOPE     "per_class" (one model per reaction class, default) or "pooled"
            (one model for all classes; features are standardised within
            each class first and a class indicator is added)
  transform(d, cls) -> dict   optional extra descriptors, added to d

Models are fitted on the train split and scored on the validation split;
with --cv K, scored by K-fold cross-validation (3 repeats, stratified) over
train+validation, the mode used to compare versions; with --final, fitted on
train+validation and scored once on the test split.
Target: high yield (>= 80 %). Metrics per class and their mean:
  auc        ROC AUC of the score for high yield versus the rest
  prec_top   share of high-yield reactions among the top third by score
             (the share in the whole split is the no-skill level)
  spearman   rank correlation of the score with the reported yield
"""
import argparse
import importlib.util
import json
import math
import os
import sys
import time

import numpy as np
from scipy.stats import spearmanr
from sklearn.metrics import roc_auc_score

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from classes import CLASSES, HIGH_YIELD  # noqa: E402
from compute import cache_path  # noqa: E402
from features import descriptors  # noqa: E402


def load_rows(data_dir):
    reactions = json.load(open(os.path.join(data_dir, "reactions.json")))["reactions"]
    cache = os.path.join(data_dir, "cache")
    memo = {}

    def load(smiles):
        if smiles not in memo:
            p = cache_path(cache, smiles)
            memo[smiles] = json.load(open(p)) if os.path.exists(p) else None
        return memo[smiles]

    rows = []
    for r in reactions:
        d = descriptors(r, load)
        if d.pop("_complete") == 1.0:
            rows.append((r, d))
    return rows


def load_model(name):
    path = os.path.join(HERE, "models", name + ".py")
    spec = importlib.util.spec_from_file_location("osp_rxn_model_" + name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def feature_list(mod, cls):
    f = mod.FEATURES
    return list(f(cls)) if callable(f) else list(f)


def matrix(rows, mod, cls):
    names = feature_list(mod, cls)
    X = []
    for r, d in rows:
        dd = dict(d)
        if hasattr(mod, "transform"):
            dd.update(mod.transform(dd, cls))
        X.append([dd.get(n, math.nan) for n in names])
    return np.array(X, dtype=float), names


def metrics(score, y_pct):
    y_pct = np.asarray(y_pct, dtype=float)
    hi = (y_pct >= HIGH_YIELD).astype(int)
    out = {"n": int(len(hi)), "base": float(hi.mean())}
    out["auc"] = float(roc_auc_score(hi, score)) if 0 < hi.sum() < len(hi) else math.nan
    k = max(1, len(score) // 3)
    top = np.argsort(-np.asarray(score))[:k]
    out["prec_top"] = float(hi[top].mean())
    out["spearman"] = float(spearmanr(score, y_pct).correlation)
    return out


def class_standardise(X, cls_of, stats=None):
    X = X.copy()
    stats = stats or {}
    for c in set(cls_of):
        idx = [i for i, k in enumerate(cls_of) if k == c]
        if c not in stats:
            mu = np.nanmean(X[idx], axis=0)
            sd = np.nanstd(X[idx], axis=0)
            stats[c] = (mu, np.where(sd > 0, sd, 1.0))
        mu, sd = stats[c]
        X[idx] = (X[idx] - mu) / sd
    return X, stats


def attach_sources(rows, db):
    """ORD source (patent or paper) of each reaction, for grouped CV."""
    import sqlite3
    con = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
    src = {}
    ids = [r["id"] for r, _ in rows]
    for i in range(0, len(ids), 500):
        chunk = ids[i:i + 500]
        q = "SELECT id, source FROM reactions WHERE id IN (%s)" % ",".join("?" * len(chunk))
        src.update(dict(con.execute(q, chunk).fetchall()))
    for r, _ in rows:
        r["source"] = src.get(r["id"]) or f"unknown-{r['id']}"


def evaluate_cv(mod, rows, k, repeats=3, grouped=False):
    """Mean metrics over repeated stratified K-fold CV on train+val. With
    grouped, reactions from the same ORD source (patent) stay in one fold."""
    from sklearn.model_selection import RepeatedStratifiedKFold, StratifiedGroupKFold
    pool = [x for x in rows if x[0]["split"] in ("train", "val")]
    acc = {c: [] for c in CLASSES}
    hi = np.array([r["yield"] >= HIGH_YIELD for r, _ in pool], dtype=int)
    strat = [f"{r['cls']}:{h}" for (r, _), h in zip(pool, hi)]
    if grouped:
        groups = [r["source"] for r, _ in pool]
        splits = []
        for rep in range(repeats):
            sgk = StratifiedGroupKFold(n_splits=k, shuffle=True, random_state=5 + rep)
            splits += list(sgk.split(np.zeros(len(pool)), strat, groups))
    else:
        rskf = RepeatedStratifiedKFold(n_splits=k, n_repeats=repeats, random_state=5)
        splits = list(rskf.split(np.zeros(len(pool)), strat))
    for fit_idx, ev_idx in splits:
        relabelled = [({**pool[i][0], "split": "train"}, pool[i][1]) for i in fit_idx] + \
                     [({**pool[i][0], "split": "val"}, pool[i][1]) for i in ev_idx]
        per, _ = evaluate(mod, relabelled)
        for c, m in per.items():
            acc[c].append(m)
    per = {}
    for c, ms in acc.items():
        per[c] = {key: float(np.nanmean([m[key] for m in ms])) for key in ("auc", "prec_top", "base", "spearman")}
        per[c]["n"] = int(sum(m["n"] for m in ms) / repeats)
        per[c]["auc_se"] = float(np.nanstd([m["auc"] for m in ms]) / math.sqrt(len(ms)))
    mean = {key: float(np.nanmean([per[c][key] for c in per])) for key in ("auc", "prec_top", "spearman", "base")}
    mean["auc_se"] = float(math.sqrt(sum(per[c]["auc_se"] ** 2 for c in per)) / len(per))
    return per, mean


def evaluate(mod, rows, final=False):
    fit_splits = {"train", "val"} if final else {"train"}
    eval_split = "test" if final else "val"
    per = {}
    scope = getattr(mod, "SCOPE", "per_class")
    classes = list(CLASSES)
    if scope == "pooled":
        tr = [x for x in rows if x[0]["split"] in fit_splits]
        ev = [x for x in rows if x[0]["split"] == eval_split]
        Xtr, _ = matrix(tr, mod, None)
        Xev, _ = matrix(ev, mod, None)
        ctr, cev = [r["cls"] for r, _ in tr], [r["cls"] for r, _ in ev]
        Xtr, st = class_standardise(Xtr, ctr)
        Xev, _ = class_standardise(Xev, cev, st)
        onehot = lambda cs: np.array([[float(c == k) for k in classes] for c in cs])  # noqa: E731
        Xtr, Xev = np.hstack([Xtr, onehot(ctr)]), np.hstack([Xev, onehot(cev)])
        ytr = np.array([r["yield"] >= HIGH_YIELD for r, _ in tr], dtype=int)
        model = mod.make().fit(Xtr, ytr)
        s = model.predict_proba(Xev)[:, 1]
        for c in classes:
            idx = [i for i, k in enumerate(cev) if k == c]
            per[c] = metrics(s[idx], [ev[i][0]["yield"] for i in idx])
    else:
        for c in classes:
            tr = [x for x in rows if x[0]["cls"] == c and x[0]["split"] in fit_splits]
            ev = [x for x in rows if x[0]["cls"] == c and x[0]["split"] == eval_split]
            Xtr, _ = matrix(tr, mod, c)
            Xev, _ = matrix(ev, mod, c)
            ytr = np.array([r["yield"] >= HIGH_YIELD for r, _ in tr], dtype=int)
            model = mod.make().fit(Xtr, ytr)
            s = model.predict_proba(Xev)[:, 1]
            per[c] = metrics(s, [r["yield"] for r, _ in ev])
    mean = {k: float(np.nanmean([per[c][k] for c in per])) for k in ("auc", "prec_top", "spearman", "base")}
    return per, mean


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("models", nargs="+")
    ap.add_argument("--final", action="store_true")
    ap.add_argument("--cv", type=int, default=0)
    ap.add_argument("--group-db", default=None,
                    help="ORD database: keep reactions of one source (patent) in one CV fold")
    ap.add_argument("--log", default=None)
    args = ap.parse_args()
    rows = load_rows(args.data)
    if args.group_db:
        attach_sources(rows, args.group_db)
        print(f"{len({r['source'] for r, _ in rows})} distinct sources")
    split_n = {s: sum(r["split"] == s for r, _ in rows) for s in ("train", "val", "test")}
    print(f"{len(rows)} reactions with complete descriptors {split_n}")
    for name in args.models:
        mod = load_model(name)
        if args.cv and not args.final:
            per, mean = evaluate_cv(mod, rows, args.cv, grouped=bool(args.group_db))
            tag = f"{args.cv}-fold {'source-grouped ' if args.group_db else ''}CV x3"
        else:
            per, mean = evaluate(mod, rows, final=args.final)
            tag = "TEST" if args.final else "val"
        print(f"\n[{name}] {mod.NAME}  ({tag})")
        print(f"  {'class':11s} {'n':>4s} {'auc':>6s} {'top1/3':>7s} {'base':>6s} {'rho':>6s}")
        for c, m in per.items():
            print(f"  {c:11s} {m['n']:4d} {m['auc']:6.3f} {m['prec_top']:7.3f} {m['base']:6.3f} {m['spearman']:6.3f}")
        se = f"  (AUC +/- {mean['auc_se']:.3f})" if "auc_se" in mean else ""
        print(f"  {'MEAN':11s} {'':4s} {mean['auc']:6.3f} {mean['prec_top']:7.3f} {mean['base']:6.3f} {mean['spearman']:6.3f}{se}")
        if args.log:
            with open(args.log, "a") as f:
                f.write(json.dumps({"time": time.strftime("%Y-%m-%d %H:%M"), "model": name,
                                    "desc": mod.NAME, "split": tag, "mean": mean,
                                    "per_class": per}) + "\n")


if __name__ == "__main__":
    main()
