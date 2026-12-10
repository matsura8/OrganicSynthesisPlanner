# Organic Synthesis Planner - load mechanism-scan results into the
# calculation database (OSP-CALCDB-01). See docs/CALC-DATABASE.md.
# SPDX-License-Identifier: Apache-2.0
"""  python ingest_mechscan.py --db FILE <bench dir> [...] [--store osp-results.sqlite]

Per reaction directory (result.json, frames.xyz) it reads, when present:
  refine/            GFN2-xTB separated reactants, TS and IRC sides
  sens/*.json        DFT single points at the xTB geometries (several levels)
  dft/dft.json       wB97X-D3BJ single points at the xTB geometries
  dft_ts*/           DFT-optimised reactants, complex and TS, IRC endpoints
  dft_ts*/optsens.json  larger-basis / other-functional barriers (step level)
  cluster/           explicit-solvent clusters and their energies

Older runs did not record program versions, integration grids or
convergence settings, so their specifications are marked incomplete: they
serve as reference data and starting points, never as exact cache hits.
They come from OSP's own verified pipeline and are not quarantined.
--store links measured barriers (and their roles) from the results store."""
import argparse
import glob
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "mechscan"))

import calcdb  # noqa: E402

EPS = {"water": 78.36, "acetonitrile": 35.69, "dmf": 37.22, "dmso": 46.83, "ch2cl2": 8.93, "thf": 7.43,
       "methanol": 32.61, "toluene": 2.37, "acetone": 20.49, "benzene": 2.27, "chcl3": 4.71}


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def read_xyz(path):
    return calcdb.read_xyz(path)


def xtb_spec(solvent):
    return {"program": "xtb", "method": "gfn2-xtb", "solvent_model": "alpb" if solvent and solvent != "gas" else "gas",
            "solvent": solvent if solvent != "gas" else None}


def pyscf_spec(method, basis, dispersion, solvent, model="ief-pcm"):
    if model == "gas" or not solvent or solvent == "gas":
        return {"program": "pyscf", "method": method, "basis": basis, "dispersion": dispersion,
                "density_fit": "true", "solvent_model": "gas"}
    params = {"eps": EPS.get(solvent)} if model == "ief-pcm" else None
    return {"program": "pyscf", "method": method, "basis": basis, "dispersion": dispersion, "density_fit": "true",
            "solvent_model": model, "solvent": solvent, "solvent_params": params}


def parse_method(text):
    """'M06-2X/def2-svp', 'PBE0/def2-tzvpd/d3bj', 'wb97x-d3bj/def2-svp/benzene' -> (method, basis, dispersion)."""
    parts = [p for p in text.split()[0].split("/") if p]
    method = parts[0].lower()
    basis = parts[1].lower() if len(parts) > 1 else None
    disp = None
    for p in parts[2:]:
        if p.lower().startswith("d3") or p.lower().startswith("d4"):
            disp = p.lower()
    return method, basis, disp


def template(family, bonds_formed, bonds_broken, symbols):
    def pairs(bonds):
        out = []
        for b in bonds:
            el = []
            for a in b.split("-"):
                i = int("".join(c for c in a if c.isdigit())) - 1
                el.append(symbols[i])
            out.append("-".join(sorted(el)))
        return ",".join(sorted(out))
    return f"{family}|f:{pairs(bonds_formed)}|b:{pairs(bonds_broken)}"


def fragment_keys(db, structure_id):
    r = db.one("SELECT fragment_keys FROM structures WHERE id=?", (structure_id,))
    if r:
        return json.loads(r)
    mk = db.one("SELECT m.identity_key FROM structures s JOIN molecules m ON m.id=s.molecule_id WHERE s.id=?",
                (structure_id,))
    return [mk] if mk else []


def reaction_key(db, reactant_ids, product_id, formed, broken):
    left = sorted(k for sid in reactant_ids for k in fragment_keys(db, sid))
    right = sorted(fragment_keys(db, product_id)) if product_id else []
    return ".".join(left) + ">>" + ".".join(right) + "|" + ",".join(sorted(formed)) + ";" + ",".join(sorted(broken))


