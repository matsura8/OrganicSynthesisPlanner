# Organic Synthesis Planner

Local-first C++20 workbench for organic synthesis research and route comparison.

## Primary research goal

OSP aims to use AI to choose and combine methods from open-source
computational chemistry suites for the question at hand. The workflow will
record reaction conditions, products, byproducts, and mechanisms documented in
the research literature. It will benchmark methods against experimental and
reference data and record calculation settings, uncertainty, and runtime. OSP
will use pattern recognition across these records to choose more efficient
methods for future calculations, future reactions, and build confidence in
calculations for novel reactions.

- **Retrosynthesis.** Evaluate candidate disconnections and compare multistep
  routes using reaction precedents and calculated evidence.
- **Mechanisms.** Compare plausible pathways and characterize intermediates,
  transition states, and barriers.
- **Energy costs.** Screen for energetically favorable routes and estimate
  process heating and cooling demand under defined conditions.
- **Yields.** Prioritize candidate reactions and routes with stronger evidence
  for higher yields.
- **Novel reactions.** Propose and rank new transformations for experimental
  validation.

The first draft described below implements the scaffold in [PLAN.md](PLAN.md)
with a dependency-light core, a command-line demo, CTest checks, and an
optional Qt 6 shell.

> **First-draft data.** The examples in this milestone use illustrative
> synthetic fixture data from `src/core/fixtures.cpp` and the
> `synthetic-fixture-v1` dataset.

## What the first draft does

- **Molecule input contract with explicit stereochemistry**
  (`src/core/osp/molecule.hpp`): `StereoStatus` is a four-state enum
  (`Absent` / `Specified` / `Unspecified` / `Unknown`). `Unknown` is a
  first-class value that is reported, never coerced. Real SMILES/MOL/SDF
  parsing is deliberately left to a future RDKit adapter.
- **Route model** (`src/core/osp/route.hpp`): steps, reagents and routes with
  tri-state numeric values (`TriValue<T>`), so a missing cost or energy is
  `unknown` - never zero-filled.
- **User-selectable ranking** (`src/core/osp/ranking.cpp`): objectives
  `reagent-cost`, `energy`, `step-count`, `safer-reagents`. All four values
  are always computed and shown; the selection only picks the primary sort
  key. Unknown primary values sort last. Ties break deterministically on the
  remaining objectives, then route id, and `ties_present` is reported.
- **Safer-reagents toggle** excludes routes with caution or unknown hazards
  and reports the exclusion count. With the filter off, unknown hazard
  records remain visible for review.
- **Empty cases handled explicitly:** no routes for a target vs. every route
  filtered out (`NoRouteReason`).
- **Molecule workbench** (`src/core/osp/workbench.hpp`): an editing
  session tying the molecule contract to structure sources. The core never
  parses SMILES/MOL/SDF itself; a structure string is accepted only when an
  injected `StructureCodec` (the optional RDKit adapter, or a test fixture
  codec) decodes it, and without a codec every attempt reports
  `codec-unavailable` explicitly. Every entry carries a non-empty provenance
  label; the starter set is synthetic (`synthetic-workbench-v1`).
- **CAS lookup** (`src/core/cas_lookup.cpp`) and **structure sources**
  (`src/core/sources.cpp`): offline fixture lookups with explicit
  unreachable/ambiguous states; live DSSTox/PubChem HTTP adapters stay
  offline by default.
- **CLI demo** (`src/cli/main.cpp`, incl. `--list-workbench`) and **CTest
  checks** (`tests/`).
- **Qt 6 Widgets shell** (`src/gui/`) built only when Qt 6 is found locally
  and `OSP_BUILD_GUI=ON`.

## Building

The core, CLI and tests require only a C++20 compiler and CMake >= 3.22.
Qt 6 and RDKit are optional at configure time; the build works fully offline.

