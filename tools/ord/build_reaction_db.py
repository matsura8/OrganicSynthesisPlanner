#!/usr/bin/env python3
# Organic Synthesis Planner - build the searchable ORD reaction database
# (OSP-RXN-01).
# SPDX-License-Identifier: Apache-2.0
#
# Reads the pinned Open Reaction Database snapshot (Parquet files of ORD
# Reaction protocol buffers) and writes one SQLite file:
#
#   reactions          one row per distinct reaction (reactants>>main product),
#                      canonical SMILES, agents, best yield, temperature,
#                      provenance, record count, and four 64-bit functional-
#                      group masks: groups in the contributing reactants
#                      (fg_r), in the main product (fg_p), formed (fg_gain) and
#                      consumed (fg_loss).
#   transformations    every (fg_gain, fg_loss) pair with reaction count,
#                      yield statistics and the best-yielding example ids.
#   functional_groups  bit -> name/label/SMARTS (the app reads these, so
#                      builder and app always agree).
#   datasets, meta     provenance, license (CC BY-SA 4.0), build facts.
#   molecules          per canonical SMILES: reactions using it as a reactant
#                      and making it as the product (add_molecule_index.py).
#
# Run with the isolated ORD reader environment (ord-schema, PyArrow, RDKit):
#   ~/ord-venv/bin/python tools/ord/build_reaction_db.py \
#       --snapshot /path/to/ord-snapshot --out <file.sqlite>
#
# Reactant/agent split: for atom-mapped reaction SMILES a molecule is a
# reactant when any of its mapped atoms reaches the product; otherwise the ORD
# reaction_role decides (REACTANT vs REAGENT/SOLVENT/CATALYST/...).
# Functional-group change: per group, matches in the main product vs the sum
# over contributing reactants; more in the product -> formed, fewer -> consumed.

import argparse
import datetime
import hashlib
import json
import multiprocessing as mp
import os
import sqlite3
import sys
import time

FG_VERSION = "osp-fg-v1"

