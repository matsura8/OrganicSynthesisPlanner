# Organic Synthesis Planner - results store for mechanism runs (OSP-LEARN-01).
# See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""One SQLite file that indexes every finished mechanism run, the measured
barriers it is compared with, and versioned corrections fitted from them.

  python store.py --db FILE ingest <bench dir> [...]
  python store.py --db FILE import-refs            # curated set in mechscan/refs.py
  python store.py --db FILE import-csv FILE        # calibration CSV with a role column
  python store.py --db FILE fit --level m06-2x/tzvpd --version v1 [--note TEXT]
  python store.py --db FILE freeze v1
  python store.py --db FILE report --level m06-2x/tzvpd [--version v1]
  python store.py --db FILE stats
  python store.py --db FILE similar <reaction id>

Rules (docs/RESULTS-STORE.md):
- Only measured rows with role "calibration" enter a fit. Held-out rows are
  stored and reported, never fitted.
- A frozen correction version cannot be refitted or overwritten.
- Each fit records a hash of exactly the rows it used.
- Plain DFT barriers are always reported next to corrected ones.

The run files stay where they are; ingest is idempotent and re-reads a file
only when its content changed."""
import argparse
import csv
import datetime
import glob
import hashlib
import json
import os
import re
import sqlite3
import statistics
import sys

SCHEMA_VERSION = 1
# IEF-PCM dielectric constants, as in mechscan/dft.py.
EPS = {"water": 78.36, "acetonitrile": 35.69, "dmf": 37.22, "dmso": 46.83,
       "ch2cl2": 8.93, "thf": 7.43, "methanol": 32.61, "toluene": 2.37,
       "acetone": 20.49, "benzene": 2.27, "chcl3": 4.71}
SHRINK = 2.0          # pseudo-count pulling small groups toward the broader mean
ROLES = {"calibration", "heldout_within", "heldout_family", "outcome_only", "control"}

SCHEMA = """
CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE IF NOT EXISTS runs (
  id INTEGER PRIMARY KEY,
  reaction_id TEXT NOT NULL, family TEXT, solvent TEXT, step TEXT,
  kind TEXT NOT NULL, level TEXT NOT NULL, geometry_level TEXT,
  barrier_kj REAL, verified INTEGER, computed_on TEXT, seconds REAL,
  extra TEXT, source_path TEXT NOT NULL, source_sha1 TEXT NOT NULL, ingested_at TEXT,
  UNIQUE (source_path, kind, level, step));
CREATE TABLE IF NOT EXISTS ts_geometries (
  reaction_id TEXT NOT NULL, step TEXT NOT NULL, family TEXT, solvent TEXT,
  level TEXT, template TEXT, symbols TEXT, xyz TEXT, formed TEXT, broken TEXT,
  imaginary_cm1 REAL, source_path TEXT, source_sha1 TEXT,
  PRIMARY KEY (reaction_id, step, level));
CREATE TABLE IF NOT EXISTS measured (
  reaction_id TEXT PRIMARY KEY, family TEXT, solvent TEXT, t_k REAL,
  dg_kj REAL, role TEXT NOT NULL, source TEXT, note TEXT);
CREATE TABLE IF NOT EXISTS corrections (
  version TEXT PRIMARY KEY, created_at TEXT, level TEXT NOT NULL, model TEXT NOT NULL,
  n_points INTEGER, data_sha1 TEXT, frozen INTEGER DEFAULT 0, note TEXT);
