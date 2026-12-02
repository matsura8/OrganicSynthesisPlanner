# Organic Synthesis Planner - SMD single points for the sensitivity study
# (OSP-MECH-02b). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""The pool's pyscfprops jobs allow IEF-PCM only, so SMD runs outside it.

  python smd_batch.py export <bench dir> points.json    (where the runs are)
  python smd_batch.py run points.json results.json      (a machine with SMD)
        --python <pyscf python> --runner <osp_pyscf_runner.py>
  python smd_batch.py import <bench dir> results.json   (writes sens/smd.json)

'run' saves after every point and skips finished ones."""
import argparse
import json
import os
import subprocess
import tempfile

SMD_NAMES = {"dmf": "N,N-dimethylformamide", "dmso": "dimethylsulfoxide", "thf": "tetrahydrofuran",
             "ch2cl2": "dichloromethane", "chcl3": "chloroform", "toluene": "toluene", "benzene": "benzene",
             "acetone": "acetone", "acetonitrile": "acetonitrile", "water": "water", "methanol": "methanol"}


def export(bench, path):
    import sensitivity as sn
    out = []
    for rid in sorted(os.listdir(bench)):
        d = os.path.join(bench, rid)
        if not os.path.exists(os.path.join(d, "refine", "refine.json")):
            continue
        r, ref, sym = sn.load(d)
        f = sn.facts(d, r, sym)
        if f["metal"] or f["solvent"] not in SMD_NAMES or not any("ts" in s and "ts_xyz" in s for s in ref["steps"]):
            continue                     # SMD has no validated Pd parameters
        for label, s, x, q, _ in sn.points(d, r, ref, sym):
            xyz = f"{len(s)}\n{rid} {label}\n" + "\n".join(
                f"{a} {c[0]:.10f} {c[1]:.10f} {c[2]:.10f}" for a, c in zip(s, x)) + "\n"
            out.append({"key": f"{rid}/{label}", "xyz": xyz, "charge": int(q), "basis": f["basis"],
                        "solvent": SMD_NAMES[f["solvent"]]})
    out.sort(key=lambda p: p["xyz"].count("\n"))       # small ones first
    with open(path, "w", encoding="ascii") as h:
        json.dump(out, h)
    print(len(out), "points,", len({p["key"].split("/")[0] for p in out}), "reactions")


def run(path, results, python, runner, threads):
    pts = json.load(open(path))
    res = json.load(open(results)) if os.path.exists(results) else {}
    for n, p in enumerate(pts):
        if p["key"] in res and res[p["key"]].get("ok"):
            continue
        job = {"xyz": p["xyz"], "charge": p["charge"], "multiplicity": 1, "label": "smd",
               "params": {"task": "energy", "method": "DFT", "xc": "wb97x-d3bj", "basis": p["basis"],
                          "density_fit": "true", "solvent_model": "SMD", "solvent": p["solvent"],
                          "threads": str(threads), "device": "cpu"}}
        with tempfile.TemporaryDirectory(prefix="osp-smd-") as w:
            a, b = os.path.join(w, "in.json"), os.path.join(w, "out.json")
            json.dump(job, open(a, "w"))
            c = subprocess.run([python, runner, a, b], capture_output=True, text=True)
            d = json.load(open(b)) if os.path.exists(b) else {"ok": False, "error": c.stderr[-300:]}
        res[p["key"]] = {k: d.get(k) for k in ("ok", "energy", "converged", "wall_seconds", "error")}
        with open(results + ".tmp", "w") as h:
            json.dump(res, h, indent=1)
        os.replace(results + ".tmp", results)
        print(n + 1, "/", len(pts), p["key"], res[p["key"]]["ok"], res[p["key"]]["energy"], flush=True)


def import_(bench, results):
    import sensitivity as sn
    res = json.load(open(results))
    for rid in sorted({k.split("/")[0] for k in res}):
        d = os.path.join(bench, rid)
        r, ref, sym = sn.load(d)
        pts = sn.points(d, r, ref, sym)
        got = {p[0]: res.get(f"{rid}/{p[0]}") for p in pts}
        if not all(v and v.get("ok") and v.get("converged") for v in got.values()):
            print(rid, "incomplete, not imported")
            continue
        e = {k: v["energy"] for k, v in got.items()}
        os.makedirs(os.path.join(d, "sens"), exist_ok=True)
        with open(os.path.join(d, "sens", "smd.json"), "w", encoding="ascii") as h:
            json.dump(dict(sn.barriers(pts, e), energies_eh=e, method="wB97X-D3BJ SMD", solvated=True,
                           variant="smd", facts=sn.facts(d, r, sym)), h, indent=1)
        print(rid, "imported")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["export", "run", "import"])
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--python", default="python")
    ap.add_argument("--runner")
    ap.add_argument("--threads", type=int, default=4)
    x = ap.parse_args()
    if x.cmd == "export":
        export(x.a, x.b)
    elif x.cmd == "run":
        run(x.a, x.b, x.python, x.runner, x.threads)
    else:
        import_(x.a, x.b)
