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
        self.assertEqual(m["intermediates"][0]["status"], "candidate")
        self.assertEqual(m["steps"][0]["formed"], ["N1-C2"])
        self.assertEqual(m["steps"][1]["broken"], ["C2-Br3"])
        self.assertAlmostEqual(m["steps"][1]["barrier_kj"], 35.0)

    def test_persistence_ignores_one_frame_contact(self):
        prof = [frame(0, 0.0, 0.95), frame(10, 0.7, 0.95), frame(9, 0.1, 0.95)]
        for f in prof:
            f["xyz"] = [(0, 0, 0), (2, 0, 0), (3, 0, 0), (4, 0, 0)]
        m = analyze.mechanism(prof, SYM, formed=((0, 1),), broken=((1, 2),))
        self.assertEqual(m["n_steps"], 0)
        self.assertEqual(m["pathway_tracking"]["frames"][1]["bonds"]["N1-C2"],
                         {"bond_order": 0.7, "state": "partial", "distance_angstrom": 2.0})

    def test_unexpected_persistent_bond_flags_drift(self):
        prof = [frame(i, 0.1, 0.95) for i in range(4)]
        for f in prof[1:]:
            f["wbo"][(0, 3)] = 0.9
        m = analyze.mechanism(prof, SYM, formed=((0, 1),), broken=((1, 2),))
        self.assertEqual(m["pathway_tracking"]["possible_drift"],
                         [{"frame": 1, "unexpected_formed": ["N1-O4"]}])

    def test_intermediate_checks_formal_valence_and_minimum(self):
        try:
            import rdkit  # noqa: F401
        except ImportError:
            self.skipTest("RDKit not installed")
        xyz = [(0, 0, 0), (1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, 0, 1), (0, -1, 0)]
        orders = {(0, i): 1.0 for i in range(1, 5)}
        assess = analyze.intermediate_check
        kwargs = {"converged": True, "minimum_verified": True}
        self.assertEqual(assess(["N"] + ["H"] * 4, xyz[:5], orders, 1, **kwargs)["status"],
                         "verified-minimum")
        self.assertEqual(assess(["N"] + ["H"] * 4, xyz[:5], orders, 0, **kwargs)["status"], "candidate")
        orders[(0, 5)] = 1.0
        self.assertEqual(assess(["C"] + ["H"] * 5, xyz, orders, 0, **kwargs)["status"], "candidate")
        orders[(0, 5)] = 0.51
        self.assertEqual(assess(["C"] + ["H"] * 5, xyz, orders, 0, **kwargs)["reason"],
                         "ambiguous-bond-orders")
        self.assertEqual(assess(["N"] + ["H"] * 4, xyz[:5], {}, 1, converged=False,
                                minimum_verified=True)["reason"], "minimum-not-verified")

    def test_no_change(self):
        prof = [frame(0, 0.0, 0.95), frame(5, 0.05, 0.95), frame(9, 0.1, 0.94)]
        self.assertEqual(analyze.mechanism(prof, SYM)["verdict"], "no bond change along the scan")


VIB = """$vibrational spectrum
#  mode    symmetry     wave number   IR intensity    selection rules
#                        cm**(-1)      (km*mol^-1)        IR     RAMAN
     1                    -0.00         0.00000          -       -
     2                     0.00         0.00000          -       -
     7        a        -469.46         10.0000         YES     YES
     8        a          95.10          1.0000         YES     YES
     9        a        1200.50          3.0000         YES     YES
$end
"""
HESS_OUT = """
          | TOTAL ENERGY              -20.123456789000 Eh   |
          | TOTAL FREE ENERGY         -20.050000000000 Eh   |
 :: G(RRHO) contrib.               0.073456789000 Eh   ::
"""
GRAD = """$grad
  cycle =      1    SCF energy =   -20.12345678900   |dE/xyz| =  0.012345
    0.00000000000000      0.00000000000000      0.00000000000000      n
    1.80000000000000      0.00000000000000      0.00000000000000      h
   1.0000000000000D-02   0.0000000000000D+00  -2.0000000000000D-03
  -1.0000000000000D-02   0.0000000000000D+00   2.0000000000000D-03
$end
"""


