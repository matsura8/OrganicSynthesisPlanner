# Organic Synthesis Planner - functionals against CCSD(T) at fixed geometry and
# basis (OSP-MECH-02b). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""ccsdt.py computed DF-CCSD(T)/aug-cc-pVDZ at the xTB stationary points of a
reaction. This runs several functionals in the same basis, gas phase, at the
same points, so the difference is the functional alone (no solvent, basis or
geometry in it).

  python ccfunc.py <bench dir> <reaction> [<reaction> ...]

The geometries come from sensitivity.points(); a check against the DFT energy
that ccsdt.py stored makes sure they are the same structures."""
import json
import os
import sys

import pool
import sensitivity as sn
import xtbio

KJ = xtbio.HARTREE_KJ
# label: (pool functional, dispersion). wB97X-D3BJ carries its own dispersion.
FUNCTIONALS = {"wB97X-D3BJ": ("wB97X-D3BJ", None), "M06-2X": ("M06-2X", None),
               "PBE0-D3": ("PBE0", "d3bj"), "B3LYP-D3": ("B3LYP", "d3bj")}
BASIS = "aug-cc-pvdz"


def run(bench, rid):
    d = os.path.join(bench, rid)
    cc = json.load(open(os.path.join(d, "ccsdt", "ccsdt.json")))
    r, ref, sym = sn.load(d)
    pts = {p[0]: p for p in sn.points(d, r, ref, sym)}
    names = {"ts": "ts1", "complex": "reactant_complex", "el": "el", "nu": "nu"}
    out = {"reaction": rid, "basis": BASIS, "ccsdt": {}, "functionals": {}}
    cache = os.path.join(d, "ccsdt", "functionals.json")
    old = json.load(open(cache)) if os.path.exists(cache) else {}
    for xc, (name, disp) in FUNCTIONALS.items():
        if xc in old.get("functionals", {}):
            out["functionals"][xc] = old["functionals"][xc]
            continue
        e = {}
        for key, label in names.items():
            p = pts[label]
            props, _ = pool.Pool().compute([(p[1], p[2])], p[3], pool.method_string(name, BASIS, disp), "gas")
            if not props[0].get("converged"):
                raise RuntimeError(f"{rid} {xc} {key}: SCF not converged")
            e[key] = float(props[0]["energy"])
        out["functionals"][xc] = e
        with open(cache, "w", encoding="ascii") as f:
            json.dump(out, f, indent=1)
    pc = cc["points"]
    ccb = {"from_complex": (pc["ts"]["ccsdt_eh"] - pc["complex"]["ccsdt_eh"]) * KJ,
           "from_separated": (pc["ts"]["ccsdt_eh"] - pc["el"]["ccsdt_eh"] - pc["nu"]["ccsdt_eh"]) * KJ}
    rows = {}
    for xc, e in out["functionals"].items():
        rows[xc] = {"from_complex": (e["ts"] - e["complex"]) * KJ,
                    "from_separated": (e["ts"] - e["el"] - e["nu"]) * KJ}
    return ccb, rows


def main():
    bench = sys.argv[1]
    summary = {}
    for rid in sys.argv[2:]:
        ccb, rows = run(bench, rid)
        print(f"== {rid}: DF-CCSD(T)/{BASIS} electronic barrier from complex {ccb['from_complex']:.1f}, "
              f"from separated {ccb['from_separated']:.1f} kJ/mol (gas phase, xTB geometries)")
        for xc, v in rows.items():
            dc, ds = v["from_complex"] - ccb["from_complex"], v["from_separated"] - ccb["from_separated"]
            summary.setdefault(xc, []).extend([dc, ds])
            print(f"   {xc:11s} from complex {v['from_complex']:6.1f} ({dc:+5.1f})   from separated "
                  f"{v['from_separated']:6.1f} ({ds:+5.1f})")
    print("\nmean |error| vs CCSD(T), both barriers of all reactions:")
    for xc, x in summary.items():
        print(f"   {xc:11s} {sum(map(abs, x)) / len(x):5.1f} kJ/mol  (mean signed {sum(x) / len(x):+5.1f}, n={len(x)})")


if __name__ == "__main__":
    main()
