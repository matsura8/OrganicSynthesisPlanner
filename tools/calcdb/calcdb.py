# Organic Synthesis Planner - central calculation database (OSP-CALCDB-01).
# See docs/CALC-DATABASE.md.
# SPDX-License-Identifier: Apache-2.0
"""Store and retrieve calculation results by exact geometry and full method
specification, find related structures, and exchange data.

Two levels of reuse:
- exact: same rounded geometry, charge, multiplicity and a *complete*
  specification (program version, grid, convergence, solvent parameters
  known) -> the stored result is returned and nothing is recomputed;
- near: same species (InChIKey) or same reaction key -> starting geometries,
  transition states and frequencies; the final calculation still runs.

  python calcdb.py --db FILE init
  python calcdb.py --db FILE stats
  python calcdb.py --db FILE lookup structure.xyz --charge 0 --method M06-2X --basis def2-tzvp \
      --solvent-model IEF-PCM --solvent benzene [--program pyscf --version 2.15.1]
  python calcdb.py --db FILE near structure.xyz [--charge 0]
  python calcdb.py --db FILE steps [--template TEXT]
  python calcdb.py --db FILE export-qcschema CALC_ID

SQLite by default; a postgresql:// URL uses psycopg (installed separately)."""
import argparse
import datetime
import hashlib
import json
import os
import sqlite3
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BOHR = 0.529177210903
HARTREE_KJ = 2625.499639
SPEC_FIELDS = ("program", "program_version", "method", "basis", "dispersion", "density_fit", "auxbasis",
               "grid", "conv_tol", "solvent_model", "solvent", "solvent_params")
# Fields that must be known before a stored number may be returned as an exact hit.
REQUIRED_FOR_EXACT = ("program", "program_version", "method", "solvent_model", "grid", "conv_tol")
# Replicates of one exact calculation agree when their energies are within
# this (Eh; 4e-5 Eh = 0.1 kJ/mol). Same inputs normally agree to 1e-8 Eh or
# better, CPU against GPU included; a larger spread means something differs.
REPRO_TOL_EH = 4e-5
EVIDENCE = {"kie": "direct", "intermediate_observed": "direct", "stereochemistry": "direct",
            "isotope_label": "direct", "measured_barrier": "indirect", "ord_product": "indirect",
            "literature_mechanism": "indirect", "other": "indirect"}


def now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")


# ---------------------------------------------------------------------- keys
def geometry_hash(symbols, coords, charge, multiplicity, decimals=5):
    """Exact-geometry key: atom order matters (it is part of the input)."""
    h = hashlib.sha256(f"{int(charge)}|{int(multiplicity)}|".encode())
    for s, (x, y, z) in zip(symbols, coords):
        h.update(f"{s} {x:.{decimals}f} {y:.{decimals}f} {z:.{decimals}f};".encode())
    return "g-" + h.hexdigest()[:40]


def normalise_spec(spec):
    out = {}
    for k in SPEC_FIELDS:
        v = spec.get(k)
        if v is None or v == "":
            out[k] = None
        elif isinstance(v, dict):
            out[k] = json.dumps(v, sort_keys=True)
        else:
            out[k] = str(v).strip().lower() if k not in ("program_version",) else str(v).strip()
    out["solvent_model"] = out["solvent_model"] or "gas"
    return out


def spec_hash(spec):
    n = normalise_spec(spec)
    return "s-" + hashlib.sha256(json.dumps([n[k] for k in SPEC_FIELDS]).encode()).hexdigest()[:40]


def spec_complete(spec):
    n = normalise_spec(spec)
    if any(n[k] is None for k in REQUIRED_FOR_EXACT):
        return False
    if n["solvent_model"] != "gas" and n["solvent"] is None and n["solvent_params"] is None:
        return False
    return True


def spec_label(spec):
    n = normalise_spec(spec)
    parts = [n["method"]] + [p for p in (n["basis"], n["dispersion"]) if p]
    solv = "gas" if n["solvent_model"] == "gas" else f"{n['solvent_model']}({n['solvent'] or n['solvent_params']})"
    return "/".join(parts) + " " + solv


