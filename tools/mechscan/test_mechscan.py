# Organic Synthesis Planner - offline tests for the mechanism scan
# (OSP-MECH-01). No xtb needed:  python -m unittest test_mechscan
# SPDX-License-Identifier: Apache-2.0
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import analyze  # noqa: E402
import xtbio    # noqa: E402

# Trimmed real xtb 6.7/6.8 output, three-atom example.
XTB_OUT = """
         ...           ...                  ...                  ...
         4        2.0000           -0.5000000             -13.6056 (HOMO)
         5                          -0.1000000              -2.7211 (LUMO)
 HOMO-LUMO GAP              10.884461 eV
     Fukui functions:
     #        f(+)     f(-)     f(0)
     1N       0.100    0.500    0.300
     2C       0.600    0.050    0.325
     3Br      0.300    0.450    0.375
molecular dipole:
                 x           y           z       tot (Debye)
 q only:        0.1         0.2         0.3
   full:        0.1         0.2         0.3        4.321
          | TOTAL ENERGY              -12.345678901234 Eh   |
 normal termination of xtb
"""


def frame(e, nc, cbr):
    return {"e_kj": e, "wbo": {(0, 1): nc, (1, 2): cbr, (2, 3): 0.95}}


SYM = ["N", "C", "Br", "O"]


class ParseTest(unittest.TestCase):
    def test_single_point(self):
        r = xtbio.parse_single_point(XTB_OUT, "-0.5\n0.2\n-0.3\n", "1 2 0.30\n2 3 0.64\n", 3)
        self.assertAlmostEqual(r["energy_eh"], -12.345678901234)
        self.assertAlmostEqual(r["homo_ev"], -13.6056)
        self.assertAlmostEqual(r["lumo_ev"], -2.7211)
        self.assertAlmostEqual(r["gap_ev"], 10.884461)
        self.assertAlmostEqual(r["dipole_debye"], 4.321)
        self.assertEqual(r["charges"], [-0.5, 0.2, -0.3])
        self.assertEqual(r["wbo"], {(0, 1): 0.30, (1, 2): 0.64})
        self.assertEqual(r["f_plus"], [0.1, 0.6, 0.3])
        self.assertEqual(r["f_minus"], [0.5, 0.05, 0.45])

    def test_abnormal_termination_rejected(self):
        with self.assertRaises(RuntimeError):
            xtbio.parse_single_point("abnormal termination of xtb", "", "", 1)


class AnalysisTest(unittest.TestCase):
    def test_minima_ignore_noise(self):
        self.assertEqual(analyze.local_minima([0, 10, 9, 10, 0]), [])
        self.assertEqual(analyze.local_minima([0, 30, 5, 25, -50]), [2])

    def test_concerted_sn2(self):
        prof = [frame(0, 0.0, 0.98), frame(-2, 0.0, 0.97), frame(20, 0.2, 0.8),
                frame(35, 0.35, 0.6), frame(10, 0.7, 0.2), frame(-60, 0.95, 0.0)]
        m = analyze.mechanism(prof, SYM)
        self.assertTrue(m["verdict"].startswith("concerted"))
        self.assertEqual(m["encounter_frame"], 1)
        self.assertEqual(m["highest_ts_frame"], 3)
        self.assertAlmostEqual(m["overall_barrier_kj"], 37.0)
        s = m["steps"][0]
        self.assertEqual(s["formed"], ["N1-C2"])
        self.assertEqual(s["broken"], ["C2-Br3"])
        names = [p[0] for p in s["partial_bonds_at_ts"]]
        self.assertEqual(names, ["N1-C2", "C2-Br3"])   # the bystander C-O is not listed

    def test_stepwise_with_intermediate(self):
        prof = [frame(0, 0.0, 0.95), frame(25, 0.4, 0.9), frame(-20, 0.9, 0.85),
                frame(-18, 0.9, 0.8), frame(15, 0.9, 0.4), frame(-70, 0.95, 0.0)]
        m = analyze.mechanism(prof, SYM)
        self.assertTrue(m["verdict"].startswith("stepwise"), m["verdict"])
        self.assertEqual(m["n_steps"], 2)
        self.assertEqual([i["frame"] for i in m["intermediates"]], [2])
        self.assertEqual(m["steps"][0]["formed"], ["N1-C2"])
        self.assertEqual(m["steps"][1]["broken"], ["C2-Br3"])
        self.assertAlmostEqual(m["steps"][1]["barrier_kj"], 35.0)

    def test_no_change(self):
        prof = [frame(0, 0.0, 0.95), frame(5, 0.05, 0.95), frame(9, 0.1, 0.94)]
        self.assertEqual(analyze.mechanism(prof, SYM)["verdict"], "no bond change along the scan")


if __name__ == "__main__":
    unittest.main()
