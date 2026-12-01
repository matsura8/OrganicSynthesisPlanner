#!/usr/bin/env python3
# Organic Synthesis Planner - GFN2-xTB properties for every molecule of the
# sampled reactions (OSP-RXN-02). SPDX-License-Identifier: Apache-2.0
"""Usage: compute.py --reactions reactions.json --cache DIR [--workers 10]
                     [--xtb PATH] [--pool HOST:PORT [--osp-cli PATH]
                     [--batch 64] [--in-flight 6]]

With --pool, the GFN2-xTB work is divided across the OSP runner pool
(OSP-COMPUTE-09): structures are built here with RDKit and sent as XYZ in
divided batches; runners optimise them and return energy, orbitals, charges
and Fukui indices. Molecules whose pool result failed are computed locally.
The coordinator token comes from OSP_WORKER_TOKEN_FILE / OSP_WORKER_TOKEN.

For each distinct molecule (electrophile, nucleophile, product, leaving
fragment): RDKit ETKDG conformers + MMFF, the lowest one optimised with
GFN2-xTB, then a GFN2-xTB single point with Fukui indices at that geometry.
Results are cached as DIR/<sha1 of SMILES>.json:

  {"smiles", "ok", "energy_eh", "homo_ev", "lumo_ev", "dipole_d",
   "charges": [per heavy atom], "f_plus": [...], "f_minus": [...],
   "n_heavy", "seconds", "error"}

Heavy atoms keep the order of Chem.MolFromSmiles(smiles); hydrogens follow.
"""
import argparse
import hashlib
import json
import os
import queue
import re
import shutil
import subprocess
import tempfile
import threading
import time
from multiprocessing import Pool

from rdkit import Chem, RDLogger
from rdkit.Chem import AllChem

from classes import CLASSES

RDLogger.DisableLog("rdApp.*")
XTB = "xtb"


def cache_path(cache, smiles):
    return os.path.join(cache, hashlib.sha1(smiles.encode()).hexdigest() + ".json")


def embed(smiles):
    mol = Chem.AddHs(Chem.MolFromSmiles(smiles))
    if mol.GetNumAtoms() == 1:
        mol.AddConformer(Chem.Conformer(1))
        return mol
    ids = AllChem.EmbedMultipleConfs(mol, numConfs=8, randomSeed=11)
    if not ids:
        ids = AllChem.EmbedMultipleConfs(mol, numConfs=8, randomSeed=11, useRandomCoords=True)
    if not ids:
        raise RuntimeError("RDKit could not embed a 3D structure")
    res = AllChem.MMFFOptimizeMoleculeConfs(mol, maxIters=2000)
    best = min(range(len(res)), key=lambda i: res[i][1] if res[i][0] != -1 else 1e9)
    keep = Chem.Mol(mol)
    keep.RemoveAllConformers()
    keep.AddConformer(mol.GetConformer(ids[best]), assignId=True)
    return keep


def xyz_block(mol):
    conf = mol.GetConformer()
    lines = [str(mol.GetNumAtoms()), "osp"]
    for a in mol.GetAtoms():
        p = conf.GetAtomPosition(a.GetIdx())
        lines.append(f"{a.GetSymbol()} {p.x:.6f} {p.y:.6f} {p.z:.6f}")
    return "\n".join(lines) + "\n"


def run_xtb(workdir, args, timeout=900):
    env = dict(os.environ, OMP_NUM_THREADS="1", MKL_NUM_THREADS="1", OMP_STACKSIZE="1G")
    # Explicit UTF-8: on Windows the default code page cannot decode xtb's
    # banner, and the output would silently come back empty.
    p = subprocess.run([XTB] + args, cwd=workdir, env=env, capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=timeout)
    return p.returncode, (p.stdout or "") + (p.stderr or "")


def parse(out, n_atoms, n_heavy, workdir):
    r = {}
    m = re.findall(r"TOTAL ENERGY\s+(-?\d+\.\d+)\s+Eh", out)
    if not m:
        raise RuntimeError("no total energy in the xtb output")
    r["energy_eh"] = float(m[-1])
    homo = re.findall(r"(-?\d+\.\d+)\s+\(HOMO\)", out)
    lumo = re.findall(r"(-?\d+\.\d+)\s+\(LUMO\)", out)
    r["homo_ev"] = float(homo[-1]) if homo else None
    r["lumo_ev"] = float(lumo[-1]) if lumo else None
    # The dipole's "full:" line comes first; the quadrupole has one too.
    tail = out.split("molecular dipole:")[-1]
    dip = re.search(r"full:\s+-?\d+\.\d+\s+-?\d+\.\d+\s+-?\d+\.\d+\s+(-?\d+\.\d+)", tail)
    r["dipole_d"] = float(dip.group(1)) if dip else None
    with open(os.path.join(workdir, "charges")) as f:
        q = [float(x) for x in f.read().split()]
    r["charges"] = q[:n_heavy]
    fp, fm = [None] * n_atoms, [None] * n_atoms
    block = out.split("Fukui functions:")[-1] if "Fukui functions:" in out else ""
    for line in block.splitlines()[1:n_atoms + 2]:
        parts = line.split()
        if len(parts) >= 4 and re.match(r"^\d+[A-Za-z]+$", parts[0]):
            i = int(re.match(r"^(\d+)", parts[0]).group(1)) - 1
            if 0 <= i < n_atoms:
                fp[i], fm[i] = float(parts[1]), float(parts[2])
    r["f_plus"], r["f_minus"] = fp[:n_heavy], fm[:n_heavy]
    return r