### Windows (MSVC)

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set PATH=C:\osp-deps\sdk\Library\bin;%PATH%
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --objective reagent-cost
build\src\cli\osp_cli.exe --prefer-safer-reagents
```

### Linux

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

### macOS

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

### Optional dependencies

| Option | Default | Needs |
|---|---|---|
| `OSP_BUILD_GUI=ON` | OFF | local Qt 6 (`find_package(Qt6)`) |
| `OSP_WITH_RDKIT=ON` | OFF | local RDKit C++ (`find_package(RDKit)`, SMILES + FileParsers) |
| `OSP_WITH_CUDA=ON` | OFF | local CUDA Toolkit + `nvcc` (`find_package(CUDAToolkit)`); without it CMake warns and keeps the CPU-only build |
| `OSP_BUILD_TESTS=ON` | ON | nothing beyond the compiler |

If an optional dependency is requested but not found, CMake emits a warning
and continues with the core-only build.

### Install and local packaging

```sh
cmake --install build --prefix /tmp/osp-install
cpack -G TGZ
cpack -G ZIP
build/src/cli/osp_cli --version
build/src/cli/osp_cli --release-check
```

Install trees and archives stay outside Git; packaging is local only
(no publication). Full reproducible offline + native instructions are in
`docs/BUILD.md`; the acceptance gate with the Linux/Windows/macOS,
CUDA, engine and model evidence matrix is in
`docs/RELEASE-CHECKLIST.md`.

### Qt 6 + RDKit build on Windows (isolated SDK)

Windows hosts an isolated conda-forge SDK with Qt 6.12.1 and RDKit 2026.09.3
at `C:/osp/osp-deps/sdk/Library` (Windows CMD, drive-letter paths):

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set PATH=C:\osp-deps\sdk\Library\bin;%PATH%
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSP_BUILD_GUI=ON -DOSP_WITH_RDKIT=ON -DCMAKE_PREFIX_PATH=C:/osp/osp-deps/sdk/Library
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --roundtrip smiles "CCO.CC"
set QT_QPA_PLATFORM=offscreen
build\src\gui\osp_gui.exe
```

The SDK `bin` directory must be on PATH before the first `cmake` configure step: Qt's `moc.exe` is test-run during configuration and needs the SDK DLLs, so setting PATH only after `cmake --build` fails the configure with `Test run of moc executable failed ... Exit code 0xc0000135`.
The core-only build (`cmake -S . -B build -G Ninja`, no options) keeps
working offline with no Qt/RDKit: the workbench falls back to curated
entries plus the dependency-free fixture educational allowlist, and the
RDKit gap is reported as `codec-unavailable` / `not-compiled` explicitly.

See `docs/WORKBENCH.md` for the OSP-APP-01 editor workflow, the fixture
allowlist, round-trip semantics and known limitations.

## What was exercised (first-draft validation receipt)

Built and tested on **Windows** (Windows 11, MSVC 14.44.35207 x64, CMake
4.4.4, Ninja 1.12.1, `/std:c++20` strict):

- `cmake -S . -B build -G Ninja` (core + CLI + tests; Qt/RDKit absent, so
  GUI skipped as designed).
- `cmake --build build` - clean compile, `/W4 /utf-8`.
- `ctest --test-dir build` - the `osp_tests` binary (see `tests/`) covering:
  stereo contract for all four statuses, unknown-stereo reporting, duplicate
  id / bad atom index validation, dataset referential integrity, cost and
  energy objectives with unknowns sorted last and kept explicit, step-count
  scoping to the right target, tie detection with deterministic route-id
  break, data-driven safer-reagents filter (caution and unknown hazards excluded when enabled), explicit filtered-out empty result, objective parsing, and
  fixture provenance declaring synthetic data.
- `osp_cli` demo runs: default ranking, `--objective energy`,
  `--prefer-safer-reagents`, `--list-targets`, unknown-objective error path.

Qt 6 and RDKit are **not installed on Windows**, so the GUI shell and the
real-RDKit code path were not compiled there; they are written,
configure-guarded and documented, and their build instructions above are
untested on this host. Verified fallback instead: configuring with
`-DOSP_WITH_RDKIT=ON` on Windows emits the documented
"RDKit was not found - core-only build" warning, builds clean, and the
adapter reports `not-compiled` with all 43 checks still passing
(`rdkit_adapter_reports_build_state_explicitly`). The molecule-workbench
CLI verb was exercised on Windows:
`build\src\cli\osp_cli.exe --list-workbench` prints the four
`wb-*` synthetic entries with stereo status and source labels plus the
synthetic provenance line.

