# Organic Synthesis Planner - reaction descriptors from cached GFN2-xTB
# results (OSP-RXN-02). SPDX-License-Identifier: Apache-2.0
"""descriptors(reaction, load) -> dict of named numbers (NaN when missing).

`load(smiles)` returns the cached compute.py record. Descriptor groups:

  size     n_heavy_el, n_heavy_nu
  thermo   dE_kj (reaction energy incl. the leaving fragment)
  fmo      nu_homo, el_lumo, gap (el_lumo - nu_homo), el_homo, nu_lumo
  site     q_el, fplus_el, q_nu, fminus_nu  (at the reacting atoms)
  steric   crowd_el, crowd_nu (heavy atoms within two bonds), ortho_el
  polar    dip_el, dip_nu, dip_prod
  compete  competing sites, from the Fukui indices and the structure:
           fplus_el_rel (site f+ / largest f+ in the electrophile),
           fminus_nu_rel (site f- / largest f- on N/O/S of the nucleophile),
           el_nuc_max (largest f- on N/O/S of the electrophile: it could
           react with itself), nu_el_max (largest f+ in the nucleophile),
           el_xh / nu_xh (other N-H/O-H/S-H groups besides the reacting one)
  complex  rotatable bonds, heteroatoms, rings, sp3 fraction (structure only)
  chem     site chemistry known to matter: el_site_deg (heavy neighbours of
           the electrophilic carbon: primary/secondary alkyl halide),
           el_benzylic, el_aza_ortho (ring N next to the site: activates
           SNAr), el_ring_n (ring N count in the site's ring), nu_aza_ortho
           (2-heteroaryl boronic acid: protodeboronation), nu_alpha_branch
           (carbons on the atoms next to the nucleophilic atom)
  cond     temp_c, temp_known, n_agents, pd, cu, coupling_reagent, strong_base,
           carbonate_base, amine_base, polar_aprotic  (from the ORD record,
           NOT computed: only used to compare against the computed models)
"""
import math

from rdkit import Chem

from classes import CLASSES

HARTREE_KJ = 2625.4996394799
NAN = float("nan")
GROUPS = {
    "size": ["n_heavy_el", "n_heavy_nu"],
    "thermo": ["dE_kj"],
    "fmo": ["nu_homo", "el_lumo", "gap", "el_homo", "nu_lumo"],
    "site": ["q_el", "fplus_el", "q_nu", "fminus_nu"],
    "steric": ["crowd_el", "crowd_nu", "ortho_el"],
    "polar": ["dip_el", "dip_nu", "dip_prod"],
    "compete": ["fplus_el_rel", "fminus_nu_rel", "el_nuc_max", "nu_el_max", "el_xh", "nu_xh"],
    "complex": ["rotb", "hetero", "rings", "fsp3"],
    "chem": ["el_site_deg", "el_benzylic", "el_aza_ortho", "el_ring_n", "nu_aza_ortho",
             "nu_alpha_branch"],
    "cond": ["temp_c", "temp_known", "n_agents", "pd", "cu", "coupling_reagent",
             "strong_base", "carbonate_base", "amine_base", "polar_aprotic"],
}
_QUERIES = {}


def _query(smarts):
    if smarts not in _QUERIES:
        _QUERIES[smarts] = Chem.MolFromSmarts(smarts)
    return _QUERIES[smarts]


def site_atom(smiles, smarts):
    m = Chem.MolFromSmiles(smiles)
    q = _query(smarts)
    mapped = [a.GetIdx() for a in q.GetAtoms() if a.GetAtomMapNum() == 1][0]
    hits = m.GetSubstructMatches(q)
    return m, (hits[0][mapped] if len(hits) == 1 else None)


def crowding(m, i):
    """Heavy atoms within two bonds of atom i."""
    first = {n.GetIdx() for n in m.GetAtomWithIdx(i).GetNeighbors()}
    second = {nn.GetIdx() for j in first for nn in m.GetAtomWithIdx(j).GetNeighbors()}
    return len((first | second) - {i})


