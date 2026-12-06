# Organic Synthesis Planner - transition states optimised with DFT
# (OSP-MECH-02c). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""DFT-level saddle points, for systems where xTB is unreliable (anions,
Pd) and where DFT single points on xTB geometries give no barrier.

Starting from a verified (or the highest) xTB TS of a step, Sella optimises a
first-order saddle point with DFT forces; the reactant side and the separated
reactants are optimised at the same level, all at the same time.

With OSP_DFT_POOL set, every force call is a pyscfprops "+grad" job on the
runner pool, and each stationary point gets a finite-difference Hessian from
6N pool gradients in one parallel batch (fdhess.py): DFT frequencies and RRHO
free energies in the same solvent model. A TS is verified when Sella
converged, exactly one imaginary mode is left, and short downhill
optimisations started +/- along that mode end in basins that differ in the
bonds the step forms and breaks.

Without the pool the same runs locally (PySCF forces; analytic gas-phase
Hessian), which is only practical for small systems.

Level: wB97X-D3BJ with def2-SVPD when any fragment is charged, def2-SVP
otherwise; IEF-PCM with the solvent's dielectric constant."""
import hashlib
import json
import os
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from ase import Atoms
from ase.calculators.calculator import Calculator, all_changes
from ase.data import atomic_masses, atomic_numbers
from sella import Sella

import analyze
import dft
import fdhess
import optsens
import pool
import refine
import xtbio

EV = 27.211386245988
BOHR = 0.529177210903
# Displacements along the imaginary mode for the downhill checks: the smallest
# one that has lowered the energy by KICK_DROP_KJ is used. On a flat saddle a
# short kick leaves forces below the optimiser's limit and it stops at the TS.
KICKS_ANG = (0.15, 0.3, 0.45, 0.6, 0.8)
KICK_DROP_KJ = 2.0


def basis_for(charges):
    return dft.basis_for(charges)


def _mf(sym, xyz, charge, solvent, basis):
    import pyscf.dispersion  # noqa: F401
    from pyscf import dft as pdft
    mol = dft._mol(sym, xyz, charge, basis)
    mf = pdft.RKS(mol, xc=dft.XC).density_fit()
    if solvent and solvent != "gas":
        mf = mf.PCM()
        mf.with_solvent.method = "IEF-PCM"
        mf.with_solvent.eps = dft.EPS[solvent]
    mf.conv_tol, mf.max_cycle = 1e-9, 200
    return mf


def pool_batch(items, charge, solvent, basis):
    """Energies, gradients and Mayer orders for many structures at once."""
    props, _ = pool.Pool().compute([(s, x) for s, x in items], charge,
                                   pool.method_string("wB97X-D3BJ", basis, gradient=True),
                                   pool.solvent_string(solvent))
    if len(props) != len(items) or any(
        not prop.get("converged")
        or not np.isfinite(prop.get("energy", np.nan))
        or np.asarray(prop.get("gradient", [])).size != 3 * len(symbols)
        or not np.isfinite(prop["gradient"]).all()
        for (symbols, _), prop in zip(items, props)
    ):
        raise RuntimeError("Pool returned an unconverged or incomplete DFT gradient")
    return props


class DFT(Calculator):
    """Energy and forces: one pool job per call, or local PySCF."""
    implemented_properties = ["energy", "forces"]

    def __init__(self, charge, solvent, basis, **kw):
        super().__init__(**kw)
        self.charge, self.solvent, self.basis = charge, solvent, basis
        self.dm, self.calls, self.last = None, 0, None

    def calculate(self, atoms=None, properties=("energy",), system_changes=all_changes):
        super().calculate(atoms, properties, system_changes)
        self.calls += 1
        sym = atoms.get_chemical_symbols()
        if pool.enabled():
            p = pool_batch([(sym, atoms.positions.copy())], self.charge, self.solvent, self.basis)[0]
            self.last = p
            g = np.array(p["gradient"]).reshape(-1, 3)
            self.results = {"energy": float(p["energy"]) * EV, "forces": -g * EV / BOHR}
            return
        mf = _mf(sym, atoms.positions, self.charge, self.solvent, self.basis)
        e = mf.kernel(dm0=self.dm) if self.dm is not None and self.dm.shape[0] == mf.mol.nao \
            else mf.kernel()
        if not mf.converged:
            mf = mf.newton()
            e = mf.kernel()
        self.dm = mf.make_rdm1()
        g = mf.nuc_grad_method().kernel()
        self.last = {"energy": float(e)}
        self.results = {"energy": float(e) * EV, "forces": -np.asarray(g) * EV / BOHR}


