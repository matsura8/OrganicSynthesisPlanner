# Organic Synthesis Planner - offline tests for the calculation database
# (OSP-CALCDB-01/02):  python -m unittest test_calcdb
# SPDX-License-Identifier: Apache-2.0
import json
import os
import sqlite3
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import calcdb            # noqa: E402
import ingest_mechscan   # noqa: E402

try:
    import rdkit  # noqa: F401
    HAVE_RDKIT = True
except ImportError:
    HAVE_RDKIT = False

WATER = (["O", "H", "H"], [[0.0, 0.0, 0.1173], [0.0, 0.7572, -0.4692], [0.0, -0.7572, -0.4692]])
WATER2 = (["O", "H", "H"], [[0.0, 0.0, 0.1180], [0.0, 0.7600, -0.4700], [0.0, -0.7600, -0.4700]])
FULL = {"program": "pyscf", "program_version": "2.15.1", "method": "M06-2X", "basis": "def2-TZVP",
        "density_fit": "true", "grid": "3", "conv_tol": "1e-9", "solvent_model": "IEF-PCM", "solvent": "water",
        "solvent_params": {"eps": 78.36}}


def new_db():
    return calcdb.CalcDB(os.path.join(tempfile.mkdtemp(), "c.sqlite"))


class KeyTest(unittest.TestCase):
    def test_geometry_hash(self):
        s, x = WATER
        a = calcdb.geometry_hash(s, x, 0, 1)
        self.assertEqual(a, calcdb.geometry_hash(s, [[v + 1e-7 for v in c] for c in x], 0, 1))
        self.assertNotEqual(a, calcdb.geometry_hash(s, x, 1, 2))
        self.assertNotEqual(a, calcdb.geometry_hash(list(reversed(s)), list(reversed(x)), 0, 1))

    def test_spec_hash_and_completeness(self):
        lower = dict(FULL, method="m06-2x", basis="def2-tzvp", solvent_model="ief-pcm")
        self.assertEqual(calcdb.spec_hash(FULL), calcdb.spec_hash(lower))
        self.assertNotEqual(calcdb.spec_hash(FULL), calcdb.spec_hash(dict(FULL, grid="4")))
        self.assertTrue(calcdb.spec_complete(FULL))
        self.assertFalse(calcdb.spec_complete(dict(FULL, program_version=None)))
        self.assertFalse(calcdb.spec_complete(dict(FULL, solvent=None, solvent_params=None)))
        self.assertEqual(calcdb.spec_label(FULL), "m06-2x/def2-tzvp ief-pcm(water)")

    def test_connectivity_key_ignores_atom_order(self):
        s, x = WATER
        self.assertEqual(calcdb._connectivity_key(s, x),
                         calcdb._connectivity_key([s[1], s[0], s[2]], [x[1], x[0], x[2]]))

    @unittest.skipUnless(HAVE_RDKIT, "RDKit not installed")
    def test_identity_inchikey(self):
        key, kind, smi, frags = calcdb.identity(*WATER)
        self.assertEqual(key, "XLYOFNOQVPJJNP-UHFFFAOYSA-N")
        self.assertEqual((kind, smi), ("inchikey", "O"))


