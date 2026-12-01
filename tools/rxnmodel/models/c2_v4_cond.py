# SPDX-License-Identifier: Apache-2.0
# Model version for tools/rxnmodel/iterate.py (OSP-RXN-02).
from sklearn.impute import SimpleImputer
from sklearn.linear_model import LogisticRegression
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from features import GROUPS

NAME = "v4 computed descriptors + conditions - comparison"
FEATURES = GROUPS["thermo"] + GROUPS["fmo"] + GROUPS["site"] + GROUPS["steric"] + GROUPS["size"] + GROUPS["cond"]


def make():
    return make_pipeline(SimpleImputer(strategy="median"), StandardScaler(),
                         LogisticRegression(C=0.5, max_iter=2000))
