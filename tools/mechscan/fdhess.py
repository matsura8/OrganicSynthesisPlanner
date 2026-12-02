# Organic Synthesis Planner - finite-difference Hessians and RRHO free
# energies from gradients (OSP-MECH-02c). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Hessian by central differences of analytic gradients, so frequencies and
thermal corrections come from the same DFT level and solvent model as the
transition-state search. The 6N displaced gradients are independent, so the
runner pool computes them in parallel.

Frequencies: mass-weighted Hessian with translations and rotations projected
out. Free energy: ideal-gas RRHO at 298.15 K and 1 atm,
with real modes below 100 cm-1 raised to 100 cm-1 (quasi-harmonic treatment
of soft modes); imaginary modes are left out."""
import numpy as np

BOHR = 0.529177210903
EV = 27.211386245988
AMU_ME = 1822.888486209          # electron masses per atomic mass unit
AU_CM1 = 219474.6313705          # Hartree to cm-1
SOFT_CM1 = 100.0


def displacements(xyz, step_ang=0.005):
    """6N displaced geometries: (+h, -h) for every Cartesian coordinate."""
    xyz = np.asarray(xyz, float)
    out = []
    for i in range(xyz.shape[0]):
        for c in range(3):
            for s in (1.0, -1.0):
                d = xyz.copy()
                d[i, c] += s * step_ang
                out.append(d)
    return out


def hessian_from_gradients(grads, n_atoms, step_ang=0.005):
    """grads: 6N gradients (Eh/bohr) in displacements() order. Eh/bohr^2."""
    h = step_ang / BOHR
    g = np.asarray(grads, float).reshape(len(grads), -1)
    hes = np.zeros((3 * n_atoms, 3 * n_atoms))
    for k in range(3 * n_atoms):
        hes[k] = (g[2 * k] - g[2 * k + 1]) / (2.0 * h)
    return 0.5 * (hes + hes.T)


def _tr_basis(xyz_bohr, masses):
    """Orthonormal translations + rotations in mass-weighted coordinates."""
    n = len(masses)
    sq = np.sqrt(masses)
    com = (masses[:, None] * xyz_bohr).sum(0) / masses.sum()
    r = xyz_bohr - com
    vecs = []
    for c in range(3):
        v = np.zeros((n, 3))
        v[:, c] = sq
        vecs.append(v.ravel())
    for axis in np.eye(3):
        v = np.cross(axis, r) * sq[:, None]
        vecs.append(v.ravel())
    q, rr = np.linalg.qr(np.array(vecs).T)
    keep = np.abs(np.diag(rr)) > 1e-6          # linear molecules: 5 vectors
    return q[:, keep]


def frequencies(hes, xyz_ang, masses_amu):
    """Harmonic frequencies in cm-1 (imaginary as negative), TR removed."""
    return normal_modes(hes, xyz_ang, masses_amu)[0]


def normal_modes(hes, xyz_ang, masses_amu):
    """(frequencies in cm-1, Cartesian displacement vectors (n_atoms x 3,
    unit length)), sorted by frequency; translations/rotations removed."""
    m = np.asarray(masses_amu, float)
    xyz_b = np.asarray(xyz_ang, float) / BOHR
    mw = np.repeat(1.0 / np.sqrt(m * AMU_ME), 3)
    hm = hes * mw[:, None] * mw[None, :]
    tr = _tr_basis(xyz_b, m)
    proj = np.eye(len(hm)) - tr @ tr.T
    hm = proj @ hm @ proj
    ev, vec = np.linalg.eigh(hm)
    freqs = np.sign(ev) * np.sqrt(np.abs(ev)) * AU_CM1
    # Drop the TR modes (the ~zero eigenvalues created by the projection).
    order = np.argsort(np.abs(freqs))
    drop = set(order[:tr.shape[1]].tolist())
    keep = sorted((k for k in range(len(freqs)) if k not in drop), key=lambda k: freqs[k])
    modes = []
    for k in keep:
        d = (vec[:, k] * mw).reshape(-1, 3)      # back to Cartesian displacements
        modes.append(d / np.linalg.norm(d))
    return [float(freqs[k]) for k in keep], modes


def rrho_gibbs_eh(freqs_cm1, symbols, xyz_ang, temperature=298.15, pressure=101325.0, spin=0,
                  imag_cut=-50.0):
    """Thermal free-energy correction (Eh) excluding the electronic energy:
    ideal gas, rigid rotor, harmonic oscillator, symmetry number 1.
    Modes below imag_cut (the reaction coordinate of a TS) are left out; small
    imaginary modes above it are numerical noise of soft modes and are raised
    to SOFT_CM1 like the real soft modes. spin = number of unpaired electrons."""
    from ase.data import atomic_masses, atomic_numbers
    kb, h, c = 1.380649e-23, 6.62607015e-34, 2.99792458e10
    amu, eh = 1.66053906660e-27, 4.3597447222071e-18
    kt = kb * temperature
    m = np.array([atomic_masses[atomic_numbers[x]] for x in symbols]) * amu
    x = np.asarray(xyz_ang, float) * 1e-10
    q_trans = (2 * np.pi * m.sum() * kt / h ** 2) ** 1.5 * kt / pressure
    g = -kt * np.log(q_trans)
    if len(m) > 1:
        r = x - (m[:, None] * x).sum(0) / m.sum()
        inertia = (m * (r ** 2).sum(1)).sum() * np.eye(3) - (m[:, None] * r).T @ r
        mom = np.linalg.eigvalsh(inertia)
        if mom[0] < 1e-4 * mom[2]:                       # linear molecule
            q_rot = 8 * np.pi ** 2 * mom[2] * kt / h ** 2
        else:
            q_rot = np.sqrt(np.pi * np.prod(8 * np.pi ** 2 * mom * kt / h ** 2))
        g -= kt * np.log(q_rot)
    for f in freqs_cm1:
        if f < imag_cut:
            continue
        e = h * c * max(f, SOFT_CM1)
        g += 0.5 * e + kt * np.log1p(-np.exp(-e / kt))
    g -= kt * np.log(spin + 1)
    return float(g / eh)