class StoreTest(unittest.TestCase):
    def test_exact_lookup_rules(self):
        db = new_db()
        sid = db.structure(*WATER)
        cid = db.calculation(sid, db.specification(FULL), "energy", energy_eh=-76.4, quarantine=1, source="t")
        self.assertIsNone(db.lookup_exact(*WATER, 0, 1, FULL))                      # quarantined
        self.assertEqual(db.lookup_exact(*WATER, 0, 1, FULL, allow_quarantined=True)["calculation_id"], cid)
        db.calculation(sid, db.specification(FULL), "energy", energy_eh=-76.4, quarantine=0, source="t")
        self.assertAlmostEqual(db.lookup_exact(*WATER, 0, 1, FULL)["energy_eh"], -76.4)
        self.assertIsNone(db.lookup_exact(*WATER, 0, 1, dict(FULL, grid="4")))      # other grid
        self.assertIsNone(db.lookup_exact(*WATER2, 0, 1, FULL))                     # other geometry
        legacy = dict(FULL, program_version=None)
        db.calculation(sid, db.specification(legacy), "energy", energy_eh=-76.39, quarantine=0, source="t")
        self.assertIsNone(db.lookup_exact(*WATER, 0, 1, legacy))                    # incomplete spec
        self.assertIsNotNone(db.lookup_exact(*WATER, 0, 1, legacy, allow_incomplete=True))

    def test_same_geometry_stored_once(self):
        db = new_db()
        self.assertEqual(db.structure(*WATER), db.structure(*WATER))
        self.assertEqual(db.stats()["structures"], 1)

    @unittest.skipUnless(HAVE_RDKIT, "RDKit not installed")
    def test_near_match_orders_by_rmsd(self):
        db = new_db()
        db.structure(*WATER2, origin="far")
        db.structure(*WATER, origin="exact")
        res = db.near(*WATER)
        self.assertEqual(res["matches"][0]["origin"], "exact")
        self.assertLess(res["matches"][0]["rmsd_ang"], res["matches"][1]["rmsd_ang"])

    def test_steps_barriers_measurements_links_export(self):
        db = new_db()
        ts = db.structure(*WATER, kind="ts")
        r = db.structure(*WATER2)
        st = db.step(ts, [("reactant", r)], "a>>b|x", "cls|f:|b:", [], [], True, "lvl", "src")
        db.barrier(st, "lvl", "dG_from_separated", 80.0, "t")
        db.barrier(st, "lvl", "dG_from_separated", 81.0, "t")                     # replaced, not duplicated
        self.assertEqual(db.steps()[0]["barriers"], [{"level": "lvl", "quantity": "dG_from_separated", "value_kj": 81.0}])
        db.measurement("rx1", "dG_act", 79.0, "kJ/mol", "calibration", step_id=st)
        with self.assertRaises(ValueError):
            db.measurement("rx1", "dG_act", 79.0, "kJ/mol", "heldout_within")
        db.link("step", st, "ord", "ord-123", "same_reactants", {"yield_pct": 90})
        db.link("step", st, "ord", "ord-123", "same_reactants", {"yield_pct": 90})   # idempotent
        self.assertEqual(db.stats()["links_by_database"], {"ord": 1})
        cid = db.calculation(r, db.specification(FULL), "energy", energy_eh=-76.4, source="t")
        q = db.export_qcschema(cid)
        self.assertEqual(q["schema_name"], "qcschema_output")
        self.assertAlmostEqual(q["molecule"]["geometry"][2], 0.1180 / calcdb.BOHR, places=6)
        self.assertEqual(q["model"], {"method": "m06-2x", "basis": "def2-tzvp"})


class ConfidenceTest(unittest.TestCase):
    def test_replicates_set_confidence(self):
        db = new_db()
        sid, spec = db.structure(*WATER), db.specification(FULL)
        cid = db.calculation(sid, spec, "energy", energy_eh=-76.400000, source="a.json", hardware="machine-a",
                             contributor="group A", quarantine=1)
        db.calculation(sid, spec, "energy", energy_eh=-76.400000, source="a.json", hardware="machine-a",
                       contributor="group A", quarantine=1)                      # same file again: no replicate
        row = db.q("SELECT n_runs, confidence, quarantine FROM calculations WHERE id=?", (cid,)).fetchone()
        self.assertEqual(row, (1, "single", 1))
        db.calculation(sid, spec, "energy", energy_eh=-76.400001, source="b.json", hardware="machine-b",
                       contributor="group B", quarantine=1)                      # independent agreement
        row = db.q("SELECT n_runs, confidence, quarantine FROM calculations WHERE id=?", (cid,)).fetchone()
        self.assertEqual(row, (2, "reproduced", 0))
        self.assertEqual(db.lookup_exact(*WATER, 0, 1, FULL)["confidence"], "reproduced")
        db.calculation(sid, spec, "energy", energy_eh=-76.4100, source="c.json", hardware="other",
                       contributor="group C", quarantine=1)                      # 26 kJ/mol off
        row = db.q("SELECT n_runs, confidence, quarantine, energy_eh FROM calculations WHERE id=?", (cid,)).fetchone()
        self.assertEqual(row[:3], (3, "discrepant", 1))
        self.assertAlmostEqual(row[3], -76.400001)                               # median, not the outlier
        self.assertIsNone(db.lookup_exact(*WATER, 0, 1, FULL, allow_quarantined=True))
        self.assertEqual(len(db.runs(cid)), 3)
        self.assertEqual(db.stats()["calculations_by_confidence"], {"discrepant": 1})

    def test_migration_adds_columns(self):
        p = os.path.join(tempfile.mkdtemp(), "old.sqlite")
        con = sqlite3.connect(p)
        con.execute("CREATE TABLE calculations (id INTEGER PRIMARY KEY, structure_id INTEGER, spec_id INTEGER, "
                    "driver TEXT, energy_eh REAL, g_rrho_eh REAL, results TEXT, status TEXT, wall_s REAL, hardware TEXT,"
                    " contributor TEXT, osp_commit TEXT, source TEXT, source_sha256 TEXT, quarantine INTEGER, "
                    "created_at TEXT)")
        con.commit()
        con.close()
        db = calcdb.CalcDB(p)
        cols = {r[1] for r in db.q("PRAGMA table_info(calculations)").fetchall()}
        self.assertTrue({"n_runs", "spread_eh", "confidence"} <= cols)


