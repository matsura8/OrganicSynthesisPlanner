# Organic Synthesis Planner - xtb input/output for the mechanism scan
# (OSP-MECH-01). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Run xtb, read its multi-frame XYZ files, and parse a single point with
Fukui indices into energy, frontier orbitals, dipole, charges, Wiberg bond
orders and Fukui f+/f- per atom."""
import os
import re
import subprocess

import numpy as np

XTB = os.environ.get("OSP_XTB", "xtb")
HARTREE_KJ = 2625.499639


def run(work, args, threads=2, timeout=1800):
    """Run xtb in `work`; return (exit code, stdout+stderr)."""
    env = dict(os.environ, OMP_NUM_THREADS=str(threads), OMP_STACKSIZE="1G",
               MKL_NUM_THREADS=str(threads))
    # Explicit UTF-8: the Windows code page cannot decode xtb's output.
    p = subprocess.run([XTB] + list(args), cwd=work, env=env, capture_output=True,
                       text=True, encoding="utf-8", errors="replace", timeout=timeout)
    return p.returncode, p.stdout + p.stderr


def solvent_args(solvent):
    return [] if not solvent or solvent == "gas" else ["--alpb", solvent]


def write_xyz(path, sym, xyz, comment=""):
    with open(path, "w", encoding="ascii") as f:
        write_xyz_stream(f, sym, xyz, comment)


def write_xyz_stream(f, sym, xyz, comment=""):
    f.write(f"{len(sym)}\n{comment}\n")
    for s, (x, y, z) in zip(sym, xyz):
        f.write(f"{s:2s} {x:14.8f} {y:14.8f} {z:14.8f}\n")


def read_frames(path):
    """All frames of a (multi-)XYZ file as (comment, symbols, coords)."""
    lines = open(path, encoding="utf-8", errors="replace").read().splitlines()
    frames, i = [], 0
    while i < len(lines):
        if not lines[i].strip():
            i += 1
            continue
        n = int(lines[i].split()[0])
        atoms = [ln.split() for ln in lines[i + 2:i + 2 + n]]
        frames.append((lines[i + 1], [a[0] for a in atoms],
                       np.array([[float(v) for v in a[1:4]] for a in atoms])))
        i += 2 + n
    return frames


def _last(pattern, text):
    m = re.findall(pattern, text)
    return float(m[-1]) if m else None


def parse_single_point(out, charges_text, wbo_text, n):
    """Parse an xtb --vfukui single point. Raises if it did not finish."""
    if "normal termination" not in out:
        raise RuntimeError("xtb single point did not terminate normally")
    res = {
        "energy_eh": _last(r"TOTAL ENERGY\s+(-?\d+\.\d+)", out),
        "homo_ev": _last(r"(-?\d+\.\d+)\s+\(HOMO\)", out),
        "lumo_ev": _last(r"(-?\d+\.\d+)\s+\(LUMO\)", out),
        "gap_ev": _last(r"HOMO-LUMO GAP\s+(-?\d+\.\d+)", out),
    }
    if res["energy_eh"] is None:
        raise RuntimeError("no total energy in the xtb output")
    m = re.search(r"molecular dipole:.*?full:\s+\S+\s+\S+\s+\S+\s+(\d+\.\d+)", out, re.S)
    res["dipole_debye"] = float(m.group(1)) if m else None
    res["charges"] = [float(v) for v in charges_text.split()][:n]
    wbo = {}
    for ln in wbo_text.splitlines():
        p = ln.split()
        if len(p) == 3:
            a, b = sorted((int(p[0]) - 1, int(p[1]) - 1))
            wbo[(a, b)] = float(p[2])
    res["wbo"] = wbo
    fp, fm = [0.0] * n, [0.0] * n
    if "Fukui functions:" in out:
        for ln in out.split("Fukui functions:")[-1].splitlines()[1:n + 2]:
            p = ln.split()
            m = re.match(r"(\d+)", p[0]) if p else None
            if m and len(p) >= 4:
                k = int(m.group(1)) - 1
                if 0 <= k < n:
                    fp[k], fm[k] = float(p[1]), float(p[2])
    res["f_plus"], res["f_minus"] = fp, fm
    return res


def single_point(work, sym, xyz, charge, solvent, threads=2):
    os.makedirs(work, exist_ok=True)
    write_xyz(os.path.join(work, "f.xyz"), sym, xyz)
    read = lambda name: open(os.path.join(work, name)).read()  # noqa: E731
    base = ["f.xyz", "--gfn", "2", "--chrg", str(charge)] + solvent_args(solvent)
    # Fukui indices need the N+1 and N-1 systems; for anions the N+1 SCC can
    # fail to converge. Then the frame is recomputed without Fukui indices.
    for extra in (["--vfukui"], []):
        code, out = run(work, base + extra, threads)
        if code == 0 and "normal termination" in out:
            res = parse_single_point(out, read("charges"), read("wbo"), len(sym))
            res["fukui"] = bool(extra)
            return res
    raise RuntimeError("xtb single point failed: " + out[-300:].replace("\n", " "))


def optimise(work, sym, xyz, charge, solvent, threads=2, inp=None):
    """Optimise (optionally with an xcontrol input); return (E_eh, coords)."""
    os.makedirs(work, exist_ok=True)
    write_xyz(os.path.join(work, "in.xyz"), sym, xyz)
    args = ["in.xyz", "--gfn", "2", "--chrg", str(charge), "--opt"] + solvent_args(solvent)
    if inp:
        with open(os.path.join(work, "x.inp"), "w", encoding="ascii") as f:
            f.write(inp)
        args += ["--input", "x.inp"]
    code, out = run(work, args, threads)
    path = os.path.join(work, "xtbopt.xyz")
    if code != 0 or not os.path.exists(path):
        raise RuntimeError("xtb optimisation failed: " + out[-400:].replace("\n", " "))
    return _last(r"TOTAL ENERGY\s+(-?\d+\.\d+)", out), read_frames(path)[-1][2]
