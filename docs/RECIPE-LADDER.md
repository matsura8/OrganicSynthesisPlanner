# Recipe ladder, selector and grouped holdout comparison (OSP-CALIB-05)

Deterministic low-risk comparison of three fixed calculation rungs plus an
interpretable rule-based selector. Core API: declared in
`src/core/osp/recipe_ladder.hpp`, implemented in
`src/core/recipe_ladder.cpp`, exercised by
`tests/test_recipe_ladder.cpp` (offline, deterministic, no engines run).

## Ladder rungs (fixed, versioned)

| Rung | Kind | Recipe id | Engine | Fixed unc. | Cost |
|---|---|---|---|---|---|
| semi | semiempirical | `ladder-xtb-gfn2-v1` | xtb | 8.0 kJ/mol | 1.0 |
| dft | dft | `ladder-cp2k-b3lyp-v1` | cp2k | 4.0 kJ/mol | 10.0 |
| wf | wavefunction | `ladder-psi4-mp2-v1` | psi4 | 2.0 kJ/mol | 100.0 |

- Recipes are derived from the verified typed configs (`xtb_config_recipe`,
  `cp2k_config_recipe`, `psi4_config_recipe`) and must pass
  `validate_recipe`. All rungs are gas-phase CPU-only single points.
- Uncertainties and costs are fixed illustrative labels, not fitted values.
  Per-case engine-stated uncertainties travel on computed values.
- Applicability domains (explicit, closed): semi and wf cover charge
  [-1,1] and multiplicity [1,2] (wf max 10 atoms); DFT covers charge
  [-2,2] and multiplicity [1,3] (max 20 atoms). All rungs allow H/C/N/O
  only. Outside the domain a rung is not scored: fixed baselines abstain,
  the selector tries the next rung.

## Interpretable selector (`ladder-selector-v1`)

Cheapest-first rules, no fitting (settings in `SelectorSettings`):

1. Invalid XYZ or charge/multiplicity outside [-5,5]/[1,5] abstains as
   `invalid-input`.
2. Visit rungs in cost order; the first rung passing every gate wins.
3. Gates per rung: applicability domain, semi multiplicity cap (default 2),
   spin-contamination and SCF-failure escalation (semi rung only), engine
   `Available` (when `require_engine_available`), fixed uncertainty cap
   (default 10.0 kJ/mol).
4. `allow_escalation=false` restricts the search to the cheapest rung.
5. No winner abstains as `engine-unavailable` (every applicable rung failed
   availability), `uncertainty-too-high` (every available rung failed the
   cap), else `no-applicable-rung`. Every skipped rung leaves one reason
   line.
6. Scoring adds an SCF-escalation loop: when the selected rung has no
   trusted converged number, the selector tries the next selectable rung
   with a converged number. Fixed baselines never escalate.

Tuning means editing `SelectorSettings` under a new version and re-running
the holdout comparison; no weights are learned in this milestone.

## Benchmark fixtures (`ladder-benchmark-v1`)

Six synthetic molecular cases over allowlisted XYZ (H2, H2O, CH4):

- `ladder-h2o-a` / `ladder-h2o-b` (PAPER-SYN-001, FAM-SYN-A, SCAF-H2O-01):
  H2O singlets; `-b` has a synthetic semi SCF failure so fixed semi
  abstains while the selector rescues via DFT.
- `ladder-h2-a` (PAPER-SYN-002, FAM-SYN-B, SCAF-H2-01): H2 singlet.
- `ladder-ch4-a` (PAPER-SYN-002, FAM-SYN-B, SCAF-CH4-01): CH4 singlet;
  semi is marginal (delta 7.0 vs band 6.7), DFT/wf agree.
- `ladder-h2o-triplet` (PAPER-SYN-003, FAM-SYN-C, SCAF-H2O-01): synthetic
  triplet demo; only DFT covers multiplicity 3.
- `ladder-ch4-cation` (PAPER-SYN-003, FAM-SYN-C, SCAF-CH4-01): CH4 cation
  doublet with a product-only outcome label.

Every case carries a synthetic relative-energy reference (kJ/mol,
`DLPNO-CCSD(T)/CBS(synthetic demo)`, never a real measurement), one
synthetic computed value per rung, and an outcome label kept separate
from the energy path (see below). Reference methods must not mention
`yield`; outcome values use `percent`/`fraction`, never energy units.

## Scoring and grouped holdouts

- Numeric verdicts reuse `compare_value` with `fixed-tolerance-v1`
  (tolerance 4.0 kJ/mol): `agreement` / `marginal` / `disagreement` /
  `abstain` with the same uncertainty-capping (unknown half-width caps at
  marginal, tolerance-only band). Each scored case builds a one-value
  `CalibrationSet` plus a one-observation `NumericalReference` registry.
- Holdouts reuse the grouped rule from the eval-extract contract:
  `make_ladder_holdout_split` orders distinct groups by
  FNV-1a(`salt|dimension|group`) and holds out `ceil(N*fraction)` clamped
  to `[1, N-1]`; `check_ladder_split_leakage` verifies exact partition,
  group disjointness and recorded-vs-actual groups.
- `score_holdout` reports, per strategy: held-out counts, scored/abstained
  split, verdict counts, MAE and max absolute error (kJ/mol, unknown when
  nothing scored), mean rung cost and mean half-width, engine-availability
  snapshot, and an outcome summary. `compare_strategies` runs the four
  strategies in fixed order: `fixed-semiempirical`, `fixed-dft`,
  `fixed-wavefunction`, `selector`.

## Outcome separation

Experimental outcome labels (yield/conversion/selectivity/product) are
counted in `n_outcome_labelled` / `outcome_labels` only. The energy path
(`score_case`, MAE, verdicts, cost) never reads them: relabelling an
outcome cannot change any energy metric (asserted by
`ladder_outcome_labels_never_change_energy_metrics` and
`ladder_compare_strategies_orders_and_separates_outcomes`). Cases with an
unknown energy reference and an outcome label report `outcome-only`.

## Engine availability

Reports carry the actual `EngineStatus` snapshot scored (from
`probe_engines` in tests or `probe_local_engines` in the CLI). The default
offline build probes nothing and reports gaps explicitly; missing engines
abstain as `engine-unavailable`, never as fake numbers. CPU-only: no CUDA
path is used or required.

## CLI

`osp_cli --recipe-ladder [--holdout paper|patent-family|scaffold]`
prints the ladder, the actual local engine snapshot, the deterministic
split, and the four-strategy comparison over the synthetic fixtures.

## Verification (offline, supervisor-run)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --recipe-ladder
```

Windows (CMD on Windows, drive-letter paths):

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --recipe-ladder
```

Live-engine runs stay out of scope: no process is spawned, no log is
stored in Git, and no broad model fitting or training is performed.
