# Organic Synthesis Planner - staged approach scan (OSP-MECH-01).
# See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Bring the two species together and let the bonds rearrange.

Two relaxed-scan paths are run, and the one with the lower highest point is
kept, since a relaxed scan only gives an upper bound on the barrier:

- sequential: drive the forming bond to its bond length (everything else
  free). If the leaving group is still bonded, optimise the end point
  freely; if the new bond survives, it is an intermediate. Then stretch the
  breaking bond.
- synchronous: drive the forming and the breaking bond together.

Both end with a free optimisation (product complex). Every frame gets a
GFN2-xTB single point with Fukui indices: energy, HOMO/LUMO, dipole,
charges, Wiberg bond orders."""
import csv
import json
import math
import os
import shutil
from concurrent.futures import ThreadPoolExecutor

import numpy as np

import analyze
import build
import xtbio

STEP_A = 0.08     # scan step (A)
BREAK_BY = 1.8    # how far the breaking bond is stretched (A)
FORCE = 1.0       # constraint force constant (Eh/bohr^2)


def _dist(x, i, j):
    return float(np.linalg.norm(x[i] - x[j]))


def _scan(work, sym, xyz, charge, solvent, coords, threads, hold=None):
    """Relaxed scan; coords = [(i, j, d_from, d_to), ...] driven together."""
    n = max(3, max(int(math.ceil(abs(c[2] - c[3]) / STEP_A)) + 1 for c in coords))
    inp = f"$constrain\n force constant={FORCE}\n"
    for i, j, d0, _ in coords:
        inp += f" distance: {i + 1}, {j + 1}, {d0:.4f}\n"
    if hold:
        inp += f" distance: {hold[0] + 1}, {hold[1] + 1}, {hold[2]:.4f}\n"
    inp += "$scan\n mode=concerted\n"
    for k, (_, _, d0, d1) in enumerate(coords):
        inp += f" {k + 1}: {d0:.4f}, {d1:.4f}, {n}\n"
    inp += "$end\n"
    os.makedirs(work, exist_ok=True)
    xtbio.write_xyz(os.path.join(work, "in.xyz"), sym, xyz)
    with open(os.path.join(work, "scan.inp"), "w", encoding="ascii") as f:
        f.write(inp)
    code, out = xtbio.run(work, ["in.xyz", "--gfn", "2", "--chrg", str(charge), "--opt",
                                 "--input", "scan.inp"] + xtbio.solvent_args(solvent), threads)
    path = os.path.join(work, "xtbscan.log")
    if not os.path.exists(path):
        raise RuntimeError("xtb scan failed: " + out[-400:].replace("\n", " "))
    return [f[2] for f in xtbio.read_frames(path)]


def _wbo(work, sym, x, charge, solvent, threads, i, j):
    r = xtbio.single_point(work, sym, x, charge, solvent, threads)
    return r["wbo"].get(tuple(sorted((i, j))), 0.0)


def _sequential(out, c, m, solvent, threads):
    sym, q, iN, iC, iL = c["sym"], c["charge"], c["nu_atom"], c["el_atom"], c["leaving"]
    x = c["xyz"]
    geoms = _scan(os.path.join(out, "s1"), sym, x, q, solvent,
                  [(iN, iC, _dist(x, iN, iC), m["form_end"])], threads)
    stage, inter = ["approach"] * len(geoms), []
    x = geoms[-1]
    if _wbo(os.path.join(out, "chk1"), sym, x, q, solvent, threads, iC, iL) >= analyze.BOND:
        _, xr = xtbio.optimise(os.path.join(out, "relax1"), sym, x, q, solvent, threads)
        hold = None
        if _wbo(os.path.join(out, "chk2"), sym, xr, q, solvent, threads, iN, iC) >= analyze.BOND:
            geoms.append(xr)          # a stable adduct: intermediate
            stage.append("intermediate_candidate")
            inter.append(len(geoms) - 1)
            x = xr
        else:                         # adduct falls apart: hold the forming bond
            hold = (iN, iC, m["form_end"])
        dl = _dist(x, iC, iL)
        s2 = _scan(os.path.join(out, "s2"), sym, x, q, solvent,
                   [(iC, iL, dl, dl + BREAK_BY)], threads, hold)
        geoms += s2
        stage += ["leaving"] * len(s2)
    return geoms, stage, inter


def _synchronous(out, c, m, solvent, threads):
    sym, q, iN, iC, iL = c["sym"], c["charge"], c["nu_atom"], c["el_atom"], c["leaving"]
    x = c["xyz"]
    dl = _dist(x, iC, iL)
    geoms = _scan(os.path.join(out, "sync"), sym, x, q, solvent,
                  [(iN, iC, _dist(x, iN, iC), m["form_end"]), (iC, iL, dl, dl + BREAK_BY)],
                  threads)
    return geoms, ["synchronous"] * len(geoms), []


def _analyse(out, tag, c, nu_charge, geoms, stage, inter, e_sep, solvent, threads, workers):
    sym, q, iN, iC, iL = c["sym"], c["charge"], c["nu_atom"], c["el_atom"], c["leaving"]
    _, xp = xtbio.optimise(os.path.join(out, tag, "product"), sym, geoms[-1], q, solvent, threads)
    geoms, stage = geoms + [xp], stage + ["product"]

    def sp(k):
        try:
            return xtbio.single_point(os.path.join(out, tag, "sp", f"{k:03d}"), sym, geoms[k],
                                      q, solvent, threads)
        except RuntimeError:
            return None
    with ThreadPoolExecutor(workers) as pool:
        res = list(pool.map(sp, range(len(geoms))))
    keep = [k for k, r in enumerate(res) if r is not None]   # drop failed frames
    dropped = len(res) - len(keep)
    inter = [keep.index(i) for i in inter if i in keep]
    geoms, stage, res = [geoms[k] for k in keep], [stage[k] for k in keep], [res[k] for k in keep]
    nuc = range(c["n_el"], len(sym))
    frames = []
    for k, (g, r) in enumerate(zip(geoms, res)):
        frames.append({
            "frame": k, "stage": stage[k],
            "d_forming": round(_dist(g, iN, iC), 3), "d_breaking": round(_dist(g, iC, iL), 3),
            "e_kj": (r["energy_eh"] - e_sep) * xtbio.HARTREE_KJ,
            "homo_ev": r["homo_ev"], "lumo_ev": r["lumo_ev"], "gap_ev": r["gap_ev"],
            "dipole_debye": r["dipole_debye"],
            "wbo_forming": r["wbo"].get(tuple(sorted((iN, iC))), 0.0),
            "wbo_breaking": r["wbo"].get(tuple(sorted((iC, iL))), 0.0),
            "q_nu_atom": r["charges"][iN], "q_el_atom": r["charges"][iC],
            "q_leaving": r["charges"][iL],
            "charge_transfer": round(sum(r["charges"][j] for j in nuc) - nu_charge, 4),
            "fplus_el_atom": r["f_plus"][iC] if r["fukui"] else None,
            "fminus_nu_atom": r["f_minus"][iN] if r["fukui"] else None,
            "wbo": r["wbo"],
        })
    if not frames:
        raise RuntimeError("no successful single points along the scan")
    for f, xyz in zip(frames, geoms):
        f["xyz"] = xyz
    mech = analyze.mechanism(frames, sym, inter,
                             formed=(tuple(sorted((iN, iC))),),
                             broken=(tuple(sorted((iC, iL))),))
    info = {"frames_dropped": dropped,
            "frames_without_fukui": sum(1 for r in res if not r["fukui"])}
    return frames, geoms, mech, info


def _write(out, sym, frames, geoms):
    with open(os.path.join(out, "frames.xyz"), "w", encoding="ascii") as f:
        for fr, g in zip(frames, geoms):
            xtbio.write_xyz_stream(f, sym, g, f"frame {fr['frame']} {fr['stage']} "
                                              f"E={fr['e_kj']:.2f} kJ/mol")
    cols = [k for k in frames[0] if k not in ("wbo", "bonds", "xyz")]
    with open(os.path.join(out, "profile.csv"), "w", newline="", encoding="ascii") as f:
        w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
        w.writeheader()
        w.writerows(frames)


def _peak(frames, mech):
    return frames[mech["highest_ts_frame"]]["e_kj"] if mech["highest_ts_frame"] is not None \
        else max(f["e_kj"] for f in frames)


def run_reaction(cls, el_smiles, nu_smiles, out, threads=2, workers=4, start=3.2,
                 orientations=1, solvent=None):
    m = build.MECH[cls]
    solvent = solvent or m["solvent"]
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    el, nu = build.species(cls, el_smiles, nu_smiles)
    # Separated, optimised species: the energy zero and the starting shapes.
    e_el, el["xyz"] = xtbio.optimise(os.path.join(out, "el"), el["sym"], el["xyz"],
                                     el["charge"], solvent, threads)
    e_nu, nu["xyz"] = xtbio.optimise(os.path.join(out, "nu"), nu["sym"], nu["xyz"],
                                     nu["charge"], solvent, threads)
    e_sep = e_el + e_nu
    paths, placed = {}, {}
    for v in range(orientations):
        c = build.place(cls, el, nu, start, variant=v)
        for name, fn in (("sequential", _sequential), ("synchronous", _synchronous)):
            tag = name if orientations == 1 else f"o{v}_{name}"
            placed[tag] = c
            try:
                g, st, inter = fn(os.path.join(out, tag), c, m, solvent, threads)
                paths[tag] = _analyse(out, tag, c, nu["charge"], g, st, inter, e_sep, solvent,
                                      threads, workers)
            except RuntimeError as e:
                paths[tag] = e
    ok = {t: p for t, p in paths.items() if not isinstance(p, Exception)}
    if not ok:
        raise RuntimeError("; ".join(f"{t}: {p}" for t, p in paths.items()))
    # An already evaluated alternative can replace a drifting seed.
    c0 = placed[next(iter(ok))]
    formed_pair = tuple(sorted((c0["nu_atom"], c0["el_atom"])))
    broken_pair = tuple(sorted((c0["el_atom"], c0["leaving"])))
    clean = {t: p for t, p in ok.items()
             if not p[2]["pathway_tracking"]["possible_drift"]
             and formed_pair in p[0][-1]["bonds"] - p[0][0]["bonds"]
             and broken_pair in p[0][0]["bonds"] - p[0][-1]["bonds"]}
    best = min(clean or ok, key=lambda t: _peak(ok[t][0], ok[t][2]))
    frames, geoms, mech, info = ok[best]
    c = placed[best]
    sym = c["sym"]
    _write(out, sym, frames, geoms)
    iN, iC, iL = c["nu_atom"], c["el_atom"], c["leaving"]
    ts = mech["highest_ts_frame"]
    result = {
        "class": cls, "label": m["label"], "electrophile": el["smiles"], "partner": nu["smiles"],
        "solvent": solvent, "charge": c["charge"],
        "method": f"GFN2-xTB relaxed scans, ALPB({solvent})",
        "atoms": {"nu": f"{sym[iN]}{iN + 1}", "el": f"{sym[iC]}{iC + 1}",
                  "leaving": f"{sym[iL]}{iL + 1}"},
        "indices": {"nu": iN, "el": iC, "leaving": iL, "n_el": c["n_el"],
                    "el_charge": el["charge"], "nu_charge": nu["charge"]},
        "separated_eh": {"el": e_el, "nu": e_nu},
        "path": best,
        "paths": {t: ({"error": str(p)} if isinstance(p, Exception) else
                      {"verdict": p[2]["verdict"], "overall_barrier_kj": p[2]["overall_barrier_kj"],
                       "peak_e_kj": round(_peak(p[0], p[2]), 1),
                       "possible_drift": p[2]["pathway_tracking"]["possible_drift"]})
                  for t, p in paths.items()},
        "n_frames": len(frames), **info, "mechanism": mech,
        "ts_guess": {k: frames[ts][k] for k in
                     ("d_forming", "d_breaking", "wbo_forming", "wbo_breaking",
                      "charge_transfer", "gap_ev", "dipole_debye")} if ts is not None else None,
    }
    with open(os.path.join(out, "result.json"), "w", encoding="ascii") as f:
        json.dump(result, f, indent=2)
    return result
