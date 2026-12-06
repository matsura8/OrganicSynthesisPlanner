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


def scan_verdict(result):
    return result.get("mechanism", {}).get("verdict")


def dft_verdict(result):
    path = result.get("dft_pathway") or {}
    return path.get("verdict") if path.get("verified") is True else None


def evaluate(results, barrier=lambda r: r.get("mechanism", {}).get("overall_barrier_kj"),
             mechanism_verdict=scan_verdict):
    out = []
    for ex in refs.EXPECT:
        row = {"id": ex["id"], "claim": ex["claim"], "kind": ex["kind"], "citation": refs.cite(ex)}
        checks = []
        if ex["kind"] == "order":
            for a, b in ex["pairs"]:
                ba, bb = barrier(results.get(a, {})), barrier(results.get(b, {}))
                ok = None if ba is None or bb is None else ba < bb
                checks.append({"lower": a, "higher": b, "barriers_kj": [ba, bb], "agrees": ok})
        else:
            for rid in ex["reactions"]:
                v = mechanism_verdict(results.get(rid, {}))
                checks.append({"reaction": rid, "verdict": v,
                               "agrees": None if v is None else v.startswith(ex["verdict"])})
        row["checks"] = checks
        done = [c["agrees"] for c in checks if c["agrees"] is not None]
        row["agreed"], row["checked"] = sum(done), len(done)
        out.append(row)
    return out


LEVELS = {
    "scan": lambda r: r.get("mechanism", {}).get("overall_barrier_kj"),
    "xtb_ts": lambda r: (r.get("refine") or {}).get("dG_span_kj"),
    "dft": lambda r: (r.get("dft") or {}).get("dG_span_kj"),
}


def attach(rid, d, r):
    """Add refine/dft/sapt results found in a reaction folder."""
    for key, rel in (("refine", ("refine", "refine.json")), ("dft", ("dft", "dft.json")),
                     ("sapt", ("sapt", "sapt.json")), ("dft_pathway", ("dft", "pathway.json"))):
        p = os.path.join(d, rid, *rel)
        if os.path.exists(p):
            r[key] = json.load(open(p))
    if "refine" in r:   # re-apply the current verification rules to saved data
        import refine
        ref = r["refine"]
        r["refine"] = ref = refine.summarise(os.path.join(d, rid, "refine"), r["solvent"],
                                             ref["separated"], ref["steps"])
        if "dft" in r:
            rel = r["dft"]["relative_to_separated"]
            ok = [f"ts{n + 1}" for n, s in enumerate(ref["steps"])
                  if s["status"] == "verified" and f"ts{n + 1}" in rel]
            top = max(ok, key=lambda k: rel[k]["dG_kj"]) if ok else None
            r["dft"]["dG_barrier_from_separated_kj"] = rel[top]["dG_kj"] if top else None
            r["dft"]["verified_highest_ts"] = top
            # Energetic span at the DFT level, over the states in path order.
            order = ["reactant_complex"] + [x for n in range(len(ref["steps"]))
                                            for x in (f"ts{n + 1}", f"intermediate{n + 1}")]
            order.append("product_complex")
            lowest, spans = 0.0, []
            for k in order:
                if k not in rel:
                    continue
                if k in ok:
                    spans.append(rel[k]["dG_kj"] - lowest)
                elif not k.startswith("ts"):
                    lowest = min(lowest, rel[k]["dG_kj"])
            span = round(max(spans), 1) if spans else None
            if span is not None and span <= 0:
                # The xTB saddle lies below an earlier state on the DFT surface:
                # DFT//xTB does not give a barrier here (needs a DFT TS search).
                r["dft"]["span_note"] = f"xTB TS below an earlier state at DFT ({span} kJ/mol)"
                span = None
            r["dft"]["dG_span_kj"] = span
    return r


