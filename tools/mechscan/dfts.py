# Organic Synthesis Planner - transition states optimised with DFT
# (OSP-MECH-02b). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""DFT-level saddle points, for systems where xTB is unreliable (anions,
Pd) and where DFT single points on xTB geometries give no barrier.

Starting from the verified xTB TS of the rate-limiting step, Sella optimises
a first-order saddle point with PySCF forces. The reactant-side minimum and
the separated reactants are optimised at the same level. A DFT Hessian gives
frequencies (one imaginary mode at the TS, none at minima) and the RRHO
free-energy correction at 298.15 K.

Level: wB97X-D3BJ with def2-SVPD (diffuse functions) when any fragment is
charged, def2-SVP otherwise; IEF-PCM with the solvent's dielectric constant."""
import json
import os
import time

import numpy as np
from ase import Atoms
from ase.calculators.calculator import Calculator, all_changes
from sella import Sella

import dft
import pool
import refine
import xtbio

EV = 27.211386245988
BOHR = 0.529177210903


def basis_for(charges):
    """Diffuse functions whenever a reacting fragment carries charge."""
    return "def2-svpd" if any(q != 0 for q in charges) else dft.BASIS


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


class PySCF(Calculator):
    """Energy and forces from PySCF; reuses the last density as a guess."""
    implemented_properties = ["energy", "forces"]

    def __init__(self, charge, solvent, basis, **kw):
        super().__init__(**kw)
        self.charge, self.solvent, self.basis = charge, solvent, basis
        self.dm, self.calls = None, 0

    def calculate(self, atoms=None, properties=("energy",), system_changes=all_changes):
        super().calculate(atoms, properties, system_changes)
        if pool.enabled():
            # One "+grad" pyscfprops job per force call on the runner pool
            # (GPU runners make each call seconds instead of minutes).
            self.calls += 1
            props, _ = pool.Pool().compute(
                [(atoms.get_chemical_symbols(), atoms.positions)], self.charge,
                pool.method_string("wB97X-D3BJ", self.basis, gradient=True),
                pool.solvent_string(self.solvent))
            g = np.array(props[0]["gradient"]).reshape(-1, 3)
            self.results = {"energy": float(props[0]["energy"]) * EV, "forces": -g * EV / BOHR}
            return
        mf = _mf(atoms.get_chemical_symbols(), atoms.positions, self.charge, self.solvent, self.basis)
        e = mf.kernel(dm0=self.dm) if self.dm is not None and self.dm.shape[0] == mf.mol.nao \
            else mf.kernel()
        if not mf.converged:
            mf = mf.newton()
            e = mf.kernel()
        self.dm, self.calls = mf.make_rdm1(), self.calls + 1
        g = mf.nuc_grad_method().kernel()
        self.results = {"energy": float(e) * EV, "forces": -np.asarray(g) * EV / BOHR}


def thermo(sym, xyz, charge, solvent, basis):
    """Energy in solvent; frequencies and the RRHO correction from an
    analytic gas-phase Hessian at the same geometry (the PCM Hessian is
    about 100x slower and changes thermal corrections little)."""
    from pyscf.hessian import thermo as th
    mf = _mf(sym, xyz, charge, solvent, basis)
    e = float(mf.kernel())
    out = {"energy_eh": e}
    try:
        gas = _mf(sym, xyz, charge, "gas", basis)
        e_gas = float(gas.kernel())
        h = gas.Hessian().kernel()
        mf, e_ref = gas, e_gas
        fr = th.harmonic_analysis(mf.mol, h)
        t = th.thermo(mf, fr["freq_au"], 298.15, 101325)
        freqs = [float(np.real(f)) if np.isreal(f) else -float(abs(np.imag(f)))
                 for f in fr["freq_wavenumber"]]
        g_rrho = float(t["G_tot"][0]) - e_ref
        out.update({"freqs_cm1": freqs, "imaginary_cm1": [f for f in freqs if f < -20.0],
                    "g_rrho_eh": g_rrho, "free_energy_eh": e + g_rrho})
    except Exception as ex:  # noqa: BLE001 - no Hessian for this setup
        out["hessian_error"] = f"{type(ex).__name__}: {ex}"[:200]
    return out


