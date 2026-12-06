# Organic Synthesis Planner - transition-state refinement (OSP-MECH-02).
# See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""From a scan's transition-state guess to a verified transition state.

For each elementary step of a scan:
1. Sella optimises the highest frame to a first-order saddle point
   (GFN2-xTB forces through xtbase.XTB, same solvent as the scan).
2. xtb --hess gives the frequencies (exactly one imaginary mode expected)
   and the RRHO free-energy correction.
3. A Sella IRC runs down both sides of the saddle; both ends are optimised
   (xtb --ohess), giving the minima the TS really connects.
4. The step is "verified" when there is one imaginary mode and the two IRC
   minima differ in the bonds that the step forms and breaks.

Free energies use the RRHO model at 298.15 K. Barriers relative to the
separated reactants include the 1 atm -> 1 M standard-state change for a
bimolecular step (-RT ln 24.46 = -7.9 kJ/mol)."""
import json
import math
import os
import re
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from ase import Atoms
from sella import IRC, Sella

import analyze
import xtbase
import xtbio

IRC_STEPS = 40
SOFT_CM1 = 50.0    # an imaginary mode this soft means a nearly flat saddle
R_KJ = 0.0083144626
T = 298.15
STD_STATE_KJ = -R_KJ * T * math.log(24.46)   # bimolecular 1 atm -> 1 M


def parse_hess(out, vib_text):
    """Frequencies (cm-1, imaginary as negative) and thermo from xtb --hess."""
    freqs = []
    for ln in vib_text.splitlines():
        p = ln.split()
        if not p or p[0].startswith(("$", "#")):
            continue
        vals = p[1:]
        if vals and vals[0].isalpha():
            vals = vals[1:]
        try:
            f = float(vals[0])
        except (IndexError, ValueError):
            continue
        if abs(f) > 1.0:
            freqs.append(f)
    def grab(pat):
        m = re.findall(pat, out)
        return float(m[-1]) if m else None
    return {"freqs_cm1": freqs,
            "imaginary_cm1": [f for f in freqs if f < -20.0],
            "energy_eh": grab(r"TOTAL ENERGY\s+(-?\d+\.\d+)"),
            "g_rrho_eh": grab(r"G\(RRHO\) contrib\.\s+(-?\d+\.\d+)"),
            "free_energy_eh": grab(r"TOTAL FREE ENERGY\s+(-?\d+\.\d+)")}


def one_imaginary(imag):
    """One clear imaginary mode. Extra modes softer than SOFT_CM1 are
    numerical noise from methyl rotors and flat solvent cavities."""
    return bool(imag) and sum(1 for f in imag if f < -SOFT_CM1) <= 1


def status(step):
    """verified / barrierless / failed, from a refined step's saved fields."""
    if "ts" not in step:
        return "failed"
    if step["converged"] and one_imaginary(step["ts"]["imaginary_cm1"]):
        if step["irc_connects"]:
            return "verified"
        # Both IRC ends already show the step's bond change: no saddle
        # separates them at this level, so the step has no real barrier.
        r, p = step["reactant_side"]["bonds"], step["product_side"]["bonds"]
        if r == p and all(r.get(b) for b in step["formed"]) and not any(
                r.get(b) for b in step["broken"]):
            return "barrierless"
    return "failed"


def hessian(work, sym, xyz, charge, solvent, threads, optimise=False):
    os.makedirs(work, exist_ok=True)
    xtbio.write_xyz(os.path.join(work, "h.xyz"), sym, xyz)
    code, out = xtbio.run(work, ["h.xyz", "--gfn", "2", "--chrg", str(charge),
                                 "--ohess" if optimise else "--hess"]
                          + xtbio.solvent_args(solvent), threads, timeout=3600)
    vib = os.path.join(work, "vibspectrum")
    if code != 0 or not os.path.exists(vib):
        raise RuntimeError("xtb hessian failed: " + out[-300:].replace("\n", " "))
    res = parse_hess(out, open(vib).read())
    opt = os.path.join(work, "xtbopt.xyz")
    res["optimized"] = bool(optimise and os.path.exists(opt)
                            and "GEOMETRY OPTIMIZATION CONVERGED" in out.upper())
    res["xyz"] = xtbio.read_frames(opt)[-1][2] if optimise and os.path.exists(opt) else xyz
    return res


