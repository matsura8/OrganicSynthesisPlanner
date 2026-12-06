# Organic Synthesis Planner - SAPT along the approach (OSP-MECH-02).
# See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Psi4 SAPT0 on the scan frames before the bond forms.

SAPT splits the interaction between the two reactants into electrostatics,
exchange (Pauli repulsion), induction (polarisation, including charge
transfer) and dispersion. It is a perturbation theory for weakly bound
pairs, so it is only run on frames where the forming bond's Wiberg order is
still below 0.1. That is the encounter region, where it explains which forces
steer the approach.

Level: SAPT0/jun-cc-pVDZ, density fitting, gas phase (Psi4's SAPT has no
implicit solvent). Systems with elements beyond Kr (Pd) are skipped: the
SAPT code needs all-electron basis sets."""
import csv
import json
import os
import time

KCAL_KJ = 4.184
HEAVY = {"Pd", "Pt", "Rh", "Ru", "Ag", "I", "Sn"}
TERMS = {"elst": "SAPT ELST ENERGY", "exch": "SAPT EXCH ENERGY",
         "ind": "SAPT IND ENERGY", "disp": "SAPT DISP ENERGY", "total": "SAPT0 TOTAL ENERGY"}


def _geom(sym, xyz, n_el, q_el, q_nu):
    a = "\n".join(f"{s} {x:.8f} {y:.8f} {z:.8f}" for s, (x, y, z) in zip(sym[:n_el], xyz[:n_el]))
    b = "\n".join(f"{s} {x:.8f} {y:.8f} {z:.8f}" for s, (x, y, z) in zip(sym[n_el:], xyz[n_el:]))
    return (f"{q_el} 1\n{a}\n--\n{q_nu} 1\n{b}\n"
            "units angstrom\nsymmetry c1\nno_com\nno_reorient\n")


def frame_sapt(sym, xyz, n_el, q_el, q_nu, basis="jun-cc-pvdz", threads=8, memory="6 GB",
               scratch=None):
    import psi4
    psi4.core.be_quiet()
    psi4.core.clean()
    psi4.core.clean_options()
    psi4.set_memory(memory)
    psi4.set_num_threads(threads)
    if scratch:
        psi4.core.IOManager.shared_object().set_default_path(scratch)
    psi4.geometry(_geom(sym, xyz, n_el, q_el, q_nu))
    psi4.set_options({"basis": basis, "scf_type": "df", "freeze_core": True})
    psi4.energy("sapt0")
    out = {k: psi4.variable(v) * 627.5094740631 * KCAL_KJ for k, v in TERMS.items()}
    psi4.core.clean()
    return out


def run(scan_dir, threads=8, max_frames=6, max_wbo=0.1):
    import xtbio
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    ix = r["indices"]
    frames = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))
    sym = frames[0][1]
    out_dir = os.path.join(scan_dir, "sapt")
    os.makedirs(out_dir, exist_ok=True)
    if HEAVY & set(sym):
        res = {"skipped": "SAPT0 needs all-electron basis sets; this system has "
                          + ", ".join(sorted(HEAVY & set(sym)))}
        json.dump(res, open(os.path.join(out_dir, "sapt.json"), "w"), indent=1)
        return res
    prof = list(csv.DictReader(open(os.path.join(scan_dir, "profile.csv"))))
    cand = [int(p["frame"]) for p in prof
            if p["stage"] in ("approach", "synchronous") and float(p["wbo_forming"]) < max_wbo]
    step = max(1, len(cand) // max_frames)
    pick = cand[::step][:max_frames]
    rows = []
    for k in pick:
        t0 = time.time()
        try:
            e = frame_sapt(sym, frames[k][2], ix["n_el"], ix["el_charge"], ix["nu_charge"],
                           threads=threads, scratch=out_dir)
        except Exception as ex:  # noqa: BLE001 - basis missing etc.: retry once with cc-pVDZ
            try:
                e = frame_sapt(sym, frames[k][2], ix["n_el"], ix["el_charge"], ix["nu_charge"],
                               basis="cc-pvdz", threads=threads, scratch=out_dir)
                e["basis"] = "cc-pvdz"
            except Exception as ex2:  # noqa: BLE001
                rows.append({"frame": k, "error": f"{type(ex).__name__}: {ex}; {ex2}"[:300]})
                continue
        e = {key: (round(v, 2) if isinstance(v, float) else v) for key, v in e.items()}
        e.update({"frame": k, "d_forming": float(prof[k]["d_forming"]),
                  "seconds": round(time.time() - t0, 1)})
        rows.append(e)
    ok = [x for x in rows if "total" in x]
    closest = min(ok, key=lambda x: x["d_forming"]) if ok else None
    res = {"method": "SAPT0/jun-cc-pVDZ (DF, frozen core), gas phase, kJ/mol", "frames": rows}
    if closest:
        attractive = {t: -closest[t] for t in ("elst", "ind", "disp") if closest[t] < 0}
        res["closest_frame"] = closest["frame"]
        res["dominant_attraction"] = max(attractive, key=attractive.get) if attractive else None
    json.dump(res, open(os.path.join(out_dir, "sapt.json"), "w"), indent=1)
    return res
