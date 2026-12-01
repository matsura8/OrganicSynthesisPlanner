# Judging reactions from computed descriptors (OSP-RXN-02)

**Question.** Given the reactants of a known reaction class (for example an
acid and an amine for amide coupling), can quantum-chemical calculations tell
whether the reaction will give a **high yield**? And, when several reaction
classes could apply to the same starting materials, can they rank which one is
most likely to work?

**Source examples.** The ORD reaction database that OSP already ships
(`ord_reactions.sqlite`, built from the ORD snapshot on the knowledge drive,
see [REACTION-DB.md](REACTION-DB.md)). Each distinct reaction carries its best
reported yield. Most records come from patents, so yields are biased upward:
failed reactions are rarely reported.

## Method

1. **Choose reaction classes.** Use classes with thousands of yield-labelled
   examples and one clear reacting site in each reactant:

   | Class | Reactants | Product | Leaving fragment |
   |---|---|---|---|
   | `amide` | carboxylic acid + primary amine | amide | H2O |
   | `suzuki` | aryl bromide + boronic acid | biaryl | B(OH)2Br |
   | `snar_cn` | aryl chloride + secondary amine | aryl amine | HCl |
   | `williamson` | alkyl bromide + phenol | aryl ether | HBr |
   | `n_alkyl` | alkyl bromide + secondary amine | tertiary amine | HBr |

2. **Sample examples.** For each class, draw reactions with exactly two
   reactants, at most 30 heavy atoms per molecule, and a reported yield. Mix
   the yields as 40 % high (≥ 80 %), 20 % medium and 40 % low (< 50 %). Then
   split by reaction, before any modelling, into:
   - **train** (60 %), used to fit the models;
   - **validation** (20 %), used to compare model versions while iterating
     (in practice repeated 5-fold cross-validation over train + validation,
     because 64 reactions per class proved too noisy);
   - **test** (20 %), the "new reactions", scored once at the end.

3. **Compute each molecule** (cached by canonical SMILES):
   - RDKit 3D structure (ETKDG + MMFF);
   - GFN2-xTB geometry optimisation;
   - GFN2-xTB properties at that geometry: total energy, HOMO, LUMO, dipole,
     Mulliken charges, and Fukui indices f+ / f− per atom.