def _wbo(work, sym, xyz, charge, solvent, threads):
    return xtbio.single_point(work, sym, xyz, charge, solvent, threads)["wbo"]


def _has(wbo, name_pairs, sym):
    """Which of the named bonds ('C2-N16') are present (order >= 0.5)."""
    out = {}
    for name in name_pairs:
        a, b = name.split("-")
        i = int(re.sub(r"\D", "", a)) - 1
        j = int(re.sub(r"\D", "", b)) - 1
        out[name] = wbo.get(tuple(sorted((i, j))), 0.0) >= analyze.BOND
    return out


def refine_step(work, sym, guess, step, charge, solvent, threads=4):
    os.makedirs(work, exist_ok=True)
    atoms = Atoms(sym, positions=guess)
    atoms.calc = xtbase.XTB(charge, solvent, threads, os.path.join(work, "calc"))
    converged = False
    for internal in (True, False):
        try:
            opt = Sella(atoms, order=1, internal=internal, logfile=os.path.join(work, "sella.log"))
            converged = bool(opt.run(fmax=0.01, steps=300))
            break
        except Exception:  # noqa: BLE001 - retry in Cartesian coordinates
            atoms.positions = guess
    ts_xyz = atoms.positions.copy()
    h = hessian(os.path.join(work, "hess"), sym, ts_xyz, charge, solvent, threads)
    def down(direction):
        # The IRC only has to leave the saddle into the right basin; the free
        # optimisation (xtb --ohess) then finds the minimum. Both directions
        # run at once, each with half the threads.
        t = max(1, threads // 2)
        a = Atoms(sym, positions=ts_xyz)
        a.calc = xtbase.XTB(charge, solvent, t, os.path.join(work, f"calc_{direction}"))
        try:
            IRC(a, dx=0.25, eta=1e-4, gamma=0, logfile=os.path.join(work, f"irc_{direction}.log")
                ).run(fmax=0.1, steps=IRC_STEPS, direction=direction)
        except Exception:  # noqa: BLE001 - keep what the IRC reached
            pass
        m = hessian(os.path.join(work, f"min_{direction}"), sym, a.positions, charge, solvent,
                    t, optimise=True)
        orders = _wbo(os.path.join(work, f"wbo_{direction}"), sym, m["xyz"], charge, solvent, t)
        m["bonds"] = _has(orders, step["formed"] + step["broken"], sym)
        m["intermediate_check"] = analyze.intermediate_check(
            sym, m["xyz"], orders, charge, converged=m["optimized"],
            minimum_verified=bool(m["freqs_cm1"]) and not m["imaginary_cm1"])
        return m
    with ThreadPoolExecutor(2) as pool:
        ends = dict(zip(("forward", "reverse"), pool.map(down, ("forward", "reverse"))))
    # Reactant side: the formed bonds absent. Product side: present.
    def score(e):
        return sum(e["bonds"][b] for b in step["formed"]) - sum(e["bonds"][b] for b in step["broken"])
    react, prod = sorted(ends, key=lambda d: score(ends[d]))
    connects = score(ends[prod]) > score(ends[react])
    one_imag = one_imaginary(h["imaginary_cm1"])
    return {
        "converged": converged, "force_calls": atoms.calc.calls,
        "soft_mode": one_imag and abs(min(h["imaginary_cm1"])) < SOFT_CM1,
        "ts": {k: v for k, v in h.items() if k != "xyz"}, "ts_xyz": ts_xyz.tolist(),
        "reactant_side": {k: (v.tolist() if k == "xyz" else v) for k, v in ends[react].items()},
        "product_side": {k: (v.tolist() if k == "xyz" else v) for k, v in ends[prod].items()},
        "one_imaginary_mode": one_imag, "irc_connects": connects,
        "verified": converged and one_imag and connects,
        "dG_barrier_kj": round((h["free_energy_eh"] - ends[react]["free_energy_eh"])
                               * xtbio.HARTREE_KJ, 1),
        "dE_barrier_kj": round((h["energy_eh"] - ends[react]["energy_eh"]) * xtbio.HARTREE_KJ, 1),
    }


def refine(scan_dir, threads=4):
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    frames = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))
    sym = frames[0][1]
    q, solvent = r["charge"], r["solvent"]
    ix = r["indices"]
    out = os.path.join(scan_dir, "refine")
    # Separated reactants: free energies for barriers from separated species.
    sep = {}
    for part, sub in (("el", "el"), ("nu", "nu")):
        f = xtbio.read_frames(os.path.join(scan_dir, sub, "xtbopt.xyz"))[-1]
        sep[part] = hessian(os.path.join(out, f"sep_{part}"), f[1], f[2],
                            ix[f"{part}_charge"], solvent, threads, optimise=True)
    g_sep = sep["el"]["free_energy_eh"] + sep["nu"]["free_energy_eh"]
    steps = []
    for n, s in enumerate(r["mechanism"]["steps"]):
        try:
            st = refine_step(os.path.join(out, f"step{n + 1}"), sym, frames[s["ts_frame"]][2], s, q,
                             solvent, threads)
            st["dG_from_separated_kj"] = round((st["ts"]["free_energy_eh"] - g_sep)
                                               * xtbio.HARTREE_KJ + STD_STATE_KJ, 1)
        except Exception as e:  # noqa: BLE001 - report the failed step, keep going
            st = {"error": f"{type(e).__name__}: {e}"[:300], "verified": False}
        st.update({"formed": s["formed"], "broken": s["broken"], "scan_ts_frame": s["ts_frame"]})
        steps.append(st)
    return summarise(out, solvent, sep, steps)


