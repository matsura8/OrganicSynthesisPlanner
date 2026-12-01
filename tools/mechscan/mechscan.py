#!/usr/bin/env python3
# Organic Synthesis Planner - mechanism scan command line (OSP-MECH-01).
# See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Scan one reaction, or the M1 benchmark set.

  python mechscan.py scan --class n_alkyl --el CBr --nu CNC --out runs/x
  python mechscan.py bench --out runs/bench [--only sn2_me,sn2_et] [--workers 4]

Needs xtb (OSP_XTB or PATH) and a Python with RDKit and NumPy.
"""
import argparse
import json
import os
import sys
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import build   # noqa: E402
import refs    # noqa: E402
import scan    # noqa: E402
import xtbio   # noqa: E402


def show(r):
    m = r["mechanism"]
    print(f"{r['label']}: {r['electrophile']} + {r['partner']} ({r['solvent']})")
    print(f"  {m['verdict']}; overall barrier {m['overall_barrier_kj']} kJ/mol, "
          f"reaction energy {m['reaction_energy_kj']} kJ/mol")
    for s in m["steps"]:
        print(f"  step at frame {s['ts_frame']}: barrier {s['barrier_kj']} kJ/mol, "
              f"formed {s['formed']}, broken {s['broken']}, partial {s['partial_bonds_at_ts']}")


def evaluate(results):
    out = []
    for ex in refs.EXPECT:
        row = {"id": ex["id"], "claim": ex["claim"], "kind": ex["kind"], "citation": refs.cite(ex)}
        checks = []
        if ex["kind"] == "order":
            for a, b in ex["pairs"]:
                ba = results.get(a, {}).get("mechanism", {}).get("overall_barrier_kj")
                bb = results.get(b, {}).get("mechanism", {}).get("overall_barrier_kj")
                ok = None if ba is None or bb is None else ba < bb
                checks.append({"lower": a, "higher": b, "barriers_kj": [ba, bb], "agrees": ok})
        else:
            for rid in ex["reactions"]:
                v = results.get(rid, {}).get("mechanism", {}).get("verdict")
                checks.append({"reaction": rid, "verdict": v,
                               "agrees": None if v is None else v.startswith(ex["verdict"])})
        row["checks"] = checks
        done = [c["agrees"] for c in checks if c["agrees"] is not None]
        row["agreed"], row["checked"] = sum(done), len(done)
        out.append(row)
    return out


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("scan")
    s.add_argument("--class", dest="cls", required=True, choices=sorted(build.MECH))
    s.add_argument("--el", required=True)
    s.add_argument("--nu")
    s.add_argument("--out", required=True)
    b = sub.add_parser("bench")
    b.add_argument("--out", required=True)
    b.add_argument("--only")
    rp = sub.add_parser("report", help="score result.json files from one or more bench folders")
    rp.add_argument("dirs", nargs="+")
    rp.add_argument("--out", required=True)
    for p in (s, b):
        p.add_argument("--xtb", default=os.environ.get("OSP_XTB", "xtb"))
        p.add_argument("--threads", type=int, default=2)
        p.add_argument("--workers", type=int, default=4)
        p.add_argument("--json", action="store_true")
    a = ap.parse_args()
    if a.cmd == "report":
        results = {}
        for d in a.dirs:
            for rid in refs.REACTIONS:
                p = os.path.join(d, rid, "result.json")
                if os.path.exists(p):
                    results[rid] = json.load(open(p))
        finish(results, a.out)
        return
    xtbio.XTB = a.xtb
    if a.cmd == "scan":
        r = scan.run_reaction(a.cls, a.el, a.nu, a.out, a.threads, a.workers)
        print(json.dumps(r, indent=2)) if a.json else show(r)
        return
    os.makedirs(a.out, exist_ok=True)
    ids = a.only.split(",") if a.only else list(refs.REACTIONS)
    results = {}
    for rid in ids:
        cls, el, nu = refs.REACTIONS[rid]
        t0 = time.time()
        try:
            r = scan.run_reaction(cls, el, nu, os.path.join(a.out, rid), a.threads, a.workers)
            r["seconds"] = round(time.time() - t0, 1)
            results[rid] = r
            print(f"[{rid}] {r['seconds']} s")
            show(r)
        except Exception as e:  # noqa: BLE001 - one failure must not stop the set
            results[rid] = {"error": f"{type(e).__name__}: {e}"}
            print(f"[{rid}] FAILED: {e}")
            traceback.print_exc()
        sys.stdout.flush()
    finish(results, os.path.join(a.out, "benchmark.json"))


def finish(results, path):
    report = {"results": results, "expectations": evaluate(results)}
    with open(path, "w", encoding="ascii") as f:
        json.dump(report, f, indent=2)
    for rid, r in results.items():
        if "mechanism" in r:
            m = r["mechanism"]
            p = r.get("paths", {})
            alt = ", ".join(f"{t} {v.get('overall_barrier_kj')}" for t, v in p.items())
            print(f"{rid:9s} {m['verdict']:40s} barrier {m['overall_barrier_kj']:>7} "
                  f"({r.get('path')}; {alt})")
    for row in report["expectations"]:
        c = row["citation"]
        src = f"{c.get('title')} p{c.get('pdf_page')}" if c["status"] == "found" else c["status"]
        print(f"{row['id']}: {row['agreed']}/{row['checked']} agree  [{src}]")


if __name__ == "__main__":
    main()