CREATE INDEX IF NOT EXISTS runs_rid ON runs (reaction_id, level);
CREATE INDEX IF NOT EXISTS geo_template ON ts_geometries (template);
"""


def now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")


def connect(path):
    db = sqlite3.connect(path)
    db.row_factory = sqlite3.Row
    db.executescript(SCHEMA)
    db.execute("INSERT OR IGNORE INTO meta VALUES ('schema_version', ?)", (str(SCHEMA_VERSION),))
    db.commit()
    return db


def sha1_file(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def solvent_class(solvent):
    eps = EPS.get(solvent)
    if eps is None:
        return "unknown"
    return "low" if eps < 5 else "mid" if eps < 15 else "high"


def _elements(bonds, symbols):
    out = []
    for b in bonds:
        pair = []
        for a in b.split("-"):
            i = int(re.sub(r"\D", "", a)) - 1
            pair.append(symbols[i] if symbols and i < len(symbols) else re.sub(r"\d", "", a))
        out.append("-".join(sorted(pair)))
    return sorted(out)


def template(family, formed, broken, symbols):
    """Reaction template for structure reuse: class plus the element pairs of
    the bonds that form and break at the step."""
    return f"{family}|f:{','.join(_elements(formed, symbols))}|b:{','.join(_elements(broken, symbols))}"


# ------------------------------------------------------------------ ingest
def _upsert_run(db, row):
    cols = ",".join(row)
    marks = ",".join("?" for _ in row)
    upd = ",".join(f"{k}=excluded.{k}" for k in row if k not in ("source_path", "kind", "level", "step"))
    db.execute(f"INSERT INTO runs ({cols}) VALUES ({marks}) "
               f"ON CONFLICT (source_path, kind, level, step) DO UPDATE SET {upd}", list(row.values()))


def _seen(db, path, sha):
    r = db.execute("SELECT 1 FROM runs WHERE source_path=? AND source_sha1=? LIMIT 1", (path, sha)).fetchone()
    return r is not None


def _first(v):
    """Imaginary frequency: a number, or the first of a list."""
    if isinstance(v, (list, tuple)):
        return float(v[0]) if v else None
    return None if v is None else float(v)


def _read_symbols(case_dir):
    f = os.path.join(case_dir, "frames.xyz")
    if not os.path.exists(f):
        return None
    with open(f, encoding="utf-8", errors="replace") as fh:
        n = int(fh.readline().split()[0])
        fh.readline()
        return [fh.readline().split()[0] for _ in range(n)]


def ingest_case(db, case_dir):
    """Index every result file of one reaction directory. Returns rows written."""
    case_dir = os.path.abspath(case_dir)
    meta_f = os.path.join(case_dir, "result.json")
    if not os.path.exists(meta_f):
        return 0
    meta = json.load(open(meta_f))
    rid, family, solvent = os.path.basename(case_dir), meta.get("class"), meta.get("solvent")
    base = {"reaction_id": rid, "family": family, "solvent": solvent}
    symbols = _read_symbols(case_dir)
    written = 0
    for f in sorted(glob.glob(os.path.join(case_dir, "dft_ts*", "dft_ts.json"))):
        step = os.path.basename(os.path.dirname(f))
        sha = sha1_file(f)
        r = json.load(open(f))
        level = r.get("method", "").split(" ")[0] or "unknown"
        if not _seen(db, f, sha):
            _upsert_run(db, dict(base, step=step, kind="dft_ts", level=level, geometry_level=level,
                                 barrier_kj=r.get("ts_from_separated_kj"), verified=int(bool(r.get("verified"))),
                                 computed_on=r.get("computed_on"), seconds=r.get("seconds"),
                                 extra=json.dumps({"step": r.get("step"), "span_kj": r.get("span_kj")}),
                                 source_path=f, source_sha1=sha, ingested_at=now()))
            written += 1
            ts = r.get("points", {}).get("ts")
            if r.get("verified") and ts and symbols:
                st = r.get("step") or {}
                db.execute("INSERT OR REPLACE INTO ts_geometries VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
                           (rid, step, family, solvent, level,
                            template(family, st.get("formed", []), st.get("broken", []), symbols),
                            json.dumps(symbols), json.dumps(ts["xyz"]), json.dumps(st.get("formed", [])),
                            json.dumps(st.get("broken", [])), _first(ts.get("imaginary_cm1")), f, sha))
        sens = os.path.join(os.path.dirname(f), "optsens.json")
        if os.path.exists(sens):
            s_sha = sha1_file(sens)
            if not _seen(db, sens, s_sha):
                s = json.load(open(sens))
                for lv, val in s.get("barrier_kj", {}).items():
                    if lv == "optimised level":
                        continue
                    _upsert_run(db, dict(base, step=step, kind="optsens", level=lv,
                                         geometry_level=level, barrier_kj=val,
                                         verified=int(bool(r.get("verified"))), computed_on="pool",
                                         seconds=None, extra=None, source_path=sens,
                                         source_sha1=s_sha, ingested_at=now()))
                    written += 1
    cl = os.path.join(case_dir, "cluster", "cluster.json")
    if os.path.exists(cl):
        c_sha = sha1_file(cl)
        if not _seen(db, cl, c_sha):
            c = json.load(open(cl))
            base_lv = next(iter(c.get("base_barrier_kj", {})), "m06-2x/tzvpd")
            for n, v in c.get("by_n", {}).items():
                _upsert_run(db, dict(base, step=c.get("ts_source", "").split("/")[0], kind="cluster",
                                     level=f"{base_lv}+cc{n}", geometry_level=c.get("level"),
                                     barrier_kj=v.get("barrier_kj"), verified=1, computed_on="pool",
                                     seconds=None, extra=json.dumps(v), source_path=cl,
                                     source_sha1=c_sha, ingested_at=now()))
                written += 1
    d = os.path.join(case_dir, "dft", "dft.json")
    if os.path.exists(d):
        d_sha = sha1_file(d)
        if not _seen(db, d, d_sha):
            r = json.load(open(d))
            if "dG_barrier_from_separated_kj" in r:
                _upsert_run(db, dict(base, step=r.get("highest_ts"), kind="dft_xtbgeom",
                                     level=f"wb97x-d3bj/{r.get('basis')}//gfn2-xtb", geometry_level="gfn2-xtb",
                                     barrier_kj=r["dG_barrier_from_separated_kj"], verified=0,
                                     computed_on=r.get("computed_on"), seconds=None, extra=None,
                                     source_path=d, source_sha1=d_sha, ingested_at=now()))
                written += 1
    db.commit()
    return written


def ingest(db, bench):
    n = 0
    for case in sorted(glob.glob(os.path.join(bench, "*", "result.json"))):
        n += ingest_case(db, os.path.dirname(case))
    return n


# ---------------------------------------------------------------- measured
def add_measured(db, rid, family, solvent, t_k, dg, role, source, note=""):
    if role not in ROLES:
        raise ValueError(f"unknown role {role!r}")
    old = db.execute("SELECT role FROM measured WHERE reaction_id=?", (rid,)).fetchone()
    if old and old["role"] != role:
        raise ValueError(f"{rid}: role is fixed as {old['role']!r}; change it in the split file, not here")
    db.execute("INSERT OR REPLACE INTO measured VALUES (?,?,?,?,?,?,?,?)",
               (rid, family, solvent, t_k, dg, role, source, note))


def import_refs(db, mechscan_dir):
    sys.path.insert(0, mechscan_dir)
    import refs  # noqa: E402 - mechscan module
    fam = {"men": "n_alkyl", "snarpip": "snar_cn"}
    n = 0
    for c in refs.CURATED:
        for rid, dg in c.get("compare", {}).get("dG_kj", {}).items():
            prefix, _, solvent = rid.partition("_")
            add_measured(db, rid, fam.get(prefix), solvent, 298.15, round(float(dg), 2),
                         "calibration", c["id"])
            n += 1
    db.commit()
    return n


def csv_role(text):
    """Role words of the split file: 'calibration (explicit-water)',
    'held-out (within family)', 'held-out family (ranking only)', ..."""
    t = text.strip().lower()
    if t.startswith("calibration"):
        return "calibration"
    if t.startswith("held-out") or t.startswith("heldout"):
        return "heldout_within" if "within" in t else "heldout_family"
    if t.startswith("outcome"):
        return "outcome_only"
    if t.startswith("control"):
        return "control"
    raise ValueError(f"unknown role {text!r}")


def import_csv(db, path):
    """Calibration CSV (osp-calibration-dG-*.csv): role, family, doi, reaction,
    solvent, T_K, dG_act_kJ. Reaction ids are slugs until runs exist for them."""
    n, used = 0, set()
    with open(path, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            if not row.get("dG_act_kJ"):
                continue
            role = csv_role(row["role"])
            slug = re.sub(r"[^a-z0-9]+", "_", f"{row['family']} {row['reaction']} {row['solvent']} "
                          f"{row.get('T_K', '')}K".lower()).strip("_")
            rid, k = f"csv:{slug}"[:120], 2
            while rid in used:          # same reaction, solvent and T: number the repeats
                rid, k = f"csv:{slug}"[:116] + f"_{k}", k + 1
            used.add(rid)
            add_measured(db, rid, row["family"], row["solvent"],
                         float(row["T_K"]) if row.get("T_K") else None, float(row["dG_act_kJ"]),
                         role, row.get("doi"), row.get("note", ""))
            n += 1
    db.commit()
    return n


# ------------------------------------------------------------- corrections
def pairs(db, level, roles=("calibration",)):
    """Computed (best verified run at `level`) against measured, per reaction."""
    q = f"""SELECT m.reaction_id, m.family, m.solvent, m.dg_kj, m.role, MIN(r.barrier_kj) AS barrier
            FROM measured m JOIN runs r ON r.reaction_id = m.reaction_id
            WHERE r.level = ? AND r.verified = 1 AND r.barrier_kj IS NOT NULL
              AND m.role IN ({','.join('?' for _ in roles)})
            GROUP BY m.reaction_id ORDER BY m.reaction_id"""
    return [dict(r) for r in db.execute(q, (level, *roles))]


def _fit_offsets(rows):
    """Offsets (computed - measured) per family and solvent class, shrunk
    toward the family mean and the family mean toward the global mean."""
    res = [r["barrier"] - r["dg_kj"] for r in rows]
    glob_ = statistics.fmean(res)
    fam, fc = {}, {}
    for r, e in zip(rows, res):
        fam.setdefault(r["family"], []).append(e)
        fc.setdefault(f"{r['family']}|{solvent_class(r['solvent'])}", []).append(e)
    fam_off = {f: (sum(v) + SHRINK * glob_) / (len(v) + SHRINK) for f, v in fam.items()}
    fc_off = {k: (sum(v) + SHRINK * fam_off[k.split("|")[0]]) / (len(v) + SHRINK) for k, v in fc.items()}
    return {"global": glob_, "family": fam_off, "family_class": fc_off,
            "counts": {k: len(v) for k, v in fc.items()}}


def offset_for(model, family, solvent):
    k = f"{family}|{solvent_class(solvent)}"
    if k in model["family_class"]:
        return model["family_class"][k], "family+solvent class"
    if family in model["family"]:
        return model["family"][family], "family only"
    return model["global"], "global only (family not calibrated)"


def fit(db, level, version, note=""):
    old = db.execute("SELECT frozen FROM corrections WHERE version=?", (version,)).fetchone()
    if old and old["frozen"]:
        raise ValueError(f"version {version} is frozen; fit a new version")
    rows = pairs(db, level)
    if len(rows) < 3:
        raise ValueError(f"only {len(rows)} calibration points at {level}")
    model = _fit_offsets(rows)
    loo = []
    for i, r in enumerate(rows):
        rest = rows[:i] + rows[i + 1:]
        off, _ = offset_for(_fit_offsets(rest), r["family"], r["solvent"])
        loo.append(abs(r["barrier"] - off - r["dg_kj"]))
    model["loo_mae_kj"] = round(statistics.fmean(loo), 2)
    model["plain_mae_kj"] = round(statistics.fmean(abs(r["barrier"] - r["dg_kj"]) for r in rows), 2)
    data = json.dumps([(r["reaction_id"], r["dg_kj"], r["barrier"]) for r in rows])
    db.execute("INSERT OR REPLACE INTO corrections VALUES (?,?,?,?,?,?,0,?)",
               (version, now(), level, json.dumps(model), len(rows),
                hashlib.sha1(data.encode()).hexdigest(), note))
    db.commit()
    return model, rows


def freeze(db, version):
    if db.execute("UPDATE corrections SET frozen=1 WHERE version=?", (version,)).rowcount == 0:
        raise ValueError(f"no version {version}")
    db.commit()


def correct(db, version, family, solvent, barrier):
    """Corrected barrier and how it was covered. Plain barrier is the caller's."""
    row = db.execute("SELECT model FROM corrections WHERE version=?", (version,)).fetchone()
    if row is None:
        raise ValueError(f"no version {version}")
    model = json.loads(row["model"])
    off, cover = offset_for(model, family, solvent)
    return round(barrier - off, 1), cover


