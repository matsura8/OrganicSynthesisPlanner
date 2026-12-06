# SPDX-License-Identifier: Apache-2.0
"""Measure transition-state dipole orientation on saved DFT geometries."""
import argparse
import json
import math
from pathlib import Path

import numpy as np
from pyscf import lib

import dft
import xtbio


def dipole(symbols, xyz, solvent, basis):
    _, mf = dft.scf(symbols, xyz, 0, solvent, basis=basis)
    if not mf.converged:
        raise RuntimeError("DFT dipole unavailable because SCF did not converge")
    return np.asarray(mf.dip_moment(unit="Debye", verbose=0), dtype=float)


def norm(vector):
    return float(np.linalg.norm(vector))


def direction_report(ts, el, nu, bonds, xyz):
    """Fragments are neutral and evaluated in the full TS coordinate frame."""
    combined = el + nu
    change = ts - combined
    length_product = norm(el) * norm(nu)
    cosine = None if length_product < 1e-9 else np.clip(el @ nu / length_product, -1.0, 1.0)
    projections = {}
    for bond in bonds:
        i, j = dft._pairs([bond])[0][1:]
        axis = xyz[j] - xyz[i]
        if norm(axis) > 1e-9:
            projections[bond] = float(change @ (axis / norm(axis)))
    return {
        "transition_state_debye": ts.tolist(),
        "neutral_electrophile_debye": el.tolist(),
        "neutral_nucleophile_debye": nu.tolist(),
        "fragment_angle_degrees": None if cosine is None else math.degrees(math.acos(cosine)),
        "fragment_vector_retained": None if not (norm(el) + norm(nu)) else norm(combined) / (norm(el) + norm(nu)),
        "transition_state_minus_frozen_fragments_debye": change.tolist(),
        "bond_projections_debye": projections,
    }


def report(result_path):
    result_path = Path(result_path)
    scan_dir = result_path.parent.parent
    result = json.loads(result_path.read_text(encoding="utf-8"))
    meta = json.loads((scan_dir / "result.json").read_text(encoding="utf-8"))
    ix = meta["indices"]
    if not result["verified"]:
        raise ValueError("Dipole orientation requires a verified transition state")
    if any((meta["charge"], ix["el_charge"], ix["nu_charge"])):
        raise ValueError("This comparison requires neutral fragments and transition state")
    symbols = xtbio.read_frames(str(scan_dir / "frames.xyz"))[0][1]
    xyz = np.asarray(result["points"]["ts"]["xyz"])
    n = ix["n_el"]
    solvent = meta["solvent"]
    basis = result["basis"]
    ts = dipole(symbols, xyz, solvent, basis)
    el = dipole(symbols[:n], xyz[:n], solvent, basis)
    nu = dipole(symbols[n:], xyz[n:], solvent, basis)
    directions = direction_report(ts, el, nu, result["step"]["formed"] + result["step"]["broken"], xyz)
    return {
        "source": str(result_path),
        "geometry_method": result["method"],
        "dipole_method": f"{dft.XC}/{basis}, IEF-PCM({solvent}), frozen geometries",
        **directions,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("result", type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--threads", default=2, type=int)
    args = parser.parse_args()
    lib.num_threads(args.threads)
    value = report(args.result)
    temp = args.out.with_suffix(".tmp")
    temp.write_text(json.dumps(value, indent=2, allow_nan=False), encoding="utf-8")
    temp.replace(args.out)
    print(args.out, flush=True)


if __name__ == "__main__":
    main()