class Case:
    def __init__(self, db, case_dir):
        self.db, self.dir = db, os.path.abspath(case_dir)
        self.rid = os.path.basename(self.dir)
        self.meta = json.load(open(os.path.join(self.dir, "result.json")))
        self.sym = read_xyz(os.path.join(self.dir, "frames.xyz"))[0]
        ix = self.meta["indices"]
        self.n_el, self.q = ix["n_el"], self.meta["charge"]
        self.q_el, self.q_nu = ix["el_charge"], ix["nu_charge"]
        self.solvent = self.meta["solvent"]
        self.family = self.meta.get("class")
        self.counts = {"calculations": 0, "steps": 0}

    def calc(self, sid, spec, driver, energy, src, g=None, results=None, wall=None):
        self.db.calculation(sid, self.db.specification(spec), driver, energy_eh=energy, g_rrho_eh=g,
                            results=results, wall_s=wall, source=os.path.relpath(src, os.path.dirname(self.dir)),
                            source_sha256=sha256(src), quarantine=0, contributor="osp-pipeline")
        self.counts["calculations"] += 1

    # ---------------------------------------------------------------- xTB
    def xtb(self):
        rf = os.path.join(self.dir, "refine", "refine.json")
        if not os.path.exists(rf):
            return None
        r = json.load(open(rf))
        spec = xtb_spec(self.solvent)
        sep = {}
        for part, q, syms in (("el", self.q_el, self.sym[:self.n_el]), ("nu", self.q_nu, self.sym[self.n_el:])):
            f = os.path.join(self.dir, "refine", f"sep_{part}", "xtbopt.xyz")
            if not os.path.exists(f):
                continue
            s, x = read_xyz(f)
            sep[part] = self.db.structure(s, x, q, 1, "minimum", "xtb opt")
            d = r["separated"][part]
            self.calc(sep[part], spec, "hessian", d["energy_eh"], rf, d.get("g_rrho_eh"),
                      {"freqs_cm1": d.get("freqs_cm1"), "imaginary_cm1": d.get("imaginary_cm1")})
        steps = []
        for k, st in enumerate(r.get("steps", []), 1):
            if not st.get("ts_xyz"):
                continue
            ts = self.db.structure(self.sym, st["ts_xyz"], self.q, 1, "ts", f"xtb sella ts step {k}")
            self.calc(ts, spec, "hessian", st["ts"]["energy_eh"], rf, st["ts"].get("g_rrho_eh"),
                      {"freqs_cm1": st["ts"].get("freqs_cm1"), "imaginary_cm1": st["ts"].get("imaginary_cm1")})
            sides = {}
            for side in ("reactant_side", "product_side"):
                d = st.get(side) or {}
                if d.get("xyz"):
                    sides[side] = self.db.structure(self.sym, d["xyz"], self.q, 1, "complex", f"xtb irc {side} step {k}")
                    self.calc(sides[side], spec, "hessian", d["energy_eh"], rf, d.get("g_rrho_eh"),
                              {"freqs_cm1": d.get("freqs_cm1"), "imaginary_cm1": d.get("imaginary_cm1")})
            formed, broken = st.get("formed", []), st.get("broken", [])
            sid = self.db.step(ts, [("reactant", sep.get("el")), ("reactant", sep.get("nu")),
                                    ("reactant_complex", sides.get("reactant_side")),
                                    ("product_complex", sides.get("product_side"))],
                               reaction_key(self.db, [v for v in sep.values()], sides.get("product_side"), formed, broken),
                               template(self.family, formed, broken, self.sym), formed, broken, st.get("verified"),
                               "gfn2-xtb", os.path.relpath(rf, os.path.dirname(self.dir)))
            for q, key in (("dG_from_separated", "dG_from_separated_kj"), ("dG_from_complex", "dG_barrier_kj"),
                           ("dE_from_complex", "dE_barrier_kj")):
                if st.get(key) is not None:
                    self.db.barrier(sid, f"gfn2-xtb/alpb({self.solvent})", q, st[key], "refine.json")
            steps.append({"ts": ts, "sides": sides})
            self.counts["steps"] += 1
        return {"sep": sep, "steps": steps}

    # -------------------------------------------- DFT at xTB geometries
    def dft_at_xtb(self, x):
        if not x:
            return
        geo = dict(x["sep"])
        for k, st in enumerate(x["steps"], 1):
            geo[f"ts{k}"] = st["ts"]
            if k == 1 and "reactant_side" in st["sides"]:
                geo["reactant_complex"] = st["sides"]["reactant_side"]
        if x["steps"] and "product_side" in x["steps"][-1]["sides"]:
            geo["product_complex"] = x["steps"][-1]["sides"]["product_side"]
        for f in sorted(glob.glob(os.path.join(self.dir, "sens", "*.json"))):
            s = json.load(open(f))
            variant = s.get("variant") or os.path.basename(f)[:-5]
            # alpb: DFT gas phase plus an xTB solvation term, not one method;
            # files without a method or energies record a skipped variant.
            if variant == "alpb" or "method" not in s or not s.get("energies_eh"):
                continue
            method, basis, disp = parse_method(s["method"])
            model = "gas" if variant == "gas" or not s.get("solvated", True) else ("smd" if variant == "smd" else "ief-pcm")
            spec = pyscf_spec(method, basis, disp, self.solvent, model)
            for label, e in s.get("energies_eh", {}).items():
                if label in geo:
                    self.calc(geo[label], spec, "energy", e, f, results=s.get("properties", {}).get(label))
        f = os.path.join(self.dir, "dft", "dft.json")
        if os.path.exists(f):
            d = json.load(open(f))
            spec = pyscf_spec("wb97x-d3bj", d.get("basis"), None, self.solvent)
            for label, p in d.get("points", {}).items():
                if label in geo:
                    self.calc(geo[label], spec, "properties", p["energy_eh"], f,
                              results={k: p.get(k) for k in ("homo_ev", "lumo_ev", "dipole_debye", "mulliken", "mayer")},
                              wall=p.get("seconds"))

    # ---------------------------------------------------- DFT TS search
    def dft_ts(self):
        out = []
        for f in sorted(glob.glob(os.path.join(self.dir, "dft_ts*", "dft_ts.json"))):
            d = os.path.dirname(f)
            r = json.load(open(f))
            pts = r.get("points", {})
            if "ts" not in pts:
                continue
            level = pts["ts"].get("level") or r["method"].split(" ")[0]
            method, basis, disp = parse_method(level)
            spec = pyscf_spec(method, basis, disp, self.solvent)
            ids = {}
            for name, syms, q, kind in (("el", self.sym[:self.n_el], self.q_el, "minimum"),
                                        ("nu", self.sym[self.n_el:], self.q_nu, "minimum"),
                                        ("reactant_complex", self.sym, self.q, "complex"),
                                        ("ts", self.sym, self.q, "ts")):
                p = pts.get(name)
                if not p or not p.get("xyz"):
                    continue
                ids[name] = self.db.structure(syms, p["xyz"], q, 1, kind, f"dft {'ts ' if kind == 'ts' else ''}opt")
                drv = "ts_optimization" if kind == "ts" else "optimization"
                self.calc(ids[name], spec, drv, p.get("energy_eh"), f, p.get("g_rrho_eh"),
                          {"freqs_cm1": p.get("freqs_cm1"), "imaginary_cm1": p.get("imaginary_cm1"),
                           "mayer": p.get("mayer"), "converged": p.get("converged"), "force_calls": p.get("force_calls")})
            ends = {}
            for side, c in (r.get("connection") or {}).items():
                if isinstance(c, dict) and c.get("xyz"):
                    ends[side] = (self.db.structure(self.sym, c["xyz"], self.q, 1, "irc_endpoint", f"dft irc {side}"), c)
                    self.calc(ends[side][0], spec, "optimization", c.get("energy_eh"), f,
                              results={"bonds": c.get("bonds"), "converged": c.get("converged")})
            formed = (r.get("step") or {}).get("formed", [])
            broken = (r.get("step") or {}).get("broken", [])
            product = None
            for side, (sid, c) in ends.items():
                b = c.get("bonds") or {}
                if formed and all(b.get(x) for x in formed) and not any(b.get(x) for x in broken):
                    product = sid
            spec_label = calcdb.spec_label(spec)
            sid = self.db.step(ids["ts"], [("reactant", ids.get("el")), ("reactant", ids.get("nu")),
                                           ("reactant_complex", ids.get("reactant_complex"))]
                               + [(f"irc_{s}", v[0]) for s, v in ends.items()]
                               + [("product_complex", product)],
                               reaction_key(self.db, [ids[k] for k in ("el", "nu") if k in ids], product, formed, broken),
                               template(self.family, formed, broken, self.sym), formed, broken, r.get("verified"),
                               spec_label, os.path.relpath(f, os.path.dirname(self.dir)))
            if r.get("ts_from_separated_kj") is not None:
                self.db.barrier(sid, spec_label, "dG_from_separated", r["ts_from_separated_kj"], "dft_ts.json")
            if r.get("dE_ts_from_complex_kj") is not None:
                self.db.barrier(sid, spec_label, "dE_from_complex", r["dE_ts_from_complex_kj"], "dft_ts.json")
            sens = os.path.join(d, "optsens.json")
            if os.path.exists(sens):
                for lv, v in json.load(open(sens)).get("barrier_kj", {}).items():
                    if lv != "optimised level" and v is not None:
                        self.db.barrier(sid, f"{lv} // {spec_label}", "dG_from_separated", v, "optsens.json")
            self.counts["steps"] += 1
            out.append((sid, ids, f))
        return out

    # --------------------------------------------------------- clusters
    def clusters(self, dft_steps):
        cdir = os.path.join(self.dir, "cluster")
        ef, cf = os.path.join(cdir, "energies.json"), os.path.join(cdir, "cluster.json")
        if not (os.path.exists(ef) and dft_steps):
            return
        import pool  # mechscan: the pool label is the key the energies were stored under
        energies = json.load(open(ef))
        info = json.load(open(cf)) if os.path.exists(cf) else {}
        method = pool.method_string("M06-2X", "def2-tzvp", None)
        solv = pool.solvent_string(self.solvent)
        spec = pyscf_spec("m06-2x", "def2-tzvp", None, self.solvent)
        step_id, ids, ts_file = dft_steps[0]
        pts = json.load(open(ts_file))["points"]
        species = {"ts": (self.sym, self.q), "el": (self.sym[:self.n_el], self.q_el),
                   "nu": (self.sym[self.n_el:], self.q_nu)}
        for name, (syms, q) in species.items():
            for n in range(0, 10):
                if n == 0:
                    if name not in pts:
                        continue
                    s, x = list(syms), pts[name]["xyz"]
                else:
                    f = os.path.join(cdir, f"{name}_S{n}.xyz")
                    if not os.path.exists(f):
                        break
                    s, x = read_xyz(f)
                lab = pool.label(s, x, q, method, solv)
                if lab not in energies:
                    continue
                kind = "ts" if name == "ts" and n == 0 else ("cluster" if n else "minimum")
                st = self.db.structure(s, x, q, 1, kind, f"{name} + {n} explicit {self.solvent}" if n else "dft opt")
                self.calc(st, spec, "energy", energies[lab]["energy_eh"], ef, results={"pool_label": lab,
                                                                                      "explicit_solvent": n})
        for n, v in (info.get("by_n") or {}).items():
            if v.get("barrier_kj") is not None:
                self.db.barrier(step_id, f"m06-2x/def2-tzvpd + cluster-continuum n={n} (m06-2x/def2-tzvp)",
                                "dG_from_separated", v["barrier_kj"], "cluster.json")


