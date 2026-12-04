# Organic Synthesis Planner - barriers and rates at the reaction temperature
# (for the M3 competition step). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Free-energy barrier, rate constant and activation parameters of a DFT
transition state at any temperature, from the frequencies dfts.py saved. No new
quantum chemistry.

  python temperature.py <dft_ts.json> [--temps 25,60,100]      (degrees C)

Reactants are the separated molecules at 1 M. What does not change with
temperature here: the electronic energies, the geometries and the solvent model
(IEF-PCM with the room-temperature dielectric constant). Soft modes are treated
as in fdhess.py, so dS is approximate."""
import argparse
import json
import math

from ase.data import atomic_numbers  # noqa: F401 - fail early without ASE

import fdhess
import xtbio

KJ = xtbio.HARTREE_KJ
R = 8.314462618e-3            # kJ/(mol K)
KB_H = 1.380649e-23 / 6.62607015e-34


def std_state_kj(t):
    """1 atm ideal gas -> 1 M for a bimolecular step (kJ/mol, negative)."""
    return -R * t * math.log(0.082057366 * t)


def rate_constant(dg_kj, t):
    """Eyring, M^-1 s^-1 for a bimolecular step (transmission coefficient 1)."""
    return KB_H * t * math.exp(-dg_kj / (R * t))


def barrier(points, symbols, t):
    """Free energy of the TS above the separated reactants at t (K), kJ/mol.
    points: the 'points' of dft_ts.json; symbols: {'ts': [...], 'el': ..., 'nu': ...}."""
    g = {k: points[k]["energy_eh"] + fdhess.rrho_gibbs_eh(points[k]["freqs_cm1"], symbols[k],
                                                         points[k]["xyz"], temperature=t)
         for k in ("ts", "el", "nu")}
    return (g["ts"] - g["el"] - g["nu"]) * KJ + std_state_kj(t)


def activation(points, symbols, t, dt=5.0):
    """(dG, dH, dS) at t: kJ/mol, kJ/mol, J/(mol K). dS = -d(dG)/dT."""
    dg = barrier(points, symbols, t)
    ds = -(barrier(points, symbols, t + dt) - barrier(points, symbols, t - dt)) / (2 * dt)
    return dg, dg + t * ds, ds * 1000.0


def split_symbols(scan_dir):
    import os
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    sym = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))[0][1]
    n = r["indices"]["n_el"]
    return {"ts": sym, "el": sym[:n], "nu": sym[n:]}


def main():
    import os
    ap = argparse.ArgumentParser(description="barrier and rate at a reaction temperature")
    ap.add_argument("dft_ts")
    ap.add_argument("--temps", default="25,60,100", help="degrees C, comma separated")
    a = ap.parse_args()
    d = json.load(open(a.dft_ts))
    sym = split_symbols(os.path.dirname(os.path.dirname(os.path.abspath(a.dft_ts))))
    print(f"stored barrier at 25 C: {d['ts_from_separated_kj']} kJ/mol, verified: {d['verified']}")
    refined = d.get("barrier_refinement", {})
    if refined.get("status") == "refined":
        print(f"calibrated barrier at 25 C: {refined['ts_from_separated_kj']} kJ/mol "
              f"({refined['method']}); temperature sweep uses the original level.")
    print(f"{'T/C':>6s}{'dG':>8s}{'dH':>8s}{'dS':>9s}{'k / M-1 s-1':>14s}{'k/k(25 C)':>11s}")
    k25 = rate_constant(barrier(d["points"], sym, 298.15), 298.15)
    for c in (float(x) for x in a.temps.split(",")):
        t = c + 273.15
        dg, dh, ds = activation(d["points"], sym, t)
        k = rate_constant(dg, t)
        print(f"{c:6.0f}{dg:8.1f}{dh:8.1f}{ds:9.1f}{k:14.3g}{k / k25:11.2f}")


if __name__ == "__main__":
    main()