def compute(job):
    smiles, cache = job
    path = cache_path(cache, smiles)
    if os.path.exists(path):
        return smiles, "cached"
    t0 = time.time()
    rec = {"smiles": smiles, "ok": False}
    work = tempfile.mkdtemp(prefix="osp-rxnmodel-")
    try:
        mol = embed(smiles)
        n_atoms, n_heavy = mol.GetNumAtoms(), mol.GetNumHeavyAtoms()
        rec["n_heavy"] = n_heavy
        with open(os.path.join(work, "start.xyz"), "w") as f:
            f.write(xyz_block(mol))
        if n_atoms > 1:
            code, out = run_xtb(work, ["start.xyz", "--gfn", "2", "--opt", "normal"])
            if code != 0 or not os.path.exists(os.path.join(work, "xtbopt.xyz")):
                raise RuntimeError("xtb optimisation failed: " + out[-300:].replace("\n", " "))
            geom = "xtbopt.xyz"
        else:
            geom = "start.xyz"
        code, out = run_xtb(work, [geom, "--gfn", "2", "--vfukui"])
        if code != 0:
            raise RuntimeError("xtb single point failed: " + out[-300:].replace("\n", " "))
        rec.update(parse(out, n_atoms, n_heavy, work))
        rec["ok"] = True
    except Exception as e:  # noqa: BLE001 - recorded, never fatal
        rec["error"] = f"{type(e).__name__}: {e}"[:400]
    finally:
        shutil.rmtree(work, ignore_errors=True)
    rec["seconds"] = round(time.time() - t0, 2)
    with open(path + ".tmp", "w") as f:
        json.dump(rec, f)
    os.replace(path + ".tmp", path)
    return smiles, "ok" if rec["ok"] else rec["error"]


def _label(smiles):
    return "m-" + hashlib.sha1(smiles.encode()).hexdigest()


def _prepare(smiles):
    """(smiles, label, xyz, n_heavy) or (smiles, None, error, 0)."""
    try:
        mol = embed(smiles)
        conf = mol.GetConformer()
        lines = [str(mol.GetNumAtoms()), "osp"]
        for a in mol.GetAtoms():
            pnt = conf.GetAtomPosition(a.GetIdx())
            lines.append(f"{a.GetSymbol()} {pnt.x:.5f} {pnt.y:.5f} {pnt.z:.5f}")
        return smiles, _label(smiles), "\n".join(lines) + "\n", mol.GetNumHeavyAtoms()
    except Exception as e:  # noqa: BLE001
        return smiles, None, f"{type(e).__name__}: {e}", 0


def _write_record(cache, smiles, n_heavy, props, seconds, by):
    rec = {"smiles": smiles, "ok": True, "n_heavy": n_heavy,
           "energy_eh": props["energy_eh"], "homo_ev": props.get("homo_ev"),
           "lumo_ev": props.get("lumo_ev"), "dipole_d": props.get("dipole_d"),
           "charges": props["charges"][:n_heavy], "f_plus": props["f_plus"][:n_heavy],
           "f_minus": props["f_minus"][:n_heavy], "seconds": seconds, "computed_by": by}
    path = cache_path(cache, smiles)
    with open(path + ".tmp", "w") as f:
        json.dump(rec, f)
    os.replace(path + ".tmp", path)


