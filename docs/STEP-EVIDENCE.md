# Per-step evidence and separations (OSP-APP-05)

Evidence-based checks for competing functional groups, reaction
conditions/solvent, byproduct reporting and LC/distillation feasibility
over curated low-risk educational fixtures. Offline, CPU-only, Apache-2.0.
All boards, measurements and review notes are synthetic demo data; nothing
is a chemistry prediction. The core API is declared in
`src/core/osp/step_evidence.hpp` and implemented in
`src/core/step_evidence.cpp`.

## Boards

`compare_routes()` uses one approved world (same in CLI, GUI, tests):

- Groups `demo-groups-v1` (`make_demo_group_registry()`): per-molecule
  functional-group annotations (`carboxylic-acid`, `amine`, `alcohol`,
  `ester`, `amide`). Synthetic demo labels, not SMILES perception.
  `mol-sm-b` carries `amine + alcohol + carboxylic-acid` so the T2
  mixed-sites flag is a true positive; `mol-blocked` has no record
  (registry-unknown path).
- Conditions `demo-conditions-v1`: solvent identity + temperature / time /
  concentration per template. T1-T3 fully known (experimental demo kind);
  T4 partial (solvent + time known, temp/conc unknown); T6 no row;
  T5 out of scope.
- Byproducts `demo-byproducts-v1`: expected byproducts with illustrative
  amounts (mol/mol) and uncertainties. T1 one carry-over (experimental);
  T2 diacylated by-product (computed stand-in) + solvent residue
  (predicted stand-in, amount unknown); T3 curated none expected;
  T4 record absent. Origins use `demo_byproduct_origins()`.
- Separation `demo-separation-v1`: boiling-point gaps (C) and LC
  retention-factor gaps (Rf) with uncertainties per template. T1 close
  boiling range (LC feasible, distillation limited); T2 narrow gaps
  (LC limited, distillation infeasible, demo azeotrope note); T3 wide
  gaps (both feasible, computed stand-in); T4 gaps unknown.

`validate_*_board()` checks names, synthetic provenance, covered scopes,
unique template ids, non-empty source/citation, vocabulary membership
(groups/origins) and non-negative amounts/uncertainties plus gap ranges
(`delta_bp >= 0`, `delta_rf in [0, 1]`). One issue per problem.

## Competing groups

`check_competing_groups()` validates the assessment board's free-text site
labels against the registry by vocabulary-substring match (deterministic,
vocabulary order). Outcomes:

- `flag_upheld`: at least one flagged group present on a stated reactant.
- `false_positive`: MixedSites raised but every flagged group absent from
  every stated reactant that HAS a record. Unknown-registry reactants
  never count toward a false positive.
- `registry_unknown`: a reactant has no record (explicit unknown).
- `unmapped_label`: flag text names no known group (explicit unknown).
- Site-selective with no flag: `no-flag`, never a false positive;
  inconsistent rows (site-selective + flagged groups) are reported, not
  upheld.

`mol-sm-a` (acid only) flagged for `amine` is the canned false-positive
test; T2 (`amine vs alcohol` on `mol-sm-b`) is the canned true positive.

## Conditions and byproducts

`assess_conditions()` / `assess_byproducts()` enforce scope, then copy the
row with unknowns preserved. Missing rows, out-of-scope steps and partial
records (T4) report `unknown` / `NO-RECORD`, never zero-filled solvents,
temperatures or amounts. Each facet keeps its `EvidenceKind`, `Confidence`,
source and citation into `step_evidence_records()`.

## Separation model

Thresholds (inclusive `>=` on the uncertainty-discounted effective value
`effective = value - uncertainty` when both known):

- Distillation: `>= 30 C` feasible, `>= 15 C` limited, else infeasible.
- LC: `>= 0.15 Rf` feasible, `>= 0.08 Rf` limited, else infeasible.

