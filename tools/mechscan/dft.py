# Organic Synthesis Planner - DFT on refined stationary points (OSP-MECH-02).
# See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""PySCF single points at the GFN2-xTB stationary points (DFT//xTB).

Default level: wB97X-D3BJ/def2-SVP, density fitting, IEF-PCM with the
class's solvent dielectric constant. (SMD is not compiled into the
conda-forge PySCF build, so solvation is electrostatic only.) Pd gets the
def2 effective core potential.

Per point: energy, HOMO/LUMO, dipole, Mulliken charges, Mayer bond orders
for the bonds that form and break. At each transition state, a density
difference cube: rho(TS) - rho(fragment A) - rho(fragment B), all at the TS
geometry, which shows where electron density moves as the bonds change.

Free energies combine the DFT energy with the xTB RRHO correction:
G = E(DFT) + G_RRHO(xTB)."""
import json
import os
import re
import time

import numpy as np
from pyscf import dft, gto
from pyscf.dft import numint
from pyscf.tools import cubegen

import pool
import refine
import xtbio

EPS = {"water": 78.36, "acetonitrile": 35.69, "dmf": 37.22, "dmso": 46.83,
       "ch2cl2": 8.93, "thf": 7.43, "methanol": 32.61, "toluene": 2.37,
       "acetone": 20.49, "benzene": 2.27, "chcl3": 4.71}
XC, BASIS = "wb97x-d3bj", "def2-svp"
ECP_ELEMENTS = {"Pd", "Pt", "Rh", "Ru", "Ag", "I", "Sn"}


def _mol(sym, xyz, charge, basis=BASIS):
    atoms = [(s, tuple(p)) for s, p in zip(sym, xyz)]
    ecp = {s: basis for s in set(sym) if s in ECP_ELEMENTS}
    return gto.M(atom=atoms, basis=basis, ecp=ecp, charge=charge, spin=0, unit="Angstrom",
                 verbose=0, max_memory=6000)


def basis_for(charges):
    """Diffuse functions (def2-SVPD) whenever a reacting fragment is charged."""
    return "def2-svpd" if any(q != 0 for q in charges) else BASIS


def scf(sym, xyz, charge, solvent, xc=XC, basis=BASIS):
    import pyscf.dispersion  # noqa: F401 - registers the D3(BJ) part
    mol = _mol(sym, xyz, charge, basis)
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
    return mol, mf


def mayer(mol, dm):
    """Mayer bond orders for a closed-shell density matrix."""
    ps = dm @ mol.intor("int1e_ovlp")
    sl = mol.aoslice_by_atom()
    n = mol.natm
    b = np.zeros((n, n))
    for i in range(n):
        a0, a1 = sl[i][2], sl[i][3]
        for j in range(i + 1, n):
            c0, c1 = sl[j][2], sl[j][3]
            b[i, j] = b[j, i] = float(np.sum(ps[a0:a1, c0:c1] * ps[c0:c1, a0:a1].T))
    return b


def _pairs(names):
    out = []
    for name in names:
        a, b = name.split("-")
        out.append((name, int(re.sub(r"\D", "", a)) - 1, int(re.sub(r"\D", "", b)) - 1))
    return out


def point(sym, xyz, charge, solvent, bonds, basis=BASIS):
    t0 = time.time()
    mol, mf = scf(sym, xyz, charge, solvent, basis=basis)
    dm = mf.make_rdm1()
    nocc = int(np.sum(mf.mo_occ > 0))
    bo = mayer(mol, dm)
    return {
        "energy_eh": float(mf.e_tot), "converged": bool(mf.converged),
        "homo_ev": float(mf.mo_energy[nocc - 1] * 27.211386), "lumo_ev": float(mf.mo_energy[nocc] * 27.211386),
        "dipole_debye": float(np.linalg.norm(mf.dip_moment(unit="Debye", verbose=0))),
        "mulliken": [float(v) for v in mf.mulliken_pop(verbose=0)[1]],
        "mayer": {name: round(float(bo[i, j]), 3) for name, i, j in _pairs(bonds)},
        "seconds": round(time.time() - t0, 1),
    }, (mol, dm)


def from_pool(props, bonds):
    """A pool (pyscfprops) result in the same shape as point()."""
    bo = {(i, j): b for i, j, b in props.get("mayer", [])}
    return {
        "energy_eh": float(props["energy"]), "converged": bool(props.get("converged")),
        "homo_ev": props.get("homo_ev"), "lumo_ev": props.get("lumo_ev"),
        "dipole_debye": props.get("dipole_debye"), "mulliken": props.get("mulliken", []),
        "mayer": {name: round(float(bo.get((min(i, j), max(i, j)), 0.0)), 3)
                  for name, i, j in _pairs(bonds)},
        "seconds": round(float(props.get("wall_seconds", 0.0)), 1),
        "device": props.get("device"), "computed_on": "pool",
    }


def pool_points(groups, solvent, basis, bonds):
    """groups: {charge: [(key, sym, xyz)]}. One pool job per charge state."""
    pl, method, out = pool.Pool(), pool.method_string("wB97X-D3BJ", basis), {}
    for charge, items in groups.items():
        props, _ = pl.compute([(s, x) for _, s, x in items], charge, method,
                              pool.solvent_string(solvent))
        for (key, _, _), pr in zip(items, props):
            out[key] = from_pool(pr, bonds)
    return out


def density_difference(path, sym, xyz, n_el, charges, solvent, full):
    """Write rho(TS) - rho(A) - rho(B) on the TS's cube grid."""
    mol, dm = full
    cube = cubegen.Cube(mol, nx=60, ny=60, nz=60)
    grid = cube.get_coords()
    rho = numint.eval_rho(mol, numint.eval_ao(mol, grid), dm)
    for part, (a, b) in (("el", (0, n_el)), ("nu", (n_el, len(sym)))):
        fm, ff = scf(sym[a:b], xyz[a:b], charges[part], solvent, basis=full[0].basis)
        rho = rho - numint.eval_rho(fm, numint.eval_ao(fm, grid), ff.make_rdm1())
    cube.write(rho.reshape(cube.nx, cube.ny, cube.nz), path,
               comment="OSP density difference rho(TS) - rho(A) - rho(B)")
    return float(np.sum(np.abs(rho)) * np.prod(np.diag(cube.box)) / grid.shape[0] / 2)