def ingest_case(db, case_dir):
    c = Case(db, case_dir)
    x = c.xtb()
    c.dft_at_xtb(x)
    steps = c.dft_ts()
    c.clusters(steps)
    db.commit()
    return c.rid, c.counts


def link_measured(db, store_path):
    import sqlite3
    con = sqlite3.connect(store_path)
    n = 0
    for rid, family, solvent, t_k, dg, role, source in con.execute(
            "SELECT reaction_id, family, solvent, t_k, dg_kj, role, source FROM measured"):
        step = db.one("SELECT es.id FROM elementary_steps es WHERE es.source LIKE ? AND es.level <> 'gfn2-xtb' "
                      "ORDER BY es.id LIMIT 1", (f"{rid}/dft_ts%",))
        db.measurement(rid, "dG_act", dg, "kJ/mol", role, solvent, t_k, source, step_id=step)
        n += 1
    db.commit()
    con.close()
    return n


def link_literature(db, case_dirs):
    """Indirect evidence from the curated textbook mechanism classes
    (mechscan/refs.py EXPECT, kind "mechanism"): the computed mechanism
    verdict (result.json) against the textbook's concerted/stepwise class.
    Expectations without a citation are skipped."""
    try:
        import refs
    except ImportError:
        return 0
    by_rid = {os.path.basename(os.path.abspath(d)): d for d in case_dirs}
    n = 0
    for e in getattr(refs, "EXPECT", []):
        if e.get("kind") != "mechanism" or not e.get("source"):
            continue
        for rid in e.get("reactions", []):
            if rid not in by_rid:
                continue
            verdict = (json.load(open(os.path.join(by_rid[rid], "result.json"))).get("mechanism") or {}).get("verdict", "")
            status = "consistent" if verdict.startswith(e["verdict"]) else "contradicts"
            for (step_id,) in db.q("SELECT id FROM elementary_steps WHERE source LIKE ?", (f"{rid}/%",)).fetchall():
                db.validate(step_id, "literature_mechanism", status, f"{e['source']} (textbook)", "auto:refs.EXPECT",
                            note=f"{e['claim']}; computed: {verdict}")
                n += 1
    db.commit()
    return n