def fd_hessian_ev(sym, xyz, charge, solvent, basis):
    """Finite-difference DFT Hessian (eV/A^2) from one parallel pool batch."""
    disp = fdhess.displacements(np.asarray(xyz, float))
    props = pool_batch([(sym, d) for d in disp], charge, solvent, basis)
    hes = fdhess.hessian_from_gradients([p["gradient"] for p in props], len(sym))
    return hes * EV / BOHR ** 2


def _mayer_orders(props):
    return {(min(i, j), max(i, j)): value for i, j, value in (props or {}).get("mayer") or []}


def _track_dft_frames(frames, sym, step):
    if not frames:
        return {"frames": [], "possible_drift": [], "status": "bond-orders-unavailable"}
    pairs = set().union(*(frame["wbo"] for frame in frames))
    for frame, state in zip(frames, analyze.persistent_bonds(frames, pairs)):
        frame["bonds"] = state
    formed, broken = [
        [tuple(sorted((i, j))) for _, i, j in dft._pairs(step[key])]
        for key in ("formed", "broken")
    ]
    return analyze.pathway_tracking(frames, sym, formed, broken)


def optimise(sym, xyz, charge, solvent, basis, order, fmax=0.02, steps=80, log=None, step=None):
    traj = log[:-4] + ".traj" if log and log.endswith(".log") else None
    if traj and os.path.exists(traj) and os.path.getsize(traj) > 0:
        try:   # resume from the last geometry of an interrupted run
            from ase.io import read
            last = read(traj, index=-1)
            if last.get_chemical_symbols() == list(sym):
                xyz = last.positions.copy()
        except Exception:  # noqa: BLE001 - unreadable trajectory: start fresh
            pass
    a = Atoms(sym, positions=xyz)
    a.calc = DFT(charge, solvent, basis)
    conv = False
    kw = {}
    if order == 1 and pool.enabled():
        # Saddle searches start from an exact DFT Hessian built in parallel on
        # the pool; otherwise Sella explores the curvature with one serial
        # gradient call after another (most of an hour for 25 atoms).
        kw = {"hessian_function": lambda at: fd_hessian_ev(at.get_chemical_symbols(), at.positions,
                                                           charge, solvent, basis),
              "diag_every_n": None}
    frames = []

    def observe():
        orders = _mayer_orders(a.calc.last)
        if orders and not a.calc.check_state(a):
            frames.append({"wbo": orders, "xyz": a.positions.copy()})

    for internal in (True, False):
        try:
            opt = Sella(a, order=order, internal=internal, logfile=log, trajectory=traj,
                        append_trajectory=True, **kw)
            if step is not None and pool.enabled():
                opt.attach(observe)
            conv = bool(opt.run(fmax=fmax, steps=steps))
            break
        except Exception:  # noqa: BLE001 - retry in Cartesian coordinates
            frames.clear()
            a.positions = np.asarray(xyz, float)
    last = a.calc.last
    if step is not None:
        last = {**(last or {}), "pathway_tracking": _track_dft_frames(frames, sym, step)}
    return a.positions.copy(), conv, a.calc.calls, last