## What was exercised (OSP-APP-01 receipt - pending supervisor runs)

OSP-APP-01 (Qt 6 workbench + RDKit SMILES/MOL/SDF round trips) was
implemented on branch `muse/osp-roadmap` with edits left in the working
tree. The author's host has **Muse's Bash tool disabled** (Bubblewrap
cannot start it), so **no compiler, CMake, CTest or Git command was run
in this session**; all checks below are pending the supervising runner
on Linux and Windows:

- Core-only offline build + `ctest` (no Qt/RDKit): `cmake -S . -B build`,
  `cmake --build build`, `ctest --test-dir build` - must pass incl. the
  new `test_molecule` bond/mixture cases, `test_workbench` editing-workflow
  cases and `test_roundtrip` fixture round trips.
- Qt 6 + RDKit build on Windows with the isolated SDK (see above):
  `OSP_BUILD_GUI=ON OSP_WITH_RDKIT=ON`, `ctest` incl. native
  `rdkit_smiles_mol_sdf_round_trips_when_built`, CLI `--decode` /
  `--roundtrip` for SMILES/MOL/SDF, and an offscreen `osp_gui` smoke start.
- Fixture allowlist, stereo/mixture semantics and limitations: see
  `docs/WORKBENCH.md`.

## What was exercised (OSP-APP-02 receipt - pending supervisor runs)

OSP-APP-02 (source-aware CAS lookup + persistent offline cache + DSSTox /
PubChem transports behind doubles + CAS Common Chemistry opt-in +
workbench provenance) was implemented on branch `muse/osp-roadmap` with
edits left in the working tree. The author's host still has **Muse's Bash
tool disabled** (Bubblewrap cannot start it), so **no compiler, CMake,
CTest or Git command was run in this session**; all checks below are
pending the supervising runner on Linux and Windows ( CMD
with drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit, no network): `cmake -S .
  -B build`, `cmake --build build`, `ctest --test-dir build` - must pass
  incl. the new `test_cas_cache` (fixtures/mixture/salt/stereo, TSV round
  trip, corrupt handling, resolver cache-first/ambiguity/truncation,
  workbench annotations) and `test_cas_transport` (URL shapes, canned
  PubChem/DSSTox/CC payloads, offline/malformed/disabled, 3-way CC opt-in
  gating) plus the unchanged `test_cas` / `test_sources` /
  `test_workbench` suites.
- CLI (offline, synthetic only): `osp_cli --cas-lookup "64-17-5"`,
  `osp_cli --cas-lookup "synthetic solvent isomer mix"` (ambiguous),
  `osp_cli --cas-resolve "synthetic solvent isomer mix" --select 1`,
  `osp_cli --cas-cache-init build/osp-cas-cache.tsv` (ignored, outside
  Git) + `--cas-cache-stats` + `--cas-lookup` (cache-first hit),
  `osp_cli --list-workbench` (now shows `cas=[summary]` per entry).
- Qt 6 GUI (when enabled): offscreen `osp_gui` smoke start; CAS panel
  resolves via fixtures + cache (transports show `offline`), attaches only
  explicitly selected candidates, and entry details show `cas=[summary]`.
- Details, file format, URL/payload shapes, opt-in rules and limitations:
  see `docs/CAS-LOOKUP.md`.

## What was exercised (OSP-APP-03 receipt - pending supervisor runs)

OSP-APP-03 (licensed local RAG: approved ORD/Lowe/permitted-lit records,
quote/local-retrieval/training/redistribution permissions, versioned
provenance, review/attribution enforcement, synthetic deny/unknown cases)
was implemented on branch `muse/osp-roadmap` with edits left in the
working tree. The author's host still has **Muse's Bash tool disabled**
(Bubblewrap cannot start it), so **no compiler, CMake, CTest or Git
command was run in this session**; all checks below are pending the
supervising runner on Linux and Windows ( CMD with
drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit, no network): `cmake -S .
  -B build`, `cmake --build build`, `ctest --test-dir build` - must pass
  incl. the new `test_licensed_retrieval` (all-operation checks,
  index/retrieval skip gates, per-hit training/redistribution,
  review/attribution enforcement, provenance preservation, import
  validation, determinism) plus the unchanged `test_retrieval` /
  `test_baselines` / `test_assessments` suites (legacy demo behavior
  preserved).