class RefineParseTest(unittest.TestCase):
    def setUp(self):
        try:
            import ase  # noqa: F401
            import sella  # noqa: F401
        except ImportError:
            self.skipTest("ASE/Sella not installed (run in the osp-mech environment)")

    def test_hessian_output(self):
        import refine
        r = refine.parse_hess(HESS_OUT, VIB)
        self.assertEqual(r["freqs_cm1"], [-469.46, 95.10, 1200.50])
        self.assertEqual(r["imaginary_cm1"], [-469.46])
        self.assertAlmostEqual(r["energy_eh"], -20.123456789)
        self.assertAlmostEqual(r["free_energy_eh"], -20.05)
        self.assertAlmostEqual(r["g_rrho_eh"], 0.073456789)

    def test_status_and_energetic_span(self):
        import tempfile
        import refine

        def step(dg_sep, dg_bar, imag, connects, r_bonds, p_bonds, formed, broken):
            return {"ts": {"imaginary_cm1": imag}, "converged": True, "irc_connects": connects,
                    "dG_from_separated_kj": dg_sep, "dG_barrier_kj": dg_bar,
                    "reactant_side": {"bonds": r_bonds}, "product_side": {"bonds": p_bonds},
                    "formed": formed, "broken": broken}
        # Step 1: barrierless addition (both IRC ends bonded). Intermediate at
        # -40; step 2 TS at -20 from separated, 20 above the intermediate.
        s1 = step(5.0, 2.0, [-30.0], False, {"C-N": True}, {"C-N": True}, ["C-N"], [])
        s2 = step(-20.0, 20.0, [-300.0, -25.0], True, {"C-Cl": True}, {"C-Cl": False}, [], ["C-Cl"])
        res = refine.summarise(tempfile.mkdtemp(), "dmso", {}, [s1, s2])
        self.assertEqual(res["step_status"], ["barrierless", "verified"])
        self.assertEqual(res["intermediates"], [])
        self.assertEqual(res["intermediate_candidates"],
                         [{"after_step": 1, "status": "candidate", "reason": "legacy-result"}])
        self.assertEqual(res["dG_span_kj"], 20.0)
        self.assertEqual(res["highest_dG_from_separated_kj"], -20.0)
        self.assertTrue(res["all_verified"])
        bad = step(30.0, 30.0, [-300.0, -120.0], True, {}, {}, ["C-N"], [])
        self.assertEqual(refine.status(bad), "failed")

    def test_gradient_file(self):
        import xtbase
        g = xtbase.parse_gradient(GRAD, 2)
        self.assertEqual(g.shape, (2, 3))
        self.assertAlmostEqual(g[0, 0], 0.01)
        self.assertAlmostEqual(g[1, 2], 0.002)


class FdHessTest(unittest.TestCase):
    def setUp(self):
        try:
            import numpy  # noqa: F401
        except ImportError:
            self.skipTest("numpy not installed")

    def test_hessian_from_gradients_recovers_quadratic(self):
        import numpy as np
        import fdhess
        rng = np.random.default_rng(3)
        a = rng.normal(size=(6, 6))
        h_true = a @ a.T                      # Eh/bohr^2
        x0 = rng.normal(size=(2, 3))
        grads = [h_true @ ((d - x0).ravel() / fdhess.BOHR) for d in fdhess.displacements(x0)]
        h = fdhess.hessian_from_gradients(grads, 2)
        self.assertTrue(np.allclose(h, h_true, atol=1e-8))

    def test_modes_count_and_tr_removed(self):
        import numpy as np
        import fdhess
        xyz = np.array([[0.0, 0.0, 0.0], [0.0, 0.757, 0.586], [0.0, -0.757, 0.586]])
        rng = np.random.default_rng(5)
        a = rng.normal(size=(9, 9))
        freqs, modes = fdhess.normal_modes(a @ a.T, xyz, [16.0, 1.008, 1.008])
        self.assertEqual(len(freqs), 3)          # 3N - 6 for a bent triatomic
        self.assertEqual(len(modes), 3)
        self.assertEqual(freqs, sorted(freqs))
        for d in modes:
            self.assertAlmostEqual(float(np.linalg.norm(d)), 1.0, places=6)