# ------------------------------------------------------------------ identity
def formula(symbols):
    counts = {}
    for s in symbols:
        counts[s] = counts.get(s, 0) + 1
    order = (["C", "H"] if "C" in counts else []) + sorted(k for k in counts if k not in ("C", "H") or "C" not in counts)
    return "".join(f"{e}{counts[e] if counts[e] > 1 else ''}" for e in order if e in counts)


def _rdkit_mol(symbols, coords):
    from rdkit import Chem
    from rdkit.Geometry import Point3D
    m = Chem.RWMol()
    for s in symbols:
        m.AddAtom(Chem.Atom(s))
    conf = Chem.Conformer(len(symbols))
    for i, (x, y, z) in enumerate(coords):
        conf.SetAtomPosition(i, Point3D(float(x), float(y), float(z)))
    m.AddConformer(conf, assignId=True)
    return m


def identity(symbols, coords, charge=0, multiplicity=1):
    """(identity_key, kind, smiles, fragment_keys). InChIKey from perceived
    bonds when RDKit can assign them; otherwise a connectivity hash."""
    try:
        from rdkit import Chem
        from rdkit.Chem import rdDetermineBonds
    except ImportError:
        return _connectivity_key(symbols, coords), "connectivity", None, None
    try:
        m = _rdkit_mol(symbols, coords)
        rdDetermineBonds.DetermineBonds(m, charge=int(charge))
        mol = m.GetMol()
        Chem.SanitizeMol(mol)
        smi = Chem.MolToSmiles(Chem.RemoveHs(mol))
        frags = [Chem.MolToInchiKey(f) for f in Chem.GetMolFrags(mol, asMols=True)]
        key = Chem.MolToInchiKey(mol)
        if key:
            return key, "inchikey", smi, sorted(frags)
    except Exception:  # noqa: BLE001 - zwitterions, TS-like geometries: fall back
        pass
    return _connectivity_key(symbols, coords), "connectivity", None, None


def _connectivity_key(symbols, coords):
    """Element-graph hash from covalent-radius connectivity (WL refinement):
    same bonding pattern -> same key, independent of atom order."""
    radii = {"H": 0.31, "C": 0.76, "N": 0.71, "O": 0.66, "F": 0.57, "P": 1.07, "S": 1.05, "Cl": 1.02,
             "Br": 1.20, "I": 1.39, "B": 0.84, "Si": 1.11, "Pd": 1.39}
    n = len(symbols)
    nb = [[] for _ in range(n)]
    for i in range(n):
        for j in range(i + 1, n):
            d = sum((a - b) ** 2 for a, b in zip(coords[i], coords[j])) ** 0.5
            if d < 1.2 * (radii.get(symbols[i], 1.5) + radii.get(symbols[j], 1.5)):
                nb[i].append(j)
                nb[j].append(i)
    labels = list(symbols)
    for _ in range(4):
        labels = [hashlib.sha1((labels[i] + "|" + ",".join(sorted(labels[j] for j in nb[i]))).encode()).hexdigest()[:12]
                  for i in range(n)]
    return "conn:" + hashlib.sha256(",".join(sorted(labels)).encode()).hexdigest()[:27]


