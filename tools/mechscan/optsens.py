# Organic Synthesis Planner - basis-set check on DFT-optimised transition states
# (OSP-MECH-02b). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""sensitivity.py works on xTB geometries; this does the basis-set part on the
verified DFT transition states of dfts.py / dftscan.py, where the geometry is
no longer in question.

  python optsens.py <bench dir> [--only substring]

For each verified dft_ts*.json: single points with larger basis sets and other functionals at the
optimised geometries. barrier(new) = barrier(dfts) + change of the electronic
barrier; the thermal corrections stay those of the optimisation level. Results
go next to it as optsens.json and are reused."""
import argparse
import glob
import json
import os
from concurrent.futures import ThreadPoolExecutor

import pool
import xtbio

KJ = xtbio.HARTREE_KJ
# name: (functional, basis, dispersion). The first two keep the functional of the
# optimisation; the others keep the large basis and change the functional.
LEVELS = {
    "def2-tzvp": ("wB97X-D3BJ", "def2-tzvp", None),
    "def2-tzvpd": ("wB97X-D3BJ", "def2-tzvpd", None),
    "m06-2x/tzvpd": ("M06-2X", "def2-tzvpd", None),
    "pbe0-d3/tzvpd": ("PBE0", "def2-tzvpd", "d3bj"),
    "b3lyp-d3/tzvpd": ("B3LYP", "def2-tzvpd", "d3bj"),
}


def electronic_barrier(e):
    return (e["ts"] - e["el"] - e["nu"]) * KJ


def check(path, scan_dir):
    out = os.path.join(os.path.dirname(path), "optsens.json")
    r = json.load(open(path))
    if not r.get("verified"):
        return None
    res = json.load(open(out)) if os.path.exists(out) else {}
    if set(LEVELS) <= set(res.get("barrier_kj", {})):
        return res
    meta = json.load(open(os.path.join(scan_dir, "result.json")))
    sym = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))[0][1]
    ix, p = meta["indices"], r["points"]
    pts = [("el", sym[:ix["n_el"]], p["el"]["xyz"], ix["el_charge"]),
           ("nu", sym[ix["n_el"]:], p["nu"]["xyz"], ix["nu_charge"]),
           ("ts", sym, p["ts"]["xyz"], meta["charge"])]
    e0 = {k: p[k]["energy_eh"] for k, *_ in pts}
    res = {"optimised_at": r["basis"],
           "barrier_kj": dict(res.get("barrier_kj", {}), **{"optimised level": r["ts_from_separated_kj"]})}
    groups = {}
    for x in pts:
        groups.setdefault(x[3], []).append(x)
    for b, (xc, basis, disp) in LEVELS.items():
        if b in res["barrier_kj"]:
            continue
        e = {}
        for q, items in groups.items():
            props, _ = pool.Pool().compute([(x[1], x[2]) for x in items], q, pool.method_string(xc, basis, disp),
                                           pool.solvent_string(meta["solvent"]))
            for x, pr in zip(items, props):
                if not pr.get("converged"):
                    raise RuntimeError(f"{b}: SCF of {x[0]} not converged")
                e[x[0]] = float(pr["energy"])
        res["barrier_kj"][b] = round(r["ts_from_separated_kj"] + electronic_barrier(e) - electronic_barrier(e0), 1)
        with open(out + ".tmp", "w", encoding="ascii") as f:
            json.dump(res, f, indent=1)
        os.replace(out + ".tmp", out)
    return res


def measured(rid):
    import refs
    for c in refs.CURATED:
        if rid in c["compare"].get("dG_kj", {}):
            return c["compare"]["dG_kj"][rid]
    return None


def main():
    ap = argparse.ArgumentParser(description="larger basis sets on verified DFT transition states")
    ap.add_argument("bench")
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    jobs = [(f, os.path.dirname(os.path.dirname(f)))
            for f in sorted(glob.glob(os.path.join(a.bench, "*", "dft_ts*", "dft_ts.json"))) if a.only in f]

    def one(j):
        try:
            return j, check(*j)
        except Exception as e:  # noqa: BLE001 - one failure must not stop the set
            return j, {"error": f"{type(e).__name__}: {e}"[:300]}
    with ThreadPoolExecutor(3) as ex:
        for (f, d), r in ex.map(one, jobs):
            rid = os.path.basename(d)
            if r is None:
                continue
            e = measured(rid)
            print(f"{rid}/{os.path.basename(os.path.dirname(f))}: {r.get('error') or r['barrier_kj']}"
                  + (f"  measured {e}" if e else ""), flush=True)


if __name__ == "__main__":
    main()