# (name, label, SMARTS). At most 64 entries: the bit is the list index.
FUNCTIONAL_GROUPS = [
    ("alkene", "alkene", "[CX3;!a]=[CX3;!a]"),
    ("alkyne", "alkyne", "[CX2]#[CX2]"),
    ("arene", "aromatic ring", "c1ccccc1"),
    ("heteroarene", "heteroaromatic ring", "[n,o,s;a]"),
    ("arene_nh", "aromatic N-H (pyrrole/indole)", "[nH]"),
    ("alcohol", "alcohol", "[CX4][OX2H]"),
    ("phenol", "phenol", "c[OX2H]"),
    ("ether", "ether", "[OX2;!R]([#6;!$(C=[O,S,N])])[#6;!$(C=[O,S,N])]"),
    ("cyclic_ether", "cyclic ether", "[OX2;R;!a]([#6;!$(C=[O,S,N])])[#6;!$(C=[O,S,N])]"),
    ("epoxide", "epoxide", "C1OC1"),
    ("acetal", "acetal/ketal", "[CX4]([OX2][#6])[OX2][#6]"),
    ("aldehyde", "aldehyde", "[CX3H1](=O)[#6,#1]"),
    ("ketone", "ketone", "[#6][CX3](=O)[#6]"),
    ("carboxylic_acid", "carboxylic acid", "[CX3](=O)[OX2H1]"),
    ("carboxylate", "carboxylate salt", "[CX3](=O)[O-]"),
    ("ester", "ester", "[#6][CX3](=O)[OX2H0][#6]"),
    ("acyl_halide", "acyl halide", "[CX3](=O)[F,Cl,Br,I]"),
    ("anhydride", "anhydride", "[CX3](=O)[OX2][CX3](=O)"),
    ("amide", "amide", "[NX3][CX3](=[OX1])[#6]"),
    ("urea", "urea", "[NX3][CX3](=O)[NX3]"),
    ("carbamate", "carbamate", "[NX3][CX3](=O)[OX2][#6]"),
    ("boc", "Boc group", "CC(C)(C)OC(=O)[NX3]"),
    ("cbz", "Cbz group", "[CH2](c1ccccc1)OC(=O)[NX3]"),
    ("primary_amine", "primary amine", "[NX3;H2;!$(NC=[O,S,N]);!$(Na)][CX4]"),
    ("secondary_amine", "secondary amine", "[NX3;H1;!$(NC=[O,S,N]);!$(N-a);!$(N-[SX4])]([CX4])[CX4]"),
    ("tertiary_amine", "tertiary amine", "[NX3;H0;!$(NC=[O,S,N]);!$(N-a);!$(N-[SX4]);!$(N~[!#6])]([CX4])([CX4])[CX4]"),
    ("aniline", "aniline / aryl amine", "c[NX3;!$(NC=[O,S,N]);!$(N-[SX4]);!$(N=*);!$([N+])]"),
    ("ammonium", "ammonium", "[NX4+]"),
    ("imine", "imine", "[CX3]=[NX2;!$(N-O);!a]"),
    ("oxime", "oxime", "[CX3]=[NX2][OX2H]"),
    ("hydrazine", "hydrazine/hydrazide", "[NX3][NX3]"),
    ("azide", "azide", "[$(N=[N+]=[N-]),$(N=N=N),$([N-][N+]#N)]"),
    ("nitrile", "nitrile", "[CX2]#[NX1]"),
    ("isocyanate", "isocyanate", "N=C=O"),
    ("nitro", "nitro", "[$([NX3](=O)=O),$([NX3+](=O)[O-])]"),
    ("sulfonamide", "sulfonamide", "[SX4](=O)(=O)[NX3]"),
    ("sulfonyl_halide", "sulfonyl halide", "[SX4](=O)(=O)[F,Cl,Br,I]"),
    ("sulfonate_ester", "sulfonate ester (OTs/OMs/OTf)", "[SX4](=O)(=O)[OX2][#6]"),
    ("sulfone", "sulfone", "[#6][SX4](=O)(=O)[#6]"),
    ("sulfoxide", "sulfoxide", "[#6][SX3](=O)[#6]"),
    ("thiol", "thiol", "[SX2H]"),
    ("thioether", "thioether", "[#6][SX2;!a][#6]"),
    ("alkyl_fluoride", "alkyl fluoride", "[CX4]F"),
    ("alkyl_chloride", "alkyl chloride", "[CX4]Cl"),
    ("alkyl_bromide", "alkyl bromide", "[CX4]Br"),
    ("alkyl_iodide", "alkyl iodide", "[CX4]I"),
    ("aryl_fluoride", "aryl fluoride", "cF"),
    ("aryl_chloride", "aryl chloride", "cCl"),
    ("aryl_bromide", "aryl bromide", "cBr"),
    ("aryl_iodide", "aryl iodide", "cI"),
    ("vinyl_halide", "vinyl halide", "[CX3;!a]=[CX3;!a][Cl,Br,I]"),
    ("triflate", "triflate", "OS(=O)(=O)C(F)(F)F"),
    ("boronic", "boronic acid/ester", "[BX3]([OX2])[OX2]"),
    ("silyl_ether", "silyl ether", "[Si][OX2][#6]"),
    ("phosphorus_ester", "phosphate/phosphonate", "[PX4](=O)([OX2])"),
    ("trifluoromethyl", "trifluoromethyl", "C(F)(F)F"),
    ("organometallic", "organometallic (Mg/Li/Zn/Sn/Cu)", "[Mg,Li,Zn,Sn,Cu]~[#6]"),
    ("lactam", "lactam", "[NX3;R][CX3;R](=O)"),
    ("lactone", "lactone", "[OX2;R][CX3;R](=O)"),
    ("thioamide", "thioamide/thiourea", "[NX3][CX3]=[SX1]"),
    ("biaryl", "biaryl (aryl-aryl bond)", "a-!@a"),
]
assert len(FUNCTIONAL_GROUPS) <= 64

_rdkit = None
_patterns = None
_cache = {}


def _init_worker():
    global _rdkit, _patterns
    from rdkit import Chem, RDLogger
    RDLogger.DisableLog("rdApp.*")
    _rdkit = Chem
    _patterns = []
    for name, _label, smarts in FUNCTIONAL_GROUPS:
        p = Chem.MolFromSmarts(smarts)
        if p is None:
            raise ValueError(f"bad SMARTS for {name}: {smarts}")
        _patterns.append(p)