def stage(rid, d, a):
    """Run the requested M2 stages for one scanned reaction."""
    import dft as dft_mod
    import refine
    import sapt as sapt_mod
    path = os.path.join(d, rid)
    want = lambda opt: opt and (opt == "all" or rid in opt.split(","))  # noqa: E731
    for name, flag, fn in (("refine", a.refine, lambda: refine.refine(path, a.qc_threads)),
                           ("dft", a.dft, lambda: dft_mod.run(path, a.qc_threads)),
                           ("sapt", a.sapt, lambda: sapt_mod.run(path, a.qc_threads))):
        if not want(flag) or (name == "dft" and not os.path.exists(
                os.path.join(path, "refine", "refine.json"))):
            continue
        t0 = time.time()
        try:
            fn()
            print(f"[{rid}] {name} done in {time.time() - t0:.0f} s")
        except Exception as e:  # noqa: BLE001 - one failure must not stop the set
            print(f"[{rid}] {name} FAILED: {type(e).__name__}: {e}")
            traceback.print_exc()
        sys.stdout.flush()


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
    b.add_argument("--skip-scan", action="store_true", help="reuse existing scans")
    b.add_argument("--refine", help="'all' or reaction ids: TS optimisation, frequencies, IRC")
    b.add_argument("--dft", help="'all' or reaction ids: PySCF single points (needs --refine)")
    b.add_argument("--sapt", help="'all' or reaction ids: Psi4 SAPT0 along the approach")
    rp = sub.add_parser("report", help="score result.json files from one or more bench folders")
    rp.add_argument("dirs", nargs="+")
    rp.add_argument("--out", required=True)
    for p in (s, b):
        p.add_argument("--xtb", default=os.environ.get("OSP_XTB", "xtb"))
        p.add_argument("--threads", type=int, default=2)
        p.add_argument("--workers", type=int, default=4)
        p.add_argument("--qc-threads", type=int, default=8)
        p.add_argument("--orientations", type=int, default=1)
        p.add_argument("--json", action="store_true")
    a = ap.parse_args()
    if a.cmd == "report":
        results = {}
        for d in a.dirs:
            for rid in refs.REACTIONS:
                p = os.path.join(d, rid, "result.json")
                if os.path.exists(p):
                    results[rid] = attach(rid, d, json.load(open(p)))
        finish(results, a.out)
        return
    xtbio.XTB = a.xtb
    if a.cmd == "scan":
        r = scan.run_reaction(a.cls, a.el, a.nu, a.out, a.threads, a.workers,
                              orientations=a.orientations)
        print(json.dumps(r, indent=2)) if a.json else show(r)
        return
    os.makedirs(a.out, exist_ok=True)
    ids = a.only.split(",") if a.only else list(refs.REACTIONS)
    results = {}
    for rid in ids:
        cls, el, nu, *rest = refs.REACTIONS[rid]
        solvent = rest[0] if rest else None   # per-reaction solvent override
        t0 = time.time()
        res_path = os.path.join(a.out, rid, "result.json")
        try:
            if a.skip_scan and os.path.exists(res_path):
                r = json.load(open(res_path))
            else:
                r = scan.run_reaction(cls, el, nu, os.path.join(a.out, rid), a.threads,
                                      a.workers, orientations=a.orientations, solvent=solvent)
                r["seconds"] = round(time.time() - t0, 1)
                print(f"[{rid}] scan {r['seconds']} s")
                show(r)
            sys.stdout.flush()
            stage(rid, a.out, a)
            results[rid] = attach(rid, a.out, r)
        except Exception as e:  # noqa: BLE001 - one failure must not stop the set
            results[rid] = {"error": f"{type(e).__name__}: {e}"}
            print(f"[{rid}] FAILED: {e}")
            traceback.print_exc()
        sys.stdout.flush()
    finish(results, os.path.join(a.out, "benchmark.json"))


