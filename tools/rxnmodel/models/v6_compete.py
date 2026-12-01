# SPDX-License-Identifier: Apache-2.0
# Model version for tools/rxnmodel/iterate.py (OSP-RXN-02).
from sklearn.ensemble import HistGradientBoostingClassifier

from features import GROUPS

NAME = "v5 + competing sites (Fukui selectivity, rival X-H groups), gradient boosting"
FEATURES = (GROUPS["thermo"] + GROUPS["fmo"] + GROUPS["site"] + GROUPS["steric"]
            + GROUPS["size"] + GROUPS["compete"])


def make():
    return HistGradientBoostingClassifier(max_depth=3, learning_rate=0.05, max_iter=200,
                                          l2_regularization=1.0, min_samples_leaf=15)
