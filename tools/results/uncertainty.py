# Organic Synthesis Planner - per-prediction uncertainty and the checks that
# relate it to outcomes (OSP-LEARN-P3). See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Uncertainty of a barrier prediction and the verification metrics that test
whether uncertainty tracks real outcomes (yields, ORD condition caps).

Pure Python: no NumPy or scikit-learn needed, so it runs in CI and in OSP.

The coverage factors below are starting values, to be refitted from data once
held-out and ORD results exist; they are recorded with every prediction."""
import math

COVERAGE_FACTOR = {"family+solvent class": 1.0, "family only": 1.5,
                   "global only (family not calibrated)": 2.5}
DEFAULT_SIGMA_KJ = 5.0       # used when no leave-one-out error is known yet


def barrier_sigma(loo_mae_kj=None, coverage="global only (family not calibrated)",
                  functional_spread_kj=None, conformer_spread_kj=None):
    """1-sigma uncertainty (kJ/mol) of one barrier.

    loo_mae_kj: leave-one-out MAE of the correction (MAE * 1.25 ~ sigma).
    functional_spread_kj: max - min over the functionals in optsens.json;
    half of it counts as one sigma. conformer_spread_kj: same for conformers."""
    base = (loo_mae_kj * 1.25) if loo_mae_kj is not None else DEFAULT_SIGMA_KJ
    parts = [base]
    if functional_spread_kj is not None:
        parts.append(functional_spread_kj / 2.0)
    if conformer_spread_kj is not None:
        parts.append(conformer_spread_kj / 2.0)
    return round(math.sqrt(sum(p * p for p in parts)) * COVERAGE_FACTOR.get(coverage, 2.5), 2)


def normal_cdf(x):
    return 0.5 * (1.0 + math.erf(x / math.sqrt(2.0)))


def p_below(barrier_kj, sigma_kj, cap_kj):
    """Probability that the true barrier is at or below cap (e.g. an ORD cap)."""
    if sigma_kj <= 0:
        return 1.0 if barrier_kj <= cap_kj else 0.0
    return normal_cdf((cap_kj - barrier_kj) / sigma_kj)


# ----------------------------------------------------------------- metrics
def brier(probs, outcomes):
    pairs = list(zip(probs, outcomes))
    if not pairs:
        raise ValueError("no data")
    return sum((p - float(y)) ** 2 for p, y in pairs) / len(pairs)


def reliability(probs, outcomes, bins=5):
    """[(bin lower, bin upper, n, mean predicted, observed rate)]."""
    out = []
    for b in range(bins):
        lo, hi = b / bins, (b + 1) / bins
        sel = [(p, y) for p, y in zip(probs, outcomes) if lo <= p < hi or (b == bins - 1 and p == 1.0)]
        if sel:
            out.append((lo, hi, len(sel), sum(p for p, _ in sel) / len(sel),
                        sum(float(y) for _, y in sel) / len(sel)))
    return out


def auc(scores, outcomes):
    """ROC AUC by the rank-sum (Mann-Whitney) formula; ties count half."""
    pos = [s for s, y in zip(scores, outcomes) if y]
    neg = [s for s, y in zip(scores, outcomes) if not y]
    if not pos or not neg:
        return None
    wins = 0.0
    for p in pos:
        for n in neg:
            wins += 1.0 if p > n else 0.5 if p == n else 0.0
    return wins / (len(pos) * len(neg))


def accuracy_coverage(sigmas, correct, steps=(1.0, 0.8, 0.6, 0.4)):
    """Accuracy when only the most certain fraction is kept: [(coverage, n, accuracy)]."""
    order = sorted(zip(sigmas, correct), key=lambda t: t[0])
    out = []
    for c in steps:
        k = max(1, int(round(c * len(order))))
        kept = order[:k]
        out.append((c, k, sum(1.0 for _, ok in kept if ok) / k))
    return out


def split_auc(scores, outcomes, sigmas):
    """AUC in the lower and upper half of uncertainty."""
    rows = sorted(zip(sigmas, scores, outcomes), key=lambda t: t[0])
    h = len(rows) // 2
    low, high = rows[:h], rows[h:]
    return (auc([s for _, s, _ in low], [y for _, _, y in low]),
            auc([s for _, s, _ in high], [y for _, _, y in high]))


def p3_verdict(sigmas, correct, scores, outcomes):
    """Pass criteria fixed before scoring (run plan, P3):
    1. accuracy rises as the least certain predictions are dropped
       (accuracy at 40 % coverage above accuracy at 100 %);
    2. AUC in the low-uncertainty half above the high-uncertainty half."""
    curve = accuracy_coverage(sigmas, correct)
    lo, hi = split_auc(scores, outcomes, sigmas)
    rises = curve[-1][2] > curve[0][2]
    ranks = lo is not None and hi is not None and lo > hi
    return {"accuracy_coverage": curve, "auc_low_uncertainty": lo, "auc_high_uncertainty": hi,
            "accuracy_rises": rises, "low_ranks_better": ranks, "pass": bool(rises and ranks)}