def run(scan_dir, threads=8):
    from pyscf import lib
    lib.num_threads(threads)
    r = json.load(open(os.path.join(scan_dir, "result.json")))
    ref = json.load(open(os.path.join(scan_dir, "refine", "refine.json")))
    sym = xtbio.read_frames(os.path.join(scan_dir, "frames.xyz"))[0][1]
    q, solvent, ix = r["charge"], r["solvent"], r["indices"]
    bonds = sorted({b for s in r["mechanism"]["steps"] for b in s["formed"] + s["broken"]})
    out = os.path.join(scan_dir, "dft")
    os.makedirs(out, exist_ok=True)
    basis = basis_for([q, ix["el_charge"], ix["nu_charge"]])
    pts, g_rrho = {}, {}
    seps = {}
    for part in ("el", "nu"):
        f = xtbio.read_frames(os.path.join(scan_dir, "refine", f"sep_{part}", "xtbopt.xyz"))[-1]
        seps[part] = f
        g_rrho[part] = ref["separated"][part]["g_rrho_eh"]
    geoms = refine.irc_end_geometries(ref)
    on_pool = pool.enabled()
    if on_pool:
        groups = {}
        for part, f in seps.items():
            groups.setdefault(ix[f"{part}_charge"], []).append((part, f[1], f[2]))
        for label, xyz in geoms:
            groups.setdefault(q, []).append((label, sym, xyz))
        pts.update(pool_points(groups, solvent, basis, bonds))
    else:
        for part, f in seps.items():
            pts[part], _ = point(f[1], f[2], ix[f"{part}_charge"], solvent, [], basis)
    for label, xyz in geoms:
        if not on_pool:
            pts[label], full = point(sym, xyz, q, solvent, bonds, basis)
        st = ref["steps"][int(label[2:]) - 1] if label.startswith("ts") else None
        if st:
            g_rrho[label] = st["ts"]["g_rrho_eh"]
            if not on_pool:   # the cube needs the density matrix: local runs only
                pts[label]["density_difference_abs_e"] = round(density_difference(
                    os.path.join(out, f"{label}_deltarho.cube"), sym, xyz, ix["n_el"],
                    {"el": ix["el_charge"], "nu": ix["nu_charge"]}, solvent, full), 3)
        elif label == "reactant_complex":
            g_rrho[label] = ref["steps"][0]["reactant_side"]["g_rrho_eh"]
        else:
            k = len(ref["steps"]) - 1 if label == "product_complex" else int(label[12:]) - 1
            g_rrho[label] = ref["steps"][k]["product_side"]["g_rrho_eh"]
    for label, point_result in pts.items():
        if not point_result["converged"] or not np.isfinite(point_result["energy_eh"]):
            raise RuntimeError(f"DFT calculation for {label} did not return a converged finite energy")
    kj = xtbio.HARTREE_KJ
    e = {k: v["energy_eh"] for k, v in pts.items()}
    g = {k: e[k] + (g_rrho.get(k) or 0.0) for k in e}
    sep_e, sep_g = e["el"] + e["nu"], g["el"] + g["nu"]
    summary = {}
    for k in e:
        if k in ("el", "nu"):
            continue
        summary[k] = {"dE_kj": round((e[k] - sep_e) * kj, 1),
                      "dG_kj": round((g[k] - sep_g) * kj + refine.STD_STATE_KJ, 1)}
    ts = [k for k in summary if k.startswith("ts")]
    res = {"computed_on": "pool" if on_pool else "local", "basis": basis,
           "method": f"{XC}/{basis} (density fitting), IEF-PCM eps={EPS.get(solvent)} "
                     f"({solvent}) // GFN2-xTB geometries; G = E(DFT) + G_RRHO(xTB), 1 M",
           "points": pts, "relative_to_separated": summary,
           "highest_ts": max(ts, key=lambda k: summary[k]["dG_kj"]) if ts else None}
    if ts:
        top = res["highest_ts"]
        res["dG_barrier_from_separated_kj"] = summary[top]["dG_kj"]
        if "reactant_complex" in summary:
            res["dG_barrier_from_complex_kj"] = round(summary[top]["dG_kj"]
                                                      - summary["reactant_complex"]["dG_kj"], 1)
    with open(os.path.join(out, "dft.json"), "w", encoding="ascii") as f:
        json.dump(res, f, indent=1)
    return res