class ValidationTest(unittest.TestCase):
    def setUp(self):
        self.db = new_db()
        ts = self.db.structure(*WATER, kind="ts")
        self.step = self.db.step(ts, [], "a>>b|x", "t", [], [], True, "lvl", "rx/dft_ts/dft_ts.json")

    def test_status_ladder(self):
        db, st = self.db, self.step
        self.assertEqual(db.step_status(st), "computed_verified")
        db.validate(st, "measured_barrier", "consistent", "ref1", "auto", 80.0, 78.0, "kJ/mol", 8.0)
        self.assertEqual(db.step_status(st), "consistent_with_experiment")
        db.validate(st, "literature_mechanism", "contradicts", "textbook", "auto")
        self.assertEqual(db.step_status(st), "questioned")
        db.validate(st, "kie", "supports", "10.1000/kie", "reviewer")
        self.assertEqual(db.step_status(st), "experimentally_supported")
        db.validate(st, "stereochemistry", "contradicts", "10.1000/stereo", "reviewer")
        self.assertEqual(db.step_status(st), "contradicted")
        with self.assertRaises(ValueError):
            db.validate(st, "hunch", "supports", "x", "y")

    def test_validate_barriers_from_measurements(self):
        db, st = self.db, self.step
        db.barrier(st, "m06-2x/tzvpd // lvl", "dG_from_separated", 85.0, "t")
        db.barrier(st, "lvl", "dG_from_separated", 100.0, "t")
        db.measurement("rx", "dG_act", 80.0, "kJ/mol", "calibration", step_id=st, source="Mancini 1984")
        self.assertEqual(db.validate_barriers(tolerance_kj=8.0), 1)
        ev = db.steps()[0]["evidence"][0]
        self.assertEqual((ev["status"], ev["computed"], ev["measured"]), ("consistent", 85.0, 80.0))
        db.validate_barriers(tolerance_kj=3.0)
        self.assertEqual(db.steps()[0]["evidence"][0]["status"], "contradicts")
        self.assertEqual(len(db.steps()[0]["evidence"]), 1)                    # replaced, not duplicated


def make_bench(root):
    """Minimal mechanism-scan directory: water + H+ style toy, two fragments."""
    d = os.path.join(root, "toy_water")
    os.makedirs(os.path.join(d, "refine", "sep_el"))
    os.makedirs(os.path.join(d, "refine", "sep_nu"))
    os.makedirs(os.path.join(d, "dft_ts"))
    os.makedirs(os.path.join(d, "sens"))
    sym = ["O", "H", "H", "O", "H", "H"]
    a = WATER[1]
    b = [[c[0] + 3.0, c[1], c[2]] for c in WATER[1]]
    ts = [[c[0] + 2.5, c[1], c[2]] for c in WATER[1]]
    json.dump({"class": "toy", "solvent": "water", "charge": 0,
               "indices": {"n_el": 3, "el_charge": 0, "nu_charge": 0}}, open(os.path.join(d, "result.json"), "w"))
    with open(os.path.join(d, "frames.xyz"), "w") as f:
        f.write("6\nx\n" + "".join(f"{s} {x} {y} {z}\n" for s, (x, y, z) in zip(sym, a + b)))
    for part, xyz in (("el", a), ("nu", b)):
        with open(os.path.join(d, "refine", f"sep_{part}", "xtbopt.xyz"), "w") as f:
            f.write("3\nx\n" + "".join(f"{s} {x} {y} {z}\n" for s, (x, y, z) in zip(sym[:3], xyz)))
    json.dump({"method": "GFN2-xTB", "separated": {p: {"energy_eh": -5.0, "g_rrho_eh": 0.01, "freqs_cm1": [1600.0],
                                                       "imaginary_cm1": []} for p in ("el", "nu")},
               "steps": [{"ts_xyz": a + ts, "ts": {"energy_eh": -9.9, "g_rrho_eh": 0.02, "imaginary_cm1": [-300.0]},
                          "reactant_side": {"xyz": a + b, "energy_eh": -10.01},
                          "product_side": {"xyz": a + b, "energy_eh": -10.02},
                          "formed": ["O1-H5"], "broken": ["O4-H5"], "verified": True, "dG_from_separated_kj": 50.0}]},
              open(os.path.join(d, "refine", "refine.json"), "w"))
    json.dump({"method": "M06-2X/def2-svp", "variant": "m06-2x", "solvated": True,
               "energies_eh": {"el": -76.3, "nu": -76.3, "ts1": -152.5}}, open(os.path.join(d, "sens", "m06-2x.json"), "w"))
    json.dump({"method": "wb97x-d3bj/def2-svp (DF)", "verified": True, "ts_from_separated_kj": 60.0,
               "step": {"formed": ["O1-H5"], "broken": ["O4-H5"]},
               "points": {"el": {"xyz": a, "energy_eh": -76.4, "level": "wb97x-d3bj/def2-svp/water"},
                          "nu": {"xyz": b, "energy_eh": -76.4},
                          "ts": {"xyz": a + ts, "energy_eh": -152.7, "imaginary_cm1": [-500.0],
                                 "level": "wb97x-d3bj/def2-svp/water"}},
               "connection": {"plus": {"xyz": a + b, "energy_eh": -152.8, "bonds": {"O1-H5": True, "O4-H5": False}}}},
              open(os.path.join(d, "dft_ts", "dft_ts.json"), "w"))
    json.dump({"barrier_kj": {"optimised level": 60.0, "m06-2x/tzvpd": 55.0}},
              open(os.path.join(d, "dft_ts", "optsens.json"), "w"))
    return root