- CLI (offline, synthetic only):
  `osp_cli --list-licensed-sources`,
  `osp_cli --retrieve-licensed "esterification"` (8 indexed / 3 skipped,
  deny/unknown never appear),
  `osp_cli --retrieve-licensed "missingreviewtoken"` (review denial),
  `osp_cli --retrieve "esterification"` (legacy demo, unchanged hits).
- Details, permission matrix, provenance rules and limitations: see
  `docs/LICENSED-RETRIEVAL.md`.

## What was exercised (OSP-APP-04 receipt - pending supervisor runs)

OSP-APP-04 (approved route search + comparison: bounded search over the
supported reviewed low-risk graph, unsupported/out-of-scope/missing-evidence
abstentions, four-objective comparison with batch heat/energy, inventory
price provenance, CLI + desktop workbench via shared `compare_routes()`)
was implemented on branch `muse/osp-roadmap` with edits left in the
working tree. The author's host still has **Muse's Bash tool disabled**
(Bubblewrap cannot start it), so **no compiler, CMake, CTest or Git
command was run in this session**; all checks below are pending the
supervising runner on Linux and Windows ( CMD with
drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit, no network): `cmake -S .
  -B build`, `cmake --build build`, `ctest --test-dir build` - must pass
  incl. the new `test_route_compare` (approved validation, supported
  targets, 3 abstention kinds, partial missing review, 4-objective
  determinism, safer 1/3 guard, filtered-out empty, inventory provenance,
  thermal known/unknown, presentation unknowns, workbench-id abstention)
  plus the unchanged `test_search` / `test_baselines` / `test_thermal` /
  `test_assessments` / `test_retrieval` suites (search semantics
  preserved).
- CLI (offline, synthetic only):
  `osp_cli --list-supported-targets`,
  `osp_cli --search-routes --target mol-target --objective reagent-cost`,
  `osp_cli --search-routes --target mol-target --objective energy
  --prefer-safer-reagents` (1 route, 3 filtered),
  `osp_cli --search-routes --target mol-blocked` (unsupported abstention),
  `osp_cli --search-routes --target no-such-molecule` (unsupported).
- Qt 6 GUI (when enabled): offscreen `osp_gui` smoke start; Route search
  panel lists dataset + workbench targets, ranks via `compare_routes()`,
  shows cost/mol-energy/thermal/safer/evidence + stock provenance + heat
  + abstentions, workbench-only ids abstain explicitly.
- Details, support/abstention rules, objectives, provenance and
  limitations: see `docs/ROUTE-SEARCH.md`.

## What was exercised (OSP-APP-05 receipt - pending supervisor runs)

OSP-APP-05 (per-step evidence and separations: competing-functional-group
validation with false-positive detection, conditions/solvent reporting,
byproduct amounts with distinct experimental/computed/predicted kinds, and
LC/distillation feasibility from synthetic gaps with uncertainty,
unsupported techniques and unknowns explicit, all wired through
`compare_routes()` into the CLI and desktop workbench) was implemented on
branch `muse/osp-roadmap` with edits left in the working tree. The
author's host still has **Muse's Bash tool disabled** (Bubblewrap cannot
start it), so **no compiler, CMake, CTest or Git command was run in this
session**; all checks below are pending the supervising runner on Linux
and Windows ( CMD with drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit, no network): `cmake -S .
  -B build`, `cmake --build build`, `ctest --test-dir build` - must pass
  incl. the new `test_step_evidence` (board validation, T2 true positive,
  amine-on-acid false positive, unknown-registry/unmapped unknowns,
  conditions partial/missing/out-of-scope, byproduct kinds + unknown
  amounts, separation demo verdicts/unknowns/unsupported/narrow-gap guard,
  inclusive 30/15 C and 0.15/0.08 Rf boundaries, provisional capping,
  route complete/incomplete, record kinds + permission denial,
  determinism, approved integration with `stepev-N` ids) plus the
  unchanged `test_assessments` / `test_route_compare` / `test_thermal` /
  `test_search` suites (ranking, thermals and abstentions preserved).