# -------------------------------------------------------------------- db
class CalcDB:
    def __init__(self, url):
        self.pg = url.startswith(("postgresql://", "postgres://"))
        if self.pg:
            import psycopg  # noqa: F401 - optional dependency for the shared server
            self.con = psycopg.connect(url)
        else:
            self.con = sqlite3.connect(url)
            self.con.execute("PRAGMA foreign_keys = ON")
        with open(os.path.join(HERE, "schema.sql"), encoding="utf-8") as f:
            sql = f.read()
        if self.pg:
            sql = sql.replace("INTEGER PRIMARY KEY", "BIGSERIAL PRIMARY KEY")
            with self.con.cursor() as cur:
                cur.execute(sql)
        else:
            self.con.executescript(sql)
        self._migrate()
        self.commit()

    def _migrate(self):
        """Add columns introduced after a database was created."""
        added = {"calculations": [("n_runs", "INTEGER NOT NULL DEFAULT 1"), ("spread_eh", "REAL NOT NULL DEFAULT 0"),
                                  ("confidence", "TEXT NOT NULL DEFAULT 'single'")]}
        for table, cols in added.items():
            if self.pg:
                have = {r[0] for r in self.q("SELECT column_name FROM information_schema.columns WHERE table_name=?",
                                             (table,)).fetchall()}
            else:
                have = {r[1] for r in self.q(f"PRAGMA table_info({table})").fetchall()}
            for name, decl in cols:
                if name not in have:
                    self.q(f"ALTER TABLE {table} ADD COLUMN {name} {decl}")

    # small portability layer: '?' placeholders everywhere
    def q(self, sql, args=()):
        if self.pg:
            sql = sql.replace("?", "%s")
        cur = self.con.cursor()
        cur.execute(sql, args)
        return cur

    def one(self, sql, args=()):
        r = self.q(sql, args).fetchone()
        return r[0] if r else None

    def commit(self):
        self.con.commit()

    def close(self):
        self.con.close()

    def _insert_id(self, sql, args):
        if self.pg:
            return self.q(sql + " RETURNING id", args).fetchone()[0]
        return self.q(sql, args).lastrowid

    # ---- writers (get-or-create)
    def molecule(self, symbols, coords, charge=0, multiplicity=1):
        key, kind, smi, frags = identity(symbols, coords, charge, multiplicity)
        mid = self.one("SELECT id FROM molecules WHERE identity_key=?", (key,))
        if mid is None:
            mid = self._insert_id("INSERT INTO molecules (identity_key, identity_kind, smiles, formula, charge, "
                                  "multiplicity) VALUES (?,?,?,?,?,?)",
                                  (key, kind, smi, formula(symbols), int(charge), int(multiplicity)))
        return mid, key, frags

    def structure(self, symbols, coords, charge=0, multiplicity=1, kind="minimum", origin=None):
        coords = [[float(v) for v in c] for c in coords]
        gh = geometry_hash(symbols, coords, charge, multiplicity)
        sid = self.one("SELECT id FROM structures WHERE geometry_hash=?", (gh,))
        if sid is not None:
            return sid
        mol_id, frags = None, None
        if kind != "ts":
            mol_id, _, frags = self.molecule(symbols, coords, charge, multiplicity)
        heavy = sum(1 for s in symbols if s != "H")
        return self._insert_id(
            "INSERT INTO structures (geometry_hash, kind, molecule_id, fragment_keys, symbols, coords_ang, n_atoms, "
            "n_heavy, charge, multiplicity, origin) VALUES (?,?,?,?,?,?,?,?,?,?,?)",
            (gh, kind, mol_id, json.dumps(frags) if frags else None, json.dumps(list(symbols)), json.dumps(coords),
             len(symbols), heavy, int(charge), int(multiplicity), origin))

    def specification(self, spec):
        sh = spec_hash(spec)
        sid = self.one("SELECT id FROM specifications WHERE spec_hash=?", (sh,))
        if sid is None:
            n = normalise_spec(spec)
            sid = self._insert_id(
                "INSERT INTO specifications (spec_hash, " + ", ".join(SPEC_FIELDS) + ", complete, label) VALUES ("
                + ",".join("?" for _ in range(len(SPEC_FIELDS) + 3)) + ")",
                (sh, *[n[k] for k in SPEC_FIELDS], int(spec_complete(spec)), spec_label(spec)))
        return sid

    def calculation(self, structure_id, spec_id, driver, energy_eh=None, g_rrho_eh=None, results=None,
                    status="ok", wall_s=None, hardware=None, contributor=None, osp_commit=None, source="",
                    source_sha256=None, quarantine=1):
        """Record one run. The first run creates the calculation; a later run
        of the same structure, specification and driver from another source is
        a replicate: the calculation keeps the median energy, and its
        confidence becomes 'reproduced' (spread within REPRO_TOL_EH) or
        'discrepant'. Loading the same file again changes nothing."""
        cid = self.one("SELECT id FROM calculations WHERE structure_id=? AND spec_id=? AND driver=?",
                       (structure_id, spec_id, driver))
        if cid is None:
            cid = self._insert_id(
                "INSERT INTO calculations (structure_id, spec_id, driver, energy_eh, g_rrho_eh, results, status, wall_s, "
                "hardware, contributor, osp_commit, source, source_sha256, quarantine, created_at) "
                "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                (structure_id, spec_id, driver, energy_eh, g_rrho_eh, json.dumps(results) if results is not None else None,
                 status, wall_s, hardware, contributor, osp_commit, source, source_sha256, int(quarantine), now()))
        same = self.one("SELECT id FROM calculation_runs WHERE calculation_id=? AND source=? AND "
                        "COALESCE(source_sha256,'')=COALESCE(?,'')", (cid, source, source_sha256))
        if same is None:
            self.q("INSERT INTO calculation_runs (calculation_id, energy_eh, g_rrho_eh, wall_s, hardware, contributor, "
                   "osp_commit, source, source_sha256, created_at) VALUES (?,?,?,?,?,?,?,?,?,?)",
                   (cid, energy_eh, g_rrho_eh, wall_s, hardware, contributor, osp_commit, source, source_sha256, now()))
        else:
            self.q("UPDATE calculation_runs SET energy_eh=?, g_rrho_eh=?, wall_s=?, hardware=?, contributor=?, "
                   "osp_commit=? WHERE id=?", (energy_eh, g_rrho_eh, wall_s, hardware, contributor, osp_commit, same))
        self._consensus(cid, quarantine)
        return cid

    def _consensus(self, cid, quarantine):
        runs = self.q("SELECT energy_eh, contributor, hardware, source FROM calculation_runs WHERE calculation_id=?",
                      (cid,)).fetchall()
        es = sorted(r[0] for r in runs if r[0] is not None)
        spread = (es[-1] - es[0]) if es else 0.0
        if len(runs) < 2:
            conf = "single"
        elif spread > REPRO_TOL_EH:
            conf = "discrepant"
        else:
            conf = "reproduced"
        median = None
        if es:
            m = len(es) // 2
            median = es[m] if len(es) % 2 else (es[m - 1] + es[m]) / 2
        # Independent agreement (another contributor or machine) clears quarantine;
        # a disagreement puts the calculation back in quarantine until reviewed.
        independent = len({(r[1], r[2]) for r in runs}) >= 2
        q = 1 if conf == "discrepant" else (0 if (conf == "reproduced" and independent) else int(quarantine))
        if len(runs) == 1:
            q = int(quarantine)
        self.q("UPDATE calculations SET energy_eh=COALESCE(?, energy_eh), n_runs=?, spread_eh=?, confidence=?, "
               "quarantine=? WHERE id=?", (median, len(runs), spread, conf, q, cid))

    def runs(self, cid):
        return [dict(zip(("energy_eh", "hardware", "contributor", "source", "created_at"), r)) for r in self.q(
            "SELECT energy_eh, hardware, contributor, source, created_at FROM calculation_runs WHERE calculation_id=? "
            "ORDER BY id", (cid,)).fetchall()]

    # ---- validation evidence
    def validate(self, step_id, evidence, status, reference, source, computed_value=None, measured_value=None,
                 unit=None, tolerance=None, note=None):
        if evidence not in EVIDENCE:
            raise ValueError(f"unknown evidence {evidence!r}; one of {sorted(EVIDENCE)}")
        if status not in ("supports", "consistent", "contradicts", "reference"):
            raise ValueError(f"unknown status {status!r}")
        self.q("DELETE FROM validations WHERE step_id=? AND evidence=? AND reference=? AND source=?",
               (step_id, evidence, reference, source))
        self.q("INSERT INTO validations (step_id, evidence, directness, status, computed_value, measured_value, unit, "
               "tolerance, reference, source, note, created_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
               (step_id, evidence, EVIDENCE[evidence], status, computed_value, measured_value, unit, tolerance,
                reference, source, note, now()))

    def step_status(self, step_id):
        """Validation level of a step, strongest evidence first:
        contradicted (direct evidence against) > experimentally_supported
        (direct evidence for) > questioned (indirect evidence against) >
        consistent_with_experiment (indirect evidence for) > computed_verified
        (one imaginary mode, IRC connects) > computed_unverified."""
        ev = self.q("SELECT directness, status FROM validations WHERE step_id=?", (step_id,)).fetchall()
        if ("direct", "contradicts") in ev:
            return "contradicted"
        if ("direct", "supports") in ev:
            return "experimentally_supported"
        if ("indirect", "contradicts") in ev:
            return "questioned"
        if any(d == "indirect" and s in ("supports", "consistent") for d, s in ev):
            return "consistent_with_experiment"
        return "computed_verified" if self.one("SELECT verified FROM elementary_steps WHERE id=?", (step_id,)) \
            else "computed_unverified"

    def validate_barriers(self, tolerance_kj=8.0, level_contains="m06-2x/tzvpd"):
        """Indirect evidence from measured barriers: for each step with a
        linked measurement, compare the barrier at the preferred level (else
        the step's own) with the measured value."""
        n = 0
        for step_id, mval, src, rid in self.q("SELECT step_id, value, source, reaction_id FROM measurements "
                                              "WHERE step_id IS NOT NULL AND quantity='dG_act'").fetchall():
            bars = self.q("SELECT level, value_kj FROM step_barriers WHERE step_id=? AND quantity='dG_from_separated'",
                          (step_id,)).fetchall()
            pick = [b for b in bars if level_contains and b[0].startswith(level_contains)] or \
                   [b for b in bars if "//" not in b[0] and "cluster" not in b[0]]
            if not pick:
                continue
            level, val = pick[0]
            self.validate(step_id, "measured_barrier", "consistent" if abs(val - mval) <= tolerance_kj else "contradicts",
                          f"{src or 'measured'} ({rid})", "auto:validate_barriers", val, mval, "kJ/mol", tolerance_kj,
                          note=f"computed at {level}")
            n += 1
        self.commit()
        return n

    def step(self, ts_structure_id, members, reaction_key, template, formed, broken, verified, level, source):
        key = hashlib.sha256(f"{ts_structure_id}|{level}".encode()).hexdigest()[:40]
        sid = self.one("SELECT id FROM elementary_steps WHERE step_key=?", (key,))
        if sid is None:
            sid = self._insert_id(
                "INSERT INTO elementary_steps (step_key, ts_structure_id, reaction_key, template, formed, broken, "
                "verified, level, source) VALUES (?,?,?,?,?,?,?,?,?)",
                (key, ts_structure_id, reaction_key, template, json.dumps(formed), json.dumps(broken),
                 int(bool(verified)), level, source))
        for role, struct_id in members:
            if struct_id is not None and not self.one(
                    "SELECT 1 FROM step_members WHERE step_id=? AND role=? AND structure_id=?", (sid, role, struct_id)):
                self.q("INSERT INTO step_members VALUES (?,?,?)", (sid, role, struct_id))
        return sid

    def barrier(self, step_id, level, quantity, value_kj, source):
        self.q("DELETE FROM step_barriers WHERE step_id=? AND level=? AND quantity=?", (step_id, level, quantity))
        self.q("INSERT INTO step_barriers VALUES (?,?,?,?,?)", (step_id, level, quantity, float(value_kj), source))

    def measurement(self, reaction_id, quantity, value, unit, role, solvent=None, t_k=None, source=None,
                    note=None, step_id=None):
        old = self.q("SELECT role FROM measurements WHERE reaction_id=?", (reaction_id,)).fetchone()
        if old and old[0] != role:
            raise ValueError(f"{reaction_id}: role fixed as {old[0]}")
        self.q("DELETE FROM measurements WHERE reaction_id=?", (reaction_id,))
        self.q("INSERT INTO measurements (reaction_id, step_id, quantity, value, unit, solvent, t_k, role, source, "
               "note) VALUES (?,?,?,?,?,?,?,?,?,?)", (reaction_id, step_id, quantity, value, unit, solvent, t_k,
                                                      role, source, note))

    def link(self, local_kind, local_id, database, external_id, match, details=None):
        if not self.one("SELECT 1 FROM external_links WHERE local_kind=? AND local_id=? AND database=? AND "
                        "external_id=?", (local_kind, local_id, database, external_id)):
            self.q("INSERT INTO external_links (local_kind, local_id, database, external_id, match, details) "
                   "VALUES (?,?,?,?,?,?)", (local_kind, local_id, database, external_id, match,
                                            json.dumps(details) if details else None))

    # ---- readers
    def lookup_exact(self, symbols, coords, charge, multiplicity, spec, driver="energy", allow_incomplete=False,
                     allow_quarantined=False):
        """Stored result for exactly this calculation, or None. Incomplete
        specifications never give an exact hit unless allow_incomplete."""
        if not (spec_complete(spec) or allow_incomplete):
            return None
        gh = geometry_hash(symbols, coords, charge, multiplicity)
        sql = ("SELECT c.id, c.energy_eh, c.g_rrho_eh, c.results, c.quarantine, c.confidence, c.n_runs, c.spread_eh "
               "FROM calculations c JOIN structures st ON st.id = c.structure_id "
               "JOIN specifications s ON s.id = c.spec_id "
               "WHERE st.geometry_hash=? AND s.spec_hash=? AND c.driver=? AND c.status='ok'")
        r = self.q(sql, (gh, spec_hash(spec), driver)).fetchone()
        # Discrepant replicates are never returned: they need review first.
        if r is None or r[5] == "discrepant" or (r[4] and not allow_quarantined):
            return None
        return {"calculation_id": r[0], "energy_eh": r[1], "g_rrho_eh": r[2],
                "results": json.loads(r[3]) if r[3] else None, "quarantined": bool(r[4]),
                "confidence": r[5], "n_runs": r[6], "spread_kj": round(r[7] * HARTREE_KJ, 4)}

    def near(self, symbols, coords, charge=0, multiplicity=1, limit=10):
        """Stored structures of the same species, closest geometry first
        (RMSD after alignment when RDKit can map the atoms)."""
        key, _, _, _ = identity(symbols, coords, charge, multiplicity)
        rows = self.q("SELECT st.id, st.symbols, st.coords_ang, st.kind, st.origin FROM structures st "
                      "JOIN molecules m ON m.id = st.molecule_id WHERE m.identity_key=?", (key,)).fetchall()
        out = []
        for sid, syms, xyz, kind, origin in rows:
            out.append({"structure_id": sid, "kind": kind, "origin": origin,
                        "rmsd_ang": _rmsd(symbols, coords, json.loads(syms), json.loads(xyz), charge),
                        "calculations": [dict(zip(("id", "spec", "driver", "energy_eh"), c)) for c in self.q(
                            "SELECT c.id, s.label, c.driver, c.energy_eh FROM calculations c JOIN specifications s "
                            "ON s.id = c.spec_id WHERE c.structure_id=?", (sid,)).fetchall()]})
        out.sort(key=lambda r: (r["rmsd_ang"] is None, r["rmsd_ang"] or 0))
        return {"identity_key": key, "matches": out[:limit]}

    def steps(self, template=None, reaction_key=None):
        sql = "SELECT id, reaction_key, template, verified, level, source FROM elementary_steps"
        args, cond = [], []
        if template:
            cond.append("template=?")
            args.append(template)
        if reaction_key:
            cond.append("reaction_key=?")
            args.append(reaction_key)
        if cond:
            sql += " WHERE " + " AND ".join(cond)
        out = []
        for sid, rk, tp, ver, lv, src in self.q(sql, args).fetchall():
            bars = self.q("SELECT level, quantity, value_kj FROM step_barriers WHERE step_id=?", (sid,)).fetchall()
            ev = self.q("SELECT evidence, directness, status, computed_value, measured_value, reference FROM validations "
                        "WHERE step_id=?", (sid,)).fetchall()
            out.append({"step_id": sid, "reaction_key": rk, "template": tp, "verified": bool(ver), "level": lv,
                        "source": src, "status": self.step_status(sid),
                        "barriers": [dict(zip(("level", "quantity", "value_kj"), b)) for b in bars],
                        "evidence": [dict(zip(("evidence", "directness", "status", "computed", "measured", "reference"),
                                              e)) for e in ev]})
        return out

    def stats(self):
        t = ("molecules", "structures", "specifications", "calculations", "elementary_steps", "step_barriers",
             "measurements", "external_links")
        out = {k: self.one(f"SELECT COUNT(*) FROM {k}") for k in t}
        out["structures_by_kind"] = dict(self.q("SELECT kind, COUNT(*) FROM structures GROUP BY kind").fetchall())
        out["complete_specs"] = self.one("SELECT COUNT(*) FROM specifications WHERE complete=1")
        out["links_by_database"] = dict(self.q("SELECT database, COUNT(*) FROM external_links GROUP BY database")
                                        .fetchall())
        out["calculations_by_confidence"] = dict(self.q("SELECT confidence, COUNT(*) FROM calculations "
                                                        "GROUP BY confidence").fetchall())
        out["calculation_runs"] = self.one("SELECT COUNT(*) FROM calculation_runs")
        status = {}
        for (sid,) in self.q("SELECT id FROM elementary_steps").fetchall():
            st = self.step_status(sid)
            status[st] = status.get(st, 0) + 1
        out["steps_by_status"] = status
        return out

    def export_qcschema(self, calc_id):
        """One calculation as a QCSchema AtomicResult (qcschema_output v1)."""
        r = self.q("SELECT c.driver, c.energy_eh, c.results, c.status, st.symbols, st.coords_ang, st.charge, "
                   "st.multiplicity, s.program, s.program_version, s.method, s.basis, s.dispersion, s.solvent_model, "
                   "s.solvent, s.solvent_params, s.density_fit, s.grid FROM calculations c "
                   "JOIN structures st ON st.id=c.structure_id JOIN specifications s ON s.id=c.spec_id WHERE c.id=?",
                   (calc_id,)).fetchone()
        if r is None:
            raise KeyError(calc_id)
        (driver, e, res, status, syms, xyz, q, mult, prog, ver, meth, basis, disp, sm, solv, sp, df, grid) = r
        geom = [v / BOHR for c in json.loads(xyz) for v in c]
        kw = {k: v for k, v in (("dispersion", disp), ("solvent_model", sm), ("solvent", solv),
                                ("solvent_params", sp), ("density_fit", df), ("grid", grid)) if v}
        return {"schema_name": "qcschema_output", "schema_version": 1,
                "molecule": {"schema_name": "qcschema_molecule", "schema_version": 2, "symbols": json.loads(syms),
                             "geometry": geom, "molecular_charge": q, "molecular_multiplicity": mult},
                "driver": "energy" if driver in ("energy", "properties", "ts_optimization", "optimization") else driver,
                "model": {"method": meth, "basis": basis}, "keywords": kw,
                "return_result": e, "properties": {"return_energy": e},
                "extras": {"osp_calculation_id": calc_id, "osp_driver": driver,
                           "osp_results": json.loads(res) if res else None},
                "provenance": {"creator": prog, "version": ver or "unknown", "routine": "osp-calcdb"},
                "success": status == "ok"}


