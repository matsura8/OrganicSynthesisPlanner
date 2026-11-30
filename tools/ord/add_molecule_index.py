#!/usr/bin/env python3
# Organic Synthesis Planner - molecule usage index for the ORD reaction
# database (OSP-RXN-02).
# SPDX-License-Identifier: Apache-2.0
#
# Adds (or rebuilds) the `molecules` table:
#
#   molecules(smiles PRIMARY KEY, n_reactant, n_product)
#
# n_reactant = distinct reactions that use the molecule as a contributing
# reactant, n_product = distinct reactions that make it as the main product.
# The precedent route search treats frequently used reactants as likely
# building blocks (commercially available or easily made) and stops there.
# The reactions table already holds canonical SMILES, so only the standard
# library is needed. Called by build_reaction_db.py and runnable on an
# existing file:
#
#   python3 tools/ord/add_molecule_index.py ord_reactions.sqlite
import argparse
import sqlite3
import sys
import time
from collections import Counter


def add_molecule_index(con: sqlite3.Connection) -> int:
    reactant = Counter()
    product = Counter()
    for reactants, prod in con.execute("SELECT reactants, product FROM reactions"):
        for smi in set(s for s in (reactants or "").split(".") if s):
            reactant[smi] += 1
        if prod:
            product[prod] += 1
    con.execute("DROP TABLE IF EXISTS molecules")
    con.execute("CREATE TABLE molecules(smiles TEXT PRIMARY KEY, n_reactant INTEGER NOT NULL,"
                " n_product INTEGER NOT NULL) WITHOUT ROWID")
    keys = set(reactant) | set(product)
    con.executemany("INSERT INTO molecules VALUES (?,?,?)",
                    ((k, reactant.get(k, 0), product.get(k, 0)) for k in sorted(keys)))
    con.execute("INSERT OR REPLACE INTO meta VALUES ('molecule_index', 'osp-molecules-v1')")
    con.execute("INSERT OR REPLACE INTO meta VALUES ('molecules', ?)", (str(len(keys)),))
    con.commit()
    return len(keys)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("db", help="ord_reactions.sqlite to update in place")
    ap.add_argument("--no-vacuum", action="store_true")
    a = ap.parse_args()
    t0 = time.time()
    con = sqlite3.connect(a.db)
    n = add_molecule_index(con)
    if not a.no_vacuum:
        con.execute("ANALYZE")
        con.execute("VACUUM")
    con.close()
    print(f"molecules: {n} distinct SMILES in {time.time() - t0:.0f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