def ortho_substituents(m, i):
    """Non-hydrogen substituents on the ring atoms next to aromatic atom i."""
    a = m.GetAtomWithIdx(i)
    if not a.GetIsAromatic():
        return 0
    n = 0
    for nb in a.GetNeighbors():
        if not nb.GetIsAromatic():
            continue
        for x in nb.GetNeighbors():
            if x.GetIdx() != i and not x.IsInRing():
                n += 1
    return n


def _at(arr, i):
    try:
        v = arr[i]
        return NAN if v is None else float(v)
    except (TypeError, IndexError):
        return NAN


def _num(v):
    return NAN if v is None else float(v)


def condition_flags(agents, temp):
    a = agents or ""
    toks = [t for t in a.split(".") if t]
    has = lambda *ks: float(any(k in a for k in ks))  # noqa: E731
    return {
        "temp_c": _num(temp) if temp is not None else 25.0,
        "temp_known": float(temp is not None),
        "n_agents": float(len(toks)),
        "pd": has("Pd"),
        "cu": has("Cu"),
        # HATU/HBTU (uronium, F6P), EDC (N=C=N), DCC, T3P (P(=O)), CDI
        "coupling_reagent": has("N=C=N", "[P-](F)(F)", "F[P-]", "On1nnc2", "n1nnc2", "P1(=O)"),
        "strong_base": has("[Na+].[H-]", "[H-]", "[Li]", "[K+].[O-]C(C)(C)C", "CC(C)(C)[O-]"),
        "carbonate_base": has("C(=O)([O-])[O-]", "O=C([O-])[O-]"),
        "amine_base": has("CCN(CC)CC", "CCN(C(C)C)C(C)C", "CN1CCOCC1", "c1ccncc1"),
        "polar_aprotic": has("CN(C)C=O", "CS(C)=O", "CC#N", "CN1CCCC1=O"),
    }


def _xh_count(m, skip=None):
    """N-H, O-H and S-H groups, not counting atom `skip`."""
    return float(sum(1 for a in m.GetAtoms()
                     if a.GetSymbol() in ("N", "O", "S") and a.GetTotalNumHs() > 0
                     and a.GetIdx() != skip))


def _max_on(m, arr, symbols=None, skip=None):
    vals = [_at(arr, a.GetIdx()) for a in m.GetAtoms()
            if (symbols is None or a.GetSymbol() in symbols) and a.GetIdx() != skip]
    vals = [v for v in vals if v == v]
    return max(vals) if vals else NAN


def _aza_ortho(m, i):
    """Aromatic N atoms bonded to atom i (2-position heteroaryl)."""
    return float(sum(1 for n in m.GetAtomWithIdx(i).GetNeighbors()
                     if n.GetSymbol() == "N" and n.GetIsAromatic()))


def _ring_n(m, i):
    ri = m.GetRingInfo()
    rings = [r for r in ri.AtomRings() if i in r]
    if not rings:
        return 0.0
    ring = min(rings, key=len)
    return float(sum(1 for j in ring if m.GetAtomWithIdx(j).GetSymbol() == "N"))


def _chem(d, me, ie, mn, inu):
    if ie is not None:
        a = me.GetAtomWithIdx(ie)
        d["el_site_deg"] = float(sum(1 for n in a.GetNeighbors() if n.GetAtomicNum() > 1))
        d["el_benzylic"] = float(not a.GetIsAromatic() and
                                 any(n.GetIsAromatic() for n in a.GetNeighbors()))
        d["el_aza_ortho"] = _aza_ortho(me, ie)
        d["el_ring_n"] = _ring_n(me, ie)
    if inu is not None:
        d["nu_aza_ortho"] = _aza_ortho(mn, inu)
        d["nu_alpha_branch"] = float(sum(
            sum(1 for x in n.GetNeighbors() if x.GetAtomicNum() == 6 and x.GetIdx() != inu)
            for n in mn.GetAtomWithIdx(inu).GetNeighbors() if n.GetAtomicNum() == 6))


