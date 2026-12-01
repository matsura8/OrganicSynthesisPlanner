# SPDX-License-Identifier: Apache-2.0
# Model version for tools/rxnmodel/iterate.py (OSP-RXN-02).
from sklearn.ensemble import HistGradientBoostingClassifier, VotingClassifier
from sklearn.impute import SimpleImputer
from sklearn.linear_model import LogisticRegression
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from features import GROUPS

NAME = "v11 ensemble + site chemistry descriptors"
FEATURES = (GROUPS["thermo"] + GROUPS["fmo"] + GROUPS["site"] + GROUPS["steric"]
            + GROUPS["size"] + GROUPS["compete"] + GROUPS["complex"] + GROUPS["chem"])


def make():
    gbm = HistGradientBoostingClassifier(max_depth=4, learning_rate=0.03, max_iter=600,
                                         l2_regularization=2.0, min_samples_leaf=20,
                                         early_stopping=True, validation_fraction=0.15,
                                         n_iter_no_change=40, random_state=0)
    lr = make_pipeline(SimpleImputer(strategy="median"), StandardScaler(),
                       LogisticRegression(C=0.3, max_iter=3000))
    return VotingClassifier([("gbm", gbm), ("lr", lr)], voting="soft", weights=[2, 1])