def main(argv=None):
    ap = argparse.ArgumentParser(description="load mechanism-scan results into the calculation database")
    ap.add_argument("--db", default=os.environ.get("OSP_CALCDB", "osp-calcdb.sqlite"))
    ap.add_argument("bench", nargs="+")
    ap.add_argument("--store", help="results store (osp-results.sqlite) for measured values and roles")
    ap.add_argument("--tolerance", type=float, default=8.0, help="kJ/mol for barrier evidence (validate_barriers)")
    a = ap.parse_args(argv)
    db = calcdb.CalcDB(a.db)
    all_dirs = []
    for bench in a.bench:
        dirs = [bench] if os.path.exists(os.path.join(bench, "result.json")) else \
            sorted(os.path.dirname(p) for p in glob.glob(os.path.join(bench, "*", "result.json")))
        all_dirs += dirs
        for d in dirs:
            try:
                rid, counts = ingest_case(db, d)
                print(f"{rid}: {counts['calculations']} calculations, {counts['steps']} steps")
            except Exception as exc:  # noqa: BLE001 - one bad directory must not stop the rest
                db.con.rollback()
                print(f"{os.path.basename(d)}: skipped ({type(exc).__name__}: {exc})"[:200])
    if a.store:
        print(f"{link_measured(db, a.store)} measured values linked")
        print(f"{db.validate_barriers(a.tolerance)} steps compared with measured barriers")
    print(f"{link_literature(db, all_dirs)} textbook mechanism checks recorded")
    print(json.dumps(db.stats()))
    db.close()


if __name__ == "__main__":
    main()