def _mol_info(smiles):
    """canonical SMILES, heavy atoms, per-group match counts (cached)."""
    hit = _cache.get(smiles)
    if hit is not None:
        return hit
    Chem = _rdkit
    mol = Chem.MolFromSmiles(smiles)
    if mol is None:
        info = None
    else:
        for a in mol.GetAtoms():
            a.SetAtomMapNum(0)
        counts = [len(mol.GetSubstructMatches(p, maxMatches=64)) for p in _patterns]
        info = (Chem.MolToSmiles(mol), mol.GetNumHeavyAtoms(), counts)
    if len(_cache) < 400000:
        _cache[smiles] = info
    return info


def _signed(mask):
    return mask - (1 << 64) if mask >= (1 << 63) else mask


def _mask(counts):
    m = 0
    for i, c in enumerate(counts):
        if c:
            m |= 1 << i
    return m


def _compound_smiles(component):
    from ord_schema.proto import reaction_pb2
    smiles = name = None
    for ident in component.identifiers:
        t = reaction_pb2.CompoundIdentifier.CompoundIdentifierType.Name(ident.type)
        if t == "SMILES" and ident.value:
            smiles = ident.value
        elif t in ("NAME", "IUPAC_NAME") and ident.value and not name:
            name = ident.value
    return smiles, name


def _temperature_c(rx):
    sp = rx.conditions.temperature.setpoint
    if not rx.conditions.temperature.HasField("setpoint"):
        return None
    from ord_schema.proto import reaction_pb2
    unit = reaction_pb2.Temperature.TemperatureUnit.Name(sp.units)
    v = sp.value
    if unit == "CELSIUS":
        return v
    if unit == "FAHRENHEIT":
        return (v - 32.0) * 5.0 / 9.0
    if unit == "KELVIN":
        return v - 273.15
    return None


