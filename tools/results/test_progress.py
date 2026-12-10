# Organic Synthesis Planner - offline tests for the progress report
# (OSP-LEARN-06):  python -m unittest test_progress
# SPDX-License-Identifier: Apache-2.0
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import progress  # noqa: E402
import store     # noqa: E402
from test_store import make_case  # noqa: E402


class ProgressTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        bench = os.path.join(self.tmp, "bench")
        self.db_path = os.path.join(self.tmp, "r.sqlite")
        db = store.connect(self.db_path)
        data = [("men_dmso", "dmso", 90.5, 90.5, "calibration"), ("men_thf", "thf", 96.4, 101.2, "calibration"),
                ("men_benzene", "benzene", 111.3, 103.1, "calibration"),
                ("snarpip_dmso", "dmso", 74.6, 71.4, "calibration"), ("snarpip_dmf", "dmf", 74.2, 72.7, "calibration"),
                ("snarpip_benzene", "benzene", 92.2, 79.3, "calibration"),
                ("snarpip_thf", "thf", 75.2, 76.1, "heldout_within"),
                ("snarpip_acetone", "acetone", 74.7, 74.8, "heldout_within"),
                ("snarpip_chcl3", "chcl3", 88.5, 79.1, "heldout_within")]
        for rid, solv, calc, meas, role in data:
            cls = "n_alkyl" if rid.startswith("men") else "snar_cn"
            make_case(bench, rid, cls, solv, calc + 20, sens={"m06-2x/tzvpd": calc},
                      cluster={1: -6.5} if solv == "benzene" else None)
            store.add_measured(db, rid, cls, solv, 298.15, meas, role, "test")
        db.commit()
        store.ingest(db, bench)
        store.fit(db, "m06-2x/tzvpd", "v1")
        store.freeze(db, "v1")
        db.close()

    def write_jsonl(self, name, rows):
        p = os.path.join(self.tmp, name)
        with open(p, "w") as f:
            for r in rows:
                f.write(json.dumps(r) + "\n")
        return p

    def run_report(self, extra=()):
        out = os.path.join(self.tmp, "rep")
        progress.main(["--db", self.db_path, "--out", out, "--version", "v1", *extra])
        return json.load(open(out + ".json")), open(out + ".md", encoding="utf-8").read()

    def test_core_sections_from_store(self):
        rep, md = self.run_report()
        self.assertEqual(rep["header"]["level"], "m06-2x/tzvpd")       # taken from the version
        self.assertTrue(rep["1_calibration"]["correction"]["frozen"])
        self.assertEqual(rep["2_heldout"]["n"], 3)
        self.assertIn("abstention_rate", rep["2_heldout"])
        levels = {r["level"] for r in rep["4_solvent_spread"]}
        self.assertIn("m06-2x/tzvpd", levels)
        snar = [r for r in rep["4_solvent_spread"] if r["family"] == "snar_cn" and r["level"] == "m06-2x/tzvpd"][0]
        self.assertGreater(snar["ratio"], 1.0)        # computed spread wider than measured
        for k in range(1, 11):
            self.assertIn(f"## {k}.", md)
        self.assertIn("_No shortening runs yet._", md)
        self.assertIn("_Not frozen yet._", md)
        self.assertTrue(os.path.exists(rep["header"]["snapshot"]))

    def test_optional_inputs(self):
        ord_f = self.write_jsonl("ord.jsonl", [{"verdict": "fail", "product": "main"},
                                               {"verdict": "consistent", "product": "absent"}])
        preds = self.write_jsonl("p.jsonl", [
            {"sigma": s, "correct": c, "score": sc, "outcome": y}
            for s, c, sc, y in zip([1, 1, 1, 1, 9, 9, 9, 9], [1, 1, 1, 1, 0, 1, 0, 0],
                                   [0.9, 0.8, 0.2, 0.1, 0.4, 0.6, 0.5, 0.3], [1, 1, 0, 0, 1, 0, 0, 1])])
        spots = self.write_jsonl("s.jsonl", [{"ok": True, "stored_kj": 67.0, "recomputed_kj": 67.0},
                                             {"ok": False, "stored_kj": 50.0, "recomputed_kj": 52.5}])
        usage = self.write_jsonl("u.jsonl", [{"stage": "1", "su": 60000}, {"stage": "2", "su": 1000}])
        budget = os.path.join(self.tmp, "b.json")
        json.dump({"stages": [{"stage": "1", "name": "calibration", "estimate": 50000, "complete": True},
                              {"stage": "2", "name": "shortening", "estimate": 17000},
                              {"stage": "3", "name": "M3", "estimate": 60000}]}, open(budget, "w"))
        pros = os.path.join(self.tmp, "set.csv")
        open(pros, "w").write("id,smiles\na,CCO\nb,CCN\n")
        rep, md = self.run_report(["--ord-checks", ord_f, "--yield-preds", preds, "--spotchecks", spots,
                                   "--usage", usage, "--budget", budget, "--prospective", pros])
        self.assertEqual(rep["7_ord"]["condition_cap"]["fail"], 1)
        self.assertTrue(rep["7_ord"]["uncertainty_vs_yield"]["pass"])
        self.assertEqual(rep["9_reproducibility"]["pass"], 1)
        self.assertAlmostEqual(rep["9_reproducibility"]["max_diff_kj"], 2.5)
        c = rep["10_compute"]
        self.assertEqual(c["rescale_factor_from_completed"], 1.2)
        self.assertEqual([s.get("rescaled_estimate") for s in c["stages"]], [None, None, 72000])
        self.assertEqual(rep["8_prospective"]["rows"], 3)
        self.assertIn("Frozen:", md)


if __name__ == "__main__":
    unittest.main()
