# Organic Synthesis Planner - ASE calculator that runs the xtb program
# (OSP-MECH-02). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""GFN2-xTB energies and forces for ASE (used by Sella for transition-state
optimisation and IRC). Runs the same xtb binary and implicit solvent as the
scans, so all energies in a reaction are on one footing."""
import os
import re
import tempfile

import numpy as np
from ase.calculators.calculator import Calculator, all_changes

import xtbio

EV = 27.211386245988          # eV per Hartree
BOHR = 0.529177210903         # Angstrom per bohr


def parse_gradient(text, n):
    """Turbomole-style `gradient` file written by xtb --grad: the last cycle
    has n coordinate lines then n gradient lines (Eh/bohr)."""
    lines = [ln for ln in text.splitlines() if ln.strip() and not ln.startswith("$")]
    last = max(i for i, ln in enumerate(lines) if "cycle" in ln)
    rows = lines[last + 1 + n:last + 1 + 2 * n]
    g = np.array([[float(v.replace("D", "E").replace("d", "e")) for v in r.split()[:3]]
                  for r in rows])
    if g.shape != (n, 3):
        raise RuntimeError("unexpected xtb gradient file")
    return g


class XTB(Calculator):
    implemented_properties = ["energy", "forces"]

    def __init__(self, charge=0, solvent=None, threads=2, workdir=None, **kw):
        super().__init__(**kw)
        self.charge, self.solvent, self.threads = charge, solvent, threads
        self.workdir = workdir or tempfile.mkdtemp(prefix="osp-xtbase-")
        self.calls = 0

    def calculate(self, atoms=None, properties=("energy",), system_changes=all_changes):
        super().calculate(atoms, properties, system_changes)
        os.makedirs(self.workdir, exist_ok=True)
        self.calls += 1
        sym = atoms.get_chemical_symbols()
        xtbio.write_xyz(os.path.join(self.workdir, "g.xyz"), sym, atoms.positions)
        for name in ("gradient", "energy", "xtbrestart"):
            p = os.path.join(self.workdir, name)
            if os.path.exists(p):
                os.remove(p)
        code, out = xtbio.run(self.workdir, ["g.xyz", "--gfn", "2", "--chrg", str(self.charge),
                                             "--grad"] + xtbio.solvent_args(self.solvent),
                              self.threads)
        m = re.findall(r"TOTAL ENERGY\s+(-?\d+\.\d+)", out)
        if code != 0 or not m:
            raise RuntimeError("xtb gradient failed: " + out[-300:].replace("\n", " "))
        g = parse_gradient(open(os.path.join(self.workdir, "gradient")).read(), len(sym))
        self.results = {"energy": float(m[-1]) * EV, "forces": -g * EV / BOHR}
