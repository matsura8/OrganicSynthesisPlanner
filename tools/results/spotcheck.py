# Organic Synthesis Planner - reproducibility spot check for contributed
# bundles (OSP-LEARN-05). See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Recompute the separated reactants and the transition state of a bundle's
verified dft_ts.json at the level it states, with local PySCF, and compare the
electronic barrier with the bundle's own energies.

  python spotcheck.py <bundle> [...] [--tolerance 1.0]

Runs offline (no pool, no network), so it can run in the isolated CI
container. Exit code 1 when a barrier differs by more than the tolerance."""
import argparse
import glob
import json
import os
import re
import sys

HARTREE_KJ = 2625.499639
EPS = {"water": 78.36, "acetonitrile": 35.69, "dmf": 37.22, "dmso": 46.83,
       "ch2cl2": 8.93, "thf": 7.43, "methanol": 32.61, "toluene": 2.37,
       "acetone": 20.49, "benzene": 2.27, "chcl3": 4.71}
ECP = {"Pd", "Pt", "Rh", "Ru", "Ag", "I", "Sn"}


def parse_level(method):
    """'wb97x-d3bj/def2-svp (DF), IEF-PCM eps=2.27 (benzene); ...' -> (xc, basis)."""
    m = re.match(r"\s*([^/\s]+)/([^\s(,;]+)", method)
    if not m:
        raise ValueError(f"cannot read level from {method!r}")
    return m.group(1), m.group(2)


def energy(sym, xyz, charge, xc, basis, solvent, threads=4):
    from pyscf import dft, gto, lib
    import pyscf.dispersion  # noqa: F401 - D3(BJ) for wb97x-d3bj
    lib.num_threads(threads)
    mol = gto.M(atom=[(s, tuple(p)) for s, p in zip(sym, xyz)], basis=basis,
                ecp={s: basis for s in set(sym) if s in ECP}, charge=charge, spin=0,
                unit="Angstrom", verbose=0, max_memory=6000)
    mf = dft.RKS(mol, xc=xc).density_fit()
    if solvent and solvent != "gas":
        mf = mf.PCM()
        mf.with_solvent.method = "IEF-PCM"
        mf.with_solvent.eps = EPS[solvent]
    mf.conv_tol, mf.max_cycle = 1e-8, 200
    mf.kernel()
    if not mf.converged:
        mf = mf.newton()
        mf.kernel()
    if not mf.converged:
        raise RuntimeError("SCF not converged")
    return float(mf.e_tot)


def check(bundle, tolerance):
    meta = json.load(open(os.path.join(bundle, "result.json")))
    lines = open(os.path.join(bundle, "frames.xyz")).read().splitlines()
    sym = [ln.split()[0] for ln in lines[2:2 + int(lines[0].split()[0])]]
    n_el, ix = meta["indices"]["n_el"], meta["indices"]
    out = []
    for f in sorted(glob.glob(os.path.join(bundle, "dft_ts*", "dft_ts.json"))):
        r = json.load(open(f))
        if not r.get("verified"):
            continue
        xc, basis = parse_level(r["method"])
        pts = r["points"]
        parts = {"el": (sym[:n_el], ix["el_charge"]), "nu": (sym[n_el:], ix["nu_charge"]),
                 "ts": (sym, meta["charge"])}
        new = {k: energy(s, pts[k]["xyz"], q, xc, basis, meta["solvent"]) for k, (s, q) in parts.items()}
        old_b = (pts["ts"]["energy_eh"] - pts["el"]["energy_eh"] - pts["nu"]["energy_eh"]) * HARTREE_KJ
        new_b = (new["ts"] - new["el"] - new["nu"]) * HARTREE_KJ
        out.append({"file": os.path.relpath(f, bundle), "stored_kj": round(old_b, 2),
                    "recomputed_kj": round(new_b, 2), "ok": abs(new_b - old_b) <= tolerance})
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description="rerun sampled DFT points of contributed bundles")
    ap.add_argument("bundles", nargs="+")
    ap.add_argument("--tolerance", type=float, default=1.0, help="kJ/mol on the electronic barrier")
    a = ap.parse_args(argv)
    bad = False
    for b in a.bundles:
        for r in check(b, a.tolerance):
            bad |= not r["ok"]
            print(json.dumps(dict(r, bundle=os.path.basename(os.path.abspath(b)))))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
