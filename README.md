# Organic Synthesis Planner

Local-first C++20 application scaffold for comparing multi-step organic
synthesis routes. This repository implements the **first draft** defined in
`PLAN.md`: a dependency-light core, a command-line demo, CTest checks and a
configure-optional Qt 6 shell.

> **Important - data status.** Every molecule, reagent, cost, energy and
> hazard value in this milestone is **illustrative synthetic fixture data**
> (`src/core/fixtures.cpp`, dataset `synthetic-fixture-v1`). Nothing here is
> a chemistry prediction, a real catalog price or a real toxicology result,
> and no placeholder is presented as a prediction.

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
- **Safer-reagents toggle** as a *data-driven filter*: routes containing a
  reagent curated `ScreenedCaution` are excluded and the exclusion count is
  reported. Reagents with `Unknown` hazard are **not** excluded - absence of
  a hazard record is not evidence of safety - and stay visible with their
  status.
- **Empty cases handled explicitly:** no routes for a target vs. every route
  filtered out (`NoRouteReason`).
- **CLI demo** (`src/cli/main.cpp`) and **CTest checks** (`tests/`).
- **Qt 6 Widgets shell** (`src/gui/`) built only when Qt 6 is found locally
  and `OSP_BUILD_GUI=ON`.

## Building

The core, CLI and tests require only a C++20 compiler and CMake >= 3.22.
Qt 6 and RDKit are optional at configure time; the build works fully offline.

### Windows (MSVC, what was exercised on Windows)

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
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
| `OSP_WITH_RDKIT=ON` | OFF | local RDKit C++ (adapter lands in milestone 1) |
| `OSP_BUILD_TESTS=ON` | ON | nothing beyond the compiler |

If an optional dependency is requested but not found, CMake emits a warning
and continues with the core-only build.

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
  break, data-driven safer-reagents filter (caution removed, unknown hazard
  kept visible), explicit filtered-out empty result, objective parsing, and
  fixture provenance declaring synthetic data.
- `osp_cli` demo runs: default ranking, `--objective energy`,
  `--prefer-safer-reagents`, `--list-targets`, unknown-objective error path.

Qt 6 and RDKit are **not installed on Windows**, so the GUI shell and RDKit
adapter were not compiled there; they are written, configure-guarded and
documented, and their build instructions above are untested on this host.

## Licensing

- Source: Apache-2.0 (`LICENSE`, SPDX headers on every file).
- Dependencies and data: see `docs/LICENSE-MANIFEST.md`.
- Fixture data: synthetic, created for this project, Apache-2.0.

## Roadmap

See `PLAN.md` - this milestone is the "first draft" paragraph; milestones 1-5
cover the Qt editor + RDKit adapter, route graph + evidence, thermo/energy
separation, compute workers and the optional local inference adapter.