def report(db, level, version=None):
    rows = pairs(db, level, roles=tuple(sorted(ROLES)))
    out = []
    for r in rows:
        line = {"reaction": r["reaction_id"], "role": r["role"], "measured": r["dg_kj"],
                "plain": r["barrier"], "plain_err": round(r["barrier"] - r["dg_kj"], 1)}
        if version:
            c, cover = correct(db, version, r["family"], r["solvent"], r["barrier"])
            line.update(corrected=c, corrected_err=round(c - r["dg_kj"], 1), coverage=cover)
        out.append(line)
    return out


def stats(db):
    """Per level and family: points, mean signed and absolute error, total
    seconds. The data method selection (OSP-LEARN-04) will read."""
    q = """SELECT r.level, r.family, COUNT(*) n, AVG(r.barrier_kj - m.dg_kj) mse,
                  AVG(ABS(r.barrier_kj - m.dg_kj)) mae
           FROM runs r JOIN measured m ON m.reaction_id = r.reaction_id
           WHERE r.verified = 1 AND r.barrier_kj IS NOT NULL AND m.role = 'calibration'
           GROUP BY r.level, r.family ORDER BY r.family, mae"""
    return [dict(r) for r in db.execute(q)]


# Relative cost of a level, cheapest first (OSP-LEARN-04). Starting values from
# the stage 1 wall times; to be replaced by measured seconds per level once
# the store holds enough timed runs.
LEVEL_COST = {"gfn2-xtb": 1, "wb97x-d3bj/def2-svp": 20, "def2-tzvp": 60, "def2-tzvpd": 80,
              "b3lyp-d3/tzvpd": 70, "pbe0-d3/tzvpd": 70, "m06-2x/tzvpd": 80}