def run_pool(todo, args):
    """Divide `todo` (SMILES) across the runner pool; return the SMILES that
    still need a local calculation."""
    host, _, port = args.pool.rpartition(":")
    cli = args.osp_cli
    # 3D structures are embedded locally in the background while finished
    # batches already go out to the pool.
    prepared = queue.Queue()

    def prepare_all():
        try:
            with Pool(args.workers) as pool:
                for item in pool.imap_unordered(_prepare, todo, chunksize=8):
                    prepared.put(item)
        finally:
            prepared.put(None)

    feeder = threading.Thread(target=prepare_all, daemon=True)
    feeder.start()
    local, ready, pending, flying = [], [], [], {}
    embedding = True
    n_batches = done_n = failed_n = 0
    stamp = time.strftime("%H%M%S")
    work = tempfile.mkdtemp(prefix="osp-rxnpool-")
    t0 = time.time()
    print(f"pool: {len(todo)} molecules in batches of up to {args.batch} via {args.pool}, "
          f"embedded locally as they go", flush=True)
    try:
        while embedding or ready or pending or flying:
            while embedding and len(ready) < args.batch:
                try:
                    item = prepared.get(timeout=0.05 if (pending or flying) else 2)
                except queue.Empty:
                    break
                if item is None:
                    embedding = False
                    break
                smi, lab, xyz, nh = item
                if lab is None:
                    local.append(smi)
                else:
                    ready.append((smi, lab, xyz, nh))
            while len(ready) >= args.batch or (ready and not embedding):
                pending.append((n_batches, ready[:args.batch]))
                ready = ready[args.batch:]
                n_batches += 1
            while pending and len(flying) < args.in_flight:
                k, batch = pending.pop(0)
                job = f"rxp-{stamp}-{k}"
                fn = os.path.join(work, job + ".json")
                with open(fn, "w") as f:
                    json.dump({"molecules": [{"id": lab, "xyz": xyz} for _, lab, xyz, _ in batch]}, f)
                p = subprocess.run([cli, "--worker-submit-xyz", host, port, job, fn, "--split"],
                                   capture_output=True, text=True, encoding="utf-8", errors="replace")
                if p.returncode != 0 or "submitted" not in p.stdout:
                    msg = (p.stdout + p.stderr).strip()
                    if "cap reached" in msg:      # coordinator busy: retry later
                        pending.insert(0, (k, batch))
                        break
                    print(f"  batch {k} not accepted ({msg[:160]}); computing it locally", flush=True)
                    local += [s for s, *_ in batch]
                    continue
                flying[job] = (batch, time.time())
            if not flying:
                if pending:               # coordinator full: wait before retrying
                    time.sleep(2)
                continue
            time.sleep(2)
            for job in list(flying):
                batch, started = flying[job]
                p = subprocess.run([cli, "--worker-result", host, port, job], capture_output=True,
                                   text=True, encoding="utf-8", errors="replace")
                try:
                    res = json.loads(p.stdout)
                except ValueError:
                    continue
                if res.get("state") != "done":
                    continue
                del flying[job]
                got = {r["id"]: r for r in res.get("results", [])}
                secs = round((time.time() - started) / max(1, len(batch)), 2)
                for smi, lab, _, nh in batch:
                    r = got.get(lab)
                    if r and r.get("properties"):
                        # The part id is "<job>.<runner>.<n>": record the runner itself.
                        part = r.get("part", "")
                        who = part[len(job) + 1:].rsplit(".", 1)[0] if part.startswith(job + ".") else ""
                        _write_record(args.cache, smi, nh, r["properties"], secs, "pool:" + (who or "?"))
                        done_n += 1
                    else:
                        local.append(smi)
                        failed_n += 1
                print(f"  {job}: {len(got)}/{len(batch)} back ({res.get('ran', '')}); total {done_n} "
                      f"from the pool, {failed_n} to redo locally, {time.time() - t0:.0f} s", flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return local


def main():
    global XTB
    ap = argparse.ArgumentParser()
    ap.add_argument("--reactions", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--workers", type=int, default=10)
    ap.add_argument("--xtb", default=os.environ.get("OSP_XTB", "xtb"))
    ap.add_argument("--pool", default=None, help="coordinator HOST:PORT: divide the work across runners")
    ap.add_argument("--osp-cli", default=os.environ.get("OSP_CLI", "osp_cli"))
    ap.add_argument("--batch", type=int, default=64)
    ap.add_argument("--in-flight", type=int, default=6)
    args = ap.parse_args()
    XTB = args.xtb
    os.makedirs(args.cache, exist_ok=True)
    data = json.load(open(args.reactions))["reactions"]
    smiles = set()
    for r in data:
        smiles.update([r["el"], r["nu"], r["product"]])
    smiles.update(Chem.MolToSmiles(Chem.MolFromSmiles(c["leaving"])) for c in CLASSES.values())
    todo = sorted(smiles, key=len)
    print(f"{len(todo)} distinct molecules", flush=True)
    if args.pool:
        todo = [s for s in todo if not os.path.exists(cache_path(args.cache, s))]
        todo = run_pool(todo, args)
        print(f"{len(todo)} molecules left for local calculation", flush=True)
    done = failed = 0
    t0 = time.time()
    with Pool(args.workers) as pool:
        for smi, status in pool.imap_unordered(compute, [(s, args.cache) for s in todo]):
            done += 1
            if status not in ("ok", "cached"):
                failed += 1
            if done % 100 == 0 or done == len(todo):
                print(f"{done}/{len(todo)} done, {failed} failed, {time.time() - t0:.0f} s",
                      flush=True)


if __name__ == "__main__":
    main()
