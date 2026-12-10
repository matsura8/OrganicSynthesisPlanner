# Organic Synthesis Planner - milestone progress report from the results
# store (OSP-LEARN-06). See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Builds one Markdown report (and the same data as JSON) from a frozen
snapshot of the results store plus optional result files.

  python progress.py --db osp-results.sqlite --version stage1-v1 --out report \
      [--level m06-2x/tzvpd] [--ord-checks ord.jsonl] [--yield-preds preds.jsonl] \
      [--spotchecks spot.jsonl] [--prospective set.csv] [--budget budget.json] \
      [--usage usage.jsonl]

Sections, in order:
  1 calibration error per family and level (plain and corrected)
  2 blind held-out error, with the abstention rate
  3 accuracy against cost per family
  4 solvent spread: computed against measured, per level (incl. cluster-continuum)
  5 molecule shortening (runs of kind "truncation", when present)
  6 size transfer
  7 ORD checks and uncertainty against yield
  8 prospective set (hash and size; scores when present)
  9 reproducibility (spot checks)
 10 compute used against estimate (budget and usage files)

A section without data says so instead of being left out. The store is
copied to <out>.snapshot.sqlite first and everything is read from the copy;
the report records the copy's SHA-256 and the correction version used.

Optional input formats (one JSON object per line):
  --ord-checks   {"verdict": "fail"|"consistent", "product": "main"|"listed"|"absent", "family": ...}
  --yield-preds  {"sigma": .., "correct": 0/1, "score": .., "outcome": 0/1}
  --spotchecks   spotcheck.py output lines ({"ok": true|false, ...})
  --usage        {"stage": "1", "su": 1234.5}
  --budget       {"stages": [{"stage": "1", "name": "...", "estimate": 50000}, ...]}
  --prospective  any file; hashed, rows counted"""
import argparse
import datetime
import hashlib
import json
import os
import shutil
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import sizetransfer  # noqa: E402
import store         # noqa: E402
import uncertainty   # noqa: E402


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def jsonl(path):
    if not path:
        return None
    with open(path, encoding="utf-8") as f:
        return [json.loads(ln) for ln in f if ln.strip()]


# Short optsens keys keep the optimisation functional; show it in reports.
LEVEL_LABELS = {"def2-tzvp": "wb97x-d3bj/def2-tzvp", "def2-tzvpd": "wb97x-d3bj/def2-tzvpd"}


def label(level):
    base, sep, cc = level.partition("+")
    return LEVEL_LABELS.get(base, base) + (sep + cc if sep else "")


def mae(xs):
    return round(statistics.fmean(abs(x) for x in xs), 2) if xs else None


def mse(xs):
    return round(statistics.fmean(xs), 2) if xs else None


# ---------------------------------------------------------------- sections
def calibration(db, version):
    rows = [dict(r) for r in db.execute(
        """SELECT r.level, m.family, m.reaction_id, m.solvent, r.barrier_kj - m.dg_kj AS err
           FROM runs r JOIN measured m ON m.reaction_id = r.reaction_id
           WHERE r.verified = 1 AND r.barrier_kj IS NOT NULL AND m.role = 'calibration'""")]
    by = {}
    for r in rows:
        by.setdefault((r["family"], r["level"]), []).append(r["err"])
    table = [{"family": f, "level": label(lv), "n": len(e), "mae_kj": mae(e), "mse_kj": mse(e)}
             for (f, lv), e in sorted(by.items(), key=lambda kv: (kv[0][0] or "", mae(kv[1])))]
    corrected = None
    if version:
        row = db.execute("SELECT level, model, n_points, data_sha1, frozen FROM corrections WHERE version=?",
                         (version,)).fetchone()
        if row:
            m = json.loads(row["model"])
            corrected = {"version": version, "level": row["level"], "frozen": bool(row["frozen"]),
                         "n": row["n_points"], "data_sha1": row["data_sha1"],
                         "plain_mae_kj": m.get("plain_mae_kj"), "loo_corrected_mae_kj": m.get("loo_mae_kj")}
    return {"table": table, "correction": corrected}


def heldout(db, level, version):
    rep = store.report(db, level, version) if level else []
    held = [r for r in rep if r["role"] in ("heldout_within", "heldout_family")]
    out = {"level": level, "n": len(held)}
    if not held:
        return out
    abstain = [r for r in held if store.select_level(
        db, _family(db, r["reaction"]), _solvent(db, r["reaction"]))["decision"] == "abstain"]
    out.update(plain_mae_kj=mae([r["plain_err"] for r in held]),
               corrected_mae_kj=mae([r["corrected_err"] for r in held if "corrected_err" in r]) if version else None,
               abstained=len(abstain), abstention_rate=round(len(abstain) / len(held), 2),
               rows=held)
    return out


def _family(db, rid):
    r = db.execute("SELECT family FROM measured WHERE reaction_id=?", (rid,)).fetchone()
    return r["family"] if r else None


def _solvent(db, rid):
    r = db.execute("SELECT solvent FROM measured WHERE reaction_id=?", (rid,)).fetchone()
    return r["solvent"] if r else None


def cost_curve(db):
    """Per family and level: calibration MAE against the level's relative cost
    (store.LEVEL_COST, one scale for all levels). Mean measured seconds are shown
    beside it where runs carry them; they cover whole TS searches, so they are
    not on the same scale as single points at fixed geometry."""
    rows = [dict(r) for r in db.execute(
        """SELECT m.family, r.level, r.barrier_kj - m.dg_kj AS err, r.seconds
           FROM runs r JOIN measured m ON m.reaction_id = r.reaction_id
           WHERE r.verified = 1 AND r.barrier_kj IS NOT NULL AND m.role = 'calibration'""")]
    by = {}
    for r in rows:
        by.setdefault((r["family"], r["level"]), []).append(r)
    out = []
    for (fam, lv), rs in by.items():
        secs = [r["seconds"] for r in rs if r["seconds"]]
        out.append({"family": fam, "level": label(lv), "n": len(rs), "mae_kj": mae([r["err"] for r in rs]),
                    "relative_cost": store.level_cost(lv),
                    "measured_s": round(statistics.fmean(secs)) if secs else None})
    return sorted(out, key=lambda r: (r["family"] or "", r["relative_cost"]))


def solvent_spread(db):
    """For families measured in several solvents: computed spread
    (max - min barrier over solvents) against the measured spread, per level."""
    rows = [dict(r) for r in db.execute(
        """SELECT m.family, m.solvent, m.dg_kj, r.level, MIN(r.barrier_kj) AS b
           FROM runs r JOIN measured m ON m.reaction_id = r.reaction_id
           WHERE r.verified = 1 AND r.barrier_kj IS NOT NULL AND m.role = 'calibration'
           GROUP BY m.reaction_id, r.level""")]
    by = {}
    for r in rows:
        by.setdefault((r["family"], r["level"]), {})[r["solvent"]] = (r["b"], r["dg_kj"])
    out = []
    for (fam, lv), sv in sorted(by.items(), key=lambda kv: (kv[0][0] or "", kv[0][1])):
        if len(sv) < 2:
            continue
        b = [v[0] for v in sv.values()]
        m = [v[1] for v in sv.values()]
        out.append({"family": fam, "level": label(lv), "solvents": sorted(sv), "computed_spread_kj": round(max(b) - min(b), 1),
                    "measured_spread_kj": round(max(m) - min(m), 1),
                    "ratio": round((max(b) - min(b)) / (max(m) - min(m)), 2) if max(m) > min(m) else None})
    return out


def shortening(db):
    rows = [dict(r) for r in db.execute(
        "SELECT reaction_id, extra FROM runs WHERE kind = 'truncation' AND extra IS NOT NULL")]
    errs = []
    for r in rows:
        e = json.loads(r["extra"]).get("delta_kj")
        if e is not None:
            errs.append(e)
    if not errs:
        return {"n": 0}
    return {"n": len(errs), "mae_kj": mae(errs), "max_abs_kj": round(max(abs(e) for e in errs), 2),
            "within_1kj": sum(1 for e in errs if abs(e) <= 1.0)}


def size_transfer(db, level, version, calib_mae):
    if not (level and version and calib_mae):
        return {"n": 0}
    rows = []
    for r in store.report(db, level, version):
        if r["role"] not in ("heldout_within", "heldout_family"):
            continue
        g = db.execute("SELECT symbols FROM ts_geometries WHERE reaction_id=? LIMIT 1", (r["reaction"],)).fetchone()
        if g:
            rows.append({"heavy": sizetransfer.heavy_atoms(symbols=json.loads(g["symbols"])),
                         "measured": r["measured"], "plain": r["plain"], "corrected": r.get("corrected")})
    if len(rows) < 3:
        return {"n": len(rows)}
    return {"n": len(rows), "plain": sizetransfer.evaluate(rows, calib_mae, key="plain"),
            "corrected": sizetransfer.evaluate(rows, calib_mae, key="corrected")}


def ord_section(checks, preds):
    out = {}
    if checks:
        v = [c.get("verdict") for c in checks if c.get("verdict")]
        p = [c.get("product") for c in checks if c.get("product")]
        out["condition_cap"] = {"n": len(v), "fail": v.count("fail"), "consistent": v.count("consistent")}
        out["product"] = {"n": len(p), "main": p.count("main"), "listed": p.count("listed"), "absent": p.count("absent")}
    if preds:
        s = [x["sigma"] for x in preds]
        c = [bool(x["correct"]) for x in preds]
        sc = [x["score"] for x in preds]
        y = [int(x["outcome"]) for x in preds]
        out["uncertainty_vs_yield"] = dict(uncertainty.p3_verdict(s, c, sc, y), n=len(preds),
                                           brier=round(uncertainty.brier(sc, y), 3),
                                           reliability=uncertainty.reliability(sc, y))
    return out


def prospective(path):
    if not path:
        return {"frozen": False}
    n = sum(1 for ln in open(path, encoding="utf-8", errors="replace") if ln.strip())
    return {"frozen": True, "file": os.path.basename(path), "sha256": sha256(path), "rows": n}


def reproducibility(spots):
    if not spots:
        return {"n": 0}
    ok = sum(1 for s in spots if s.get("ok"))
    diffs = [abs(s["recomputed_kj"] - s["stored_kj"]) for s in spots if "recomputed_kj" in s and "stored_kj" in s]
    return {"n": len(spots), "pass": ok, "pass_rate": round(ok / len(spots), 2),
            "max_diff_kj": round(max(diffs), 3) if diffs else None}


def compute_use(budget, usage):
    if not budget:
        return {"stages": []}
    used = {}
    for u in usage or []:
        used[str(u["stage"])] = used.get(str(u["stage"]), 0.0) + float(u["su"])
    stages, done_est, done_used = [], 0.0, 0.0
    for s in budget["stages"]:
        st = str(s["stage"])
        u = used.get(st)
        stages.append({"stage": st, "name": s.get("name", ""), "estimate": s["estimate"],
                       "used": round(u, 1) if u is not None else None,
                       "ratio": round(u / s["estimate"], 2) if u and s["estimate"] else None})
        if u is not None and s.get("complete"):
            done_est += s["estimate"]
            done_used += u
    factor = round(done_used / done_est, 2) if done_est else None
    if factor:
        for s in stages:
            if s["used"] is None:
                s["rescaled_estimate"] = round(s["estimate"] * factor)
    return {"stages": stages, "total_used": round(sum(used.values()), 1),
            "rescale_factor_from_completed": factor}


# ------------------------------------------------------------------ output
def _tbl(rows, cols):
    if not rows:
        return "_No data yet._\n"
    head = "| " + " | ".join(c for c, _ in cols) + " |\n|" + "---|" * len(cols) + "\n"
    body = "".join("| " + " | ".join("" if r.get(k) is None else str(r.get(k)) for _, k in cols) + " |\n"
                   for r in rows)
    return head + body


def markdown(rep):
    h = rep["header"]
    md = [f"# Progress report ({h['generated'][:10]})\n",
          f"Store snapshot `{os.path.basename(h['snapshot'])}`, SHA-256 `{h['snapshot_sha256'][:16]}…`; "
          f"correction version `{h['version'] or 'none'}`; reference level `{h['level'] or 'none'}`.\n",
          "Plain DFT barriers are shown next to every corrected value. Held-out rows were never fitted.\n"]
    s1 = rep["1_calibration"]
    md.append("## 1. Calibration error per family and level\n")
    md.append(_tbl(s1["table"], [("Family", "family"), ("Level", "level"), ("n", "n"),
                                 ("MAE kJ/mol", "mae_kj"), ("Mean signed kJ/mol", "mse_kj")]))
    c = s1.get("correction")
    if c:
        md.append(f"\nCorrection `{c['version']}` at {c['level']} ({'frozen' if c['frozen'] else 'not frozen'}, "
                  f"{c['n']} points): plain MAE {c['plain_mae_kj']}, leave-one-out corrected MAE "
                  f"{c['loo_corrected_mae_kj']} kJ/mol.\n")
    s2 = rep["2_heldout"]
    md.append("\n## 2. Blind held-out error\n")
    if s2.get("n"):
        md.append(f"{s2['n']} held-out reactions at {s2['level']}: plain MAE {s2['plain_mae_kj']}, corrected MAE "
                  f"{s2.get('corrected_mae_kj')} kJ/mol; abstained on {s2['abstained']} "
                  f"({s2['abstention_rate']:.0%}).\n\n")
        md.append(_tbl(s2["rows"], [("Reaction", "reaction"), ("Role", "role"), ("Measured", "measured"),
                                    ("Plain", "plain"), ("Plain err", "plain_err"), ("Corrected", "corrected"),
                                    ("Corrected err", "corrected_err"), ("Coverage", "coverage")]))
    else:
        md.append("_No held-out reactions computed yet._\n")
    md.append("\n## 3. Accuracy against cost\n")
    md.append(_tbl(rep["3_cost"], [("Family", "family"), ("Level", "level"), ("n", "n"),
                                   ("MAE kJ/mol", "mae_kj"), ("Relative cost", "relative_cost"),
                                   ("Measured s (whole TS search)", "measured_s")]))
    md.append("\n## 4. Solvent spread (computed against measured)\n")
    md.append(_tbl(rep["4_solvent_spread"], [("Family", "family"), ("Level", "level"),
                                             ("Computed kJ/mol", "computed_spread_kj"),
                                             ("Measured kJ/mol", "measured_spread_kj"), ("Ratio", "ratio")]))
    s5 = rep["5_shortening"]
    md.append("\n## 5. Molecule shortening\n")
    md.append(f"{s5['n']} pairs: MAE {s5['mae_kj']} kJ/mol, largest {s5['max_abs_kj']}, "
              f"{s5['within_1kj']} within 1 kJ/mol.\n" if s5["n"] else "_No shortening runs yet._\n")
    s6 = rep["6_size_transfer"]
    md.append("\n## 6. Size transfer\n")
    if s6.get("plain"):
        for k in ("plain", "corrected"):
            v = s6[k]
            md.append(f"- {k}: {'pass' if v['pass'] else 'fail'}; trend {v['trend_kj_per_10_heavy']} kJ/mol per "
                      f"10 heavy atoms; largest bin {v['largest_bin_ratio']}× calibration MAE; scope: {v['scope']}\n")
    else:
        md.append(f"_Not enough held-out reactions with geometries ({s6.get('n', 0)})._\n")
    s7 = rep["7_ord"]
    md.append("\n## 7. ORD checks and uncertainty against yield\n")
    if not s7:
        md.append("_No ORD results yet._\n")
    if "condition_cap" in s7:
        cc, pp = s7["condition_cap"], s7["product"]
        md.append(f"- Condition cap: {cc['consistent']} consistent, {cc['fail']} failed of {cc['n']}.\n"
                  f"- Product: {pp['main']} main, {pp['listed']} listed, {pp['absent']} absent of {pp['n']}.\n")
    if "uncertainty_vs_yield" in s7:
        u = s7["uncertainty_vs_yield"]
        md.append(f"- Uncertainty against yield ({u['n']} predictions): {'pass' if u['pass'] else 'fail'}; "
                  f"Brier {u['brier']}; AUC low/high uncertainty {u['auc_low_uncertainty']}/"
                  f"{u['auc_high_uncertainty']}; accuracy by coverage "
                  + ", ".join(f"{int(c * 100)}%: {a:.2f}" for c, _, a in u["accuracy_coverage"]) + ".\n")
    s8 = rep["8_prospective"]
    md.append("\n## 8. Prospective set\n")
    md.append(f"Frozen: `{s8['file']}`, {s8['rows']} rows, SHA-256 `{s8['sha256']}`.\n" if s8["frozen"]
              else "_Not frozen yet._\n")
    s9 = rep["9_reproducibility"]
    md.append("\n## 9. Reproducibility\n")
    md.append(f"{s9['pass']} of {s9['n']} spot checks passed; largest difference {s9['max_diff_kj']} kJ/mol.\n"
              if s9["n"] else "_No spot checks yet._\n")
    s10 = rep["10_compute"]
    md.append("\n## 10. Compute used against estimate\n")
    md.append(_tbl(s10["stages"], [("Stage", "stage"), ("Name", "name"), ("Estimate", "estimate"),
                                   ("Used", "used"), ("Ratio", "ratio"), ("Rescaled", "rescaled_estimate")]))
    if s10.get("rescale_factor_from_completed"):
        md.append(f"\nCompleted stages used {s10['rescale_factor_from_completed']}× their estimate; "
                  "later stages are rescaled by that factor.\n")
    return "".join(md)


def build(a):
    snap = a.out + ".snapshot.sqlite"
    shutil.copyfile(a.db, snap)
    db = store.connect(snap)
    s1 = calibration(db, a.version)
    calib_mae = (s1["correction"] or {}).get("loo_corrected_mae_kj") or (s1["correction"] or {}).get("plain_mae_kj")
    rep = {
        "header": {"generated": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
                   "snapshot": snap, "snapshot_sha256": sha256(snap), "version": a.version, "level": a.level},
        "1_calibration": s1,
        "2_heldout": heldout(db, a.level, a.version),
        "3_cost": cost_curve(db),
        "4_solvent_spread": solvent_spread(db),
        "5_shortening": shortening(db),
        "6_size_transfer": size_transfer(db, a.level, a.version, calib_mae),
        "7_ord": ord_section(jsonl(a.ord_checks), jsonl(a.yield_preds)),
        "8_prospective": prospective(a.prospective),
        "9_reproducibility": reproducibility(jsonl(a.spotchecks)),
        "10_compute": compute_use(json.load(open(a.budget)) if a.budget else None, jsonl(a.usage)),
    }
    db.close()
    return rep


def main(argv=None):
    ap = argparse.ArgumentParser(description="milestone progress report from the results store")
    ap.add_argument("--db", default=os.environ.get("OSP_RESULTS_DB", "osp-results.sqlite"))
    ap.add_argument("--out", required=True, help="output prefix: writes .md, .json, .snapshot.sqlite")
    ap.add_argument("--version", help="correction version (freeze it before scoring held-out data)")
    ap.add_argument("--level", help="reference level for held-out and size-transfer sections")
    for k in ("ord-checks", "yield-preds", "spotchecks", "prospective", "budget", "usage"):
        ap.add_argument(f"--{k}")
    a = ap.parse_args(argv)
    if a.version and not a.level:
        db = store.connect(a.db)
        row = db.execute("SELECT level FROM corrections WHERE version=?", (a.version,)).fetchone()
        db.close()
        a.level = row["level"] if row else None
    rep = build(a)
    with open(a.out + ".json", "w", encoding="utf-8") as f:
        json.dump(rep, f, indent=1, default=str)
    with open(a.out + ".md", "w", encoding="utf-8") as f:
        f.write(markdown(rep))
    print(f"wrote {a.out}.md, {a.out}.json, {a.out}.snapshot.sqlite")


if __name__ == "__main__":
    main()
