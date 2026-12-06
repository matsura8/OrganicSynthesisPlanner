# Organic Synthesis Planner - CCSD(T) reference barriers (OSP-MECH-02b).
# See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Check the DFT functional against CCSD(T) on identical geometries.

For one reaction: the verified xTB transition state, the reactant-side IRC
minimum and the separated reactants get gas-phase single points with
  - Psi4 DF-CCSD(T)/aug-cc-pVDZ (frozen core), and
  - PySCF wB97X-D3BJ with the basis the DFT stage uses.
The electronic barriers (TS - complex, TS - separated) are compared. The
same geometries for both methods isolate the functional's error; solvent and
thermal terms are left out on purpose.

  python ccsdt.py <scan_dir> [--threads 8] [--basis aug-cc-pvdz]"""
import argparse
import json
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dft      # noqa: E402
import refine   # noqa: E402
import xtbio    # noqa: E402


def psi4_ccsdt(sym, xyz, charge, basis, threads, memory="10 GB"):
    import psi4
    psi4.core.be_quiet()
    psi4.core.clean()
    psi4.core.clean_options()
    psi4.set_memory(memory)
    psi4.set_num_threads(threads)
    # CCSD(T) writes large integral files: keep them off a small /tmp.
    scratch = os.environ.get("PSI_SCRATCH") or os.path.expanduser("~/psi4-scratch")
    os.makedirs(scratch, exist_ok=True)
    psi4.core.IOManager.shared_object().set_default_path(scratch)
    atoms = "\n".join(f"{s} {x:.8f} {y:.8f} {z:.8f}" for s, (x, y, z) in zip(sym, xyz))
    psi4.geometry(f"{charge} 1\n{atoms}\nunits angstrom\nsymmetry c1\nno_com\nno_reorient\n")
    psi4.set_options({"basis": basis, "scf_type": "df", "cc_type": "df", "freeze_core": True})
    e = psi4.energy("ccsd(t)")
    psi4.core.clean()
    return float(e)


def run(scan_dir, threads=8, basis="aug-cc-pvdz"):
    from pyscf import lib
    lib.num_threads(threads)
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    ref = json.load(open(os.path.join(scan_dir, "refine", "refine.json")))
    ix, q = r["indices"], r["charge"]
    sym = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))[0][1]
    ok = [s for s in ref["steps"] if refine.status(s) == "verified"]
    step = max(ok, key=lambda s: s["dG_span_kj"])
    dft_basis = dft.basis_for([q, ix["el_charge"], ix["nu_charge"]])
    pts = {"ts": (sym, np.array(step["ts_xyz"]), q),
           "complex": (sym, np.array(step["reactant_side"]["xyz"]), q)}
    for part in ("el", "nu"):
        f = xtbio.read_frames(os.path.join(scan_dir, "refine", f"sep_{part}", "xtbopt.xyz"))[-1]
        pts[part] = (f[1], f[2], ix[f"{part}_charge"])
    res = {"cc": f"DF-CCSD(T)/{basis} (Psi4, frozen core)", "dft": f"{dft.XC}/{dft_basis} (PySCF)",
           "geometries": "GFN2-xTB stationary points (verified TS, IRC reactant side, separated)",
           "points": {}}
    out = os.path.join(scan_dir, "ccsdt")
    os.makedirs(out, exist_ok=True)
    cache_path = os.path.join(out, "points-cache.json")
    cache = json.load(open(cache_path)) if os.path.exists(cache_path) else {}
    for k, (s, x, c) in pts.items():
        if k in cache and cache[k].get("basis") == basis:   # finished in an earlier run
            res["points"][k] = cache[k]
            print(k, "cached", cache[k], flush=True)
            continue
        t0 = time.time()
        e_cc = psi4_ccsdt(s, x, c, basis, threads)
        _, mf = dft.scf(s, x, c, "gas", basis=dft_basis)
        res["points"][k] = {"ccsdt_eh": e_cc, "dft_eh": float(mf.e_tot),
                            "seconds": round(time.time() - t0, 1), "basis": basis}
        cache[k] = res["points"][k]
        with open(cache_path, "w", encoding="ascii") as f:   # survive interruptions
            json.dump(cache, f, indent=1)
        print(k, res["points"][k], flush=True)
    kj = xtbio.HARTREE_KJ
    p = res["points"]
    for m in ("ccsdt", "dft"):
        sep = p["el"][f"{m}_eh"] + p["nu"][f"{m}_eh"]
        res[f"{m}_barrier_from_complex_kj"] = round((p["ts"][f"{m}_eh"] - p["complex"][f"{m}_eh"]) * kj, 1)
        res[f"{m}_barrier_from_separated_kj"] = round((p["ts"][f"{m}_eh"] - sep) * kj, 1)
    res["dft_error_from_complex_kj"] = round(res["dft_barrier_from_complex_kj"]
                                             - res["ccsdt_barrier_from_complex_kj"], 1)
    with open(os.path.join(out, "ccsdt.json"), "w", encoding="ascii") as f:
        json.dump(res, f, indent=1)
    return res


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("scan_dir")
    ap.add_argument("--threads", type=int, default=8)
    ap.add_argument("--basis", default="aug-cc-pvdz")
    a = ap.parse_args()
    r = run(a.scan_dir, a.threads, a.basis)
    print(json.dumps({k: v for k, v in r.items() if k != "points"}, indent=1))