class RrhoTest(unittest.TestCase):
    W = ["O", "H", "H"]
    X = [[0.0, 0.0, 0.0], [0.0, 0.757, 0.586], [0.0, -0.757, 0.586]]

    def setUp(self):
        try:
            import ase  # noqa: F401
        except ImportError:
            self.skipTest("ase not installed")

    def test_matches_ase_for_minima(self):
        import fdhess
        from ase import Atoms
        from ase.thermochemistry import IdealGasThermo
        for sym, xyz, freqs, geom in ((self.W, self.X, [1600.0, 3700.0, 3800.0], "nonlinear"),
                                      (["N", "N"], [[0, 0, 0], [0, 0, 1.1]], [2350.0], "linear")):
            ref = IdealGasThermo(vib_energies=[f / fdhess.AU_CM1 * fdhess.EV for f in freqs], geometry=geom,
                                 atoms=Atoms(sym, positions=xyz), symmetrynumber=1, spin=0,
                                 potentialenergy=0.0).get_gibbs_energy(298.15, 101325.0, verbose=False)
            self.assertAlmostEqual(fdhess.rrho_gibbs_eh(freqs, sym, xyz), ref / fdhess.EV, places=6)

    def test_ts_with_one_imaginary_mode(self):
        import fdhess
        g_ts = fdhess.rrho_gibbs_eh([-500.0, 3700.0, 3800.0], self.W, self.X)
        g_min = fdhess.rrho_gibbs_eh([1600.0, 3700.0, 3800.0], self.W, self.X)
        self.assertLess(g_ts, g_min)              # one mode fewer, no exception
        # small imaginary modes count as soft modes
        self.assertAlmostEqual(fdhess.rrho_gibbs_eh([-20.0, 3700.0, 3800.0], self.W, self.X),
                               fdhess.rrho_gibbs_eh([60.0, 3700.0, 3800.0], self.W, self.X), places=10)


class DftScanTest(unittest.TestCase):
    def setUp(self):
        try:
            import sella  # noqa: F401
        except ImportError:
            self.skipTest("sella not installed")

    def test_helpers(self):
        import numpy as np
        import dftscan
        self.assertEqual(dftscan.bond_indices("C2-N18"), (1, 17))
        self.assertEqual(dftscan.bond_indices("Cl1-C2"), (0, 1))
        x = dftscan.set_bond([[0, 0, 0], [0, 0, 1.5], [0, 1, 2.0]], 0, 1, 2.5, {1, 2})
        self.assertAlmostEqual(float(np.linalg.norm(x[1] - x[0])), 2.5)
        self.assertAlmostEqual(float(np.linalg.norm(x[2] - x[1])), float(np.sqrt(1.25)))
        self.assertTrue(1.5 < dftscan.bonded_length("C", "N") < 1.7)
        self.assertTrue(1.9 < dftscan.bonded_length("C", "Cl") < 2.1)
        self.assertEqual(dftscan.pick_ts([0.0, 2.0, 5.0, 1.0]), 2)
        self.assertIsNone(dftscan.pick_ts([0.0, 1.0, 2.0]))      # monotonic: barrierless
        self.assertIsNone(dftscan.pick_ts([3.0, 1.0, 2.0]))
        # a bump inside counts although the last frame is higher; noise does not
        self.assertEqual(dftscan.pick_ts([v / 2625.5 for v in (0.0, 8.1, 12.9, 11.6, 14.1)]), 2)
        self.assertIsNone(dftscan.pick_ts([v / 2625.5 for v in (0.0, 8.1, 12.9, 12.5, 14.1)]))


class PoolRetryTest(unittest.TestCase):
    """A dropped coordinator call must not lose hours of work."""

    def setUp(self):
        import pool
        self.pool = pool
        self.sleep, pool.time.sleep = pool.time.sleep, lambda s: None

    def tearDown(self):
        self.pool.time.sleep = self.sleep

    def make(self, replies):
        p = self.pool.Pool.__new__(self.pool.Pool)
        p.host, p.port, p.cli, p.poll_s, p.timeout_s = "h", "1", "osp_cli", 0.0, 100
        calls = []

        def run(args):
            calls.append(args[0])
            return replies.pop(0)
        p._run = run
        return p, calls

    def test_wait_survives_transport_errors(self):
        bad = (1, "status rejected: transport: recv() failed or timed out", "")
        res = '{"state":"done","results":[{"id":"a","properties":{"energy":1.0}}],"failures":[],"ran":"x"}'
        p, calls = self.make([bad, (0, "state: done", ""), (1, '{"error":"transport: timed out"}', ""),
                              (0, "state: done", ""), (0, res, "")])
        got, ran = p.wait("j", ["a"])
        self.assertEqual((got[0]["energy"], ran), (1.0, "x"))

    def test_real_errors_still_raise(self):
        p, _ = self.make([(1, "status rejected: no such job: j", "")])
        with self.assertRaises(RuntimeError):
            p.wait("j", ["a"])


