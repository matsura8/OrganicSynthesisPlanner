# Organic Synthesis Planner - verify mechanism predictions against ORD
# records (OSP-LEARN-P2). See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Two checks that need no rate constants:

1. Condition cap. A reaction that reached yield Y within time t at
   temperature T had at least that conversion, so its rate constant is at
   least k_min, and transition-state theory caps its effective barrier:
       first order:   k_min = -ln(1 - Y) / t
       second order:  k_min = Y / ((1 - Y) c0 t)     (equal starting conc. c0)
       dG_cap = R T ln(kB T / (h k_min))              (1 M standard state)
   A computed barrier well above the cap is a failure. The check is one-sided:
   reported times are often longer than needed, so a low barrier proves nothing.
2. Product and site. The predicted product against the main product (and the
   product list) of the ORD record.

The SQLite reaction database (docs/REACTION-DB.md) holds temperature and yield
but not reaction time or concentrations; `ord_conditions.py` reads those from
the snapshot. Records without a time are skipped, never given an assumed one."""
import math

R = 8.314462618e-3            # kJ/(mol K)
KB_H = 2.083661912e10         # kB/h in 1/(s K)
YIELD_CLIP = 0.99             # yields of 100 % are read as 99 % (finite cap)


def k_min(yield_frac, t_s, order=2, c0_m=None):
    if not 0.0 < yield_frac <= 1.0 or t_s <= 0:
        raise ValueError("yield must be in (0, 1] and time positive")
    y = min(yield_frac, YIELD_CLIP)
    if order == 1:
        return -math.log(1.0 - y) / t_s
    if order == 2:
        if not c0_m or c0_m <= 0:
            raise ValueError("second order needs the starting concentration")
        return y / ((1.0 - y) * c0_m * t_s)
    raise ValueError("order must be 1 or 2")


def barrier_cap_kj(t_k, t_s, yield_frac, order=2, c0_m=None):
    """Upper limit on the effective free-energy barrier (kJ/mol)."""
    return R * t_k * math.log(KB_H * t_k / k_min(yield_frac, t_s, order, c0_m))


def check_barrier(computed_kj, cap_kj, sigma_kj=0.0, margin_kj=5.0):
    """'fail' when the computed barrier exceeds the cap by more than
    max(margin, 2 sigma); otherwise 'consistent'."""
    excess = computed_kj - cap_kj
    return {"cap_kj": round(cap_kj, 1), "computed_kj": computed_kj, "excess_kj": round(excess, 1),
            "verdict": "fail" if excess > max(margin_kj, 2.0 * sigma_kj) else "consistent"}


def canonical(smiles):
    try:
        from rdkit import Chem
    except ImportError:
        return smiles
    m = Chem.MolFromSmiles(smiles)
    return Chem.MolToSmiles(m) if m is not None else None


def product_match(predicted, main_product, products=""):
    """'main' if the prediction is the reported main product, 'listed' if it
    is among the reported products, else 'absent'."""
    p = canonical(predicted)
    if p is None:
        return "invalid prediction"
    if p == canonical(main_product):
        return "main"
    listed = {canonical(s) for s in products.split(".") if s} if products else set()
    # Multi-fragment predictions: every fragment must be listed.
    frags = set(p.split("."))
    return "listed" if frags <= listed else "absent"


def records(db_path, product=None, limit=200):
    """ORD reactions from the SQLite database, optionally for one product."""
    import sqlite3
    con = sqlite3.connect(db_path)
    con.row_factory = sqlite3.Row
    q = "SELECT ord_id, reactants, product, products, yield, temp_c, source FROM reactions"
    args = ()
    if product:
        q += " WHERE product = ?"
        args = (canonical(product),)
    rows = [dict(r) for r in con.execute(q + " LIMIT ?", args + (limit,))]
    con.close()
    return rows
