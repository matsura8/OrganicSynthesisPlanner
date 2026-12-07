# Results store and learning loop (OSP-LEARN-01 to 04)

OSP keeps mechanism results as JSON files in each run's folder
(`dft_ts*/dft_ts.json`, `optsens.json`, `cluster/cluster.json`, `dft/dft.json`).
`tools/results/store.py` indexes them in one SQLite file together with the
measured barriers they are compared with and the corrections fitted from them.
The JSON files stay the record; the store can be rebuilt from them at any time.

## Using it

```bash
export OSP_RESULTS_DB=~/mechruns/osp-results.sqlite
python tools/results/store.py ingest ~/mechruns/bench_m2
python tools/results/store.py import-refs                     # Abraham, Mancini/Nudelman sets
python tools/results/store.py import-csv osp-calibration-dG-2026-12-06.csv
python tools/results/store.py stats                           # error per level and family
python tools/results/store.py fit --level m06-2x/tzvpd --version stage1-v1
python tools/results/store.py report --level m06-2x/tzvpd --version stage1-v1
python tools/results/store.py freeze stage1-v1                # before scoring M3
python tools/results/store.py similar snarpip_benzene         # verified TSs to reuse
```

With `OSP_RESULTS_DB` set, `optsens.py` and `cluster.py` add each finished
reaction to the store as they go (`tools/mechscan/store_hook.py`). Without it
they behave as before. A store error is printed and never stops a run.
`ingest` is idempotent: a file is read again only when its content changed.

## Tables

| Table | Holds |
|---|---|
| `runs` | One row per reaction, step, kind and level: barrier, verified flag, where it ran, source file and its SHA-1 |
| `ts_geometries` | Verified DFT transition states with a reaction template (class + element pairs of the bonds formed and broken) |
| `measured` | Measured ΔG‡ with a fixed role: `calibration`, `heldout_within`, `heldout_family`, `outcome_only` or `control` |
| `corrections` | Versioned correction models, the hash of the rows each was fitted on, and a frozen flag |

## Learning parts

| Part | Status | What it does |
|---|---|---|
| OSP-LEARN-01 results store and recalibration | Built | Offset (computed − measured) per family and solvent class (low ε < 5, mid 5–15, high > 15), shrunk toward the family and global means (pseudo-count 2). Reports plain and corrected barriers side by side, leave-one-out error and coverage: family + solvent class, family only, or global only for an uncalibrated family |
| OSP-LEARN-02 structure reuse | Data side built | `similar` lists verified transition states with the same template. Seeding new searches from them is the next step (stage 3) |
| OSP-LEARN-03 DeePEST-OS fine-tuning | Planned | Trains on `ts_geometries` and verified points; local GPUs only, outside the ACCESS allocation |
| OSP-LEARN-04 learned method selection | Data side built | `stats` gives error and count per level and family; the selection rule waits for a few hundred runs (stage 6) |

## Verification and contribution modules (`tools/results/`)

| Module | Plan item | What it does |
|---|---|---|
| `store.py select FAMILY SOLVENT` | OSP-LEARN-04 | Cheapest level whose calibration MAE is within tolerance (default 4 kJ/mol) on ≥ 3 points, for the solvent class when it has enough points, else the family; abstains otherwise. Level costs are starting values to be replaced by measured seconds |
| `uncertainty.py` | P3 | Per-barrier sigma from the correction's leave-one-out MAE, coverage, functional spread and conformer spread; Brier score, reliability curve, AUC, accuracy against coverage, and the P3 pass criteria |
| `ordcheck.py` | P2 | Condition cap on the barrier from yield, time, temperature and starting concentration (first or second order, 1 M standard state); one-sided verdict with a margin of max(5 kJ/mol, 2 sigma); predicted product against the ORD main product and product list; reads `ord_reactions.sqlite` |
| `ord_conditions.py` | P2 | Reads temperature, reaction time and limiting-reactant concentration from the ORD snapshot (run in the ORD reader environment). The SQLite database has no times, so records without one are skipped |
| `sizetransfer.py` | Size-transfer test | MAE by heavy-atom bin and signed-error trend per 10 heavy atoms; pass if the largest bin is within 1.5× the calibration MAE and the trend within 2 kJ/mol; otherwise reports the size limit |
| `contrib.py` | OSP-LEARN-05 | Checks a contributed bundle: provenance fields, file hashes, license allow-list, UMA/fairchem exclusion, one imaginary frequency for verified TSs, converged points, atom counts, secrets and personal data, protected paths; flags disagreement with the store. `spot-sample` picks about 1 bundle in 10 for a rerun |
| `spotcheck.py` | OSP-LEARN-05 | Recomputes the reactants and TS of a bundle at its stated level with local PySCF and compares the electronic barrier (default tolerance 1 kJ/mol). Offline, for the isolated CI container |
| `progress.py` | Progress reports | Copies the store to a snapshot (SHA-256 recorded) and writes one Markdown and JSON report with ten sections: calibration error per family and level; blind held-out error with abstention rate; accuracy against cost; solvent spread against measured; molecule shortening; size transfer; ORD checks and uncertainty against yield; prospective set hash; spot-check reproducibility; compute used against estimate, with later stages rescaled from completed ones. Optional inputs are JSON-lines files; the budget file is kept outside the repository. A section without data says so |
| `ci/osp-results-checks.yml` | OSP-LEARN-05 | Workflow template for the shared results repository: hosted checks on every PR; spot checks on one self-hosted runner only after the `spotcheck-approved` label, in a container without network |

First real spot check (men_benzene, wB97X-D3BJ/def2-SVP, CPU): stored 67.0, recomputed 67.0 kJ/mol, 534 s.

Not built yet: seeding new searches from `similar` (needs atom mapping between template and new reaction), DeePEST-OS fine-tuning (OSP-LEARN-03), the product-side yield model inputs (P1), and the shared repository itself.

Tests: `cd tools/results && python -m unittest test_store test_learning test_progress` (30 tests with `test_progress`; one needs RDKit).

## Rules

- Only `calibration` rows enter a fit. Held-out rows are stored and reported, never fitted.
- A measured row's role cannot be changed through the store; change the split file.
- A frozen version cannot be refitted. Each milestone is scored against a frozen version, and refits happen only after scoring.
- Every fit stores the SHA-1 of the (reaction, measured, computed) rows it used.
- Corrected values never replace plain DFT barriers in reports.
- Size transfer (stage 3): fit on calibration molecules, score larger held-out
  molecules by heavy-atom count; a correction that fails is limited to the size
  range it was fitted on.

## Cluster-continuum check (`tools/mechscan/cluster.py`)

Adds 1–3 explicit solvent molecules to a verified transition state and its
separated reactants (greedy placement, best of 12 GFN2-xTB/ALPB relaxations per
molecule with the solute frozen), keeps IEF-PCM around them, and computes

ΔΔE(n) = [E(TS·Sₙ) − E(TS)] − minₐ ([E(el·Sₐ) − E(el)] + [E(nu·Sₙ₋ₐ) − E(nu)])

at M06-2X/def2-TZVP on the pool. Both sides hold n solvent molecules, so the
monomer energies and most concentration and RRHO terms cancel. Not included:
solute relaxation, counterpoise, RRHO of the solvent shell. The corrected
barrier is the M06-2X/def2-TZVPD barrier from `optsens.json` plus ΔΔE(n); the
store files it under level `m06-2x/tzvpd+ccN`.

