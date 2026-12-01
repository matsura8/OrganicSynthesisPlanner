# Searchable ORD reaction database (OSP-RXN-01)

OSP can search the reactions of the pinned Open Reaction Database snapshot
(`open-reaction-database/ord-data`, HF revision `69a17d69…`, **CC BY-SA 4.0**,
see [ORD-SNAPSHOT-READER.md](ORD-SNAPSHOT-READER.md)) by the functional groups
a reaction forms or consumes. The search is tuned for questions like "how do
people make an amide from an acid?" and "which reactions form the groups my
target has?".

## Contents

| | |
|---|---|
| ORD records decoded | 2,429,275 (2,428,968 usable) |
| Distinct reactions (reactants >> main product) | **1,142,381** |
| Reactions with a reported yield | 46 % |
| Distinct functional-group changes ("transformations") | **91,062** |
| File size | 484 MB |
| Build time (multiprocess, 24-core VM) | about 9 minutes |

Most common transformations: ester → carboxylic acid (42,561), carboxylic
acid + primary amine → amide (28,215), Suzuki biaryl coupling (19,514),
nitro → aniline (17,408).

## Building the file

The builder needs the isolated ORD reader venv (ord-schema, PyArrow, RDKit):

```bash
~/ord-venv/bin/python tools/ord/build_reaction_db.py \
    --snapshot /path/to/ord-snapshot \
    --out ~/osp-data/ord_reactions.sqlite
```

`--limit-files N` builds from the first N parquet files only, for quick
checks. The snapshot is read-only, so the output goes outside the knowledge
drive. The reference build lives in `~/osp-data/` on
Linux and in `C:\osp-data\` on Windows.

The repository carries the built file in Git LFS as
`data/ord/ord_reactions.sqlite.tar.zst` (about 120 MB; checksums in
`data/ord/README.md`). After a rebuild, refresh it with:

```bash
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
    -C ~/osp-data -cf - ord_reactions.sqlite \
  | zstd -19 -T0 -o data/ord/ord_reactions.sqlite.tar.zst
