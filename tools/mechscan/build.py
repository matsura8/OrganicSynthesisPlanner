# Organic Synthesis Planner - reacting species and starting geometry for the
# mechanism scan (OSP-MECH-01). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""How each reaction class is modelled, and how the two reacting species are
placed in space before the approach scan.

The class definitions reuse the reacting-atom SMARTS of tools/rxnmodel. Some
classes react through a different species than the ORD reactants:
- amide: the acid is modelled as its acyl chloride (an activated acid);
- williamson: the phenol reacts as its phenoxide (charge -1);
- suzuki: the boronic acid is not involved in the rate-determining oxidative
  addition, so the partner is the catalyst Pd(PMe3)2.
"""
import math

import numpy as np
from rdkit import Chem
from rdkit.Chem import AllChem

PD_CATALYST = "Pd(PMe3)2"

# approach: where the attacking atom comes from (see place()).
# form_end: length of the forming bond at the end of the first scan (A).
MECH = {
    "n_alkyl": {"el": "[CX4:1][Br,I]", "nu": "[NX3;H0,H1,H2,H3;!$(NC=[O,S,N]);!$(N-a);!$(N=*):1]",
                "approach": "backside", "solvent": "acetonitrile", "form_end": 1.48,
                "charge": 0, "label": "amine + alkyl bromide (SN2)"},
    "williamson": {"el": "[CX4:1]Br", "nu": "c[OX1-:1]", "nu_prep": "[c:1][OX2H1]>>[c:1][O-]",
                   "approach": "backside", "solvent": "dmf", "form_end": 1.43,
                   "charge": -1, "label": "phenoxide + alkyl bromide (SN2)"},
    # Potassium phenoxide as an ion pair: K+ sits on the oxygen (counterion
    # model for Williamson conditions such as K2CO3 or KOtBu in DMF).
    "williamson_k": {"el": "[CX4:1]Br", "nu": "c[OX1-:1]", "nu_prep": "[c:1][OX2H1]>>[c:1][O-]",
                     "counterion": ("K", 2.55, 120.0),
                     "approach": "backside", "solvent": "dmf", "form_end": 1.43,
                     "charge": 0, "label": "potassium phenoxide ion pair + alkyl bromide (SN2)"},
    "snar_cn": {"el": "[c:1]Cl", "nu": "[NX3;H1,H2;!$(NC=[O,S,N]);!$(N-a):1]",
                "approach": "ring_normal", "solvent": "dmso", "form_end": 1.50,
                "charge": 0, "label": "amine + aryl chloride (SNAr)"},
    "amide": {"el": "[CX3:1](=O)Cl", "el_prep": "[CX3:1](=[O:2])[OX2H1]>>[C:1](=[O:2])Cl",
              "nu": "[NX3;H2,H1;!$(NC=[O,S,N]);!$(Na):1]",
              "approach": "burgi_dunitz", "solvent": "ch2cl2", "form_end": 1.50,
              "charge": 0, "label": "amine + activated acid (acyl chloride model)"},
    "suzuki": {"el": "[c:1][Br,I]", "nu": None, "approach": "side_on", "solvent": "thf",
               "form_end": 2.05, "charge": 0,
               "label": "aryl bromide + Pd(PMe3)2 (oxidative addition step)"},
}
LEAVING = ("Br", "Cl", "I")


def _prep(smiles, rxn):
    mol = Chem.MolFromSmiles(smiles)
    if mol is None:
        raise ValueError(f"bad SMILES: {smiles}")
    if rxn:
        out = AllChem.ReactionFromSmarts(rxn).RunReactants((mol,))
        if out:
            mol = out[0][0]
            Chem.SanitizeMol(mol)
    return mol


def reacting_atom(mol, smarts):
    patt = Chem.MolFromSmarts(smarts)
    k = [a.GetIdx() for a in patt.GetAtoms() if a.GetAtomMapNum() == 1][0]
    hits = {m[k] for m in mol.GetSubstructMatches(patt)}
    if len(hits) != 1:
        raise ValueError(f"{Chem.MolToSmiles(mol)}: {len(hits)} sites match {smarts}")
    return hits.pop()


def embed(mol, seed=7):
    mol = Chem.AddHs(mol)
    if AllChem.EmbedMolecule(mol, randomSeed=seed) != 0:
        raise ValueError(f"could not embed {Chem.MolToSmiles(mol)}")
    AllChem.MMFFOptimizeMolecule(mol)
    return mol, [a.GetSymbol() for a in mol.GetAtoms()], mol.GetConformer().GetPositions()


def pd_catalyst():
    """Linear Pd(PMe3)2, built by hand (MMFF has no Pd parameters)."""
    pm, ps, px = embed(Chem.MolFromSmiles("CP(C)C"))
    ip = ps.index("P")
    nb = [n.GetIdx() for n in pm.GetAtomWithIdx(ip).GetNeighbors()]
    lone = -sum(_unit(px[j] - px[ip]) for j in nb)
    px = (px - px[ip]) @ _rot(lone, np.array([-1.0, 0, 0])).T
    sym, xyz = ["Pd"], [np.zeros(3)]
    for side in (1, -1):
        r = px * np.array([side, side, 1.0]) + np.array([2.30 * side, 0, 0])
        sym += ps
        xyz += list(r)
    return sym, np.array(xyz), 0, [1 + ip, 1 + len(ps) + ip]


def species(cls, el_smiles, nu_smiles):
    """Return the electrophile and partner as dicts with symbols, coordinates,
    reacting atom, its neighbours, leaving atom and charge."""
    m = MECH[cls]
    em, es, ex = embed(_prep(el_smiles, m.get("el_prep")))
    ie = reacting_atom(em, m["el"])
    lg = [n.GetIdx() for n in em.GetAtomWithIdx(ie).GetNeighbors() if n.GetSymbol() in LEAVING][0]
    el = {"sym": es, "xyz": ex, "atom": ie, "leaving": lg, "charge": 0,
          "nb": [n.GetIdx() for n in em.GetAtomWithIdx(ie).GetNeighbors()],
          "smiles": Chem.MolToSmiles(Chem.RemoveHs(em))}
    if cls == "suzuki":
        s, x, ia, nb = pd_catalyst()
        nu = {"sym": s, "xyz": x, "atom": ia, "nb": nb, "charge": 0, "smiles": PD_CATALYST}
    else:
        nm, ns, nx = embed(_prep(nu_smiles, m.get("nu_prep")))
        ia = reacting_atom(nm, m["nu"])
        nu = {"sym": ns, "xyz": nx, "atom": ia, "charge": Chem.GetFormalCharge(nm),
              "nb": [n.GetIdx() for n in nm.GetAtomWithIdx(ia).GetNeighbors()],
              "smiles": Chem.MolToSmiles(Chem.RemoveHs(nm))}
        if m.get("counterion"):
            add_counterion(nu, *m["counterion"])
    return el, nu


def add_counterion(nu, element, dist, angle_deg):
    """Put a +1 counterion on the reacting atom, in the plane of its first
    neighbour's ring, at `angle_deg` from the neighbour-atom bond. The free
    lone pair (along the bond axis, away from the neighbour) stays open."""
    x, ia = np.array(nu["xyz"]), nu["atom"]
    nb = nu["nb"][0]
    u = _unit(x[ia] - x[nb])
    others = [j for j in range(len(x)) if j not in (ia, nb)]
    ref = x[min(others, key=lambda j: np.linalg.norm(x[j] - x[nb]))] - x[nb]
    n = np.cross(u, ref)
    n = _unit(n) if np.linalg.norm(n) > 1e-6 else _unit(np.cross(u, [0, 0, 1.0]))
    p = _unit(np.cross(n, u))
    a = math.radians(180.0 - angle_deg)
    pos = x[ia] + dist * (math.cos(a) * u + math.sin(a) * p)
    nu["sym"] = list(nu["sym"]) + [element]
    nu["xyz"] = np.vstack([x, pos])
    nu["charge"] += 1
    nu["smiles"] += f".[{element}+]"


def _unit(v):
    return v / np.linalg.norm(v)


def _rot(v, t):
    """Rotation matrix taking the direction of v onto the direction of t."""
    v, t = _unit(v), _unit(t)
    c = float(np.dot(v, t))
    if c > 1 - 1e-9:
        return np.eye(3)
    if c < -1 + 1e-9:
        a = np.cross(v, [1, 0, 0]) if abs(v[0]) < 0.9 else np.cross(v, [0, 1, 0])
        a = _unit(a)
        return 2 * np.outer(a, a) - np.eye(3)
    k = np.cross(v, t)
    kx = np.array([[0, -k[2], k[1]], [k[2], 0, -k[0]], [-k[1], k[0], 0]])
    return np.eye(3) + kx + kx @ kx * ((1 - c) / np.dot(k, k))


def _axis_rot(axis, ang):
    a = _unit(axis)
    kx = np.array([[0, -a[2], a[1]], [a[2], 0, -a[0]], [-a[1], a[0], 0]])
    return np.eye(3) + math.sin(ang) * kx + (1 - math.cos(ang)) * kx @ kx


def _normal(x, i, nb):
    p = np.array([x[j] - x[i] for j in nb[:3]])
    n = np.cross(p[1] - p[0], p[2] - p[0]) if len(p) >= 3 else np.cross(p[0], [0, 0, 1.0])
    return _unit(n)


def place(cls, el, nu, start=3.2, variant=0):
    """Put the partner's reacting atom `start` A from the attack point, along
    the class's approach direction, with its lone pair (or open site) facing
    the electrophile. Returns symbols, coordinates and atom indices.

    variant 0 is the least crowded spin about the approach axis. Higher
    variants turn the partner by 120 degrees steps and, for attack on a
    plane (ring, carbonyl, Pd above the ring), alternate between the two
    faces: (face +, spin 0), (face -, spin 0), (face +, 120), ..."""
    x, ie, lg = el["xyz"], el["atom"], el["leaving"]
    kind = MECH[cls]["approach"]
    two_faces = kind != "backside"
    face = -1.0 if two_faces and variant % 2 else 1.0
    turn = (variant // 2 if two_faces else variant) % 3
    anchor = x[ie]
    if kind == "backside":
        d = _unit(x[ie] - x[lg])
    elif kind == "ring_normal":
        d = _normal(x, ie, el["nb"])
    elif kind == "burgi_dunitz":
        o = [j for j in el["nb"] if el["sym"][j] == "O"][0]
        d = _unit(_normal(x, ie, el["nb"]) * 0.956 - _unit(x[o] - x[ie]) * 0.29)
    else:  # side_on: above the C-X bond, perpendicular to the ring
        anchor = 0.5 * (x[ie] + x[lg])
        d = _normal(x, ie, el["nb"])
    if kind != "backside":
        d = d * face
    y, ia = nu["xyz"] - nu["xyz"][nu["atom"]], nu["atom"]
    lone = -sum(_unit(y[j]) for j in nu["nb"])
    if np.linalg.norm(lone) < 0.3:   # linear centre: use a perpendicular
        lone = np.cross(y[nu["nb"][0]], [0, 0, 1.0])
        if np.linalg.norm(lone) < 1e-3:
            lone = np.cross(y[nu["nb"][0]], [0, 1.0, 0])
    y = y @ _rot(lone, -d).T
    spins = []
    for k in range(12):   # spin about the approach axis in 30 degree steps
        yk = y @ _axis_rot(d, k * math.pi / 6).T + anchor + start * d
        spins.append((min(np.linalg.norm(a - b) for a in yk for b in x), yk))
    s0 = max(range(12), key=lambda k: spins[k][0])   # least crowded
    best = spins[(s0 + 4 * turn) % 12]
    n_el = len(el["sym"])
    return {"sym": el["sym"] + nu["sym"], "xyz": np.vstack([x, best[1]]),
            "el_atom": ie, "leaving": lg, "nu_atom": n_el + ia, "n_el": n_el,
            "charge": el["charge"] + nu["charge"]}