def optimise(sym, xyz, charge, solvent, basis, order, fmax=0.02, steps=80, log=None):
    a = Atoms(sym, positions=xyz)
    a.calc = PySCF(charge, solvent, basis)
    conv = bool(Sella(a, order=order, internal=True, logfile=log).run(fmax=fmax, steps=steps))
    return a.positions.copy(), conv, a.calc.calls


def run(scan_dir, threads=8):
    from pyscf import lib
    lib.num_threads(threads)
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    ref = json.load(open(os.path.join(scan_dir, "refine", "refine.json")))
    ix, q, solvent = r["indices"], r["charge"], r["solvent"]
    sym = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))[0][1]
    basis = basis_for([q, ix["el_charge"], ix["nu_charge"]])
    out = os.path.join(scan_dir, "dft_ts")
    os.makedirs(out, exist_ok=True)
    ok = [s for s in ref["steps"] if refine.status(s) == "verified"]
    if not ok:
        raise RuntimeError("no verified xTB transition state to start from")
    step = max(ok, key=lambda s: s["dG_span_kj"])
    t0 = time.time()
    res = {"method": f"{dft.XC}/{basis} (DF), IEF-PCM eps={dft.EPS.get(solvent)} ({solvent}); "
                     "Sella TS, analytic Hessian, RRHO 298.15 K, 1 M",
           "basis": basis, "step": {"formed": step["formed"], "broken": step["broken"]}}
    ts_xyz, conv, calls = optimise(sym, np.array(step["ts_xyz"]), q, solvent, basis, 1,
                                   log=os.path.join(out, "sella_ts.log"))
    res["ts"] = thermo(sym, ts_xyz, q, solvent, basis)
    res["ts"].update({"converged": conv, "force_calls": calls, "xyz": ts_xyz.tolist()})
    rc_xyz, conv_rc, _ = optimise(sym, np.array(step["reactant_side"]["xyz"]), q, solvent, basis, 0,
                                  log=os.path.join(out, "sella_rc.log"))
    res["reactant_complex"] = thermo(sym, rc_xyz, q, solvent, basis)
    res["reactant_complex"]["converged"] = conv_rc
    sep = {}
    for part in ("el", "nu"):
        f = xtbio.read_frames(os.path.join(scan_dir, "refine", f"sep_{part}", "xtbopt.xyz"))[-1]
        x, c, _ = optimise(f[1], f[2], ix[f"{part}_charge"], solvent, basis, 0,
                           log=os.path.join(out, f"sella_{part}.log"))
        sep[part] = thermo(f[1], x, ix[f"{part}_charge"], solvent, basis)
        sep[part]["converged"] = c
    res["separated"] = sep
    kj = xtbio.HARTREE_KJ
    key = "free_energy_eh" if all("free_energy_eh" in d for d in (res["ts"], res["reactant_complex"],
                                                                    sep["el"], sep["nu"])) else "energy_eh"
    g_sep = sep["el"][key] + sep["nu"][key]
    shift = refine.STD_STATE_KJ if key == "free_energy_eh" else 0.0
    g_ts = (res["ts"][key] - g_sep) * kj + shift
    g_rc = (res["reactant_complex"][key] - g_sep) * kj + shift
    res.update({
        "quantity": "dG" if key == "free_energy_eh" else "dE (no Hessian)",
        "ts_from_separated_kj": round(g_ts, 1), "complex_from_separated_kj": round(g_rc, 1),
        "span_kj": round(g_ts - min(0.0, g_rc), 1),
        "one_imaginary_mode": len(res["ts"].get("imaginary_cm1", [])) == 1,
        "seconds": round(time.time() - t0, 1),
    })
    res["verified"] = res["ts"]["converged"] and res["one_imaginary_mode"]
    with open(os.path.join(out, "dft_ts.json"), "w", encoding="ascii") as f:
        json.dump(res, f, indent=1)
    return res