class IngestTest(unittest.TestCase):
    def test_ingest_toy_case(self):
        db = new_db()
        rid, counts = ingest_mechscan.ingest_case(db, os.path.join(make_bench(tempfile.mkdtemp()), "toy_water"))
        self.assertEqual(rid, "toy_water")
        self.assertEqual(counts["steps"], 2)                       # xTB step and DFT step
        s = db.stats()
        self.assertEqual(s["elementary_steps"], 2)
        self.assertEqual(s["complete_specs"], 0)                   # legacy runs: never exact hits
        lv = {b["level"] for st in db.steps() for b in st["barriers"]}
        self.assertIn("m06-2x/tzvpd // wb97x-d3bj/def2-svp ief-pcm(water)", lv)
        n1 = db.stats()["calculations"]
        ingest_mechscan.ingest_case(db, os.path.join(db.one("SELECT 1") and tempfile.mkdtemp(), "x")) \
            if False else None
        rid, _ = ingest_mechscan.ingest_case(db, os.path.join(make_bench(tempfile.mkdtemp()), "toy_water"))
        self.assertEqual(db.stats()["calculations"], n1)           # same files: nothing duplicated
        self.assertEqual(db.one("SELECT COUNT(*) FROM calculations WHERE quarantine=1"), 0)

    def test_parse_method(self):
        self.assertEqual(ingest_mechscan.parse_method("PBE0/def2-tzvpd/d3bj"), ("pbe0", "def2-tzvpd", "d3bj"))
        self.assertEqual(ingest_mechscan.parse_method("wb97x-d3bj/def2-svp/benzene"), ("wb97x-d3bj", "def2-svp", None))


@unittest.skipUnless(HAVE_RDKIT, "RDKit not installed")
class OrdLinkTest(unittest.TestCase):
    def test_links_by_reactants_and_product(self):
        import ord_link
        db = new_db()
        ingest_mechscan.ingest_case(db, os.path.join(make_bench(tempfile.mkdtemp()), "toy_water"))
        p = os.path.join(tempfile.mkdtemp(), "ord.sqlite")
        con = sqlite3.connect(p)
        con.execute("CREATE TABLE reactions (ord_id TEXT, reactants TEXT, product TEXT, yield REAL, temp_c REAL, source TEXT)")
        con.executemany("INSERT INTO reactions VALUES (?,?,?,?,?,?)",
                        [("ord-1", "O", "O", 95.0, 25.0, "US1"), ("ord-2", "CO.O", "O", 50.0, 80.0, "US2"),
                         ("ord-3", "C", "CC", 10.0, 0.0, "US3")])
        con.commit()
        con.close()
        ord_link.link_all(db, p)
        links = db.q("SELECT external_id, match FROM external_links").fetchall()
        self.assertIn(("ord-1", "same_reactants_and_product"), links)
        self.assertIn(("ord-2", "same_product"), links)
        self.assertNotIn("ord-3", [x for x, _ in links])


if __name__ == "__main__":
    unittest.main()
