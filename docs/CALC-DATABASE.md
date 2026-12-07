# Calculation database (OSP-CALCDB-01, -02)

One database of verified calculation results, so a calculation that was
already done under the same conditions is not repeated, and so the results
serve later method refinements, model training, review and OSP's learning
parts. Code: `tools/calcdb/`. It sits beside the results store
([RESULTS-STORE.md](RESULTS-STORE.md)): the store indexes runs and
corrections for calibration; this database holds every structure and
calculation in reusable form.

## What it holds

| Table | Contents |
|---|---|
| `molecules` | A species: InChIKey (from RDKit bond perception) or, when bond orders cannot be assigned, a connectivity hash; SMILES, formula, charge, multiplicity |
| `structures` | One exact geometry (minimum, complex, transition state, IRC endpoint, explicit-solvent cluster); key = hash of symbols, coordinates rounded to 10⁻⁵ Å, charge and multiplicity |
| `specifications` | Everything that changes a number: program and version, method, basis, dispersion, density fitting and auxiliary basis, grid, convergence, solvent model and parameters; `complete` says whether all of these are known |
| `calculations` | One result per structure, specification and driver (energy, properties, optimisation, TS optimisation, Hessian): energy, RRHO free-energy correction, frequencies, Mayer orders, dipole, frontier orbitals; provenance (source file and SHA-256, contributor, OSP commit, hardware) and a quarantine flag |
| `elementary_steps`, `step_members` | A transition state with its reactants, complexes and IRC endpoints; reaction key (reactant keys ≫ product keys, bonds formed and broken), template, verified flag |
| `step_barriers` | Barriers as a workflow reported them, including composite levels (single points on fixed geometries, cluster-continuum corrections) |
| `measurements` | Measured values with their fixed calibration / held-out role, linked to the step they test |
| `external_links` | Links to records in other databases (ORD now; QCArchive and others later) |
| `calculation_runs` | Every run of a calculation; the calculation row holds the median and a confidence |
| `validations` | Experimental evidence per elementary step (direct or indirect), with reference and recorder |

`schema.sql` runs unchanged on SQLite (one site, development, tests) and
PostgreSQL (the shared server). `schema_pg_extras.sql` adds RDKit cartridge
columns and indexes for substructure and similarity search on PostgreSQL;
it has not yet been run against a server.

## Reuse

- **Exact:** `CalcDB.lookup_exact(symbols, coords, charge, multiplicity, spec)` returns the stored
  result when geometry, charge, multiplicity and specification match. Only
  complete specifications give exact hits, and quarantined results are not
  returned unless asked for. CLI: `calcdb.py lookup structure.xyz --method … --basis … --solvent-model … --program … --version …`.
- **Near:** `CalcDB.near(...)` lists stored structures of the same species,
  closest first (RMSD after alignment), with their calculations: starting
  geometries and frequencies for a new search. `calcdb.py steps --template …`
  lists elementary steps with the same reaction template.

## Confidence from repeated calculations

Every run of a calculation is kept in `calculation_runs`. When the same
structure, specification and driver arrive again from another source (a
rerun, another machine, another group), the calculation row keeps the
median energy and gets a confidence:

| Confidence | Meaning | Effect |
|---|---|---|
| `single` | One run | Normal; quarantine as set by its source |
| `reproduced` | Two or more runs within 4×10⁻⁵ Eh (0.1 kJ/mol) | Agreement from another contributor or machine clears quarantine |
| `discrepant` | Runs differ by more than that | Back in quarantine and never returned as an exact hit until reviewed; the spread is stored |

Identical inputs normally agree to 10⁻⁸ Eh or better (a GPU test
matched the CPU to 10⁻¹² Eh), so a discrepancy points at a real difference:
a program version, an unrecorded setting or a failed job. Loading the same
file twice is not a replicate.

## Experimental validation of transition states and mechanisms

Evidence is recorded per elementary step in `validations`, with a DOI or
citation and who recorded it.

| Evidence | Kind | Recorded |
|---|---|---|
| Kinetic isotope effect, observed or trapped intermediate, stereochemical outcome, isotope labelling | Direct: tests the transition state or intermediate itself | By a reviewer: `calcdb.py validate STEP kie supports --reference DOI --by NAME` |
| Measured barrier | Indirect | Automatically for steps with a linked measurement: consistent within 8 kJ/mol (`validate-barriers`, tolerance adjustable), at the M06-2X/def2-TZVPD refinement when present |
| ORD product | Indirect | Automatically by `ord_link.py`: recorded experiments with these reactants giving this product |
| Textbook mechanism class | Indirect | Automatically from the cited expectations in `mechscan/refs.py` (concerted or stepwise) against the computed verdict |