def descriptors(r, load):
    spec = CLASSES[r["cls"]]
    el, nu, pr = load(r["el"]), load(r["nu"]), load(r["product"])
    lv = load(Chem.MolToSmiles(Chem.MolFromSmiles(spec["leaving"])))
    d = {k: NAN for g in GROUPS.values() for k in g}
    for k in GROUPS["chem"]:
        d[k] = NAN
    d.update(condition_flags(r.get("agents"), r.get("temp_c")))
    recs = (el, nu, pr, lv)
    if not all(x and x.get("ok") for x in recs):
        d["_complete"] = 0.0
        return d
    d["_complete"] = 1.0
    d["n_heavy_el"], d["n_heavy_nu"] = float(el["n_heavy"]), float(nu["n_heavy"])
    d["dE_kj"] = (pr["energy_eh"] + lv["energy_eh"] - el["energy_eh"] - nu["energy_eh"]) * HARTREE_KJ
    d["nu_homo"], d["el_lumo"] = _num(nu["homo_ev"]), _num(el["lumo_ev"])
    d["el_homo"], d["nu_lumo"] = _num(el["homo_ev"]), _num(nu["lumo_ev"])
    d["gap"] = d["el_lumo"] - d["nu_homo"]
    me, ie = site_atom(r["el"], spec["el"])
    mn, inu = site_atom(r["nu"], spec["nu"])
    if ie is not None:
        d["q_el"], d["fplus_el"] = _at(el["charges"], ie), _at(el["f_plus"], ie)
        d["crowd_el"], d["ortho_el"] = float(crowding(me, ie)), float(ortho_substituents(me, ie))
    if inu is not None:
        d["q_nu"], d["fminus_nu"] = _at(nu["charges"], inu), _at(nu["f_minus"], inu)
        d["crowd_nu"] = float(crowding(mn, inu))
    d["dip_el"], d["dip_nu"], d["dip_prod"] = (_num(el["dipole_d"]), _num(nu["dipole_d"]),
                                               _num(pr["dipole_d"]))
    # Competing sites.
    if ie is not None:
        top = _max_on(me, el["f_plus"])
        d["fplus_el_rel"] = d["fplus_el"] / top if top and top == top and top > 0 else NAN
    if inu is not None:
        top = _max_on(mn, nu["f_minus"], ("N", "O", "S"))
        d["fminus_nu_rel"] = d["fminus_nu"] / top if top and top == top and top > 0 else NAN
    # The acid's own OH is the leaving group in amide coupling, not a rival.
    el_skip = None
    if r["cls"] == "amide" and ie is not None:
        el_skip = next((n.GetIdx() for n in me.GetAtomWithIdx(ie).GetNeighbors()
                        if n.GetSymbol() == "O" and n.GetTotalNumHs() == 1), None)
    d["el_nuc_max"] = _max_on(me, el["f_minus"], ("N", "O", "S"), el_skip)
    d["nu_el_max"] = _max_on(mn, nu["f_plus"])
    d["el_xh"] = _xh_count(me, el_skip)
    d["nu_xh"] = _xh_count(mn, inu)
    # Structure-only complexity (for comparison with size).
    from rdkit.Chem import rdMolDescriptors as rd
    both = (me, mn)
    d["rotb"] = float(sum(rd.CalcNumRotatableBonds(x) for x in both))
    d["hetero"] = float(sum(rd.CalcNumHeteroatoms(x) for x in both))
    d["rings"] = float(sum(rd.CalcNumRings(x) for x in both))
    d["fsp3"] = float(sum(rd.CalcFractionCSP3(x) for x in both) / 2)
    _chem(d, me, ie, mn, inu)
    return d


def finite(x):
    return x == x and not math.isinf(x)