class TemperatureTest(unittest.TestCase):
    def setUp(self):
        try:
            import ase  # noqa: F401
        except ImportError:
            self.skipTest("ase not installed")

    def test_standard_state_matches_refine(self):
        import refine
        import temperature
        self.assertAlmostEqual(temperature.std_state_kj(298.15), refine.STD_STATE_KJ, places=1)

    def test_rate_round_trip_with_curated_eyring(self):
        import refs
        import temperature
        for k in (1e-4, 1.93, 50.0):
            self.assertAlmostEqual(temperature.rate_constant(refs.eyring_kj(k), 298.15) / k, 1.0, places=2)

    def test_activation_entropy_matches_ase(self):
        """dS of joining two molecules against ASE's ideal-gas entropies."""
        import math
        import fdhess
        import temperature
        from ase import Atoms
        from ase.thermochemistry import IdealGasThermo
        mono = {"energy_eh": -76.0, "freqs_cm1": [1600.0, 3700.0, 3800.0],
                "xyz": [[0, 0, 0], [0, 0.757, 0.586], [0, -0.757, 0.586]]}
        pair = {"energy_eh": -151.98, "xyz": mono["xyz"] + [[x, y, z + 3.0] for x, y, z in mono["xyz"]],
                "freqs_cm1": [110.0, 120.0, 130.0, 140.0, 150.0, 160.0, 1600.0, 1600.0, 3700.0, 3700.0, 3800.0, 3800.0]}
        o = ["O", "H", "H"]
        t = 298.15
        dg, dh, ds = temperature.activation({"ts": pair, "el": mono, "nu": mono},
                                            {"ts": o + o, "el": o, "nu": o}, t)

        def entropy(p, sym):
            th = IdealGasThermo(vib_energies=[f / fdhess.AU_CM1 * fdhess.EV for f in p["freqs_cm1"]],
                                geometry="nonlinear", atoms=Atoms(sym, positions=p["xyz"]), symmetrynumber=1,
                                spin=0, potentialenergy=0.0)
            return th.get_entropy(t, 101325.0, verbose=False) * 96485.33212          # J/(mol K)
        r = 8.314462618
        ref = entropy(pair, o + o) - 2 * entropy(mono, o) + r * math.log(0.082057366 * t) + r  # 1 atm -> 1 M
        self.assertAlmostEqual(ds, ref, delta=0.2)
        self.assertAlmostEqual(dg, dh - t * ds / 1000.0, places=6)



class CalibratedBarrierTests(unittest.TestCase):
    def setUp(self):
        import optsens
        self.optsens = optsens
        self.result = {"verified": True, "method": "wb97x-d3bj/def2-svp (DF)",
                       "step": {"formed": ["C2-N20"], "broken": []},
                       "ts_from_separated_kj": 56.6}
        self.meta = {"class": "snar_cn", "electrophile": "O=[N+]([O-])c1ccc(Cl)c([N+](=O)[O-])c1",
                     "partner": "C1CCNCC1", "solvent": "thf", "charge": 0,
                     "indices": {"el_charge": 0, "nu_charge": 0}}

    def test_refines_only_calibrated_addition(self):
        for solvent in ("acetone", "dmf", "dmso", "thf"):
            self.assertEqual(self.optsens.calibrated_level(self.result, dict(self.meta, solvent=solvent)),
                             "m06-2x/tzvpd")
        for solvent in ("benzene", "chcl3", "gas"):
            self.assertIsNone(self.optsens.calibrated_level(self.result, dict(self.meta, solvent=solvent)))
        self.assertIsNone(self.optsens.calibrated_level(self.result, dict(self.meta, charge=-1)))
        self.assertIsNone(self.optsens.calibrated_level(self.result, dict(self.meta, partner="CNC")))
        self.assertIsNone(self.optsens.calibrated_level(dict(self.result, verified=False), self.meta))
        departure = {"formed": [], "broken": ["C2-Cl1"]}
        self.assertIsNone(self.optsens.calibrated_level(dict(self.result, step=departure), self.meta))

    def test_pool_failure_preserves_original_barrier(self):
        from subprocess import TimeoutExpired
        from unittest.mock import patch

        with patch.object(self.optsens.pool, "enabled", return_value=True):
            with patch.object(self.optsens, "fixed_geometry_barrier", return_value=75.2):
                record = self.optsens.calibrated_barrier(self.result, self.meta, [])
                self.assertEqual((record["status"], record["ts_from_separated_kj"]), ("refined", 75.2))
            with patch.object(self.optsens, "fixed_geometry_barrier", side_effect=TimeoutExpired("osp_cli", 180)):
                record = self.optsens.calibrated_barrier(self.result, self.meta, [])
                self.assertEqual((record["status"], record["ts_from_separated_kj"]), ("fallback", 56.6))
        self.assertEqual(self.result["ts_from_separated_kj"], 56.6)


