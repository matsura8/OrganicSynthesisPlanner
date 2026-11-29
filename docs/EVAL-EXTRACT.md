# Evaluation-extract ingest contract (OSP-CALIB-03)

The C++ contract ingests small pre-reviewed low-risk ORD-derived evidence
extracts linked to the verified manifest pair, plus separately sourced
numerical reference values for barrier/energy error scoring. The core API is
declared in `src/core/osp/eval_extract.hpp` and implemented in
`src/core/eval_extract.cpp`.

## What the contract keeps per record

- Measurement type (closed `MeasurementType`): outcome kinds
  (`product/yield/conversion/selectivity-outcome`), kinetics/thermo kinds
  (`rate-kinetics`, `barrier-from-kinetics`, `reaction-enthalpy`) and
  separately sourced reference kinds (`reaction-energy`,
  `barrier-reference`). There is deliberately no barrier-from-yield kind.
- Assay and conditions (`AssayConditions`): verbatim assay, temperature,
  solvent, concentration, duration and notes; `unknown` is written literally.
- Source and data-use permission (`DataUsePermission`): source key, license,
  per-operation flags (`allow_eval_use` / `allow_train_use` /
  `allow_display` / `allow_redistribute`) and a terms ref. Evaluation use
  must be explicitly permitted.
- Uncertainty (`TriValue<double>` plus note): stated half-width when
  available, else explicit unknown; never zero-filled.
- Provenance: citation, reviewer (ORD extracts), extraction note and, for
  ORD bundles, the pinned `snapshot_digest` / `datasets_digest`.

## Placement and yield-to-energy guards

- ORD bundles accept only `Experimental`, `PatentDerived` or
  `SyntheticFixture` kinds. `ReactionEnergy` and `BarrierReference` belong
  in the numerical set and are rejected in an ORD bundle.
- Numerical sets reject outcome measurements and any suite naming ORD
  (case-insensitive `ord`), keeping the two error inputs disjoint.
- Any energy measurement whose assay (ORD) or method (numerical) mentions
  `yield` (case-insensitive) fails validation: energy must not be inferred
  from yield. Kinetics/thermo ORD values must name `kinetics`, `eyring`,
  `calorimetry` or `thermochemistry`.

## Manifest linkage (metadata only)

`link_extracts_to_manifest` checks the bundle digests against
`ord_snapshot_digest` / `ord_datasets_digest`, resolves every
`dataset_id`/`dataset_path` against the catalog and snapshot inventory, and
requires the pinned `CC BY-SA 4.0` license on both sides. Reaction-record
bytes are never opened; only manifest metadata is read.

## Deduplication, splits and leakage checks

- Canonical keys (`canonical_key`) identify the same underlying observation;
  `deduplicate_*` sorts by `(key, id)`, keeps the first per key and reports
  `DuplicateGroup`s. Order-stable: the same multiset gives the same report.
- `make_*_holdout_split` assigns whole paper, patent-family or scaffold
  groups by FNV-1a hash of `salt|dimension|group`, holding out
  `ceil(N*fraction)` clamped to `[1, N-1]`. Empty-group records stay in
  train with an explicit note.
- `check_*_split_leakage` verifies exact partition coverage, group
  disjointness for the split dimension and recorded-vs-actual heldout
  groups. `check_cross_source_scaffold_overlap` reports scaffolds shared
  between the ORD bundle and the numerical set.

## Fixtures and verification

Tests use synthetic fixtures only
(`make_synthetic_ord_extract_bundle`,
`make_synthetic_numerical_reference_set`): benign ester/amide-style demo
chemistry with illustrative numbers, one duplicate pair per registry, shared
paper/family/scaffold groups and one kinetics-derived barrier. No real ORD
records, no downloads, no network.

Run the test suite with the normal CMake entry points:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

On Linux host, the Linux Release build and CTest are pending supervisor runs.
Windows validation is pending.
