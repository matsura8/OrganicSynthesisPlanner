# Organic Synthesis Planner - offline tests for uncertainty, ORD checks,
# size transfer, method selection and contribution checks:
#   python -m unittest test_learning
# SPDX-License-Identifier: Apache-2.0
import hashlib
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import contrib        # noqa: E402
import ord_conditions  # noqa: E402
import ordcheck       # noqa: E402
import sizetransfer   # noqa: E402
import spotcheck      # noqa: E402
import store          # noqa: E402
import uncertainty as U  # noqa: E402
from test_store import make_case  # noqa: E402

try:
    import rdkit  # noqa: F401
    HAVE_RDKIT = True
except ImportError:
    HAVE_RDKIT = False


class UncertaintyTest(unittest.TestCase):
    def test_sigma_grows_with_coverage_and_spread(self):
        a = U.barrier_sigma(2.0, "family+solvent class")
        b = U.barrier_sigma(2.0, "family only")
        c = U.barrier_sigma(2.0, "family+solvent class", functional_spread_kj=10.0)
        self.assertLess(a, b)
        self.assertLess(a, c)
        self.assertAlmostEqual(a, 2.5)

    def test_p_below(self):
        self.assertAlmostEqual(U.p_below(90, 5, 90), 0.5)
        self.assertGreater(U.p_below(80, 5, 90), 0.97)

    def test_metrics(self):
        self.assertEqual(U.auc([0.9, 0.8, 0.2, 0.1], [1, 1, 0, 0]), 1.0)
        self.assertEqual(U.auc([0.5, 0.5], [1, 0]), 0.5)
        self.assertIsNone(U.auc([0.5], [1]))
        self.assertAlmostEqual(U.brier([1.0, 0.0], [1, 0]), 0.0)
        rel = U.reliability([0.1, 0.15, 0.9, 0.95], [0, 0, 1, 1], bins=2)
        self.assertEqual([r[2] for r in rel], [2, 2])

    def test_p3_passes_when_uncertainty_tracks_errors(self):
        sig = [1, 1, 1, 1, 9, 9, 9, 9]
        correct = [1, 1, 1, 1, 0, 1, 0, 0]
        scores = [0.9, 0.8, 0.2, 0.1, 0.4, 0.6, 0.5, 0.3]
        outcomes = [1, 1, 0, 0, 1, 0, 0, 1]
        v = U.p3_verdict(sig, correct, scores, outcomes)
        self.assertTrue(v["pass"])
        v = U.p3_verdict(list(reversed(sig)), correct, scores, outcomes)
        self.assertFalse(v["pass"])


class OrdTest(unittest.TestCase):
    def test_cap_second_order(self):
        cap = ordcheck.barrier_cap_kj(298.15, 7200, 0.9, order=2, c0_m=0.5)
        self.assertAlmostEqual(cap, 87.9, delta=0.2)

    def test_cap_rises_with_time_and_falls_with_yield(self):
        a = ordcheck.barrier_cap_kj(298.15, 3600, 0.5, order=1)
        self.assertGreater(ordcheck.barrier_cap_kj(298.15, 86400, 0.5, order=1), a)
        self.assertLess(ordcheck.barrier_cap_kj(298.15, 3600, 0.95, order=1), a)
        with self.assertRaises(ValueError):
            ordcheck.barrier_cap_kj(298.15, 3600, 0.5, order=2)

    def test_check_barrier_is_one_sided(self):
        self.assertEqual(ordcheck.check_barrier(100.0, 88.0)["verdict"], "fail")
        self.assertEqual(ordcheck.check_barrier(60.0, 88.0)["verdict"], "consistent")
        self.assertEqual(ordcheck.check_barrier(95.0, 88.0, sigma_kj=5.0)["verdict"], "consistent")

    def test_product_match(self):
        self.assertEqual(ordcheck.product_match("CCO", "CCO"), "main")
        self.assertEqual(ordcheck.product_match("CO", "CCO", "CCO.CO"), "listed")
        self.assertEqual(ordcheck.product_match("CCN", "CCO", "CCO.CO"), "absent")

    @unittest.skipUnless(HAVE_RDKIT, "RDKit not installed")
    def test_product_match_canonicalises(self):
        self.assertEqual(ordcheck.product_match("OCC", "CCO"), "main")

    def test_conditions_from_record(self):
        rx = {"reactionId": "ord-1",
              "conditions": {"temperature": {"setpoint": {"value": 25, "units": "CELSIUS"}}},
              "outcomes": [{"reactionTime": {"value": 2, "units": "HOUR"}}],
              "inputs": {"a": {"components": [
                  {"reactionRole": "REACTANT", "amount": {"moles": {"value": 5, "units": "MILLIMOLE"}}},
                  {"reactionRole": "REACTANT", "amount": {"moles": {"value": 6, "units": "MILLIMOLE"}}},
                  {"reactionRole": "SOLVENT", "amount": {"volume": {"value": 10, "units": "MILLILITER"}}}]}}}
        c = ord_conditions.conditions(rx)
        self.assertAlmostEqual(c["t_k"], 298.15)
        self.assertEqual(c["time_s"], 7200.0)
        self.assertAlmostEqual(c["c0_m"], 0.5)
        self.assertIsNone(ord_conditions.conditions({"reactionId": "x"})["time_s"])