- CLI (offline, synthetic only):
  `osp_cli --step-evidence --target mol-target`,
  `osp_cli --search-routes --target mol-target --objective reagent-cost`
  (now prints per-step groups/conditions/byproducts/separation plus
  `stepev-N` records),
  `osp_cli --search-routes --target mol-blocked` (unsupported abstention).
- Qt 6 GUI (when enabled): offscreen `osp_gui` smoke start; Route search
  detail pane shows the step-evidence summary plus per-step
  groups/conditions/byproducts/separation and step notes.
- Details, boards, thresholds, unknowns/unsupported rules and
  limitations: see `docs/STEP-EVIDENCE.md`.

## What was exercised (OSP-APP-06 receipt - pending supervisor runs)

OSP-APP-06 (thermal and cost accounting: completed batch utilities with
heat input/removal, peak cooling, COP-derived cooling electricity and
per-step separation energy; barriers/enthalpies separate from utility
demand; explicit units, batch scale, yields/material balances,
structured assumptions and yield-scaled reagent costs through
`compare_routes()` into readable CLI tables and deterministic CSV
exports) was implemented on branch `muse/osp-roadmap` with edits left
in the working tree. The author's host still has **Muse's Bash tool
disabled** (Bubblewrap cannot start it), so **no compiler, CMake,
CTest or Git command was run in this session**; all checks below are
pending the supervising runner on Linux and Windows (
CMD with drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit, no network): `cmake -S .
  -B build`, `cmake --build build`, `ctest --test-dir build` - must pass
  incl. the new `test_accounting` (units, board validation, energetics
  known/unknown, barrier invariance, material scaling + unknown
  propagation, scaled-cost math, utility heat/COP/hold/separation,
  unit-yield thermal cross-check, `compare_routes()` integration,
  CSV determinism, formatters) plus the unchanged `test_thermal` /
  `test_route_compare` / `test_search` / `test_step_evidence` suites
  (legacy totals, ranking and abstentions preserved).
- CLI (offline, synthetic only):
  `osp_cli --search-routes --target mol-target --objective reagent-cost`
  (now prints accounting/material/scaled-cost/utility/energetics plus
  assumptions),
  `osp_cli --search-routes --target mol-target --batch-mol 5
  --export-csv /tmp/acct.csv --export-step-csv /tmp/steps.csv`,
  `osp_cli --search-routes --target mol-blocked` (unsupported abstention).
- Exporter: `osp_export_routes --accounting --target mol-target`
  (route-level CSV to stdout, `--out` / `--step-out` for files;
  default v1 table unchanged without the flag).
- Qt 6 GUI (when enabled): offscreen `osp_gui` smoke start; Route search
  detail pane shows the accounting one-liner plus material, scaled-cost
  and utility lines.
- Details, boards, units, assumptions, separation rules and
  limitations: see `docs/ACCOUNTING.md`.

## What was exercised (OSP-COMPUTE-01 receipt - pending supervisor runs)

OSP-COMPUTE-01 (completed multicore scheduling with deterministic
`wait_idle()`; optional native CUDA build behind `OSP_WITH_CUDA` with
graceful CPU-only fallback; portable capability discovery; deterministic
first-principles batch dispatch for xTB/CP2K/Psi4 runner tasks and tblite
Calc tasks with explicit acceleration decisions and trust-gate validation)
was implemented on branch `muse/osp-roadmap` with edits left in the
working tree. The author's host still has **Muse's Bash tool disabled**
(Bubblewrap cannot start it), so **no compiler, CMake, CTest, `nvidia-smi`
or GPU query was run in this session** and **no GPU availability is
claimed**; all checks below are pending the supervising runner on Linux
and Windows ( CMD with drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit/CUDA, no network):
  `cmake -S . -B build`, `cmake --build build`,
  `ctest --test-dir build` - must pass incl. the new
  `test_compute_dispatch` (capability discovery, benchmark validity
  with xtb XYZ plus cp2k/psi4 rendered decks,
  runner happy path with xtb-cuda / cp2k-cpu / psi4-cpu, NotProbed and
  old-GPU CPU fallbacks, invalid-never-runs, offline/untrusted/timeout
  gaps, determinism, ordering, Calc batch, 20-job `wait_idle()`) plus the
  build-aware `test_scheduler` CUDA cases and the unchanged
  `test_external_compute` / `test_engine_adapters` / `test_worker` suites
  (adapter seams and protocol preserved).