def _series_stats(pairs):
    """pairs: [(experiment, computed)]. Mean signed/absolute error, the slope
    and correlation of computed vs experiment, and the spread of each."""
    import statistics as st
    ex = [p[0] for p in pairs]
    co = [p[1] for p in pairs]
    out = {"n": len(pairs), "mse_kj": round(st.mean(c - e for e, c in pairs), 1),
           "mae_kj": round(st.mean(abs(c - e) for e, c in pairs), 1),
           "exp_range_kj": round(max(ex) - min(ex), 1), "comp_range_kj": round(max(co) - min(co), 1)}
    if len(pairs) >= 3 and st.pstdev(ex) > 0 and st.pstdev(co) > 0:
        mx, my = st.mean(ex), st.mean(co)
        sxy = sum((e - mx) * (c - my) for e, c in pairs)
        out["slope"] = round(sxy / sum((e - mx) ** 2 for e in ex), 2)
        out["r"] = round(sxy / (len(ex) * st.pstdev(ex) * st.pstdev(co)), 2)
    return out


def curated(results):
    """Compare computed barriers with the curated experimental data."""
    rows = []
    for c in refs.CURATED:
        cmp_ = c["compare"]
        row = {"id": c["id"], "source": c["source"], "kind": cmp_["kind"], "computed": {}}
        if cmp_["kind"] == "ddG":
            row["experiment_kj"] = cmp_["value_kj"]
            for lv, fn in LEVELS.items():
                hi, lo = fn(results.get(cmp_["higher"], {})), fn(results.get(cmp_["lower"], {}))
                if hi is not None and lo is not None:
                    row["computed"][lv] = {"value_kj": round(hi - lo, 1),
                                           "error_kj": round(hi - lo - cmp_["value_kj"], 1)}
        elif cmp_["kind"] == "absolute":
            exp = cmp_["dG_kj"]
            row["experiment_kj"] = exp
            for lv, fn in LEVELS.items():
                pairs = [(exp[rid], fn(results.get(rid, {}))) for rid in exp
                         if fn(results.get(rid, {})) is not None]
                if pairs:
                    row["computed"][lv] = _series_stats(pairs)
        elif cmp_["kind"] == "hammett":
            ref = cmp_["reference"]
            row["experiment_kj"] = cmp_["ddG_kj"]
            for lv, fn in LEVELS.items():
                b0 = fn(results.get(ref, {}))
                if b0 is None:
                    continue
                pairs = [(v, fn(results.get(rid, {})) - b0) for rid, v in cmp_["ddG_kj"].items()
                         if fn(results.get(rid, {})) is not None]
                if pairs:
                    row["computed"][lv] = _series_stats(pairs)
        rows.append(row)
    return rows


def finish(results, path):
    report = {"results": results,
              "expectations": {
                  lv: evaluate(results, fn, dft_verdict if lv == "dft" else scan_verdict)
                  for lv, fn in LEVELS.items()
              },
              "curated": curated(results)}
    with open(path, "w", encoding="ascii") as f:
        json.dump(report, f, indent=2)
    for rid, r in results.items():
        if "mechanism" not in r:
            continue
        ref = r.get("refine") or {}
        ver = "/".join(ref.get("step_status", [])) or "-"
        lv = "  ".join(f"{k}={fn(r)}" for k, fn in LEVELS.items())
        print(f"{rid:9s} {r['mechanism']['verdict'][:34]:34s} {lv}  TS {ver}")
    for lv, rows in report["expectations"].items():
        for row in rows:
            if row["checked"]:
                print(f"[{lv}] {row['id']}: {row['agreed']}/{row['checked']} agree")
    for row in report["curated"]:
        if row["kind"] == "ddG":
            got = ", ".join(f"{lv} {v['value_kj']} ({v['error_kj']:+})" for lv, v in row["computed"].items())
            print(f"[curated] {row['id']}: experiment {row['experiment_kj']} kJ/mol; computed {got or 'n/a'}")
        else:
            for lv, v in row["computed"].items():
                print(f"[curated] {row['id']} [{lv}]: " + ", ".join(f"{k}={x}" for k, x in v.items()))


if __name__ == "__main__":
    main()