```

Clone with `git lfs install` (or run `git lfs pull` afterwards). The build
unpacks the archive into `<build>/share/osp/`, and `cmake --install` installs it
to `share/osp/`. Turn this off with `-DOSP_BUNDLE_REACTION_DB=OFF`. Without
git-lfs the checkout only holds a small pointer file. CMake then reports this
and builds without the database.

How each record is reduced:

1. Reactants and agents are split using atom mapping where available (a
   component that contributes no atoms to the product is an agent),
   otherwise by ORD role.
2. The main product is chosen in this order: desired product, then the
   PRODUCT role, then the largest product.
3. Only YIELD measurements count. The best yield is kept.
4. SMILES are canonicalized with RDKit. Records with the same sorted
   reactants and product are merged into one reaction that keeps the best
   yield and a record count.
5. 61 functional groups (SMARTS, `osp-fg-v1`) are counted in the reactants
   and the product. A group is **formed** when the product has more matches
   than the contributing reactants, and **consumed** when it has fewer. Each
   reaction stores four 64-bit masks: reactant groups, product groups,
   formed and consumed.

Functional groups: alkene, alkyne, aromatic ring, heteroaromatic ring,
aromatic N-H, alcohol, phenol, ether, cyclic ether, epoxide, acetal/ketal,
aldehyde, ketone, carboxylic acid, carboxylate salt, ester, acyl halide,
anhydride, amide, urea, carbamate, Boc, Cbz, primary/secondary/tertiary amine,
aniline, ammonium, imine, oxime, hydrazine/hydrazide, azide, nitrile,
isocyanate, nitro, sulfonamide, sulfonyl halide, sulfonate ester, sulfone,
sulfoxide, thiol, thioether, alkyl F/Cl/Br/I, aryl F/Cl/Br/I, vinyl halide,
triflate, boronic acid/ester, silyl ether, phosphate/phosphonate,
trifluoromethyl, organometallic, lactam, lactone, thioamide/thiourea, biaryl.
The definitions are stored in the file (`functional_groups` table), so the
app always uses the same SMARTS as the builder.

## Schema (`meta.schema = osp-reaction-db-v1`)

* `reactions`: id, rxn_key (unique), reactants, agents, product, products,
  yield, temp_c, type_name, dataset, ord_id, source, n_records, fg_r, fg_p,
  fg_gain, fg_loss. Indexed on `product` and on `(fg_gain, fg_loss)`.
* `transformations`: one row per (fg_gain, fg_loss) pair, with n_reactions,
  n_records, n_with_yield, median_yield, best_yield and example ids.
* `functional_groups`, `datasets`, `meta` (snapshot revision, license, build
  statistics).

## How searches work

SQLite holds the data, but searches do not run as SQL scans. When the file
is opened (`osp::ReactionDb::open`, `src/reactions/`), the masks, yield and
record count of every reaction are loaded into a compact in-memory index of
about 40 bytes per reaction, roughly 45 MB in total. Loading takes about 1 s
on Windows and 2 s on the Linux VM. The GUI loads it in the background at
startup.

* **Functional-group change search**: one linear bit-mask scan over the index
  (formed ⊇ A, consumed ⊇ B, product has C, reactants have D, yield ≥ N),
  then only the rows to display are fetched from SQLite by primary key. The
  scan takes 7–60 ms over 1.14 million reactions.
* **Precedents for a target**: the target's groups are perceived with RDKit
  using the file's SMARTS. Exact product matches come from the indexed
  canonical SMILES column. Transformations whose formed groups are all
  present in the target are then ranked by evidence: log(number of
  reactions) weighted by median yield, plus how many of the target's groups
  they form. Changes that touch many groups at once are penalized, and
  transformations need at least 2 reactions. Examples for a transformation
  prefer products that carry all of the target's groups, as the closest
  precedents.

## Using it

**GUI**: the **Reactions** tab.

* *Precedents for a target* takes a SMILES or the workbench molecule and
  shows exact preparations plus ranked transformations. Click a
  transformation to see example reactions.
* *Search by functional-group change* lets you tick groups formed, groups
  consumed and groups the product must contain, with a minimum yield and a
  sort order.
* Results can be copied as reaction SMILES, or their reactants can be added
  to the workbench.
* *Open database...* chooses a different file. The choice is remembered.

**CLI**:

```bash
osp_cli --rxn-info
osp_cli --rxn-search "+amide -carboxylic_acid yield>=80 limit=20"
osp_cli --rxn-target "COC(=O)c1ccc(N)nc1"
```

Query syntax: `+group` means formed, `-group` consumed, `product:group` and
`reactant:group` mean present, plus `yield>=N`, `limit=N` and `sort=records`.
Groups can be given by name (`carboxylic_acid`) or label.

**Where the file is found**: first `OSP_REACTION_DB`, then
`<exe>/../share/osp/ord_reactions.sqlite` (the installed location), then
`<exe>/ord_reactions.sqlite`. The LFS copy is installed by default. To
install a different build, configure with
`-DOSP_REACTION_DB_FILE=/path/to/ord_reactions.sqlite`.

## Limits

* Precedents are literature reactions, not predictions. A precedent does not
  guarantee that the reaction works on a new substrate.
* Groups are detected with SMARTS, and changes are counted per group type.
  A change that keeps the number of matches the same, for example swapping
  one ester for another, does not show as a change.
* Yields are as reported, and only 46 % of reactions report one.
* Searches are by functional group. Substructure search (fingerprints) and
  using precedents inside multi-step route search are not done yet.

## License

The ORD data is CC BY-SA 4.0. The derived database is a share-alike adaptation:
keep the attribution (shown in the GUI tab and in `meta`) and license any
redistributed copy of the file under CC BY-SA 4.0. The SQLite amalgamation in
`third_party/sqlite3` is public domain.

The yield-labelled reactions also train OSP's computed-descriptor yield
models; see [REACTION-COMPUTE-MODEL.md](REACTION-COMPUTE-MODEL.md).