def _process(rx, dataset_idx):
    """One ORD Reaction -> row tuple, or None when it has no usable product."""
    from ord_schema.proto import reaction_pb2
    Chem = _rdkit
    role_name = reaction_pb2.ReactionRole.ReactionRoleType.Name

    rxn_smiles = None
    type_name = ""
    for ident in rx.identifiers:
        t = reaction_pb2.ReactionIdentifier.ReactionIdentifierType.Name(ident.type)
        if t in ("REACTION_SMILES", "REACTION_CXSMILES") and ident.value and rxn_smiles is None:
            rxn_smiles = ident.value.split(" ")[0]
        elif (t == "NAME" or "type" in ident.details.lower() or ident.details == "Chemistry") \
                and ident.value and not type_name:
            type_name = ident.value[:120]

    reactant_smiles, agents = [], []
    for inp in rx.inputs.values():
        for comp in inp.components:
            smiles, name = _compound_smiles(comp)
            role = role_name(comp.reaction_role)
            if role == "REACTANT" and smiles:
                reactant_smiles.append(smiles)
            elif role in ("REAGENT", "SOLVENT", "CATALYST", "REACTANT", "UNSPECIFIED"):
                if smiles or name:
                    agents.append(smiles or name)

    # Main product: desired > PRODUCT role > largest; with a YIELD if given.
    best = None
    product_list = []
    for outcome in rx.outcomes:
        for prod in outcome.products:
            smiles, _ = _compound_smiles(prod)
            if not smiles:
                continue
            role = role_name(prod.reaction_role)
            if role not in ("PRODUCT", "UNSPECIFIED"):
                continue
            info = _mol_info(smiles)
            if info is None:
                continue
            y = None
            for m in prod.measurements:
                if reaction_pb2.ProductMeasurement.ProductMeasurementType.Name(m.type) == "YIELD" \
                        and m.HasField("percentage"):
                    v = m.percentage.value
                    if 0.0 <= v <= 100.0:
                        y = v if y is None else max(y, v)
            rank = (1 if prod.is_desired_product else 0, info[1])
            product_list.append(info[0])
            if best is None or rank > best[0]:
                best = (rank, info, y)

    # Mapped reaction SMILES: refine reactants vs agents by atom maps.
    contributing = None
    if rxn_smiles and rxn_smiles.count(">") == 2:
        left, mid, right = rxn_smiles.split(">")
        rmol = Chem.MolFromSmiles(left) if left else None
        pmol = Chem.MolFromSmiles(right) if right else None
        if rmol is not None and pmol is not None:
            pmaps = {a.GetAtomMapNum() for a in pmol.GetAtoms() if a.GetAtomMapNum()}
            frags = Chem.GetMolFrags(rmol, asMols=True, sanitizeFrags=False)
            if pmaps:
                contributing, extra_agents = [], []
                for f in frags:
                    maps = {a.GetAtomMapNum() for a in f.GetAtoms() if a.GetAtomMapNum()}
                    for a in f.GetAtoms():
                        a.SetAtomMapNum(0)
                    smi = Chem.MolToSmiles(f)
                    (contributing if maps & pmaps else extra_agents).append(smi)
                if not contributing:
                    contributing = None
                else:
                    agents = extra_agents + [a for a in agents if a not in extra_agents]
            if best is None and pmol is not None:
                for f in Chem.GetMolFrags(pmol, asMols=True, sanitizeFrags=False):
                    for a in f.GetAtoms():
                        a.SetAtomMapNum(0)
                    info = _mol_info(Chem.MolToSmiles(f))
                    if info and (best is None or info[1] > best[0][1]):
                        best = ((0, info[1]), info, None)
                        product_list.append(info[0])
            if mid:
                for s in mid.split("."):
                    if s and s not in agents:
                        agents.append(s)
    if best is None:
        return None
    reactants = contributing if contributing is not None else reactant_smiles
    r_infos = [i for i in (_mol_info(s) for s in reactants) if i is not None]
    if not r_infos:
        return None
    _, p_info, yield_pct = best
    r_counts = [0] * len(FUNCTIONAL_GROUPS)
    for i in r_infos:
        for k, c in enumerate(i[2]):
            r_counts[k] += c
    p_counts = p_info[2]
    gain = loss = 0
    for k in range(len(FUNCTIONAL_GROUPS)):
        if p_counts[k] > r_counts[k]:
            gain |= 1 << k
        elif p_counts[k] < r_counts[k]:
            loss |= 1 << k
    r_canon = sorted({i[0] for i in r_infos})
    agent_txt = ".".join(sorted(set(a for a in agents if a)))[:500]
    key_src = ".".join(r_canon) + ">>" + p_info[0]
    rxn_key = hashlib.sha1(key_src.encode()).hexdigest()[:20]
    prov = rx.provenance
    source = prov.patent or prov.doi or prov.publication_url or ""
    return (rxn_key, ".".join(r_canon), agent_txt, p_info[0],
            ".".join(sorted(set(product_list)))[:500], yield_pct, _temperature_c(rx),
            type_name, dataset_idx, rx.reaction_id, source[:200],
            _signed(_mask(r_counts)), _signed(_mask(p_counts)), _signed(gain), _signed(loss))