Unsupported is explicit and never feasible: `thermally_labile` forces
distillation `separation-unsupported`; `silica_sensitive` forces LC
`separation-unsupported`. Missing gaps force `separation-unknown`.
When the value is known but its uncertainty is unknown the verdict is
provisional: the reason notes it and the confidence is capped at Low.

Every `SeparationAssessment` echoes its measurement inputs so the verdict
is auditable. `format_separation()` shows both verdicts, kind/confidence
and reasons on one line.

## Evidence kinds and permissions

`step_evidence_records()` preserves each facet's kind (experimental /
computed / predicted / reviewed-template / synthetic-fixture stay
distinct) and confidence. Display follows the retrieval index: sources
without an `allow_display` record (all demo board sources in the default
index) report `denied-by-permission`, never assumed permitted. Groups use
reviewed-template; conditions/separations use experimental except the
T3 computed stand-ins; byproducts mix experimental/computed/predicted.

## Route aggregate

`assess_route_evidence()` visits steps in route order and counts
`unknown_fields`, `unsupported_count` and `false_positive_count` with
stable human-readable `notes`. `step_evidence_complete()` requires every
facet present and known; flags (mixed, limited, infeasible, unsupported)
and false positives do NOT affect completeness (they are reported, not
hidden). `ComparedRoute::step_evidence` and the globally re-id'd
`RouteComparison::step_evidence_records` (`stepev-N`) carry the result
through `compare_routes()`; the four-objective ranking, thermals and
abstentions are unchanged.

## CLI (offline, synthetic only)

```sh
osp_cli --step-evidence --target mol-target
osp_cli --search-routes --target mol-target --objective reagent-cost
osp_cli --search-routes --target mol-blocked
```

Windows CMD uses `build\src\cli\osp_cli.exe` with drive-letter paths.
`--search-routes` prints per-step groups/conditions/byproducts/separation
plus the `stepev-N` records; `--step-evidence` prints the same facets
focused per route. Abstentions print `ABSTAIN (...)` and no ranking.

## Qt workbench

`src/gui/main.cpp`: the route-search detail pane shows the step-evidence
summary (`complete/unknowns/unsupported/false-positives`) plus per-step
groups/conditions/byproducts/separation and step notes. Same
`compare_routes()` entry point; offscreen-safe, no network.

## Tests (offline)

- `tests/test_step_evidence.cpp`: board validation, registry lookup and
  bad-row rejection, T2 true positive, amine-on-acid false positive,
  site-selective no-flag, unknown-registry and unmapped-label unknowns,
  conditions known/partial/missing/out-of-scope, byproduct kinds
  (experimental/computed/predicted distinct) and unknown amounts,
  none-expected vs missing, separation demo verdicts, unknown paths,
  labile/silica unsupported, narrow-gap guard, inclusive threshold
  boundaries (30/15 C, 0.15/0.08 Rf), provisional capping, route
  complete/incomplete/out-of-scope, record kinds + permission denial,
  determinism, approved `compare_routes()` integration
  (`stepev-N` ids, provenance pins, zero false positives on approved
  routes) and formatter explicitness.
- Existing `test_assessments` / `test_route_compare` / `test_thermal` /
  `test_search` keep passing unchanged (ranking, thermals and abstentions
  preserved; step evidence layers on top).

## Limitations (explicit, not silent)

- No real chemistry: functional groups are curated demo labels, not
  perception; flag mapping is vocabulary-substring match over board text.
- No real conditions, amounts or separations: temperatures, gaps and
  thresholds are illustrative demo values with a documented toy model.
- Evidence kinds on fixtures are synthetic stand-in labels (including the
  computed/predicted rows), not real calculations or model outputs.
- Unsupported techniques appear only when labile/sensitive flags are set
  (exercised in tests via synthetic rows); approved `mol-target` routes
  show feasible/limited/infeasible/unknown.
- The GUI Routes tab re-pulls its target list whenever the workbench
  entries change (OSP-UI-01); there is no manual refresh step.