def thermo(sym, xyz, charge, solvent, basis):
    """Energy, frequencies (+ modes) and RRHO free energy at one geometry."""
    xyz = np.asarray(xyz, float)
    masses = [atomic_masses[atomic_numbers[s]] for s in sym]
    if pool.enabled():
        disp = fdhess.displacements(xyz)
        props = pool_batch([(sym, xyz)] + [(sym, d) for d in disp], charge, solvent, basis)
        e = float(props[0]["energy"])
        mayer = props[0].get("mayer")
        hes = fdhess.hessian_from_gradients([p["gradient"] for p in props[1:]], len(sym))
        source = "finite-difference Hessian from pool gradients (same solvent model)"
    else:
        from pyscf.hessian import thermo as th  # noqa: F401 - analytic Hessian path
        mayer = None
        mf = _mf(sym, xyz, charge, solvent, basis)
        e = float(mf.kernel())
        gas = _mf(sym, xyz, charge, "gas", basis)
        gas.kernel()
        hes = gas.Hessian().kernel().transpose(0, 2, 1, 3).reshape(3 * len(sym), 3 * len(sym))
        source = "analytic gas-phase Hessian (local)"
    freqs, modes = fdhess.normal_modes(hes, xyz, masses)
    g_rrho = fdhess.rrho_gibbs_eh(freqs, sym, xyz)
    return {"energy_eh": e, "freqs_cm1": [round(f, 1) for f in freqs],
            "imaginary_cm1": [round(f, 1) for f in freqs if f < -refine.SOFT_CM1],
            "small_imaginary_cm1": [round(f, 1) for f in freqs if -refine.SOFT_CM1 <= f < -20.0],
            "g_rrho_eh": g_rrho, "free_energy_eh": e + g_rrho, "hessian": source, "mayer": mayer,
            "_lowest_mode": modes[0].tolist() if modes else None}


def _bonds_present(props, names):
    bo = _mayer_orders(props)
    out = {}
    for name in names:
        a, b = name.split("-")
        i = int("".join(c for c in a if c.isdigit())) - 1
        j = int("".join(c for c in b if c.isdigit())) - 1
        out[name] = bo.get((min(i, j), max(i, j)), 0.0) >= analyze.BOND
    return out


def identify_endpoints(plus, minus, step):
    """Identify the reactant side only when all declared bond changes match."""
    formed, broken = step["formed"], step["broken"]
    reactant = {**dict.fromkeys(formed, False), **dict.fromkeys(broken, True)}
    product = {**dict.fromkeys(formed, True), **dict.fromkeys(broken, False)}
    if not reactant or reactant == product or not all(e.get("converged") for e in (plus, minus)):
        return None
    for direction, first, second in (("plus", plus, minus), ("minus", minus, plus)):
        if first.get("bonds") == reactant and second.get("bonds") == product:
            return direction
    return None


def verify_connection(sym, ts_xyz, mode, charge, solvent, basis, step, out):
    """Downhill from TS +/- a kick along the imaginary mode; compare basins."""
    names = step["formed"] + step["broken"]
    kicks = {1.0: KICKS_ANG[0], -1.0: KICKS_ANG[0]}
    e_ts = None
    if pool.enabled():
        tries = [(sg, k) for sg in (1.0, -1.0) for k in KICKS_ANG]
        props = pool_batch([(sym, np.asarray(ts_xyz, float))] +
                           [(sym, np.asarray(ts_xyz) + sg * k * np.asarray(mode)) for sg, k in tries],
                           charge, solvent, basis)
        e_ts = float(props[0]["energy"])
        drop = {t: (e_ts - float(p["energy"])) * xtbio.HARTREE_KJ for t, p in zip(tries, props[1:])}
        for sg in kicks:
            far = [k for k in KICKS_ANG if drop[(sg, k)] >= KICK_DROP_KJ]
            kicks[sg] = far[0] if far else max(KICKS_ANG, key=lambda k: drop[(sg, k)])

    def down(sign):
        x0 = np.asarray(ts_xyz) + sign * kicks[sign] * np.asarray(mode)
        x, conv, calls, last = optimise(sym, x0, charge, solvent, basis, 0, fmax=0.02, steps=100,
                                        log=os.path.join(out, f"sella_down{'+' if sign > 0 else '-'}.log"),
                                        step=step)
        bonds = _bonds_present(last, names) if pool.enabled() else None
        return {"converged": conv, "force_calls": calls, "bonds": bonds, "kick_ang": kicks[sign],
                "energy_eh": (last or {}).get("energy"), "xyz": x.tolist(),
                "pathway_tracking": (last or {}).get("pathway_tracking")}
    with ThreadPoolExecutor(2) as ex:
        plus, minus = ex.map(down, (1.0, -1.0))
    if plus["bonds"] is None:
        return {"plus": plus, "minus": minus, "connects": None}

    left = e_ts is not None and all(
        e["energy_eh"] is not None and (e_ts - e["energy_eh"]) * xtbio.HARTREE_KJ >= KICK_DROP_KJ / 2
        for e in (plus, minus)
    )
    side = identify_endpoints(plus, minus, step) if left else None
    return {"plus": plus, "minus": minus, "connects": side is not None, "left_ts": left,
            "reactant_side": side}


