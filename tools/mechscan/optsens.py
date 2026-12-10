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
import subprocess
from concurrent.futures import ThreadPoolExecutor

import pool
import store_hook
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


def fixed_geometry_barrier(result, meta, symbols, level):
    """Replace the electronic barrier while retaining the original RRHO correction."""
    xc, basis, dispersion = LEVELS[level]
    ix, points = meta["indices"], result["points"]
    n_el = ix["n_el"]
    groups = {}
    for name, syms, charge in (
        ("el", symbols[:n_el], ix["el_charge"]),
        ("nu", symbols[n_el:], ix["nu_charge"]),
        ("ts", symbols, meta["charge"]),
    ):
        groups.setdefault(charge, []).append((name, syms, points[name]["xyz"]))
    original = {name: points[name]["energy_eh"] for name in ("el", "nu", "ts")}
    energies = {}
    method = pool.method_string(xc, basis, dispersion)
    solvent = pool.solvent_string(meta["solvent"])
    for charge, items in groups.items():
        props, _ = pool.Pool().compute([(syms, xyz) for _, syms, xyz in items], charge, method, solvent)
        if len(props) != len(items):
            raise RuntimeError(f"{level}: incomplete pool result")
        for (name, _, _), prop in zip(items, props):
            if not prop.get("converged"):
                raise RuntimeError(f"{level}: SCF of {name} not converged")
            energies[name] = float(prop["energy"])
    return round(result["ts_from_separated_kj"] + electronic_barrier(energies)
                 - electronic_barrier(original), 1)


def calibrated_level(result, meta):
    """Recipe calibrated against Mancini et al. (1984), for exact covered conditions."""
    if not result["verified"] or not result["method"].startswith("wb97x-d3bj/def2-svp "):
        return None
    if (meta.get("class"), meta.get("electrophile"), meta.get("partner")) != (
        "snar_cn", "O=[N+]([O-])c1ccc(Cl)c([N+](=O)[O-])c1", "C1CCNCC1",
    ):
        return None
    indices = meta["indices"]
    if any((meta["charge"], indices["el_charge"], indices["nu_charge"])):
        return None
    if meta["solvent"] not in {"acetone", "dmf", "dmso", "thf"}:
        return None
    formed, broken = result["step"]["formed"], result["step"]["broken"]
    if len(formed) != 1 or broken or {
        atom.rstrip("0123456789") for atom in formed[0].split("-")
    } != {"C", "N"}:
        return None
    return "m06-2x/tzvpd"


def calibrated_barrier(result, meta, symbols):
    """Return the documented refinement, or an explicit fallback after pool failure."""
    if not pool.enabled():
        return None
    level = calibrated_level(result, meta)
    if level is None:
        return None
    recipe = {"method": "M06-2X/def2-TZVPD",
              "geometry_and_thermal_source": result["method"],
              "reference": "10.1039/P29840001133"}
    try:
        barrier = fixed_geometry_barrier(result, meta, symbols, level)
    except (KeyError, OSError, RuntimeError, ValueError, subprocess.SubprocessError) as exc:
        return dict(recipe, status="fallback", reason=str(exc)[:240],
                    ts_from_separated_kj=result["ts_from_separated_kj"])
    return dict(recipe, status="refined", ts_from_separated_kj=barrier)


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
    res = {"optimised_at": r["basis"],
           "barrier_kj": dict(res.get("barrier_kj", {}), **{"optimised level": r["ts_from_separated_kj"]})}
    for level in LEVELS:
        if level in res["barrier_kj"]:
            continue
        res["barrier_kj"][level] = fixed_geometry_barrier(r, meta, sym, level)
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
            if "error" not in r:
                store_hook.ingest(d)


if __name__ == "__main__":
    main()