def _rmsd(sym_a, xyz_a, sym_b, xyz_b, charge):
    try:
        from rdkit import Chem
        from rdkit.Chem import rdDetermineBonds, rdMolAlign
        mols = []
        for s, x in ((sym_a, xyz_a), (sym_b, xyz_b)):
            m = _rdkit_mol(s, x)
            rdDetermineBonds.DetermineBonds(m, charge=int(charge))
            mols.append(m.GetMol())
        return round(rdMolAlign.GetBestRMS(mols[0], mols[1]), 4)
    except Exception:  # noqa: BLE001 - no mapping: unknown distance
        return None


def read_xyz(path):
    lines = open(path, encoding="utf-8").read().splitlines()
    n = int(lines[0].split()[0])
    atoms = [ln.split() for ln in lines[2:2 + n]]
    return [a[0] for a in atoms], [[float(v) for v in a[1:4]] for a in atoms]


def main(argv=None):
    ap = argparse.ArgumentParser(description="OSP calculation database")
    ap.add_argument("--db", default=os.environ.get("OSP_CALCDB", "osp-calcdb.sqlite"))
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("init")
    sub.add_parser("stats")
    p = sub.add_parser("lookup"); p.add_argument("xyz")
    for k in ("charge", "multiplicity"):
        p.add_argument(f"--{k}", type=int, default=0 if k == "charge" else 1)
    for k in ("program", "version", "method", "basis", "dispersion", "density-fit", "auxbasis", "grid", "conv-tol",
              "solvent-model", "solvent", "driver"):
        p.add_argument(f"--{k}")
    p.add_argument("--allow-incomplete", action="store_true")
    p = sub.add_parser("near"); p.add_argument("xyz"); p.add_argument("--charge", type=int, default=0)
    p = sub.add_parser("steps"); p.add_argument("--template")
    p = sub.add_parser("export-qcschema"); p.add_argument("calc_id", type=int)
    p = sub.add_parser("validate", help="record experimental evidence for a step")
    p.add_argument("step_id", type=int); p.add_argument("evidence", choices=sorted(EVIDENCE))
    p.add_argument("status", choices=["supports", "consistent", "contradicts", "reference"])
    p.add_argument("--reference", required=True, help="DOI or citation"); p.add_argument("--by", required=True)
    p.add_argument("--computed", type=float); p.add_argument("--measured", type=float)
    p.add_argument("--unit"); p.add_argument("--note")
    p = sub.add_parser("validate-barriers", help="indirect evidence from linked measured barriers")
    p.add_argument("--tolerance", type=float, default=8.0)
    a = ap.parse_args(argv)
    db = CalcDB(a.db)
    if a.cmd == "init":
        print(f"initialised {a.db}")
    elif a.cmd == "stats":
        print(json.dumps(db.stats(), indent=1))
    elif a.cmd == "lookup":
        sym, xyz = read_xyz(a.xyz)
        spec = {"program": a.program, "program_version": a.version, "method": a.method, "basis": a.basis,
                "dispersion": a.dispersion, "density_fit": a.density_fit, "auxbasis": a.auxbasis, "grid": a.grid,
                "conv_tol": a.conv_tol, "solvent_model": a.solvent_model, "solvent": a.solvent}
        hit = db.lookup_exact(sym, xyz, a.charge, a.multiplicity, spec, a.driver or "energy", a.allow_incomplete)
        print(json.dumps(hit) if hit else "no exact match")
    elif a.cmd == "near":
        sym, xyz = read_xyz(a.xyz)
        print(json.dumps(db.near(sym, xyz, a.charge), indent=1))
    elif a.cmd == "steps":
        print(json.dumps(db.steps(a.template), indent=1))
    elif a.cmd == "validate":
        db.validate(a.step_id, a.evidence, a.status, a.reference, a.by, a.computed, a.measured, a.unit, note=a.note)
        db.commit()
        print(f"step {a.step_id}: {db.step_status(a.step_id)}")
    elif a.cmd == "validate-barriers":
        print(f"{db.validate_barriers(a.tolerance)} steps compared with measured barriers")
    elif a.cmd == "export-qcschema":
        print(json.dumps(db.export_qcschema(a.calc_id), indent=1))
    db.close()


if __name__ == "__main__":
    sys.exit(main())