def run(scan_dir, threads=8, step_index=None, step=None, tag=None):
    from pyscf import lib
    lib.num_threads(threads)
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    ref = json.load(open(os.path.join(scan_dir, "refine", "refine.json")))
    ix, q, solvent = r["indices"], r["charge"], r["solvent"]
    sym = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))[0][1]
    basis = basis_for([q, ix["el_charge"], ix["nu_charge"]])
    if tag is None:
        tag = "" if step_index is None else f"_step{step_index + 1}"
    out = os.path.join(scan_dir, "dft_ts" + tag)
    os.makedirs(out, exist_ok=True)
    steps = [s for s in ref["steps"] if "ts_xyz" in s]
    if not steps and step is None:
        raise RuntimeError("no xTB transition state to start from")
    if step is not None:
        pass                          # guess supplied by the caller (dftscan.py)
    elif step_index is not None:
        step = ref["steps"][step_index]
    else:   # rate-limiting verified step, else the highest one that has a TS guess
        ok = [s for s in steps if refine.status(s) == "verified"] or steps
        step = max(ok, key=lambda s: s.get("dG_span_kj", s.get("dG_barrier_kj", 0)))
    t0 = time.time()
    res = {"method": f"{dft.XC}/{basis} (DF), IEF-PCM eps={dft.EPS.get(solvent)} ({solvent}); "
                     "Sella TS; RRHO 298.15 K (soft modes raised to 100 cm-1), 1 M",
           "basis": basis, "computed_on": "pool" if pool.enabled() else "local",
           "step": {"formed": step["formed"], "broken": step["broken"]}}

    seps = {p: xtbio.read_frames(os.path.join(scan_dir, "refine", f"sep_{p}", "xtbopt.xyz"))[-1]
            for p in ("el", "nu")}
    jobs = {
        "ts": (sym, np.array(step["ts_xyz"]), q, 1),
        "reactant_complex": (sym, np.array(step["reactant_side"]["xyz"]), q, 0),
        "el": (seps["el"][1], seps["el"][2], ix["el_charge"], 0),
        "nu": (seps["nu"][1], seps["nu"][2], ix["nu_charge"], 0),
    }

    def opt_and_thermo(key):
        s, x, c, order = jobs[key]
        level = f"{dft.XC}/{basis}/{solvent}"
        start = hashlib.sha1(np.round(np.asarray(x, float), 4).tobytes()).hexdigest()[:12]
        point, geom = (os.path.join(out, f"{n}_{key}.json") for n in ("point", "opt"))

        def saved(path):
            if os.path.exists(path):
                d = json.load(open(path))
                if d.get("level") == level and d.get("start") == start:
                    return d
            return None

        def save(path, d):
            with open(path + ".tmp", "w", encoding="ascii") as f:
                json.dump(dict(d, level=level, start=start), f)
            os.replace(path + ".tmp", path)
        th = saved(point)
        if th:                        # finished in an earlier run
            return key, th
        o = saved(geom)
        if not (o and o["converged"]):
            xo, conv, calls, last = optimise(s, x, c, solvent, basis, order,
                                             log=os.path.join(out, f"sella_{key}.log"),
                                             step=step if key == "ts" else None)
            o = {"converged": conv, "force_calls": calls, "xyz": xo.tolist()}
            if key == "ts":
                o["pathway_tracking"] = (last or {}).get("pathway_tracking")
            save(geom, o)             # before the long Hessian batch
        th = thermo(s, o["xyz"], c, solvent, basis)
        th.update({k: o[k] for k in ("converged", "force_calls", "xyz", "pathway_tracking") if k in o})
        save(point, th)
        return key, th
    with ThreadPoolExecutor(4) as ex:
        pts = dict(ex.map(opt_and_thermo, list(jobs)))
    ts = pts["ts"]
    mode = ts.pop("_lowest_mode")
    for k in pts:
        pts[k].pop("_lowest_mode", None)
    res["one_imaginary_mode"] = len(ts["imaginary_cm1"]) == 1
    res["connection"] = verify_connection(sym, ts["xyz"], mode, q, solvent, basis, step, out) \
        if res["one_imaginary_mode"] else None
    kj = xtbio.HARTREE_KJ
    g_sep = pts["el"]["free_energy_eh"] + pts["nu"]["free_energy_eh"]
    g_ts = (ts["free_energy_eh"] - g_sep) * kj + refine.STD_STATE_KJ
    g_rc = (pts["reactant_complex"]["free_energy_eh"] - g_sep) * kj + refine.STD_STATE_KJ
    # The start from xTB can relax into the bonded side (seen for dinitro SNAr):
    # then it is not a reactant complex and must not be used as one.
    rc_ok = None
    if pts["reactant_complex"].get("mayer"):
        b = _bonds_present(pts["reactant_complex"], step["formed"] + step["broken"])
        rc_ok = not any(b[x] for x in step["formed"]) and all(b[x] for x in step["broken"])
    res["reactant_complex_has_reactant_bonds"] = rc_ok
    if step_index is not None and step_index > 0:
        point = pts["reactant_complex"]
        res["intermediate_check"] = analyze.intermediate_check(
            sym, point["xyz"], _mayer_orders(point), q, converged=point["converged"],
            minimum_verified=bool(point["freqs_cm1"]) and not point["imaginary_cm1"]
            and not point["small_imaginary_cm1"])
        if rc_ok is not True and res["intermediate_check"]["status"] == "verified-minimum":
            res["intermediate_check"] = {"status": "candidate", "reason": "reactant-connectivity-unresolved"}
    res.update({
        "points": pts,
        "ts_from_separated_kj": round(g_ts, 1), "complex_from_separated_kj": None if rc_ok is False else round(g_rc, 1),
        "span_kj": round(g_ts - (0.0 if rc_ok is False else min(0.0, g_rc)), 1),
        "dE_ts_from_complex_kj": None if rc_ok is False else round((ts["energy_eh"] - pts["reactant_complex"]["energy_eh"]) * kj, 1),
        "seconds": round(time.time() - t0, 1),
    })
    conn = res["connection"] or {}
    res["verified"] = bool(ts["converged"] and res["one_imaginary_mode"] and conn.get("connects"))
    result_path = os.path.join(out, "dft_ts.json")
    with open(result_path, "w", encoding="ascii") as f:
        json.dump(res, f, indent=1)
    refinement = optsens.calibrated_barrier(res, r, sym)
    if refinement is not None:
        res["barrier_refinement"] = refinement
        with open(result_path + ".tmp", "w", encoding="ascii") as f:
            json.dump(res, f, indent=1)
        os.replace(result_path + ".tmp", result_path)
    return res


if __name__ == "__main__":
    import argparse
    ap = argparse.ArgumentParser(description="DFT transition state for one scanned reaction")
    ap.add_argument("scan_dir")
    ap.add_argument("--step", type=int, help="1-based step to refine (default: rate-limiting)")
    ap.add_argument("--threads", type=int, default=8)
    a = ap.parse_args()
    r = run(a.scan_dir, a.threads, None if a.step is None else a.step - 1)
    print(json.dumps({k: v for k, v in r.items() if k != "points"}, indent=1))
    print("TS imaginary:", r["points"]["ts"]["imaginary_cm1"], "small:", r["points"]["ts"]["small_imaginary_cm1"])
