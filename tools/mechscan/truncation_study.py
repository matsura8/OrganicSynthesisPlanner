# Organic Synthesis Planner - how much does shortening an alkyl chain change a
# reaction energy? (milestone M2c). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""GFN2-xTB reaction energies of straight chains C1-C8 at a neutral, an anionic
and a cationic centre, gas phase and ALPB(DMF), each against C8. All-trans
backbones, lowest of six starting orientations. Usage: python truncation_study.py"""
import os, re, subprocess, tempfile
from concurrent.futures import ThreadPoolExecutor
from rdkit import Chem
from rdkit.Chem import AllChem, rdMolTransforms as T
XTB = os.environ.get("OSP_XTB", "xtb"); KJ = 2625.499638
def build(smi, seed):
    m = Chem.AddHs(Chem.MolFromSmiles(smi)); AllChem.EmbedMolecule(m, randomSeed=seed)
    if m.GetNumAtoms() > 1 and AllChem.MMFFHasAllMoleculeParams(m): AllChem.MMFFOptimizeMolecule(m)
    c = m.GetConformer()
    for a, b, d, e in m.GetSubstructMatches(Chem.MolFromSmarts("[!#1;!R]~[#6X4,#7,#8;!R]-[#6X4,#7,#8;!R]~[!#1]")):
        T.SetDihedralDeg(c, a, b, d, e, 180.0)          # heavy-atom backbone all-trans
    return m
def run(a):
    out = [run1(a, seed) for seed in ((7,) if a[0] == "[Br-]" else (7, 11, 19, 23, 31, 43))]
    return min(out, key=lambda r: r[1][0])
def run1(a, seed):
    smi, q, solv = a
    m = build(smi, seed); d = tempfile.mkdtemp(prefix="chain-")
    open(d + "/i.xyz", "w").write(Chem.MolToXYZBlock(m))
    cmd = [XTB, "i.xyz", "--gfn", "2", "--chrg", str(q), "--opt", "tight"] + (["--alpb", solv] if solv else [])
    o = subprocess.run(cmd, cwd=d, capture_output=True, text=True, env=dict(os.environ, OMP_NUM_THREADS="1")).stdout
    e = float(re.findall(r"TOTAL ENERGY\s+(-?\d+\.\d+)", o)[-1])
    ch = [float(v) for v in open(d + "/charges").read().split()]
    het = [i for i, x in enumerate(m.GetAtoms()) if x.GetSymbol() in ("O", "N", "Br")]
    return a, (e, ch[het[0]] if het else None, "CONVERGED" in o)
N = list(range(1, 9)); C = lambda n: "C" * n
R = {"neutral centre, RBr + PhO- -> ROPh + Br-": lambda n: ([(C(n) + "Br", 0), ("[O-]c1ccccc1", -1)], [(C(n) + "Oc1ccccc1", 0), ("[Br-]", -1)], (C(n) + "Br", 0)),
     "anionic centre, RO- + MeBr -> ROMe + Br-": lambda n: ([(C(n) + "[O-]", -1), ("CBr", 0)], [(C(n) + "OC", 0), ("[Br-]", -1)], (C(n) + "[O-]", -1)),
     "cationic centre, RNH2 + MeBr -> RNH2Me+ + Br-": lambda n: ([(C(n) + "N", 0), ("CBr", 0)], [(C(n) + "[NH2+]C", 1), ("[Br-]", -1)], (C(n) + "[NH2+]C", 1))}
jobs = {(s, q, sv) for f in R.values() for n in N for sv in ("", "dmf") for side in f(n)[:2] for s, q in side}
with ThreadPoolExecutor(6) as ex: res = dict(ex.map(run, sorted(jobs)))
bad = [k for k, v in res.items() if not v[2] and k[0] != "[Br-]"]; print("species:", len(res), "not converged:", bad)
for name, f in R.items():
    for sv in ("", "dmf"):
        E = {}; Q = {}
        for n in N:
            a, b, probe = f(n)
            E[n] = (sum(res[(s, q, sv)][0] for s, q in b) - sum(res[(s, q, sv)][0] for s, q in a)) * KJ
            Q[n] = res[(*probe, sv)][1]
        print(f"\n{name} [{sv or 'gas'}]\n  error vs C8, kJ/mol:", "  ".join(f"C{n} {E[n]-E[8]:+.1f}" for n in N[:-1]))
        print("  heteroatom charge shift vs C8, e:", "  ".join(f"C{n} {Q[n]-Q[8]:+.3f}" for n in N[:-1]))
