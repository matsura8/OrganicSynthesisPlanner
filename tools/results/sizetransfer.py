# Organic Synthesis Planner - size-transfer test (stage 3, run plan).
# See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Does what was fitted on small molecules hold for larger ones?

Input rows: heavy atoms, measured, plain computed, corrected computed.
Pass criteria fixed before scoring (run plan, size-transfer test):
- MAE in the largest bin no more than 1.5x the calibration MAE;
- no signed-error trend above 2 kJ/mol per 10 heavy atoms.
Both are checked for plain and corrected values; a correction that fails is
limited to the size range it was fitted on."""
import statistics

MAX_RATIO = 1.5
MAX_TREND_PER_10 = 2.0


def heavy_atoms(smiles=None, symbols=None):
    if symbols is not None:
        return sum(1 for s in symbols if s != "H")
    from rdkit import Chem
    m = Chem.MolFromSmiles(smiles)
    if m is None:
        raise ValueError(f"bad SMILES {smiles!r}")
    return m.GetNumHeavyAtoms()


def slope(xs, ys):
    mx, my = statistics.fmean(xs), statistics.fmean(ys)
    sxx = sum((x - mx) ** 2 for x in xs)
    return 0.0 if sxx == 0 else sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx


def bins_of(rows, edges):
    out = []
    for lo, hi in zip(edges[:-1], edges[1:]):
        sel = [r for r in rows if lo <= r["heavy"] < hi]
        if sel:
            out.append((lo, hi, sel))
    return out


def evaluate(rows, calibration_mae, edges=(0, 20, 30, 45, 1000), key="corrected"):
    """rows: dicts with heavy, measured and `key`. Returns per-bin MAE, trend and verdict."""
    rows = [r for r in rows if r.get(key) is not None]
    if not rows:
        raise ValueError(f"no rows with {key}")
    errs = [r[key] - r["measured"] for r in rows]
    trend = slope([r["heavy"] for r in rows], errs) * 10.0
    bins = [(lo, hi, len(sel), statistics.fmean(abs(r[key] - r["measured"]) for r in sel))
            for lo, hi, sel in bins_of(rows, list(edges))]
    largest = bins[-1][3]
    ok_ratio = largest <= MAX_RATIO * calibration_mae
    ok_trend = abs(trend) <= MAX_TREND_PER_10
    return {"value": key, "bins": [{"heavy_atoms": f"{lo}-{hi - 1}", "n": n, "mae_kj": round(m, 2)}
                                   for lo, hi, n, m in bins],
            "trend_kj_per_10_heavy": round(trend, 2), "largest_bin_ratio": round(largest / calibration_mae, 2),
            "pass": bool(ok_ratio and ok_trend),
            "scope": "any size" if ok_ratio and ok_trend else _limit(rows, bins)}


def _limit(rows, bins):
    smaller = [r["heavy"] for r in rows if r["heavy"] < bins[-1][0]]
    return f"limit to <= {max(smaller)} heavy atoms" if smaller else "limit to the calibration size range"


def size_range(rows):
    h = [r["heavy"] for r in rows]
    return min(h), max(h)
