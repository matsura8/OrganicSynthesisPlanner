# SPDX-License-Identifier: Apache-2.0
# Model version for tools/rxnmodel/iterate.py (OSP-RXN-02).
from sklearn.ensemble import HistGradientBoostingClassifier, VotingClassifier
from sklearn.impute import SimpleImputer
from sklearn.linear_model import LogisticRegression
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from features import GROUPS

NAME = "ablation: v13 model, structure descriptors only (no xTB)"
FEATURES = (GROUPS["size"] + GROUPS["complex"] + GROUPS["steric"] + GROUPS["chem"]
            + ["el_xh", "nu_xh"])


def make():
    gbm = HistGradientBoostingClassifier(max_depth=3, learning_rate=0.05, max_iter=200,
                                         l2_regularization=1.0, min_samples_leaf=15)
    lr = make_pipeline(SimpleImputer(strategy="median"), StandardScaler(),
                       LogisticRegression(C=0.3, max_iter=3000))
    return VotingClassifier([("gbm", gbm), ("lr", lr)], voting="soft", weights=[2, 1])