class SizeTest(unittest.TestCase):
    def rows(self, drift):
        return [{"heavy": h, "measured": 80.0, "corrected": 80.0 + drift * h / 10 + (1 if h % 2 else -1)}
                for h in range(10, 60, 3)]

    def test_pass_and_fail(self):
        self.assertTrue(sizetransfer.evaluate(self.rows(0.0), calibration_mae=1.5)["pass"])
        bad = sizetransfer.evaluate(self.rows(3.0), calibration_mae=1.5)
        self.assertFalse(bad["pass"])
        self.assertTrue(bad["scope"].startswith("limit to"))

    def test_heavy_atoms(self):
        self.assertEqual(sizetransfer.heavy_atoms(symbols=["C", "H", "N", "H"]), 2)


class SelectTest(unittest.TestCase):
    def test_cheapest_qualifying_level_or_abstain(self):
        tmp = tempfile.mkdtemp()
        db = store.connect(os.path.join(tmp, "s.sqlite"))
        bench = os.path.join(tmp, "b")
        for i, (solv, meas) in enumerate([("dmso", 71.4), ("dmf", 72.7), ("acetone", 74.8)]):
            make_case(bench, f"snarpip_{solv}", "snar_cn", solv, meas + 15,
                      sens={"m06-2x/tzvpd": meas + 1.0, "pbe0-d3/tzvpd": meas - 10})
            store.add_measured(db, f"snarpip_{solv}", "snar_cn", solv, 298.15, meas, "calibration", "t")
        store.ingest(db, bench)
        s = store.select_level(db, "snar_cn", "dmso")
        self.assertEqual(s["level"], "m06-2x/tzvpd")
        self.assertEqual(s["basis"], "family+solvent class")
        self.assertEqual(store.select_level(db, "stetter", "ch2cl2")["decision"], "abstain")
        self.assertGreater(store.level_cost("m06-2x/tzvpd+cc2"), store.level_cost("m06-2x/tzvpd"))


class ContribTest(unittest.TestCase):
    def bundle(self, prov_extra=None, extra_file=None):
        tmp = tempfile.mkdtemp()
        d = make_case(tmp, "men_x", "n_alkyl", "dmso", 95.0, sens={"m06-2x/tzvpd": 90.0})
        r = json.load(open(os.path.join(d, "dft_ts", "dft_ts.json")))
        r["points"]["ts"]["imaginary_cm1"] = [-400.0]
        json.dump(r, open(os.path.join(d, "dft_ts", "dft_ts.json"), "w"))
        if extra_file:
            with open(os.path.join(d, extra_file[0]), "w") as f:
                f.write(extra_file[1])
        files = {}
        for root, _, names in os.walk(d):
            for n in names:
                p = os.path.join(root, n)
                files[os.path.relpath(p, d).replace(os.sep, "/")] = hashlib.sha1(open(p, "rb").read()).hexdigest()
        prov = {"osp_commit": "abc123", "method": "wb97x-d3bj/def2-svp", "software": {"pyscf": "2.15.1"},
                "hardware": "A4000", "contributor": "group A", "license": "CC-BY-4.0", "files": files}
        prov.update(prov_extra or {})
        json.dump(prov, open(os.path.join(d, "provenance.json"), "w"))
        return d

    def test_clean_bundle_passes(self):
        self.assertEqual(contrib.check_bundle(self.bundle())["block"], [])

    def test_blocks(self):
        self.assertTrue(contrib.check_bundle(self.bundle({"license": "proprietary"}))["block"])
        self.assertTrue(contrib.check_bundle(self.bundle({"software": {"fairchem": "2.0"}}))["block"])
        self.assertTrue(contrib.check_bundle(self.bundle(extra_file=("run.log", "host 10.0.0.5")))["block"])
        d = self.bundle()
        with open(os.path.join(d, "result.json"), "a") as f:
            f.write(" ")
        self.assertIn("hash mismatch: result.json", contrib.check_bundle(d)["block"])
        out = contrib.check_bundle(self.bundle(), changed=["split/roles.csv"])
        self.assertTrue(any("protected" in m for m in out["block"]))

    def test_verified_needs_one_imaginary(self):
        d = self.bundle()
        f = os.path.join(d, "dft_ts", "dft_ts.json")
        r = json.load(open(f))
        r["points"]["ts"]["imaginary_cm1"] = [-400.0, -50.0]
        json.dump(r, open(f, "w"))
        self.assertTrue(any("imaginary" in m for m in contrib.check_bundle(d)["block"]))

    def test_spot_sample_never_empty(self):
        self.assertEqual(len(contrib.spot_sample([self.bundle()], rate=1000)), 1)

    def test_parse_level(self):
        self.assertEqual(spotcheck.parse_level("wb97x-d3bj/def2-svp (DF), IEF-PCM eps=2.27"),
                         ("wb97x-d3bj", "def2-svp"))


if __name__ == "__main__":
    unittest.main()