def summarise(out, solvent, sep, steps):
    lowest = 0.0   # separated reactants at 1 M
    for s in steps:
        s["status"] = status(s)
        s["verified"] = s["status"] == "verified"
        if "ts" in s:
            # Energetic span: this TS above the lowest state before it.
            lowest = min(lowest, s["dG_from_separated_kj"] - s["dG_barrier_kj"])
            s["dG_span_kj"] = round(s["dG_from_separated_kj"] - lowest, 1)
    intermediates = []
    for n, s in enumerate(steps[:-1], 1):
        end = s.get("product_side", {})
        if not end:
            continue
        check = end.get("intermediate_check", {"status": "candidate", "reason": "legacy-result"})
        if check["status"] == "verified-minimum" and s["status"] not in ("verified", "barrierless"):
            check = {"status": "candidate", "reason": "incoming-path-not-verified"}
        intermediates.append({"after_step": n, **check})
    ok = [s for s in steps if s["status"] == "verified"]
    res = {"method": f"GFN2-xTB/ALPB({solvent}); Sella TS + IRC; RRHO 298.15 K",
           "separated": {p: {k: v for k, v in d.items() if k != "xyz"} for p, d in sep.items()},
           "steps": steps,
           "intermediates": [x for x in intermediates if x["status"] == "verified-minimum"],
           "intermediate_candidates": [x for x in intermediates if x["status"] != "verified-minimum"],
           "all_verified": bool(steps) and all(s["status"] in ("verified", "barrierless")
                                               for s in steps) and bool(ok),
           "step_status": [s["status"] for s in steps],
           # The rate-limiting barrier: highest verified TS. Barrierless steps
           # and failed refinements do not count.
           "highest_dG_from_separated_kj": max((s["dG_from_separated_kj"] for s in ok), default=None),
           "highest_dG_from_complex_kj": max((s["dG_barrier_kj"] for s in ok), default=None),
           "dG_span_kj": max((s["dG_span_kj"] for s in ok), default=None)}
    with open(os.path.join(out, "refine.json"), "w", encoding="ascii") as f:
        json.dump(res, f, indent=1)
    return res


def irc_end_geometries(refined):
    """(label, xyz) of every stationary point, for the DFT stage."""
    pts = []
    for n, s in enumerate(refined["steps"]):
        if "ts" not in s:
            continue
        if n == 0:
            pts.append(("reactant_complex", np.array(s["reactant_side"]["xyz"])))
        pts.append((f"ts{n + 1}", np.array(s["ts_xyz"])))
        label = "product_complex" if n == len(refined["steps"]) - 1 else f"intermediate{n + 1}"
        check = s["product_side"].get("intermediate_check")
        if label == "product_complex" or check is None or (
                check["status"] == "verified-minimum" and status(s) in ("verified", "barrierless")):
            pts.append((label, np.array(s["product_side"]["xyz"])))
    return pts