- CLI (offline, synthetic only):
  `osp_cli --compute-capabilities` (engines + CUDA + workers snapshot),
  `osp_cli --compute-dispatch` (3-task H2O runner batch + tblite Calc
  task over the pool), `osp_cli --compute-demo` (legacy 4-job demo plus
  both new sections with native-probe lines).
- Native CUDA verification is separate and unexercised here: Toolkit +
  `nvidia-smi` steps for Linux and Windows ( CMD) are in
  `docs/CUDA.md`; file the Toolkit/driver/`ctest`/CLI receipt outside
  Git. On a GPU-less host the honest `NotInstalled`/`ProbeFailed` receipt
  with CPU fallback and the same synthetic batch completing is a pass.
- Details, fallback rules, dispatch guarantees and limitations: see
  `docs/CUDA.md`.

## What was exercised (OSP-COMPUTE-02 receipt - pending supervisor runs)

OSP-COMPUTE-02 (portable C++ coordinator + opt-in localhost TCP worker:
bounded typed protocol with `policy-denied`/`resource-exhausted`,
reviewed-calculation allowlist, per-job deadlines, `max_jobs` caps,
leases/retry, cancellation, verified results, payload-refs-only privacy,
and a worker agent executing solely through the reviewed adapter seam;
server binds `127.0.0.1` ephemeral only, client refuses non-localhost,
no public exposure or service startup) was implemented on branch
`muse/osp-roadmap` with edits left in the working tree. The author's
host still has **Muse's Bash tool disabled** (Bubblewrap cannot start
it), so **no compiler, CMake, CTest or network command was run in this
session**; all checks below are pending the supervising runner on Linux
and Windows ( CMD with drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit/CUDA, localhost only):
  `cmake -S . -B build`, `cmake --build build`,
  `ctest --test-dir build` - must pass incl. the new
  `test_worker_net` (TCP round trip + wire privacy, auth, oversize
  bounds, allowlist denial + untargeted skip, agent execution + batch
  drain, lease/retry, cancellation, deadline, `max_jobs`/24 h/job-id
  limits, localhost-only refusal, bind receipt, allowlist units) plus
  the unchanged `test_worker` / `test_scheduler` /
  `test_compute_dispatch` suites (loopback protocol, pool and dispatch
  preserved).
- CLI (hermetic, synthetic only):
  `osp_cli --worker-net-demo` (ephemeral `127.0.0.1` coordinator, one
  `bench-h2o` job over TCP, agent executes via a canned reviewed
  adapter, then stops; prints net/policy/bounds provenance).
- Details, bounds, allowlist vocabulary, localhost-only rules and what
  stays out of scope (public bind, TLS, service startup, live engines):
  see `docs/WORKER-NETWORK.md`.

## What was exercised (OSP-MODEL-01 receipt - pending supervisor runs)

OSP-MODEL-01 (finished local inference adapter: model-side abstention,
strict structured-output validation, citation checks, private endpoint
configuration via env with redacted reports, richer test doubles; plus
offline `model-eval-v1` suite + harness, tuning-JSONL staging with a
training-permission gate and a staging-only interlock, and a static
readiness checklist with real operator prerequisites - no live calls,
downloads, hosted endpoints or training) was implemented on branch
`muse/osp-roadmap` with edits left in the working tree. The author's
host still has **Muse's Bash tool disabled** (Bubblewrap cannot start
it), so **no compiler, CMake, CTest or Git command was run in this
session**; all checks below are pending the supervising runner on Linux
and Windows ( CMD with drive-letter paths):