def level_cost(level):
    base = level.split("+cc")[0]
    cost = LEVEL_COST.get(base, LEVEL_COST.get(base.split("//")[0], 100))
    if "+cc" in level:
        cost *= 1 + int(level.rsplit("cc", 1)[1] or 1)     # explicit solvent adds size
    return cost


def select_level(db, family, solvent, tolerance_kj=4.0, min_points=3):
    """Cheapest level whose calibration MAE for this family (and, when there
    are enough points, this solvent class) is within tolerance. Abstains when
    no level qualifies or the family has too few points."""
    q = """SELECT r.level, m.solvent, r.barrier_kj - m.dg_kj AS err
           FROM runs r JOIN measured m ON m.reaction_id = r.reaction_id
           WHERE r.verified = 1 AND r.barrier_kj IS NOT NULL AND m.role = 'calibration' AND m.family = ?"""
    by_level = {}
    for row in db.execute(q, (family,)):
        by_level.setdefault(row["level"], []).append((row["solvent"], row["err"]))
    cls = solvent_class(solvent)
    choices = []
    for level, items in by_level.items():
        same = [e for s, e in items if solvent_class(s) == cls]
        use, scope = (same, "family+solvent class") if len(same) >= min_points else (
            [e for _, e in items], "family")
        if len(use) < min_points:
            continue
        mae = statistics.fmean(abs(e) for e in use)
        if mae <= tolerance_kj:
            choices.append((level_cost(level), level, round(mae, 2), len(use), scope))
    if not choices:
        return {"level": None, "decision": "abstain",
                "reason": f"no level within {tolerance_kj} kJ/mol on >= {min_points} calibration points"}
    cost, level, mae, n, scope = min(choices)
    return {"level": level, "decision": "use", "mae_kj": mae, "n": n, "basis": scope, "cost": cost}


