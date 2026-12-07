# Organic Synthesis Planner - link calculated reactions to Open Reaction
# Database records (OSP-CALCDB-02). See docs/CALC-DATABASE.md.
# SPDX-License-Identifier: Apache-2.0
"""  python ord_link.py --db osp-calcdb.sqlite --ord ord_reactions.sqlite [--limit 50]

For every elementary step with known reactants, finds ORD reactions
(docs/REACTION-DB.md) and records them in external_links:

  same_reactants_and_product  the ORD reactants are exactly the step's
                              reactants and its main product is one of the
                              step's product fragments
  same_reactants              same reactant set, other recorded product
  same_product                the step's product made from other reactants

Each link keeps the ORD reaction id, yield, temperature and source, which is
what the ORD checks need (barrier cap from conditions, product and site
check). Matching uses RDKit canonical SMILES, the same canonicalisation the
reaction database was built with. Only the link and these few fields are
stored: ORD itself stays the source (CC BY-SA 4.0)."""
import argparse
import json
import os
import sqlite3
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import calcdb  # noqa: E402


def canonical(smiles):
    from rdkit import Chem
    m = Chem.MolFromSmiles(smiles)
    return Chem.MolToSmiles(m) if m is not None else None


def fragment_smiles(symbols, coords, charge):
    """Canonical SMILES of each fragment of a structure, or None when bond
    orders cannot be assigned (zwitterions, partial bonds)."""
    from rdkit import Chem
    from rdkit.Chem import rdDetermineBonds
    try:
        m = calcdb._rdkit_mol(symbols, coords)
        rdDetermineBonds.DetermineBonds(m, charge=int(charge))
        mol = m.GetMol()
        Chem.SanitizeMol(mol)
        return sorted(canonical(Chem.MolToSmiles(Chem.RemoveHs(f))) for f in Chem.GetMolFrags(mol, asMols=True))
    except Exception:  # noqa: BLE001
        return None


def heavy_atoms(smiles):
    from rdkit import Chem
    m = Chem.MolFromSmiles(smiles)
    return m.GetNumHeavyAtoms() if m is not None else 0


def step_species(db, step_id):
    """(reactant SMILES, product fragment SMILES) for one step."""
    reactants, products = [], []
    for role, sid in db.q("SELECT role, structure_id FROM step_members WHERE step_id=?", (step_id,)).fetchall():
        syms, xyz, q = db.q("SELECT symbols, coords_ang, charge FROM structures WHERE id=?", (sid,)).fetchone()
        if role == "reactant":
            smi = fragment_smiles(json.loads(syms), json.loads(xyz), q)
            if not smi:          # e.g. a Pd complex: matching on the rest would mislead
                return [], []
            reactants += smi
        elif role == "product_complex":
            # Only the endpoint where the step's bonds are formed (ingest marks
            # it); the other IRC side is the reactant complex.
            products = fragment_smiles(json.loads(syms), json.loads(xyz), q) or []
    return sorted(set(r for r in reactants if r)), [p for p in products if p]


def by_product(ord_con, products, limit):
    out = []
    for p in products:
        out += ord_con.execute("SELECT ord_id, reactants, product, yield, temp_c, source FROM reactions "
                               "WHERE product = ? LIMIT ?", (p, limit)).fetchall()
    return out


def reactant_index(ord_con, wanted, limit):
    """One pass over the ORD table: rows whose reactant set equals one of the
    wanted sets (tuples of canonical SMILES). Much faster than one scan per
    step when there are many steps."""
    wanted = {tuple(w) for w in wanted if w}
    any_of = {s for w in wanted for s in w}
    found = {w: [] for w in wanted}
    for ord_id, rtext, product, y, t, src in ord_con.execute(
            "SELECT ord_id, reactants, product, yield, temp_c, source FROM reactions"):
        parts = rtext.split(".")
        if not any_of.intersection(parts):
            continue
        key = tuple(sorted(set(parts)))
        if key in found and len(found[key]) < limit:
            found[key].append((ord_id, product, y, t, src))
    return found


def link_all(db, ord_path, limit=50):
    ord_con = sqlite3.connect(f"file:{ord_path}?mode=ro", uri=True)
    summary = {}
    steps = [(sid, src, *step_species(db, sid)) for sid, src in
             db.q("SELECT id, source FROM elementary_steps").fetchall()]
    index = reactant_index(ord_con, [r for _, _, r, _ in steps], limit)
    # Rebuilt each run: the ORD snapshot or the matching rules may have changed.
    db.q("DELETE FROM external_links WHERE database='ord' AND local_kind='step'")
    db.q("DELETE FROM validations WHERE source='auto:ord_link'")
    for step_id, src, reactants, products in steps:
        # A product fragment that is also a reactant (unchanged partner, or an
        # endpoint whose partial bonds were not perceived) is not a product.
        products = [p for p in products if p not in reactants]
        # Only the main product counts: byproducts and counterions (HCl, Br-,
        # I-) would match thousands of unrelated records.
        # A salt may be recorded whole (cation.anion), so try that form too.
        whole = canonical(".".join(products)) if len(products) > 1 else None
        products = [max(products, key=heavy_atoms)] if products else []
        if products and heavy_atoms(products[0]) < 3:
            products = []
        elif whole and any("+" in p or "-" in p for p in products + [whole]):
            products.append(whole)
        n = {"same_reactants_and_product": 0, "same_reactants": 0, "same_product": 0}
        for ord_id, product, y, t, s in index.get(tuple(reactants), []):
            match = "same_reactants_and_product" if product in products else "same_reactants"
            db.link("step", step_id, "ord", ord_id, match, {"yield_pct": y, "temp_c": t, "source": s,
                                                             "product": product})
            n[match] += 1
        for ord_id, rtext, product, y, t, s in by_product(ord_con, products, limit):
            if sorted(set(rtext.split("."))) != reactants:
                db.link("step", step_id, "ord", ord_id, "same_product", {"yield_pct": y, "temp_c": t, "source": s,
                                                                          "reactants": rtext})
                n["same_product"] += 1
        if n["same_reactants_and_product"]:
            db.validate(step_id, "ord_product", "consistent",
                        f"ORD: {n['same_reactants_and_product']} record(s) with these reactants giving this product",
                        "auto:ord_link")
        elif n["same_reactants"]:
            db.validate(step_id, "ord_product", "reference",
                        f"ORD: {n['same_reactants']} record(s) with these reactants, other recorded product",
                        "auto:ord_link")
        summary[f"{src} (step {step_id})"] = {"reactants": reactants, "products": products, **n}
    db.commit()
    ord_con.close()
    return summary


def main(argv=None):
    ap = argparse.ArgumentParser(description="link calculated steps to ORD reactions")
    ap.add_argument("--db", default=os.environ.get("OSP_CALCDB", "osp-calcdb.sqlite"))
    ap.add_argument("--ord", required=True, help="ord_reactions.sqlite (docs/REACTION-DB.md)")
    ap.add_argument("--limit", type=int, default=50, help="links per step and match type")
    a = ap.parse_args(argv)
    db = calcdb.CalcDB(a.db)
    for src, s in link_all(db, a.ord, a.limit).items():
        print(f"{src}: {s['same_reactants_and_product']} same reactants+product, {s['same_reactants']} same "
              f"reactants, {s['same_product']} same product | {'.'.join(s['reactants'])} >> {'.'.join(s['products'])}")
    db.close()


if __name__ == "__main__":
    main()