def _task(args):
    path, dataset_idx, rg_start, rg_end, staging = args
    import pyarrow.parquet as pq
    from ord_schema.proto import reaction_pb2
    f = pq.ParquetFile(path)
    rows, seen, kept = [], 0, 0
    for rg in range(rg_start, rg_end):
        table = f.read_row_group(rg, columns=["reaction"])
        for blob in table.column("reaction").to_pylist():
            seen += 1
            rx = reaction_pb2.Reaction()
            try:
                rx.ParseFromString(blob)
                row = _process(rx, dataset_idx)
            except Exception:
                row = None
            if row is not None:
                rows.append(row)
    con = sqlite3.connect(staging)
    con.execute("CREATE TABLE IF NOT EXISTS raw(rxn_key TEXT, reactants TEXT, agents TEXT, product TEXT,"
                " products TEXT, yield REAL, temp_c REAL, type_name TEXT, dataset INTEGER, ord_id TEXT,"
                " source TEXT, fg_r INTEGER, fg_p INTEGER, fg_gain INTEGER, fg_loss INTEGER)")
    con.executemany("INSERT INTO raw VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)", rows)
    con.commit()
    con.close()
    return seen, len(rows)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--snapshot", default="/path/to/ord-snapshot")
    ap.add_argument("--out", required=True)
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 2) - 4))
    ap.add_argument("--limit-files", type=int, default=0, help="test mode: only the N smallest files")
    ap.add_argument("--rowgroups-per-task", type=int, default=16)
    a = ap.parse_args()

    snapshot = json.load(open(os.path.join(a.snapshot, "SNAPSHOT.json")))
    datasets = [json.loads(l) for l in open(os.path.join(a.snapshot, "DATASETS.jsonl")) if l.strip()]
    datasets.sort(key=lambda d: d["dataset_id"])
    if a.limit_files:
        datasets = sorted(datasets, key=lambda d: d["records"])[: a.limit_files]

    out_dir = os.path.dirname(os.path.abspath(a.out)) or "."
    staging_dir = os.path.join(out_dir, "staging-" + str(os.getpid()))
    os.makedirs(staging_dir, exist_ok=True)
    import pyarrow.parquet as pq
    tasks = []
    for idx, d in enumerate(datasets):
        path = os.path.join(a.snapshot, "snapshot", d["path"])
        n_rg = pq.ParquetFile(path).num_row_groups
        for start in range(0, n_rg, a.rowgroups_per_task):
            tasks.append((path, idx, start, min(n_rg, start + a.rowgroups_per_task),
                          os.path.join(staging_dir, f"part-{len(tasks):05d}.sqlite")))
    t0 = time.time()
    seen = kept = 0
    with mp.Pool(a.workers, initializer=_init_worker) as pool:
        for i, (s, k) in enumerate(pool.imap_unordered(_task, tasks)):
            seen += s
            kept += k
            if i % 20 == 0:
                print(f"[{time.time()-t0:7.0f}s] {i+1}/{len(tasks)} tasks, {seen} records, {kept} usable",
                      flush=True)
    print(f"decoded {seen} records, {kept} usable, in {time.time()-t0:.0f}s", flush=True)

    if os.path.exists(a.out):
        os.remove(a.out)
    con = sqlite3.connect(a.out)
    con.execute("PRAGMA journal_mode=OFF")
    con.execute("PRAGMA synchronous=OFF")
    con.execute("PRAGMA temp_store=FILE")
    con.execute("CREATE TABLE raw(rxn_key TEXT, reactants TEXT, agents TEXT, product TEXT, products TEXT,"
                " yield REAL, temp_c REAL, type_name TEXT, dataset INTEGER, ord_id TEXT, source TEXT,"
                " fg_r INTEGER, fg_p INTEGER, fg_gain INTEGER, fg_loss INTEGER)")
    for t in tasks:
        con.execute("ATTACH ? AS part", (t[4],))
        con.execute("INSERT INTO raw SELECT * FROM part.raw")
        con.commit()
        con.execute("DETACH part")
    print("merged staging parts", flush=True)
    # Distinct reactions: keep the best-yield record, count every record.
    con.executescript("""
    CREATE TABLE reactions(
      id INTEGER PRIMARY KEY, rxn_key TEXT NOT NULL UNIQUE, reactants TEXT NOT NULL, agents TEXT,
      product TEXT NOT NULL, products TEXT, yield REAL, temp_c REAL, type_name TEXT,
      dataset INTEGER, ord_id TEXT, source TEXT, n_records INTEGER NOT NULL,
      fg_r INTEGER NOT NULL, fg_p INTEGER NOT NULL, fg_gain INTEGER NOT NULL, fg_loss INTEGER NOT NULL);
    INSERT INTO reactions(rxn_key, reactants, agents, product, products, yield, temp_c, type_name, dataset,
                          ord_id, source, n_records, fg_r, fg_p, fg_gain, fg_loss)
    SELECT rxn_key, reactants, agents, product, products, best_yield, temp_c, type_name, dataset, ord_id,
           source, n, fg_r, fg_p, fg_gain, fg_loss FROM (
      SELECT *, MAX(yield) OVER w AS best_yield, COUNT(*) OVER w AS n,
             ROW_NUMBER() OVER (PARTITION BY rxn_key ORDER BY yield IS NULL, yield DESC, ord_id) AS rn
      FROM raw WINDOW w AS (PARTITION BY rxn_key))
    WHERE rn = 1 ORDER BY fg_gain, fg_loss, yield IS NULL, yield DESC;
    DROP TABLE raw;
    CREATE INDEX idx_reactions_product ON reactions(product);
    CREATE INDEX idx_reactions_change ON reactions(fg_gain, fg_loss);
    """)
    print("distinct reactions table built", flush=True)
    # Transformations: one row per (fg_gain, fg_loss) with yield statistics.
    con.execute("CREATE TABLE transformations(fg_gain INTEGER NOT NULL, fg_loss INTEGER NOT NULL,"
                " n_reactions INTEGER NOT NULL, n_records INTEGER NOT NULL, n_with_yield INTEGER NOT NULL,"
                " median_yield REAL, best_yield REAL, example_ids TEXT NOT NULL,"
                " PRIMARY KEY(fg_gain, fg_loss)) WITHOUT ROWID")
    cur = con.execute("SELECT fg_gain, fg_loss, id, yield, n_records FROM reactions"
                      " ORDER BY fg_gain, fg_loss, yield IS NULL, yield DESC")
    batch, group = [], None

    def flush(g):
        ids, yields, nrec = g[2], g[3], g[4]
        ys = sorted(yields)
        med = None
        if ys:
            m = len(ys) // 2
            med = ys[m] if len(ys) % 2 else (ys[m - 1] + ys[m]) / 2.0
        batch.append((g[0], g[1], len(ids), nrec, len(ys), med, ys[-1] if ys else None,
                      ",".join(str(i) for i in ids[:25])))

    for fg_gain, fg_loss, rid, y, n in cur:
        if group is None or group[0] != fg_gain or group[1] != fg_loss:
            if group is not None:
                flush(group)
            group = [fg_gain, fg_loss, [], [], 0]
        group[2].append(rid)
        if y is not None:
            group[3].append(y)
        group[4] += n
        if len(batch) >= 50000:
            con.executemany("INSERT INTO transformations VALUES (?,?,?,?,?,?,?,?)", batch)
            batch.clear()
    if group is not None:
        flush(group)
    con.executemany("INSERT INTO transformations VALUES (?,?,?,?,?,?,?,?)", batch)
    con.execute("CREATE INDEX idx_transformations_gain ON transformations(fg_gain)")

    con.execute("CREATE TABLE functional_groups(bit INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE,"
                " label TEXT NOT NULL, smarts TEXT NOT NULL)")
    con.executemany("INSERT INTO functional_groups VALUES (?,?,?,?)",
                    [(i, n, l, s) for i, (n, l, s) in enumerate(FUNCTIONAL_GROUPS)])
    con.execute("CREATE TABLE datasets(id INTEGER PRIMARY KEY, dataset_id TEXT, name TEXT, records INTEGER)")
    con.executemany("INSERT INTO datasets VALUES (?,?,?,?)",
                    [(i, d["dataset_id"], d["name"], d["records"]) for i, d in enumerate(datasets)])
    n_reactions = con.execute("SELECT COUNT(*) FROM reactions").fetchone()[0]
    n_trans = con.execute("SELECT COUNT(*) FROM transformations").fetchone()[0]
    import rdkit
    meta = {
        "schema": "osp-reaction-db-v1", "fg_version": FG_VERSION,
        "source": snapshot.get("repository", ""), "hugging_face_revision": snapshot.get("hugging_face_revision", ""),
        "github_revision": snapshot.get("github_revision", ""), "license": snapshot.get("license", "CC BY-SA 4.0"),
        "attribution": "Open Reaction Database contributors (CC BY-SA 4.0); derived index by OrganicSynthesisPlanner",
        "records_decoded": str(seen), "records_usable": str(kept), "reactions": str(n_reactions),
        "transformations": str(n_trans), "rdkit": rdkit.__version__,
        "built_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
    }
    con.execute("CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT)")
    con.executemany("INSERT INTO meta VALUES (?,?)", meta.items())
    con.commit()
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from add_molecule_index import add_molecule_index
    meta["molecules"] = str(add_molecule_index(con))
    print("molecule index built", flush=True)
    con.execute("ANALYZE")
    con.execute("VACUUM")
    con.close()
    for t in tasks:
        try:
            os.remove(t[4])
        except OSError:
            pass
    try:
        os.rmdir(staging_dir)
    except OSError:
        pass
    print(json.dumps(meta, indent=1))
    print(f"done in {time.time()-t0:.0f}s -> {a.out} ({os.path.getsize(a.out)/1e6:.0f} MB)")


if __name__ == "__main__":
    sys.exit(main())
