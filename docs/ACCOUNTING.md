# Thermal and cost accounting (OSP-APP-06)

Completed batch utility accounting for heat input, heat removal, peak
cooling and separation energy, with activation barriers and reaction
enthalpies kept separate from purchased utility demand. Units, batch
scale, per-step yields / material balances, structured assumptions and
yield-scaled reagent costs flow through `compare_routes()` into the CLI,
the desktop workbench and deterministic readable CSV exports. Offline,
CPU-only, Apache-2.0. All boards, yields, enthalpies, barriers, costs
and duties are synthetic low-risk educational fixtures; no external
corpora, credentials or staged data. The core API is declared in
`src/core/osp/accounting.hpp` and implemented in
`src/core/accounting.cpp`.

## Boards

`compare_routes()` uses one approved world (same in CLI, GUI, tests):

- Energetics `demo-energetics-v1` (`make_demo_energetics_board()`):
  per-template reaction enthalpy (signed kJ/mol, negative ==
  exothermic) and activation barrier (kJ/mol, >= 0 when known).
  T1 +42/+85, T2 +88/+110, T3 +15.5/+60, T6 +30/+75; T4 record
  present but both unknown; T5 out of scope (no row). Enthalpies
  match the legacy corpus energies; barriers are new stand-ins.
- Yields `demo-yields-v1` (`make_demo_yield_board()`): isolated-yield
  fractions in (0, 1]. T1 0.85, T2 0.78, T3 0.90, T6 0.70; T4
  unknown; T5 out of scope.
- Separation energies `demo-separation-energy-v1`: per-technique
  batch duties. LC 900 kJ + 0.25 kWh (matches `demo-scenario-v1`);
  distillation 1200 kJ + 0.10 kWh (synthetic stand-in).
- Conditions `demo-conditions-v1` and separation `demo-separation-v1`
  (OSP-APP-05) supply hold times and LC/distillation verdicts.

`validate_*_board()` checks names, synthetic provenance, covered
scopes, unique template ids, non-empty source/citation, barrier >= 0,
yield in (0, 1], technique vocabulary (`lc`/`distillation`) and
non-negative duties. One issue per problem.

## Molecular vs batch quantities

Reaction enthalpies and activation barriers are molecular (kJ/mol)
and are reported per step via `StepEnergetics`. Only the exothermic
enthalpy part sizes heat removal (`-dh * mol * loss_factor`);
endothermic steps carry no cooling duty. Barriers NEVER enter any
heat, peak, cooling-electricity, separation or total field (verified
by `accounting_barriers_never_enter_utility_totals`: changing every
barrier leaves every total bit-identical). When the board lacks an
enthalpy, the legacy `Template.energy_kj_per_mol` is used as a
documented fallback; barriers have no fallback and stay unknown.

## Material balances, costs and scale

`compute_material_balance()` walks backwards from the target batch
(`Scenario.batch_mol`, overridable via CLI `--batch-mol`): each
reactant needs `product_mol / yield` (1:1 stoichiometry assumption);
shared molecules sum; any unknown yield or non-positive scale
propagates unknown upstream. Overall yield is the product of step
yields; feedstock moles sum leaf requirements.

`compute_scaled_costs()` prices reagents at 1 mol per mol of step
product and feedstocks per mole from the inventory line, scaled by
the balance. Any unknown cost, unknown moles or missing record
yields an unknown total. Legacy unscaled `RouteFacts` totals are
unchanged for compatibility; the scaled report is the scale-aware
view.

## Completed utilities

`compute_utility()` returns yield-scaled heat duties plus purchased
cooling electricity and per-step separation energy:

- Heat added: `cp * dT * required_mol`; removal as above; peak
  cooling over the conditions `time_h` when known and positive,
  else the documented 1 h demo default.
- Cooling electricity: `removed_kJ / COP / 3600` (kWh); the legacy
  `cooling_cop` (2.0) is now exercised instead of ignored.
- Separation: one technique per step by verdict tier (feasible >
  limited; infeasible/unsupported/unknown never viable) then lower
  total kJ-equivalent (`duty + kWh*3600`), lc breaking ties. Demo
  picks: T1 lc, T2 lc, T3 distillation, T4 none (unknown). Duties
  scale linearly with `required_mol / scenario.batch_mol`.
