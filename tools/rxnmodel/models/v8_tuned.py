# SPDX-License-Identifier: Apache-2.0
# Model version for tools/rxnmodel/iterate.py (OSP-RXN-02).
from sklearn.ensemble import HistGradientBoostingClassifier

from features import GROUPS

NAME = "v7 descriptors, slower/deeper boosting with early stopping"
FEATURES = (GROUPS["thermo"] + GROUPS["fmo"] + GROUPS["site"] + GROUPS["steric"]
            + GROUPS["size"] + GROUPS["compete"] + GROUPS["complex"])


def make():
    return HistGradientBoostingClassifier(max_depth=4, learning_rate=0.03, max_iter=600,
                                          l2_regularization=2.0, min_samples_leaf=20,
                                          early_stopping=True, validation_fraction=0.15,
                                          n_iter_no_change=40, random_state=0)
