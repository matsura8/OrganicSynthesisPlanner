# Approved route search and comparison (OSP-APP-04)

Bounded retrosynthesis search over the supported, reviewed low-risk route
graph, with all four user objectives, batch heat/energy, inventory price
provenance and explicit abstentions. Offline, CPU-only, Apache-2.0. All
corpus, inventory, scenario, board and retrieval records are synthetic
low-risk educational fixtures; no external corpora, credentials or staged
data. The core API is declared in `src/core/osp/route_compare.hpp` and
implemented in `src/core/route_compare.cpp`.

## Approved fixtures

`compare_routes()` uses one approved world (same in CLI, GUI, tests):

- Dataset `synthetic-fixture-v1` (`make_synthetic_dataset()`).
- Corpus `demo-corpus-v1` (`make_demo_corpus()`): scopes `acyl-transfer`,
  `c-c-bond` supported, `photoredox` declared-but-unsupported; every
  template carries `review:demo-template-board-v1#Tx`.
- Inventory `demo-inventory-v1` (`make_demo_inventory()`): `mol-sm-a`
  in-stock, `mol-sm-b` orderable (priced), `mol-intermediate` orderable
  (cost unknown on purpose), `mol-blocked` not-available.
- Scenario `demo-scenario-v1` (`make_demo_scenario()`): 10 mol batch,
  20C to 60C, LC purification (900 kJ + 0.25 kWh).
- Board `demo-assess-board-v1` (`make_demo_assessment_board()`).
- Retrieval `demo-retrieval-v1` (`make_demo_retrieval_index()`).

`validate_approved_graph()` checks dataset + corpus integrity plus
provenance pins (`synthetic` everywhere, `reviewed` on the corpus).
`approved_route_provenance()` is `approved-route-v1`.

## Supported targets and abstentions

- `list_supported_targets()` / `is_target_supported()`:
  priced-buyable (InStock/Orderable with known cost) or produced by at
  least one in-scope template. Fixture order, deterministic.
- `support_detail()` explains buyable status, in-scope producers
  (`tpl-T1 (acyl-transfer), ...`), out-of-scope-only producers, or the
  missing curated record.
- `RouteAbstention`: `UnsupportedTarget` (unknown molecule, or known but
  with no priced stock and no producer, e.g. `mol-blocked`),
  `OutOfScope` (only out-of-scope templates produce the target),
  `MissingEvidence` (no route carries complete `review_ref` evidence).
  When `abstained` is true, `compared` is empty and no ranking is
  presented. Unknown prices, energies and hazards never abstain; the
  safer-reagents guard exclusion is an explicit empty
  (`NoRouteReason::FilteredOut`), not an abstention.
- Partial missing review keeps good routes visible: routes with
  `evidence_complete == false` carry `evidence_note` naming the
  templates, and the query abstains only when *all* routes lack review.

## Comparison

`RouteComparison` carries `search` (bounded, ranked best-first),
`compared` (one `ComparedRoute` per kept route), `evidence`
(reviewed-template + retrieval), `assessment_evidence` (board, globally
re-id'd `assev-N`), `abstention`, `scenario` and `provenance`.

Per route (`ComparedRoute`):

- `route.facts`: reagent expense (`TriValue`), molecular energy
  (`TriValue`), step count (reaction steps only; procurement leaves do
  not count), hazard flags.
- `thermal`: `compute_thermal()` under the approved scenario
  (heat added/removed, peak cooling, purification kWh, total kJ;
  unknown when any step enthalpy is unknown).
- `safer_eligible` + `safer_detail`: data-driven (no caution and no
  unknown hazards); lists caution/unknown reagent ids, never assumes.
- `inventory_lines`: one `InventoryLineView` per leaf (sorted), with
  status, cost + source, lead time + source; missing records are
  explicit Unknown.
- `assessments`, `uncertainty`, `evidence_complete` + `evidence_note`.

Ranking reuses `search_routes()` semantics: primary objective first,
unknowns last, deterministic tie-break (cost, energy, steps, safety,
then route id), `ties_present` preserved.

## Presentation (shared)

`format_money()` (`12.50 USD`), `format_energy_per_mol()`
(`107.0 kJ/mol`), `format_energy_kj()`, `format_power_kw()`,
`format_kwh()`: unknowns render as literal `<unknown>`.
`format_inventory_line()` shows
`mol-sm-a [in-stock] cost=1.20 USD (fixture:...) lead=0.00 d (...)`.
`format_safer()` shows eligibility with reagent lists.
`format_thermal()` shows totals + scenario + unknown count.
`format_abstention()` shows `ABSTAIN (reason): message` or `OK`.
`format_compared_route()` is the one-line four-objective summary.
The CLI and the Qt workbench both use these helpers, and the tests
assert through them.

## CLI (offline, synthetic only)

```sh
osp_cli --list-supported-targets
osp_cli --search-routes --target mol-target --objective reagent-cost
osp_cli --search-routes --target mol-target --objective energy --prefer-safer-reagents
osp_cli --search-routes --target mol-blocked
osp_cli --search-routes --target no-such-molecule
```

Windows CMD uses `build\src\cli\osp_cli.exe` with drive-letter paths.
`--search-routes` prints support, budgets, stop reasons, then per-route
objectives, heat, safer detail, steps, evidence state, stock lines,
unresolved leaves, confidence/uncertainty, evidence + assessment records,
ties and filter counts; abstentions print `ABSTAIN (...)` plus the
supported-target list and no ranking.

## Qt workbench

`src/gui/main.cpp`: `Routes` tab (OSP-UI-01; previously a group box on a
single long page). Target combo holds dataset molecules plus current
workbench entry ids (updated automatically when entries change); the
same Rank-by and hazard controls also drive the synthetic reference
ranking shown below the details. Workbench-only ids abstain as
unsupported-target, which keeps the connection explicit. Objective combo
+ safer checkbox drive the same `compare_routes()` entry point; the
table shows rank/route/steps/cost/mol-energy/thermal/safer/evidence and
the detail pane shows steps, stock provenance, heat, uncertainty and
evidence. Offscreen-safe, no MOC, no network.

## Tests (offline)

- `tests/test_route_compare.cpp`: approved validation + target listing,
  unknown/blocked/out-of-scope/missing-evidence abstentions, partial
  missing review, all-four-objective determinism, safer eligibility +
  guard counts (1 eligible, 3 filtered), filtered-out empty (not
  abstention), inventory provenance per leaf, thermal known/unknown,
  step counts + evidence complete, presentation unknowns, workbench-id
  abstention + reidentified-to-curated success.
- Existing `test_search` / `test_baselines` / `test_thermal` /
  `test_assessments` / `test_retrieval` keep passing unchanged (search
  semantics preserved; comparison layers on top).

## Limitations (explicit, not silent)

- No real chemistry: synthetic token/template fixtures only; review refs
  are string-presence checks on `review:demo-*-v1#*`, not editorial
  review.
- Thermal totals are demo batch duties under `demo-scenario-v1`, not
  plant predictions; molecular enthalpy stays separate per step.
- Inventory prices are fixture labels with provenance, not catalog data;
  unpriced buyable targets must still be synthesised (no zero-step
  procurement without a known price).
- The GUI Routes tab re-pulls its target list whenever the workbench
  entries change (OSP-UI-01); there is no manual refresh step.
