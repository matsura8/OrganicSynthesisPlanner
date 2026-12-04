# Organic Synthesis Planner - DFT bond scan that supplies a transition-state
# guess (OSP-MECH-02c). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""For steps where xTB has no usable TS (barrierless or wrong saddle).

1. Start from the bonded minimum of the step (the DFT one if dfts.py has it).
2. Stretch the bond in small steps with GFN2-xTB, relaxing everything else.
3. Relax every frame with DFT at its fixed bond length. The frames are
   independent, so the pool works on all of them at the same time.
4. The highest interior local maximum is the TS guess. If the energy has no interior
   maximum the step is barrierless along this bond, and that is the result.
5. dfts.py optimises and verifies the TS from that guess, in its own folder
   (dft_ts_step<N>_scan). The end frames are the starts for the two sides.

Frames are saved as they finish, so a rerun resumes."""
import json
import os
import re
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from ase import Atoms
from ase.data import atomic_numbers, covalent_radii
from sella import Constraints, Sella

import dft
import dfts
import xtbase
import xtbio

KJ = xtbio.HARTREE_KJ


def bond_indices(name):
    """'C2-N18' -> (1, 17)."""
    return tuple(int(re.sub(r"\D", "", p)) - 1 for p in name.split("-"))


def set_bond(xyz, i, j, d, move):
    """Move the atoms `move` (containing j) along i->j to the distance d."""
    x = np.array(xyz, float)
    v = x[j] - x[i]
    x[list(move)] += v / np.linalg.norm(v) * (d - np.linalg.norm(v))
    return x


def relax_fixed(calc, sym, xyz, i, j, fmax, steps, log=None):
    """Relax with the i-j distance held. Returns (xyz, energy in Eh, converged)."""
    err = None
    for internal in (True, False):
        a = Atoms(sym, positions=xyz)
        a.calc = calc
        try:
            cons = Constraints(a)
            cons.fix_bond((i, j))
            conv = bool(Sella(a, order=0, internal=internal, constraints=cons,
                              logfile=log).run(fmax=fmax, steps=steps))
            return a.positions.copy(), a.get_potential_energy() / dfts.EV, conv
        except TimeoutError:
            raise
        except Exception as e:  # noqa: BLE001 - retry in Cartesian coordinates
            err = e
    raise RuntimeError(f"constrained optimisation failed: {type(err).__name__}: {err}"[:300])


def bonded_length(a, b):
    """Generous single-bond length (A) from covalent radii."""
    return 1.1 * float(covalent_radii[atomic_numbers[a]] + covalent_radii[atomic_numbers[b]])


def pick_ts(energies, min_kj=1.0):
    """Highest interior local maximum that stands at least min_kj above the
    lowest frame on each side (energies in Eh), else None. The end of a scan may
    lie higher still, e.g. when the fragments are pulled apart."""
    best = None
    for k in range(1, len(energies) - 1):
        e = energies[k]
        if e < energies[k - 1] or e < energies[k + 1]:
            continue
        rise = e - max(min(energies[:k]), min(energies[k + 1:]))
        if rise * KJ >= min_kj and (best is None or e > energies[best]):
            best = k
    return best


def start_structure(scan_dir, step, step_index):
    """Bonded minimum of the step: where the scanned bond still exists."""
    if step["formed"]:
        return np.array(step["product_side"]["xyz"], float), "xTB product side"
    p = os.path.join(scan_dir, f"dft_ts_step{step_index + 1}", "point_reactant_complex.json")
    if os.path.exists(p):
        d = json.load(open(p))
        if d.get("converged"):
            return np.array(d["xyz"], float), "DFT minimum from dfts.py"
    return np.array(step["reactant_side"]["xyz"], float), "xTB reactant side"


def run(scan_dir, step_index, bond=None, dmax=2.9, n=9, threads=4, search=True):
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    step = json.load(open(os.path.join(scan_dir, "refine", "refine.json")))["steps"][step_index]
    ix, q, solvent = r["indices"], r["charge"], r["solvent"]
    sym = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))[0][1]
    basis = dfts.basis_for([q, ix["el_charge"], ix["nu_charge"]])
    name = bond or (step["formed"] + step["broken"])[0]
    i, j = bond_indices(name)
    nu = set(range(ix["n_el"], len(sym)))
    if (i in nu) != (j in nu):           # bond between the fragments: move the nucleophile
        i, j = (i, j) if j in nu else (j, i)
        move = nu
    else:                                # leaving group: move that atom alone
        i, j = (i, j) if j == ix["leaving"] else (j, i)
        if j != ix["leaving"]:
            raise RuntimeError(f"bond {name}: neither between the fragments nor to the leaving atom")
        move = {j}
    out = os.path.join(scan_dir, f"dft_scan_step{step_index + 1}")
    os.makedirs(out, exist_ok=True)
    xyz, origin = start_structure(scan_dir, step, step_index)
    # xTB may have no bonded minimum (amine additions in nonpolar solvents): then
    # its structure starts too far out, and the scan has to begin at a real bond.
    d0 = min(float(np.linalg.norm(xyz[i] - xyz[j])), bonded_length(sym[i], sym[j]))
    grid = [round(float(d), 3) for d in np.linspace(d0, dmax, n)]
    level = f"{dft.XC}/{basis}/{solvent}"
    print(f"scan {name}: {grid[0]} to {grid[-1]} A, {n} frames, start: {origin}", flush=True)

    frames = []
    for d in grid:                       # one after the other, seconds per frame
        xyz, _, _ = relax_fixed(xtbase.XTB(q, solvent, threads), sym, set_bond(xyz, i, j, d, move),
                                i, j, 0.05, 60)
        frames.append(xyz)

    def one(k):
        path = os.path.join(out, f"frame_{k:02d}.json")
        key = {"level": level, "bond": name, "d": grid[k], "origin": origin}
        if os.path.exists(path):
            s = json.load(open(path))
            if all(s.get(a) == b for a, b in key.items()):
                return s
        x, e, conv = relax_fixed(dfts.DFT(q, solvent, basis), sym, frames[k], i, j, 0.05, 40,
                                 os.path.join(out, f"sella_{k:02d}.log"))
        s = dict(key, energy_eh=e, converged=conv, xyz=x.tolist())
        with open(path + ".tmp", "w", encoding="ascii") as f:
            json.dump(s, f)
        os.replace(path + ".tmp", path)
        return s
    with ThreadPoolExecutor(n) as ex:
        pts = list(ex.map(one, range(n)))
    e = [p["energy_eh"] for p in pts]
    k = pick_ts(e)
    res = {"bond": name, "level": level, "start": origin, "distance_A": grid,
           "energy_kj": [round((v - e[0]) * KJ, 1) for v in e],
           "converged": [p["converged"] for p in pts],
           "ts_frame": k, "barrierless_along_bond": k is None}
    with open(os.path.join(out, "scan.json"), "w", encoding="ascii") as f:
        json.dump(res, f, indent=1)
    print(json.dumps(res), flush=True)
    if k is None or not search:
        return res, None
    # The bonded end is the reactant side when the bond breaks, the product
    # side when it forms.
    reactant = pts[-1] if step["formed"] else pts[0]
    guess = dict(step, ts_xyz=pts[k]["xyz"], reactant_side={"xyz": reactant["xyz"]})
    return res, dfts.run(scan_dir, threads, step_index, step=guess, tag=f"_step{step_index + 1}_scan")


if __name__ == "__main__":
    import argparse
    ap = argparse.ArgumentParser(description="DFT bond scan, then a DFT TS search from its maximum")
    ap.add_argument("scan_dir")
    ap.add_argument("--step", type=int, required=True, help="1-based step")
    ap.add_argument("--bond", help="bond to stretch, e.g. C2-N18 (default: the step's first changed bond)")
    ap.add_argument("--dmax", type=float, default=2.9)
    ap.add_argument("--frames", type=int, default=9)
    ap.add_argument("--no-search", action="store_true", help="scan only")
    a = ap.parse_args()
    _, t = run(a.scan_dir, a.step - 1, a.bond, a.dmax, a.frames, search=not a.no_search)
    if t:
        print(json.dumps({k: t[k] for k in ("verified", "one_imaginary_mode",
                                            "reactant_complex_has_reactant_bonds", "ts_from_separated_kj",
                                            "complex_from_separated_kj", "span_kj")}))
        if "barrier_refinement" in t:
            print("Calibrated barrier:", json.dumps(t["barrier_refinement"]))
        print("TS imaginary:", t["points"]["ts"]["imaginary_cm1"])
