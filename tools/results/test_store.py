# Organic Synthesis Planner - offline tests for the results store
# (OSP-LEARN-01):  python -m unittest test_store
# SPDX-License-Identifier: Apache-2.0
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import store  # noqa: E402


def make_case(bench, rid, cls, solvent, barrier, sens=None, verified=True, cluster=None):
    d = os.path.join(bench, rid)
    os.makedirs(os.path.join(d, "dft_ts"), exist_ok=True)
    json.dump({"class": cls, "solvent": solvent, "charge": 0,
               "indices": {"n_el": 2, "el_charge": 0, "nu_charge": 0}},
              open(os.path.join(d, "result.json"), "w"))
    with open(os.path.join(d, "frames.xyz"), "w") as f:
        f.write("3\nx\nC 0 0 0\nI 0 0 2\nN 0 0 -2\n")
    json.dump({"method": "wb97x-d3bj/def2-svp (DF), IEF-PCM", "verified": verified,
               "ts_from_separated_kj": barrier, "computed_on": "pool", "seconds": 10,
               "step": {"formed": ["C1-N3"], "broken": ["C1-I2"]},
               "points": {"ts": {"xyz": [[0, 0, 0], [0, 0, 2.3], [0, 0, -2.1]], "imaginary_cm1": [-400.0]}}},
              open(os.path.join(d, "dft_ts", "dft_ts.json"), "w"))
    if sens:
        json.dump({"optimised_at": "def2-svp", "barrier_kj": dict({"optimised level": barrier}, **sens)},
                  open(os.path.join(d, "dft_ts", "optsens.json"), "w"))
    if cluster:
        os.makedirs(os.path.join(d, "cluster"))
        json.dump({"level": "m06-2x/tzvp", "ts_source": "dft_ts/dft_ts.json",
                   "base_barrier_kj": {"m06-2x/tzvpd": sens["m06-2x/tzvpd"]},
                   "by_n": {str(n): {"ddE_kj": v, "barrier_kj": sens["m06-2x/tzvpd"] + v}
                            for n, v in cluster.items()}},
                  open(os.path.join(d, "cluster", "cluster.json"), "w"))
    return d


class StoreTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.bench = os.path.join(self.tmp, "bench")
        self.db = store.connect(os.path.join(self.tmp, "r.sqlite"))
        # computed M06-2X: polar solvents near measured, benzene 10 high
        data = [("men_dmso", "dmso", 90.5, 90.5), ("men_thf", "thf", 96.4, 101.2),
                ("men_benzene", "benzene", 111.3, 103.1), ("snarpip_dmso", "dmso", 74.6, 71.4),
                ("snarpip_dmf", "dmf", 74.2, 72.7), ("snarpip_benzene", "benzene", 92.2, 79.3),
                ("snarpip_chcl3", "chcl3", 88.5, 79.1)]
        for rid, solv, calc, meas in data:
            cls = "n_alkyl" if rid.startswith("men") else "snar_cn"
            make_case(self.bench, rid, cls, solv, calc + 20, sens={"m06-2x/tzvpd": calc},
                      cluster={1: -3.0, 2: -6.0} if solv == "benzene" else None)
            store.add_measured(self.db, rid, cls, solv, 298.15, meas, "calibration", "test")
        make_case(self.bench, "snarpip_thf", "snar_cn", "thf", 95.2, sens={"m06-2x/tzvpd": 75.2})
        store.add_measured(self.db, "snarpip_thf", "snar_cn", "thf", 298.15, 76.1, "heldout_within", "test")
        self.db.commit()

    def test_ingest_is_idempotent_and_reads_all_kinds(self):
        n1 = store.ingest(self.db, self.bench)
        n2 = store.ingest(self.db, self.bench)
        self.assertGreater(n1, 0)
        self.assertEqual(n2, 0)
        kinds = {r[0] for r in self.db.execute("SELECT DISTINCT kind FROM runs")}
        self.assertEqual(kinds, {"dft_ts", "optsens", "cluster"})
        lv = {r[0] for r in self.db.execute("SELECT level FROM runs WHERE reaction_id='men_benzene'")}
        self.assertIn("m06-2x/tzvpd+cc2", lv)

    def test_changed_file_is_reingested(self):
        store.ingest(self.db, self.bench)
        f = os.path.join(self.bench, "men_dmso", "dft_ts", "optsens.json")
        s = json.load(open(f))
        s["barrier_kj"]["m06-2x/tzvpd"] = 91.0
        json.dump(s, open(f, "w"))
        store.ingest(self.db, self.bench)
        v = self.db.execute("SELECT barrier_kj FROM runs WHERE reaction_id='men_dmso' "
                            "AND level='m06-2x/tzvpd'").fetchall()
        self.assertEqual([r[0] for r in v], [91.0])

    def test_fit_never_uses_heldout(self):
        store.ingest(self.db, self.bench)
        model, rows = store.fit(self.db, "m06-2x/tzvpd", "v1")
        self.assertNotIn("snarpip_thf", [r["reaction_id"] for r in rows])
        self.assertEqual(len(rows), 7)
        self.assertLess(model["loo_mae_kj"], model["plain_mae_kj"])
        # benzene offset for SNAr is positive (computed too high), shrunk below 12.9
        off = model["family_class"]["snar_cn|low"]
        self.assertTrue(0 < off < 12.9)

    def test_frozen_version_cannot_be_refitted(self):
        store.ingest(self.db, self.bench)
        store.fit(self.db, "m06-2x/tzvpd", "v1")
        store.freeze(self.db, "v1")
        with self.assertRaises(ValueError):
            store.fit(self.db, "m06-2x/tzvpd", "v1")

    def test_role_cannot_change(self):
        with self.assertRaises(ValueError):
            store.add_measured(self.db, "snarpip_thf", "snar_cn", "thf", 298.15, 76.1, "calibration", "x")

    def test_report_keeps_plain_and_flags_coverage(self):
        store.ingest(self.db, self.bench)
        store.fit(self.db, "m06-2x/tzvpd", "v1")
        rep = {r["reaction"]: r for r in store.report(self.db, "m06-2x/tzvpd", "v1")}
        self.assertEqual(rep["snarpip_thf"]["role"], "heldout_within")
        self.assertEqual(rep["snarpip_thf"]["plain"], 75.2)
        self.assertEqual(rep["snarpip_thf"]["coverage"], "family only")   # no SNAr THF point is fitted
        c, cover = store.correct(self.db, "v1", "stetter", "ch2cl2", 80.0)
        self.assertTrue(cover.startswith("global only"))

    def test_similar_finds_same_template(self):
        store.ingest(self.db, self.bench)
        sim = {r["reaction_id"] for r in store.similar(self.db, "men_benzene")}
        self.assertIn("men_dmso", sim)
        self.assertNotIn("snarpip_dmf", sim)  # other family, same bonds: not a template match

    def test_csv_roles(self):
        self.assertEqual(store.csv_role("calibration (explicit-water)"), "calibration")
        self.assertEqual(store.csv_role("held-out (within family)"), "heldout_within")
        self.assertEqual(store.csv_role("held-out family (ranking only)"), "heldout_family")
        with self.assertRaises(ValueError):
            store.csv_role("maybe")

    def test_csv_import_keeps_every_row(self):
        p = os.path.join(self.tmp, "c.csv")
        with open(p, "w") as f:
            f.write("role,family,doi,reaction,solvent,T_K,k,k_unit,dG_act_kJ,standard_state,note\n"
                    "calibration,thio,x,A + water,MeCN,296.15,1,s-1,95.2,,\n"
                    "calibration,thio,x,A + water,MeCN,296.15,2,s-1,96.0,,\n"
                    "calibration,thio,x,A + water,MeCN,318.15,3,s-1,97.0,,\n"
                    "held-out family (ranking only),stetter,x,B,CD2Cl2,298,1,rel,,,\n")
        self.assertEqual(store.import_csv(self.db, p), 3)

    def test_solvent_class(self):
        self.assertEqual(store.solvent_class("benzene"), "low")
        self.assertEqual(store.solvent_class("thf"), "mid")
        self.assertEqual(store.solvent_class("dmso"), "high")


if __name__ == "__main__":
    unittest.main()