- Core-only offline build + `ctest` (no Qt/RDKit/CUDA, no model, no
  network): `cmake -S . -B build`, `cmake --build build`,
  `ctest --test-dir build` - must pass incl. the new
  `test_model_eval` (suite validity, 10/10 harness with exact
  aggregates, never-called gates, digest determinism, redacted
  reports, index-gated validation, prompt rebuild, export happy
  path/skips/interlock/escaping, record validation, readiness) plus
  the extended `test_inference` cases 15-25 (abstention, strict
  validator, citation checks, private config, richer doubles) and the
  unchanged suites (adapter, retrieval, route, compute preserved).
- CLI (hermetic, synthetic only):
  `osp_cli --inference-demo` (one canned exchange, strict verdict),
  `osp_cli --inference-eval` (10/10, precision 0.500, digest),
  `osp_cli --inference-readiness` (READY-TO-CONNECT + smoke command,
  never probes),
  `osp_cli --inference-export /tmp/osp-tuning.jsonl` (1 exported +
  1 training-denied skip; keep outside Git).
- Details, pinned ether0 Q6_K profile, endpoint privacy, eval/export
  gates and operator prerequisites: see `docs/MODEL-READINESS.md`.

## What was exercised (OSP-RELEASE-01 receipt - pending supervisor runs)

OSP-RELEASE-01 (cross-platform release readiness: GNUInstallDirs
install rules + local-only CPack TGZ/ZIP, full `LICENSE` + `NOTICE`,
versioned release metadata with license inventory / install layout /
acceptance checklist, CLI `--version` / `--release-check`,
`docs/BUILD.md` reproducible offline + native instructions,
`docs/RELEASE-CHECKLIST.md` acceptance gate with the Linux / Windows /
macOS / CUDA / engine / model evidence matrix) was implemented on
branch `muse/osp-roadmap` with edits left in the working tree. The
author's host still has **Muse's Bash tool disabled** (Bubblewrap cannot
start it), so **no compiler, CMake, CTest, install, packaging,
`nvidia-smi`, engine or model command was run in this session**; all
checks below are pending the supervising runner on Linux and Windows ( CMD with drive-letter paths, receipts outside Git):

- Core-only offline build + `ctest` (no Qt/RDKit/CUDA, no network):
  `cmake -S . -B build`, `cmake --build build`,
  `ctest --test-dir build` - must pass incl. the new `test_release`
  (version triplet, build honesty, inventory, layout, checklist, static
  assessment) plus the unchanged suites.
- CLI (offline, synthetic only): `osp_cli --version`
  (`0.1.0`, `rdkit=not-compiled cuda=not-compiled
  cpu-offline=supported`), `osp_cli --release-check` (inventory +
  layout + checklist + static PASS), plus the existing example
  workflows and `osp_export_routes` byte-reproducibility (default v1 +
  `--accounting --target mol-target`).
- Local install + packaging: `cmake --install build --prefix
  <local-prefix>` (layout matches `make_install_layout()`),
  `cpack -G TGZ` / `cpack -G ZIP`, installed-tree `--version` /
  `--release-check` smoke; archives and trees stay outside Git.
- Qt 6.12.1 + RDKit 2026.09.3 native build on Windows with the isolated
  SDK (`OSP_BUILD_GUI=ON OSP_WITH_RDKIT=ON`, native round-trip CTest,
  offscreen `osp_gui` smoke) re-evidenced fresh; native CUDA, live
  engines, live llama.cpp/ether0 and macOS stay optional with honest
  gaps (fallback/offline gates the release).
- Details: `docs/BUILD.md`, `docs/RELEASE-CHECKLIST.md`,
  `docs/RELEASE-VERIFICATION.md` (OSP-RELEASE-01 section; unresolved
  flags preserved).

## Licensing

- Source: Apache-2.0 (`LICENSE`, `NOTICE`, SPDX headers on every file).
- Dependencies and data: see `docs/LICENSE-MANIFEST.md`.
- Fixture data: synthetic, created for this project, Apache-2.0.

## Roadmap

See `PLAN.md` - this milestone is the "first draft" paragraph; milestones 1-5
cover the Qt editor + RDKit adapter, route graph + evidence, thermo/energy
separation, compute workers and the optional local inference adapter.