class DFTProvenanceTests(unittest.TestCase):
    def test_score_requires_dft_pathway_for_dft_mechanism(self):
        from unittest.mock import patch
        import mechscan

        expected = {"id": "mechanism", "kind": "mechanism", "claim": "",
                    "reactions": ["example"], "verdict": "concerted"}
        bare = {"mechanism": {"verdict": "concerted from scan"}, "dft": {"dG_span_kj": 42.0}}
        with patch.object(mechscan.refs, "EXPECT", [expected]), patch.object(mechscan.refs, "cite", return_value={}):
            self.assertEqual(mechscan.evaluate({"example": bare})[0]["checked"], 1)
            rows = mechscan.evaluate({"example": bare}, mechanism_verdict=mechscan.dft_verdict)
            self.assertEqual(rows[0]["checked"], 0)
            bare["dft_pathway"] = {"verified": True, "verdict": "concerted, one connected DFT saddle"}
            rows = mechscan.evaluate({"example": bare}, mechanism_verdict=mechscan.dft_verdict)
            self.assertEqual((rows[0]["agreed"], rows[0]["checked"]), (1, 1))

    def test_frozen_fragment_projection_rotates_with_geometry(self):
        import numpy as np
        import dipole_orientation as dip

        rotation = np.array([[0., 1., 0.], [-1., 0., 0.], [0., 0., 1.]])
        ts, el, nu = (np.array(v) for v in ([2., 1., 0.], [1., 0., 0.], [0., 1., 0.]))
        coords = np.array([[0., 0., 0.], [1., 0., 0.]])
        base = dip.direction_report(ts, el, nu, ["C1-N2"], coords)
        rotated = dip.direction_report(ts @ rotation, el @ rotation, nu @ rotation, ["C1-N2"],
                                       coords @ rotation + [5., -3., 2.])
        self.assertAlmostEqual(rotated["fragment_angle_degrees"], 90.0)
        self.assertEqual(rotated["bond_projections_debye"], base["bond_projections_debye"])


    def test_dft_endpoint_signatures_require_converged_complete_paths(self):
        import dfts

        step = {"formed": ["C1-N2"], "broken": ["C1-Br3"]}
        reactant = {"converged": True, "bonds": {"C1-N2": False, "C1-Br3": True}}
        product = {"converged": True, "bonds": {"C1-N2": True, "C1-Br3": False}}
        partial = {"converged": True, "bonds": {"C1-N2": True, "C1-Br3": True}}
        self.assertEqual(dfts.identify_endpoints(reactant, product, step), "plus")
        self.assertEqual(dfts.identify_endpoints(product, reactant, step), "minus")
        self.assertIsNone(dfts.identify_endpoints(reactant, partial, step))
        self.assertIsNone(dfts.identify_endpoints(dict(reactant, converged=False), product, step))


class PoolTransportTests(unittest.TestCase):
    def test_recovers_wsl_status_timeout_without_resubmission(self):
        import json
        from unittest.mock import patch
        import pool

        client = pool.Pool(address="127.0.0.1:7411")
        done = json.dumps({"failures": [], "state": "done",
                           "results": [{"id": "a", "properties": {"energy": -1.0}}]})
        with patch.object(client, "_run", side_effect=[
            (1, "", "WSL ERROR: UtilAcceptVsock:281: accept4 failed 110"),
            (0, "state: done", ""),
            (0, done, ""),
        ]) as calls, patch.object(pool.time, "sleep"):
            self.assertEqual(client.wait("known-job", ["a"])[0], [{"energy": -1.0}])
            self.assertEqual([c.args[0][0] for c in calls.call_args_list],
                             ["--worker-status", "--worker-status", "--worker-result"])


if __name__ == "__main__":
    unittest.main()