4. **Descriptors per reaction:**
   - **thermodynamics:** reaction energy ΔE = E(product) + E(leaving fragment)
     − ΣE(reactants);
   - **frontier orbitals:** nucleophile HOMO, electrophile LUMO and the gap
     between them;
   - **reacting site** (found with the class's SMARTS): partial charge and
     Fukui index at the electrophilic carbon and at the nucleophilic atom;
   - **sterics:** heavy-atom neighbours within two bonds of each reacting
     atom, and ortho substituents on aryl electrophiles;
   - **size:** heavy atoms.

5. **Customisable model code.** Each model version is a small Python file in
   `tools/rxnmodel/models/` that defines which descriptors to use and how to
   turn them into a score. The driver fits the version on train and reports it
   on validation. Models emphasise high yield: the target is "high yield
   (≥ 80 %)", and the main metric is how well the score separates high-yield
   reactions from the rest, measured as ROC AUC and precision among the
   top-scored third.

6. **Iterate.** Start with thermodynamics only, then add descriptor groups and
   model forms (logistic regression, gradient boosting) one at a time. Keep a
   change only if it improves validation. Record every version and its scores.

7. **Verify on new reactions.** Score the chosen version once on the untouched
   test set. As a guard against learning nothing at all, compare it with
   models built on molecule size alone and on structure alone, without
   quantum chemistry.

8. **Use in OSP.** Ship the chosen model version with the computed training
   table, so OSP can fit it in seconds at start-up. The command
   `osp_cli --rxn-assess "<reactants>[>><product>]"` lists the reactions the
   molecules can undergo, with the descriptors and the high-yield
   probability of each.

## Results (run of 2026-12-01)

**Data.** 7,220 reactions: 1,500 each for amide coupling, Suzuki and
Williamson, 1,437 for SNAr C–N and 1,283 for N-alkylation (the last two ran
out of usable low-yield examples). 14,321 distinct molecules, all computed
with GFN2-xTB in 26 minutes on 12 cores; none failed. A first pilot with
1,600 reactions showed that 64 validation reactions per class gave AUC
uncertainties near ±0.07, too coarse to choose between versions, so the run
was repeated at this size with cross-validation.

**Iterations** (5-fold cross-validation × 3 over train + validation; mean of
the five classes; AUC uncertainty about ±0.003). "Top third" is the share of
high-yield reactions among the third with the best scores. The no-skill
level is 0.41.

| Version | Descriptors | Model | AUC | Top third |
|---|---|---|---|---|
| v0 | molecule size | logistic | 0.596 | 0.50 |
| b1 | size + rings, rotatable bonds, heteroatoms (no xTB) | logistic | 0.648 | 0.55 |
| c1 | reaction conditions from the ORD record (not computed) | logistic | 0.585 | 0.49 |
| v1 | reaction energy | logistic | 0.507 | 0.40 |
| v2 | + frontier orbitals | logistic | 0.617 | 0.51 |
| v4 | + reacting-site charge/Fukui, sterics, size | logistic | 0.640 | 0.54 |
| v5 | v4 | gradient boosting | 0.676 | 0.57 |
| v6 | + competing sites (Fukui selectivity, rival X–H) | boosting | 0.685 | 0.59 |
| v7 | + structure complexity | boosting | 0.692 | 0.59 |
| v8 | v7, deeper boosting | boosting | 0.688 | 0.59 |
| v9 | v8, one model for all classes | boosting | 0.682 | 0.58 |
| v10 | v8 + dipoles | boosting | 0.686 | 0.59 |
| v11 | v7 | boosting + logistic | 0.699 | 0.60 |
| v12 | + site chemistry (2-heteroaryl boron, aza activation, alkyl halide degree, branching) | boosting + logistic | 0.700 | 0.61 |
| **v13** | v12, v7 boosting settings | boosting + logistic | **0.702** | **0.61** |

What the iterations showed:
- **Reaction energy alone says nothing** (AUC 0.51). All five classes are
  strongly downhill, and the yield is decided elsewhere.
- **Frontier orbitals and the reacting site carry the electronic signal.**
  Non-linear models use it far better than linear ones (v4 → v5).
- **Competing sites matter.** A second nucleophilic or electrophilic site,
  seen in the Fukui indices and in extra N–H/O–H groups, predicts low yields
  (v5 → v6).
- **Size is a strong baseline.** Smaller, simpler molecules report higher
  yields, partly real and partly reporting bias, so every model has to beat
  it.

**Contribution of the calculations.** With the v13 model:
- structure descriptors alone: AUC 0.691;
- xTB descriptors alone: 0.674;
- both together: 0.702.

The calculations add a small but real gain over structure, and most of what
they capture overlaps with structure.

**Verification on new reactions.**

| Check | Size only | Structure only | xTB only | v13 |
|---|---|---|---|---|
| Held-out test split (1,443 reactions, scored once) | 0.605 | 0.696 | 0.680 | **0.711** (top third 0.62 vs 0.42) |
| Cross-validation keeping each patent in one fold | 0.595 | 0.673 | 0.650 | **0.682** (top third 0.58 vs 0.41) |

Test AUC per class for v13: amide 0.74, Suzuki 0.71, SNAr 0.75, Williamson
0.75, N-alkylation 0.61 (the weakest class).

Patents report series of near-identical reactions. A random split puts some
of these near-twins on both sides, which inflates the scores. The
patent-grouped cross-validation is the honest estimate for genuinely new
chemistry: **AUC about 0.68**. For the same reason, a further check on 750
fresh ORD reactions (`verify_new.py`) gave AUC about 0.80 for amide, Suzuki
and Williamson, which is optimistic, since those reactions share patents
with the training table.

**Bottom line.** On new reactions, the computed model ranks high-yield
reactions clearly above chance and above size or structure alone. A
reaction it places in its top third is about 1.4 times as likely as average
to be high-yielding. That is useful for ordering candidate reactions or
routes. It is not a yield prediction, and it cannot replace the reaction
conditions, which this model never sees.

## Using it in OSP

```bash
osp_cli --rxn-assess "BrCc1ccccc1.C1CCNCC1.Oc1ccc(Cl)cc1"
```

The command tries every class template on the given molecules and generates
each product. It computes the new molecules with GFN2-xTB (cached in
`~/.cache/osp/rxnmodel`) and ranks the candidate reactions by the
probability of a yield of 80 % or more. With `>>product`, it scores only
reactions that give that product; `--json` gives machine-readable output.
For the example above:

| Candidate | P(high yield) |
|---|---|
| Williamson ether | 0.68 |
| N-alkylation | 0.62 |
| SNAr on the unactivated, OH-bearing chlorophenol | 0.18 |

**Requirements:**
- xtb (`OSP_XTB`);
- a Python with RDKit, NumPy, SciPy and scikit-learn (`OSP_RXNMODEL_PYTHON`).
  To create one:
  `python3 -m venv rxnmodel-venv && rxnmodel-venv/bin/pip install rdkit numpy scipy scikit-learn`.

On Windows, create the environment from conda-forge instead, because PyPI
may have no RDKit build for the newest Python:
`micromamba create -p C:\osp-deps\rxnmodel-env -c conda-forge python=3.12 rdkit numpy scipy scikit-learn`.
Then point `OSP_RXNMODEL_PYTHON` at its `python.exe`.

The models are fitted at start-up, in seconds, from
`data/rxnmodel/training.json.gz`: every reaction's descriptors and yield
(ORD, CC BY-SA 4.0). No pickled model files are shipped.

## Reproducing and changing the models

All code is in `tools/rxnmodel/`. Model versions are plain Python files in
`models/`: to try an idea, copy one, change `FEATURES`, `transform()` or
`make()`, and run `iterate.py`.

```bash
PY=rxnmodel-venv/bin/python
$PY select_reactions.py --db ord_reactions.sqlite --out DATA/reactions.json --per-class 1500 --seed 23
$PY compute.py --reactions DATA/reactions.json --cache DATA/cache --workers 12
# or divide the xtb work across the OSP runner pool (OSP-COMPUTE-09; 2.5x faster in tests):
$PY compute.py --reactions DATA/reactions.json --cache DATA/cache --pool <coordinator>:7411 --osp-cli osp_cli
$PY iterate.py --data DATA --cv 5 v0_size v13_chem_v7gbm             # compare versions
$PY iterate.py --data DATA --cv 5 --group-db ord_reactions.sqlite v13_chem_v7gbm  # patent-grouped
$PY iterate.py --data DATA --final v13_chem_v7gbm                    # test split, once
$PY export_table.py --data DATA --out ../../data/rxnmodel/training.json.gz
```

Next steps that would likely help, in order of expected value:
- descriptors computed in implicit solvent (ALPB), averaged over several
  conformers;
- activation barriers for one or two classes, from a transition-state
  search with xTB;
- more classes;
- keeping the reaction conditions as a separate input, for when they are
  known.
