# Organic Synthesis Planner - which reactions need which extra calculations?
# (OSP-MECH-02b). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Sensitivity study on fixed xTB geometries (no re-optimisation).

For every refined reaction the barrier is recomputed with one ingredient
changed at a time, only where that change is relevant (RULES); skipped
combinations are stored with the reason. The shift of the barrier against the
baseline shows which reactions, reactants and functional groups are sensitive.

  python sensitivity.py run    <bench dir> [--only ids] [--variants v1,v2]
  python sensitivity.py report <bench dir>

Results: <reaction>/sens/<variant>.json, resumed on a rerun. Pure functionals
are left out: GPU4PySCF and PySCF gave different PBE energies (0.17 kJ/mol for
water), and the pool mixes GPU and CPU runners. Sensitivity is not error: a
large shift says the choice matters, not which choice is right."""
import argparse
import json
import os
import statistics
import tempfile
from concurrent.futures import ThreadPoolExecutor

import numpy as np

import dft
import pool
import refine
import xtbase
import xtbio

KJ = xtbio.HARTREE_KJ
METALS = {"Pd", "Ni", "Cu", "Pt"}
FLAG_KJ = 4.0        # a barrier shift above this counts as "matters"


def facts(d, r, sym):
    ix = r["indices"]
    return {"charged": bool(r["charge"] or ix["el_charge"] or ix["nu_charge"]),
            "metal": bool(METALS & set(sym)), "solvent": r["solvent"], "atoms": len(sym),
            "basis": dft.basis_for([r["charge"], ix["el_charge"], ix["nu_charge"]]).lower()}


# variant: (functional, basis or None = baseline basis, dispersion, solvated, rule)
# rule(facts) returns None when relevant, else the reason it is skipped.
VARIANTS = {
    "baseline": ("wB97X-D3BJ", None, None, True, lambda f: None),
    "gas": ("wB97X-D3BJ", None, None, False, lambda f: None),
    "diffuse": ("wB97X-D3BJ", "def2-svpd", None, True,
                lambda f: "baseline already has diffuse functions" if f["basis"] == "def2-svpd"
                else "metal complex: diffuse functions on ligands add cost, not charge" if f["metal"] else None),
    "triple_zeta": ("wB97X-D3BJ", "TZ", None, True, lambda f: None),
    "m06-2x": ("M06-2X", None, None, True,
               lambda f: "M06-2X is not meant for transition metals" if f["metal"] else None),
    "pbe0-d3": ("PBE0", None, "d3bj", True, lambda f: None),
    "b3lyp-d3": ("B3LYP", None, "d3bj", True, lambda f: None),
}
# Built from the stored gas-phase energies, no extra DFT: "alpb" = DFT gas +
# xTB ALPB solvation energy at the same geometry.
DERIVED = ("alpb", "smd")          # smd: written by smd_batch.py


def load(d):
    r = json.load(open(os.path.join(d, "result.json")))
    ref = json.load(open(os.path.join(d, "refine", "refine.json")))
    sym = xtbio.read_frames(os.path.join(d, "frames.xyz"))[0][1]
    return r, ref, sym


def points(d, r, ref, sym):
    """[(label, sym, xyz, charge, g_rrho)] for separated reactants and every
    stationary point, with the xTB thermal corrections of the baseline."""
    ix, out = r["indices"], []
    for part in ("el", "nu"):
        f = xtbio.read_frames(os.path.join(d, "refine", f"sep_{part}", "xtbopt.xyz"))[-1]
        out.append((part, f[1], f[2], ix[f"{part}_charge"], ref["separated"][part]["g_rrho_eh"]))
    for label, xyz in refine.irc_end_geometries(ref):
        if label.startswith("ts"):
            g = ref["steps"][int(label[2:]) - 1]["ts"]["g_rrho_eh"]
        elif label == "reactant_complex":
            g = ref["steps"][0]["reactant_side"]["g_rrho_eh"]
        else:
            continue                              # products do not enter the barrier
        out.append((label, sym, xyz, r["charge"], g))
    return out


def barriers(pts, e):
    """Free energies (kJ/mol, 1 M) relative to the separated reactants."""
    g = {p[0]: e[p[0]] + (p[4] or 0.0) for p in pts}
    sep = g["el"] + g["nu"]
    rel = {k: (v - sep) * KJ + refine.STD_STATE_KJ for k, v in g.items() if k not in ("el", "nu")}
    ts = [k for k in rel if k.startswith("ts")]
    out = {"relative_kj": {k: round(v, 2) for k, v in rel.items()}}
    if ts:
        out["barrier_kj"] = round(max(rel[k] for k in ts), 2)
    return out


def solvation_xtb(sym, xyz, charge, solvent):
    """ALPB solvation energy (Eh) at a fixed geometry with GFN2-xTB."""
    from ase import Atoms
    e = []
    for s in (solvent, None):
        with tempfile.TemporaryDirectory(prefix="osp-sens-") as w:
            a = Atoms(sym, positions=xyz)
            a.calc = xtbase.XTB(charge, s, 2, w)
            e.append(a.get_potential_energy())
    return (e[0] - e[1]) / xtbase.EV


def run_reaction(d, names):
    r, ref, sym = load(d)
    f = facts(d, r, sym)
    if not any("ts_xyz" in s and "ts" in s for s in ref["steps"]):
        return "no TS geometry"
    out = os.path.join(d, "sens")
    os.makedirs(out, exist_ok=True)
    pts = points(d, r, ref, sym)
    done = []

    def save(name, res):
        with open(os.path.join(out, name + ".json.tmp"), "w", encoding="ascii") as h:
            json.dump(dict(res, facts=f, variant=name), h, indent=1)
        os.replace(os.path.join(out, name + ".json.tmp"), os.path.join(out, name + ".json"))

    for name in names:
        path = os.path.join(out, name + ".json")
        if os.path.exists(path) or name in DERIVED:
            continue
        xc, basis, disp, solvated, rule = VARIANTS[name]
        why = rule(f)
        if why:
            save(name, {"skipped": why})
            continue
        basis = {"TZ": "def2-tzvpd" if f["charged"] else "def2-tzvp", None: f["basis"]}.get(basis, basis)
        e, props, groups = {}, {}, {}
        for p in pts:
            groups.setdefault(p[3], []).append(p)
        for q, items in groups.items():
            res, _ = pool.Pool().compute([(p[1], p[2]) for p in items], q, pool.method_string(xc, basis, disp),
                                         pool.solvent_string(f["solvent"] if solvated else "gas"))
            for p, x in zip(items, res):
                if not x.get("converged"):
                    raise RuntimeError(f"{name}: SCF of {p[0]} not converged")
                e[p[0]] = float(x["energy"])
                props[p[0]] = {k: x.get(k) for k in ("dipole_debye", "homo_ev", "lumo_ev", "device")}
        save(name, dict(barriers(pts, e), energies_eh=e, properties=props,
                        method=pool.method_string(xc, basis, disp), solvated=solvated))
        done.append(name)
    gas = os.path.join(out, "gas.json")
    if "alpb" in names and os.path.exists(gas) and not os.path.exists(os.path.join(out, "alpb.json")):
        g = json.load(open(gas))
        solv = {p[0]: solvation_xtb(p[1], p[2], p[3], f["solvent"]) for p in pts}
        e = {k: v + solv[k] for k, v in g["energies_eh"].items()}
        save("alpb", dict(barriers(pts, e), energies_eh=e, solvation_eh=solv,
                          method=g["method"] + " gas + GFN2-xTB ALPB solvation", solvated=True))
        done.append("alpb")
    return "done: " + (", ".join(done) or "nothing new")


def feature_row(rid, d):
    """Reaction features to look for patterns in."""
    r, _, sym = load(d)
    f = facts(d, r, sym)
    cls = next((c for p, c in (("men_", "menshutkin"), ("sn2_", "n-alkylation"), ("wilk_", "williamson+K"),
                               ("wil_", "williamson anion"), ("snarpip_", "SNAr piperidine"), ("snar_", "SNAr amine"),
                               ("oa_", "Pd oxidative addition"), ("amide_", "acyl transfer")) if rid.startswith(p)), "?")
    b = os.path.join(d, "sens", "baseline.json")
    f.update(reaction=rid, cls=cls, nitro=sum(1 for i, s in enumerate(sym) if s == "N") if "snar" in rid else 0,
             heavy_halogen="I" if "I" in sym else "Br" if "Br" in sym else "Cl" if "Cl" in sym else "-",
             eps=dft.EPS.get(f["solvent"]))
    if os.path.exists(b):
        p = json.load(open(b)).get("properties", {})
        ts = [k for k in p if k.startswith("ts")]
        if ts and p[ts[0]].get("dipole_debye") is not None:
            f["ts_dipole"] = round(float(np.linalg.norm(p[ts[0]]["dipole_debye"])), 1)
            f["ts_gap_ev"] = round(p[ts[0]]["lumo_ev"] - p[ts[0]]["homo_ev"], 2)
    return f


def report(bench):
    rows = []
    for rid in sorted(os.listdir(bench)):
        d = os.path.join(bench, rid)
        base = os.path.join(d, "sens", "baseline.json")
        if not os.path.exists(base):
            continue
        b0 = json.load(open(base)).get("barrier_kj")
        row = feature_row(rid, d)
        row["baseline_kj"] = b0
        row["shift_kj"] = {}
        for v in list(VARIANTS) + list(DERIVED):
            p = os.path.join(d, "sens", v + ".json")
            if v != "baseline" and os.path.exists(p):
                j = json.load(open(p))
                if j.get("barrier_kj") is not None and b0 is not None:
                    row["shift_kj"][v] = round(j["barrier_kj"] - b0, 1)
        rows.append(row)
    vs = [v for v in list(VARIANTS) + list(DERIVED) if v != "baseline"]
    classes = {}
    for r in rows:
        classes.setdefault(r["cls"], []).append(r)
    table = {}
    print(f"{len(rows)} reactions; median |barrier shift| in kJ/mol (n), ! = above {FLAG_KJ}")
    print(f"{'class':24s}" + "".join(f"{v:>14s}" for v in vs))
    for c, rs in classes.items():
        line, table[c] = f"{c:24s}", {}
        for v in vs:
            x = [abs(r["shift_kj"][v]) for r in rs if v in r["shift_kj"]]
            if x:
                m = statistics.median(x)
                table[c][v] = {"median_abs_kj": round(m, 1), "max_abs_kj": round(max(x), 1), "n": len(x)}
                line += f"{m:>8.1f}{'!' if m > FLAG_KJ else ' '}({len(x):2d}) "
            else:
                line += f"{'-':>13s} "
        print(line)
    # Rank correlation of |shift| with the numeric features. Only a hint: the
    # solvent series share one reaction, so the points are not independent.
    print("\nSpearman rank correlation of |shift| with features (n >= 8 only)")
    corr = {}
    for v in vs:
        for feat in ("atoms", "eps", "ts_dipole", "ts_gap_ev"):
            xy = [(r[feat], abs(r["shift_kj"][v])) for r in rows if v in r["shift_kj"] and r.get(feat) is not None]
            if len(xy) >= 8:
                a, b = (np.argsort(np.argsort(np.array(c))) for c in zip(*xy))
                if np.std(a) and np.std(b):
                    corr[f"{v}~{feat}"] = {"rho": round(float(np.corrcoef(a, b)[0, 1]), 2), "n": len(xy)}
    for k, c in sorted(corr.items(), key=lambda t: -abs(t[1]["rho"]))[:12]:
        print(f"  {k:28s} rho {c['rho']:+.2f}  n {c['n']}")
    out = os.path.join(bench, "sensitivity.json")
    with open(out, "w", encoding="ascii") as f:
        json.dump({"reactions": rows, "by_class": table, "correlations": corr, "flag_kj": FLAG_KJ}, f, indent=1)
    return out


def main():
    ap = argparse.ArgumentParser(description="which reactions need which extra calculations")
    ap.add_argument("cmd", choices=["run", "report"])
    ap.add_argument("bench")
    ap.add_argument("--only")
    ap.add_argument("--variants")
    ap.add_argument("--parallel", type=int, default=4)
    a = ap.parse_args()
    if a.cmd == "report":
        print("\nwrote", report(a.bench))
        return
    names = a.variants.split(",") if a.variants else list(VARIANTS) + list(DERIVED)
    ids = a.only.split(",") if a.only else sorted(
        x for x in os.listdir(a.bench) if os.path.exists(os.path.join(a.bench, x, "refine", "refine.json")))

    def one(rid):
        try:
            return rid, run_reaction(os.path.join(a.bench, rid), names)
        except Exception as e:  # noqa: BLE001 - one failure must not stop the set
            return rid, f"FAILED {type(e).__name__}: {e}"[:300]
    with ThreadPoolExecutor(a.parallel) as ex:
        for rid, msg in ex.map(one, ids):
            print(f"[{rid}] {msg}", flush=True)


if __name__ == "__main__":
    main()
