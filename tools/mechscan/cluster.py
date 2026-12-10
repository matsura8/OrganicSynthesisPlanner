# Organic Synthesis Planner - cluster-continuum check on verified DFT
# transition states (OSP-MECH-02c). See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Adds 1..n explicit solvent molecules to a verified transition state and to
its separated reactants, keeps the implicit solvent around them, and measures
how much the barrier changes.

  python cluster.py <bench dir> --cases men_benzene,snarpip_chcl3 [--nmax 3]

Placement: each solvent molecule is added in turn (greedy). For each addition,
`--tries` random placements next to a reacting or polar atom are relaxed with
GFN2-xTB/ALPB, the solute frozen; the lowest one is kept.

Energies: single points at --level with IEF-PCM of the same solvent on the
pool. The specific-solvation correction for n molecules is

  ddE(n) = [E(TS.Sn) - E(TS)] - min_a ([E(el.Sa) - E(el)] + [E(nu.S(n-a)) - E(nu)])

Both sides carry n solvent molecules, so the solvent monomer energies and
most of the concentration and RRHO terms cancel. Not included: relaxation
of the solute, counterpoise, RRHO of the solvent shell. The corrected
barrier adds ddE(n) to the M06-2X/def2-TZVPD barrier of optsens.json.

Results: <case>/cluster/cluster.json, resumed on the next run."""
import argparse
import glob
import hashlib
import json
import os

import numpy as np

import pool
import store_hook
import xtbio

KJ = xtbio.HARTREE_KJ
SOLVENT_SMILES = {"benzene": "c1ccccc1", "chcl3": "ClC(Cl)Cl", "dmso": "CS(C)=O",
                  "thf": "C1CCOC1", "acetone": "CC(C)=O", "dmf": "CN(C)C=O",
                  "acetonitrile": "CC#N", "toluene": "Cc1ccccc1", "ch2cl2": "ClCCl"}
LEVELS = {"m06-2x/tzvp": ("M06-2X", "def2-tzvp", None)}
POLAR = {"N", "O", "Cl", "Br", "I", "F", "S", "P"}
MIN_DIST = 2.3        # Angstrom, closest allowed contact for a new molecule


def solvent_molecule(name, work):
    """xTB-optimised solvent molecule (symbols, coords), cached in work."""
    path = os.path.join(work, f"solvent_{name}.xyz")
    if os.path.exists(path):
        f = xtbio.read_frames(path)[-1]
        return f[1], f[2]
    from rdkit import Chem
    from rdkit.Chem import AllChem
    m = Chem.AddHs(Chem.MolFromSmiles(SOLVENT_SMILES[name]))
    AllChem.EmbedMolecule(m, randomSeed=7)
    AllChem.MMFFOptimizeMolecule(m)
    sym = [a.GetSymbol() for a in m.GetAtoms()]
    xyz = m.GetConformer().GetPositions()
    _, xyz = xtbio.optimise(os.path.join(work, f"opt_{name}"), sym, xyz, 0, name)
    xtbio.write_xyz(path, sym, xyz, f"{name} GFN2-xTB/ALPB")
    return sym, xyz


def rotation(rng):
    q, r = np.linalg.qr(rng.normal(size=(3, 3)))
    q = q @ np.diag(np.sign(np.diag(r)))
    if np.linalg.det(q) < 0:
        q[:, 0] = -q[:, 0]
    return q


def anchors(sym, reacting):
    """Atoms next to which solvent is placed: reacting atoms count twice."""
    out = [i for i, s in enumerate(sym) if s in POLAR] + list(reacting) * 2
    return out or list(range(len(sym)))


def place(sym, xyz, solv_sym, solv_xyz, anchor_ix, rng):
    """One random non-clashing placement of a solvent molecule."""
    centred = solv_xyz - solv_xyz.mean(axis=0)
    for _ in range(50):
        a = anchor_ix[rng.integers(len(anchor_ix))]
        d = rng.normal(size=3)
        d /= np.linalg.norm(d)
        body = centred @ rotation(rng).T
        for r in np.arange(3.0, 9.0, 0.25):
            trial = body + xyz[a] + d * r
            gap = np.min(np.linalg.norm(xyz[:, None, :] - trial[None, :, :], axis=2))
            if gap >= MIN_DIST:
                return trial
    raise RuntimeError("no free placement found")


def add_one(work, sym, xyz, charge, solvent, n_fixed, solv, reacting, tries, seed, threads):
    """Best of `tries` xTB-relaxed placements; solute atoms 1..n_fixed frozen."""
    rng = np.random.default_rng(seed)
    inp = f"$fix\n atoms: 1-{n_fixed}\n$end\n"
    best = None
    for t in range(tries):
        trial = place(sym, xyz, solv[0], solv[1], anchors(sym[:n_fixed], reacting), rng)
        s2, x2 = sym + solv[0], np.vstack([xyz, trial])
        try:
            e, x2 = xtbio.optimise(os.path.join(work, f"try{t}"), s2, x2, charge, solvent,
                                   threads, inp=inp)
        except RuntimeError:
            continue
        if e is not None and (best is None or e < best[0]):
            best = (e, s2, x2)
    if best is None:
        raise RuntimeError("every placement failed")
    return best


def find_ts(case_dir):
    """The verified DFT transition state that optsens refined (first one)."""
    for f in sorted(glob.glob(os.path.join(case_dir, "dft_ts*", "dft_ts.json"))):
        r = json.load(open(f))
        if r.get("verified"):
            return f, r
    return None, None


def build_clusters(case_dir, nmax, tries, threads):
    meta = json.load(open(os.path.join(case_dir, "result.json")))
    path, ts = find_ts(case_dir)
    if ts is None:
        raise RuntimeError("no verified DFT transition state")
    sym = xtbio.read_frames(os.path.join(case_dir, "frames.xyz"))[0][1]
    ix, solvent = meta["indices"], meta["solvent"]
    n_el = ix["n_el"]
    reacting = sorted({int("".join(c for c in a if c.isdigit())) - 1
                       for b in ts["step"]["formed"] + ts["step"]["broken"] for a in b.split("-")})
    species = {
        "ts": (sym, np.array(ts["points"]["ts"]["xyz"]), meta["charge"], reacting),
        "el": (sym[:n_el], np.array(ts["points"]["el"]["xyz"]), ix["el_charge"],
               [i for i in reacting if i < n_el]),
        "nu": (sym[n_el:], np.array(ts["points"]["nu"]["xyz"]), ix["nu_charge"],
               [i - n_el for i in reacting if i >= n_el]),
    }
    work = os.path.join(case_dir, "cluster")
    os.makedirs(work, exist_ok=True)
    solv = solvent_molecule(solvent, work)
    out = {}
    for name, (s0, x0, q, react) in species.items():
        out[name] = {0: (list(s0), x0, q)}
        s, x = list(s0), x0
        for n in range(1, nmax + 1):
            fx = os.path.join(work, f"{name}_S{n}.xyz")
            if os.path.exists(fx):
                f = xtbio.read_frames(fx)[-1]
                s, x = f[1], f[2]
            else:
                seed = int(hashlib.sha1(f"{case_dir}|{name}|{n}".encode()).hexdigest()[:8], 16)
                _, s, x = add_one(os.path.join(work, f"{name}_S{n}"), s, x, q, solvent, len(s0),
                                  solv, react, tries, seed, threads)
                xtbio.write_xyz(fx, s, x, f"{name} + {n} {solvent}, GFN2-xTB/ALPB, solute frozen")
            out[name][n] = (list(s), x, q)
    return meta, path, out


def energies(work, clusters, solvent, level):
    """Single points on the pool, cached in energies.json by structure label."""
    cache_f = os.path.join(work, "energies.json")
    cache = json.load(open(cache_f)) if os.path.exists(cache_f) else {}
    xc, basis, disp = LEVELS[level]
    method, solv = pool.method_string(xc, basis, disp), pool.solvent_string(solvent)
    todo = {}
    for name, sizes in clusters.items():
        for n, (s, x, q) in sizes.items():
            lab = pool.label(s, x.tolist(), q, method, solv)
            if lab not in cache:
                todo.setdefault(q, []).append((lab, s, x.tolist()))
    for q, items in todo.items():
        props, ran = pool.Pool().compute([(s, x) for _, s, x in items], q, method, solv)
        for (lab, _, _), p in zip(items, props):
            if not p.get("converged"):
                raise RuntimeError(f"SCF not converged for {lab}")
            cache[lab] = {"energy_eh": float(p["energy"]), "ran": ran}
        with open(cache_f + ".tmp", "w", encoding="ascii") as f:
            json.dump(cache, f, indent=1)
        os.replace(cache_f + ".tmp", cache_f)
    return {name: {n: cache[pool.label(s, x.tolist(), q, method, solv)]["energy_eh"]
                   for n, (s, x, q) in sizes.items()} for name, sizes in clusters.items()}


def corrections(e, nmax):
    bind = {k: {n: (e[k][n] - e[k][0]) * KJ for n in e[k]} for k in e}
    out = {}
    for n in range(1, nmax + 1):
        split = min(range(n + 1), key=lambda a: bind["el"][a] + bind["nu"][n - a])
        out[n] = {"ddE_kj": round(bind["ts"][n] - bind["el"][split] - bind["nu"][n - split], 1),
                  "reactant_split": [split, n - split],
                  "ts_binding_kj": round(bind["ts"][n], 1)}
    return out


def run_case(case_dir, nmax=3, tries=12, level="m06-2x/tzvp", threads=4):
    meta, ts_path, clusters = build_clusters(case_dir, nmax, tries, threads)
    work = os.path.join(case_dir, "cluster")
    e = energies(work, clusters, meta["solvent"], level)
    sens_f = os.path.join(os.path.dirname(ts_path), "optsens.json")
    base = json.load(open(sens_f))["barrier_kj"].get("m06-2x/tzvpd") if os.path.exists(sens_f) else None
    corr = corrections(e, nmax)
    res = {"solvent": meta["solvent"], "level": level, "pcm": "IEF-PCM",
           "ts_source": os.path.relpath(ts_path, case_dir),
           "placement": f"greedy, {tries} GFN2-xTB/ALPB tries per molecule, solute frozen",
           "base_barrier_kj": {"m06-2x/tzvpd": base},
           "by_n": {str(n): dict(c, barrier_kj=None if base is None else round(base + c["ddE_kj"], 1))
                    for n, c in corr.items()},
           "not_included": ["solute relaxation", "counterpoise", "RRHO of the solvent shell"]}
    with open(os.path.join(work, "cluster.json"), "w", encoding="ascii") as f:
        json.dump(res, f, indent=1)
    return res


def main():
    ap = argparse.ArgumentParser(description="cluster-continuum check on verified DFT TSs")
    ap.add_argument("bench")
    ap.add_argument("--cases", required=True, help="comma-separated case directories")
    ap.add_argument("--nmax", type=int, default=3)
    ap.add_argument("--tries", type=int, default=12)
    ap.add_argument("--level", default="m06-2x/tzvp", choices=sorted(LEVELS))
    ap.add_argument("--threads", type=int, default=4)
    a = ap.parse_args()
    from optsens import measured
    for case in a.cases.split(","):
        d = os.path.join(a.bench, case)
        try:
            r = run_case(d, a.nmax, a.tries, a.level, a.threads)
        except Exception as exc:  # noqa: BLE001 - one failure must not stop the set
            print(f"{case}: error {type(exc).__name__}: {exc}"[:300], flush=True)
            continue
        m = measured(case)
        rows = ", ".join(f"n={n}: {v['barrier_kj']} (ddE {v['ddE_kj']:+})" for n, v in r["by_n"].items())
        print(f"{case}: base {r['base_barrier_kj']['m06-2x/tzvpd']}; {rows}"
              + (f"; measured {m}" if m else ""), flush=True)
        store_hook.ingest(d)


if __name__ == "__main__":
    main()