- Totals: `heat_added + heat_removed + separation_kJ +
  (cooling + separation kWh)*3600`; purchased kWh sums cooling +
  separation electricity. Any unknown step duty yields an unknown
  route total. `base_thermal` keeps the legacy unscaled
  `compute_thermal()` report for cross-checks.

Every `UtilityReport` carries an explicit `assumptions` list
(stoichiometry, hold policy, COP, loss factor, separation rule,
scale basis, barrier separation, units) printed by the CLI and
embedded in CSV `#` comment lines.

## Units

Closed vocabularies with explicit conversions (unsupported units
return nullopt, never guessed): batch energy `kJ/J/kWh/kcal`,
power `kW/W`, amount `mol/mmol/umol`, temperature `C/K`, time
`h/min/s`. Per-mole molecular energies reuse the external-compute
`kJ/mol` conversions. CSV headers name units per column.

## Route comparison integration

`ComparedRoute::accounting` (`RouteAccounting`: material + costs +
utility + energetics + assumptions) is computed for every kept
route at `scenario.batch_mol`. Provenance pins `energetics`,
`yields` and `sep-energy` board names. Approved `mol-target`
routes: T1/T2+T3 chains complete; T4 chains unknown across
material, costs and utilities. Ranking, thermals, safer guard and
abstentions are unchanged; accounting layers on top.

## CLI (offline, synthetic only)

```sh
osp_cli --search-routes --target mol-target --objective reagent-cost
osp_cli --search-routes --target mol-target --batch-mol 5
osp_cli --search-routes --target mol-target --export-csv /tmp/acct.csv --export-step-csv /tmp/steps.csv
osp_cli --search-routes --target mol-blocked
```

Windows CMD uses `build\src\cli\osp_cli.exe` with drive-letter
paths. `--search-routes` prints per-route accounting, material,
scaled-cost, utility and energetics lines plus the shared
assumptions block; `--batch-mol` rescales the batch; `--export-csv`
/ `--export-step-csv` write deterministic route-level and per-step
CSVs.

## Exports

`export_accounting_csv()` (route-level) and
`export_step_accounting_csv()` (per-step) are byte-stable: id
order, fixed precision, unknowns as literal `unknown`, `#`
provenance/scenario/units/assumptions headers. `tools/export_routes`
keeps its default v1 first-draft table unchanged and adds
`--accounting --target <id> [--batch-mol N] [--out P] [--step-out Q]`
for the searched-route accounting CSVs.

## Qt workbench

`src/gui/main.cpp`: the route-search detail pane shows the
accounting one-liner plus material, scaled-cost and utility lines
under the legacy heat line. Same `compare_routes()` entry point;
offscreen-safe, no network.

## Tests (offline)

- `tests/test_accounting.cpp`: unit conversions + rejections, board
  validation + bad-row guards, energetics known/unknown/out-of-scope,
  barrier-separation invariance (known/unknown barriers), material
  scaling math + unknown propagation + non-positive scale, scaled
  cost math + unknown visibility, utility heat/cooling/separation
  math + exothermic hold/COP + unknown/unsupported paths + unit-yield
  cross-check vs legacy thermal, `compare_routes()` integration
  (provenance pins, complete/unknown split, determinism), CSV
  determinism/explicitness/ordering, formatter explicitness.
- Existing `test_thermal` / `test_route_compare` / `test_search` /
  `test_step_evidence` / `test_assessments` keep passing unchanged
  (legacy thermal totals, ranking and abstentions preserved;
  accounting layers on top).

## Limitations (explicit, not silent)

- No real chemistry, plant data, catalog prices or thermochemistry:
  yields, enthalpies, barriers, duties and costs are illustrative
  demo values with a documented toy model (1:1 stoichiometry,
  constant cp, 1 h default hold, linear separation scaling).
- One purification per reaction step; procurement routes carry zero
  heat/separation in the scaled view (legacy route-level
  purification stays in `base_thermal` for comparison).
- Barriers are synthetic stand-ins for separation bookkeeping, not
  computed or measured values; they never affect ranking.
- The GUI Routes tab re-pulls its target list whenever the workbench
  entries change (OSP-UI-01); there is no manual refresh step.