def similar(db, reaction_id, limit=10):
    """Verified TS geometries with the same template (structure reuse, OSP-LEARN-02)."""
    t = db.execute("SELECT template FROM ts_geometries WHERE reaction_id=? LIMIT 1",
                   (reaction_id,)).fetchone()
    if t is None:
        return []
    return [dict(r) for r in db.execute(
        "SELECT reaction_id, step, solvent, level, source_path FROM ts_geometries "
        "WHERE template=? AND reaction_id<>? LIMIT ?", (t["template"], reaction_id, limit))]


# --------------------------------------------------------------------- cli
def main(argv=None):
    ap = argparse.ArgumentParser(description="OSP mechanism results store")
    ap.add_argument("--db", default=os.environ.get("OSP_RESULTS_DB", "osp-results.sqlite"))
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("ingest"); p.add_argument("bench", nargs="+")
    p = sub.add_parser("import-refs")
    p.add_argument("--mechscan", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mechscan"))
    p = sub.add_parser("import-csv"); p.add_argument("csv")
    p = sub.add_parser("fit"); p.add_argument("--level", required=True); p.add_argument("--version", required=True)
    p.add_argument("--note", default="")
    p = sub.add_parser("freeze"); p.add_argument("version")
    p = sub.add_parser("report"); p.add_argument("--level", required=True); p.add_argument("--version")
    sub.add_parser("stats")
    p = sub.add_parser("similar"); p.add_argument("reaction_id")
    p = sub.add_parser("select"); p.add_argument("family"); p.add_argument("solvent")
    p.add_argument("--tolerance", type=float, default=4.0)
    a = ap.parse_args(argv)
    db = connect(a.db)
    if a.cmd == "ingest":
        print(f"{sum(ingest(db, b) for b in a.bench)} rows written")
    elif a.cmd == "import-refs":
        print(f"{import_refs(db, a.mechscan)} measured rows")
    elif a.cmd == "import-csv":
        print(f"{import_csv(db, a.csv)} measured rows")
    elif a.cmd == "fit":
        model, rows = fit(db, a.level, a.version, a.note)
        print(f"{a.version}: {len(rows)} calibration points at {a.level}; plain MAE {model['plain_mae_kj']}, "
              f"leave-one-out corrected MAE {model['loo_mae_kj']} kJ/mol")
        for k, v in sorted(model["family_class"].items()):
            print(f"  offset {k}: {v:+.1f} (n={model['counts'][k]})")
    elif a.cmd == "freeze":
        freeze(db, a.version)
        print(f"{a.version} frozen")
    elif a.cmd == "report":
        for r in report(db, a.level, a.version):
            print(json.dumps(r))
    elif a.cmd == "stats":
        for r in stats(db):
            print(f"{r['family']:10s} {r['level']:28s} n={r['n']:2d} MSE {r['mse']:+6.1f} MAE {r['mae']:5.1f}")
    elif a.cmd == "select":
        print(json.dumps(select_level(db, a.family, a.solvent, a.tolerance)))
    elif a.cmd == "similar":
        for r in similar(db, a.reaction_id):
            print(json.dumps(r))


if __name__ == "__main__":
    main()
