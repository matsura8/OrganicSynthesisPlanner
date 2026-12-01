# SPDX-License-Identifier: Apache-2.0
# Model version for tools/rxnmodel/iterate.py (OSP-RXN-02).
from sklearn.ensemble import HistGradientBoostingClassifier, VotingClassifier
from sklearn.impute import SimpleImputer
from sklearn.linear_model import LogisticRegression
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from features import GROUPS

NAME = "v12 with the v7 boosting settings"
FEATURES = (GROUPS["thermo"] + GROUPS["fmo"] + GROUPS["site"] + GROUPS["steric"]
            + GROUPS["size"] + GROUPS["compete"] + GROUPS["complex"] + GROUPS["chem"])


def make():
    gbm = HistGradientBoostingClassifier(max_depth=3, learning_rate=0.05, max_iter=200,
                                         l2_regularization=1.0, min_samples_leaf=15)
    lr = make_pipeline(SimpleImputer(strategy="median"), StandardScaler(),
                       LogisticRegression(C=0.3, max_iter=3000))
    return VotingClassifier([("gbm", gbm), ("lr", lr)], voting="soft", weights=[2, 1])