Each step then has a validation level, strongest evidence first:
`contradicted` (direct evidence against) > `experimentally_supported`
(direct evidence for) > `questioned` (indirect evidence against) >
`consistent_with_experiment` > `computed_verified` (one imaginary mode, IRC
connects) > `computed_unverified`. Agreement with a measured barrier or a
product is consistent with a transition state, not proof of it; only direct
evidence raises a step to `experimentally_supported`.

## Loading results

```bash
export OSP_CALCDB=~/mechruns/osp-calcdb.sqlite
python tools/calcdb/ingest_mechscan.py ~/mechruns/bench_m2 --store ~/mechruns/osp-results.sqlite
python tools/calcdb/calcdb.py stats
```

`ingest_mechscan.py` reads a mechanism-scan directory: xTB reactants,
transition states and IRC sides (`refine/`), DFT single points at the xTB
geometries (`sens/`, `dft/`), DFT-optimised reactants, complexes,
transition states and IRC endpoints (`dft_ts*/`), the basis/functional
barriers (`optsens.json`) and explicit-solvent clusters (`cluster/`). It is
idempotent. Runs made before this database did not record program versions,
grids or convergence settings, so their specifications are incomplete: they
are reference data and starting points, never exact hits. They come from
OSP's own verified pipeline and are not quarantined. Contributed results
enter only through the shared repository's checks (`tools/results/contrib.py`).

First load (2026-12-06, the stage 1 benchmark directories): 38 reactions,
76 species, 297 structures (62 transition states), 84 specifications,
1,459 calculations from 1,586 runs, 62 elementary steps, 256 reported
barriers, 110 measured values.

- Confidence: 53 calculations were present in two files (the same structure
  and level written by two workflows) and agree to within 6×10⁻⁷ Eh
  (`reproduced`). One is `discrepant`: an SMD(DMF) wB97X-D3BJ energy of the
  same xTB geometry differs by 24.7 kJ/mol between the `wil_et` and `wilk_et`
  runs; it is quarantined until the cause is found.
- Validation: 18 steps `consistent_with_experiment` (measured barriers within
  8 kJ/mol, textbook mechanism classes), 6 `questioned` (three measured
  barriers off by 9–13 kJ/mol in benzene and chloroform; three steps whose
  computed mechanism class differs from the textbook: `amide_bz`, `snar_p`),
  31 `computed_verified`, 7 `computed_unverified`. No step has direct
  experimental evidence yet.
- ORD: 21 links. None of these textbook model reactions appears in ORD with
  exactly the same reactants (ORD is mostly patents); the links are records
  making the same main product from other reactants (N-methylbenzamide,
  phenetole, anisole, N,N-dimethylaniline).

## Working with other databases

| Database | What OSP does with it | How |
|---|---|---|
| **Open Reaction Database (ORD)** | Links each calculated step to recorded experiments with the same reactants (and product), with yield, temperature and source. These links feed the ORD checks: the barrier cap from reported conditions, the product and site check, and uncertainty against yield | `ord_link.py --ord ord_reactions.sqlite` (the database OSP ships, [REACTION-DB.md](REACTION-DB.md)); match types `same_reactants_and_product`, `same_reactants`, `same_product`. Only the link and a few fields are stored; ORD stays the source (CC BY-SA 4.0). ORD's schema describes experiments, so computed results are linked to it rather than deposited in it. Reaction times and concentrations for the barrier cap come from the snapshot (`tools/results/ord_conditions.py`) |
| **QCArchive (MolSSI)** | Exchange of single-molecule results in its standard format | `calcdb.py export-qcschema CALC_ID` writes a QCSchema `AtomicResult`. A QCArchive record id can be stored in `external_links`. Depositing datasets on a QCArchive server is by arrangement with its operators |
| **Versioned public snapshots** | A citable copy of each frozen release of the database | Export the SQLite file and a manifest of hashes per release; deposit with a DOI service. To decide when the shared repository opens |

Rules carried over from the learning plan: held-out and prospective
measurements never enter a training export; each export records its license
and excludes results produced with UMA; every prediction records the
database snapshot it used.

## Tests

`cd tools/calcdb && python -m unittest test_calcdb` (15 tests; 3 need RDKit).
