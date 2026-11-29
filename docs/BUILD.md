# Reproducible builds: offline default and native options (OSP-RELEASE-01)

How to build, test, install and package Organic Synthesis Planner
reproducibly on Linux, Windows and macOS. The default build is CPU-only
and fully offline (C++20 compiler + CMake >= 3.22, no network); Qt 6,
RDKit C++ and CUDA are configure-time opt-ins that warn and fall back
when absent. All example workflows use synthetic low-risk educational
fixtures; no real chemistry, prices, energetics or literature are needed
to build or test. Packaging is local only (`cmake --install`, `cpack`
TGZ/ZIP); nothing uploads or publishes.

Remote Windows commands run on Windows using CMD (or explicit PowerShell)
with drive-letter paths. Linux host's local shell is Linux.

## Supported configurations

| Option | Default | Needs | Fallback when absent |
|---|---|---|---|
| `OSP_BUILD_GUI=ON` | OFF | local Qt 6 (`find_package(Qt6 Widgets)`) | warning, GUI skipped |
| `OSP_WITH_RDKIT=ON` | OFF | local RDKit C++ (`find_package(RDKit)`, SMILES + FileParsers) | warning, core-only; codec reports `not-compiled` |
| `OSP_WITH_CUDA=ON` | OFF | CUDA Toolkit + `nvcc` (`find_package(CUDAToolkit)` + CUDA compiler) | warning, CPU-only probe stub |
| `OSP_BUILD_TESTS=ON` | ON | nothing beyond the compiler | n/a |

If an optional dependency is requested but not found, CMake emits a
warning and continues with the core-only build. The core, CLI, tests and
route exporter never require Qt, RDKit, CUDA, engines, a model or the
network.

## Prerequisites

- C++20 compiler: MSVC 2022 (Windows), GCC 13+ (Linux) or Apple Clang
  (macOS). Exercised: MSVC 14.44.35207 x64 (`/std:c++20 /W4 /utf-8`),
  Linux g++ 13 (`-std=c++20 -Wall -Wextra -Werror` where used).
- CMake >= 3.22 (exercised: 4.4.4) and Ninja 1.12.1 (Windows) or Make
  (Linux/macOS).
- No downloads at configure or build time: the build never fetches
  packages, weights, corpora or engine data.

## Reproducible offline build (default, CPU-only)

Linux (Linux host shell):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --version
./build/src/cli/osp_cli --release-check
```

Windows CMD (Windows, drive-letter paths):

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set PATH=C:\osp-deps\sdk\Library\bin;%PATH%
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --version
build\src\cli\osp_cli.exe --release-check
```

macOS (documented, untested here - no host claimed):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --version
```

Expected CPU-only receipts: `osp_cli --version` prints `0.1.0` with
`rdkit=not-compiled cuda=not-compiled cpu-offline=supported`;
`--compute-capabilities` reports `OSP_WITH_CUDA=OFF` / `not compiled` /
`not-probed`; engines report local PATH states (tblite stays
`not-probed` as library-only); the synthetic H2O batch completes with
xtb falling back to `cpu (cuda-not-probed)`.

## Example workflows (offline, synthetic only)

```sh
./build/src/cli/osp_cli --objective reagent-cost
./build/src/cli/osp_cli --prefer-safer-reagents
./build/src/cli/osp_cli --list-targets
./build/src/cli/osp_cli --list-workbench
./build/src/cli/osp_cli --search-routes --target mol-target --objective reagent-cost
./build/src/cli/osp_cli --search-routes --target mol-blocked
./build/src/cli/osp_cli --decode smiles "CCO.CC"
./build/src/cli/osp_cli --roundtrip smiles "CCO.CC"
./build/src/cli/osp_cli --compute-capabilities
./build/src/cli/osp_cli --compute-dispatch
./build/src/cli/osp_cli --worker-net-demo
./build/src/cli/osp_cli --inference-demo
./build/src/cli/osp_cli --inference-eval
./build/src/cli/osp_cli --inference-readiness
./build/osp_export_routes > /tmp/r1.csv
./build/osp_export_routes > /tmp/r2.csv
cmp /tmp/r1.csv /tmp/r2.csv
./build/osp_export_routes --accounting --target mol-target > /tmp/acct.csv
```

Windows CMD uses `build\src\cli\osp_cli.exe`, `build\osp_export_routes.exe`
and `fc /b` for the byte comparison, with drive-letter scratch paths
(e.g. `C:\Temp\r1.csv`). Keep scratch CSVs, caches, exports and receipts
outside Git (see `.gitignore`).

## Native Qt 6 + RDKit build on Windows (isolated SDK)

Windows hosts an isolated conda-forge SDK with Qt 6.12.1 and RDKit
2026.09.3 at `C:/osp/osp-deps/sdk/Library` (Windows CMD,
drive-letter paths):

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
Expected native receipts: CTest passes including
`rdkit_smiles_mol_sdf_round_trips_when_built`; CLI `--decode` /
`--roundtrip` use the RDKit codec (`rdkit: compiled`); the Qt workbench
starts offscreen with no dialogs or network. File the configure log,
`ctest` output and CLI/GUI receipts outside Git. Qt stays dynamically
linked; review LGPL obligations before shipping a GUI binary.

## Native CUDA build (optional, Toolkit + GPU)

Install only for native verification, never for the default build: an
NVIDIA driver plus a CUDA Toolkit that ships `nvcc` and `cudart`. Record
the exact `nvcc --version` and `nvidia-smi` strings in the receipt. A
host with a Toolkit but no GPU reports `NotInstalled` (zero devices);
a broken runtime reports `ProbeFailed`. Both are honest non-fatal states
with CPU fallback. The Toolkit is an operator install under NVIDIA's own
license and is never redistributed from this repository.

Linux (Linux host shell):

```sh
nvidia-smi
nvcc --version
cmake -S . -B build-cuda -DCMAKE_BUILD_TYPE=Release -DOSP_WITH_CUDA=ON
cmake --build build-cuda
ctest --test-dir build-cuda --output-on-failure
./build-cuda/src/cli/osp_cli --compute-capabilities
./build-cuda/src/cli/osp_cli --compute-dispatch
```

Windows CMD (Windows, drive-letter paths):

```bat
nvidia-smi
nvcc --version
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set PATH=C:\osp-deps\sdk\Library\bin;%PATH%
cmake -S . -B build-cuda -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSP_WITH_CUDA=ON
cmake --build build-cuda
ctest --test-dir build-cuda --output-on-failure
build-cuda\src\cli\osp_cli.exe --compute-capabilities
build-cuda\src\cli\osp_cli.exe --compute-dispatch
```

File the native receipt outside Git: Toolkit/driver/GPU strings, CMake
configure log (native probe enabled vs. CPU-only fallback warning),
`ctest` output and both CLI outputs. On a GPU-less host the honest
`NotInstalled`/`ProbeFailed` receipt with CPU fallback and the same
synthetic batch completing is a pass for fallback, not a failure. Full
dispatch semantics are in `docs/CUDA.md`.

## External engines (operator installs, never linked)

The default build links, spawns and probes no engine. Install an engine
only for live runs outside CTest (usual portable route: conda-forge
`xtb`, `cp2k`, `psi4` builds; keep binaries on PATH and basis/potential
data with the engine install, never in this repository). Review upstream
terms before installing, especially CP2K (GPL-family). Discovery
smoke test without running calculations:

```sh
command -v xtb; command -v cp2k; command -v psi4
./build/src/cli/osp_cli --compute-demo
```

```bat
where xtb & where cp2k & where psi4
build\src\cli\osp_cli.exe --compute-demo
```

Live single-point runs stay manual and out-of-tree: stage a rendered
deck under an `osp-scratch` leaf, run the allowlisted binary with the
validated argv array and timeout, parse the log with the matching
`parse_*_output` helper, and file the per-invocation receipt (argv,
scratch leaf, timeout, units, engine version, convergence, wall time)
outside Git. Scratch leaves, engine logs and credentials stay outside
Git. See `docs/EXTERNAL-ENGINES.md`.

## Private model integration (operator workstation, opt-in)

No model, weights, GPU or network is needed to build or test. The pinned
live profile (ether0 Q6_K via llama.cpp, 16,384 context, one slot, Flash
Attention, Q8_0 K/V cache, GPU offload auto; 32,768 context as a measured
secondary profile) stays an operator prerequisite on the private
workstation: install llama.cpp (MIT), provide the operator's own weights
file (model license per release, never committed or downloaded by the
build), start the private server exactly as printed by
`osp_cli --inference-readiness`, health-probe it (`curl
http://gpu-node:8080/health` for the default host/port), and optionally
export `OSP_INFERENCE_HOST` / `OSP_INFERENCE_PORT` (never commit them).
The adapter, eval harness, tuning exporter and readiness checklist never
open a socket or probe the endpoint. Until the operator reports the
endpoint up, integration stays `ready-to-connect` (see
`READY_TO_CONNECT.md` and `docs/MODEL-READINESS.md`). No training is
performed in this queue.

## Install and local packaging (no publication)

Install to a local prefix outside Git (portable layout: `bin/`,
`lib/`, `include/core/`, `share/doc/`, `share/licenses/`; Windows adds
`.exe`). The expected tree is `make_install_layout()` and is printed by
`osp_cli --release-check`:

```sh
cmake --install build --prefix /tmp/osp-install
ls /tmp/osp-install/bin /tmp/osp-install/share/licenses/OrganicSynthesisPlanner
```

```bat
cmake --install build --prefix C:\Temp\osp-install
dir C:\Temp\osp-install\bin
```

Package locally from the build directory (TGZ/ZIP archives land in the
build tree, already outside Git):

```sh
cmake --build build
cpack -G TGZ
cpack -G ZIP
```

```bat
cmake --build build
cpack -G ZIP
```

Verify the archive contains the binaries, headers, docs
(`README/PLAN/LICENSE-MANIFEST/BUILD/RELEASE-CHECKLIST/RELEASE-VERIFICATION`)
and `LICENSE`/`NOTICE`, and that installed `osp_cli --version` and
`--release-check` run offline. Keep install trees and archives outside
Git (`install-tree/`, `dist/`, `*.tar.gz`, `OrganicSynthesisPlanner-*.zip`
are ignored). No repository publication step is part of this milestone.

## Reproducibility notes

- Deterministic outputs: route export CSVs (default v1 and
  `--accounting`), eval digests, tuning JSONL, cache TSV and CLI tables
  are byte-stable for the same inputs (fixed order, fixed precision,
  unknowns as literal `unknown`/`<unknown>`, never zero-filled).
- Offline by construction: no configure/fetch step, no test and no CLI
  verb opens a socket except the opt-in localhost `--worker-net-demo`
  (ephemeral `127.0.0.1`, nothing persists).
- CPU-only default: `OSP_WITH_CUDA=OFF` links no CUDA; CUDA execution
  stays decision-only with explicit CPU-fallback reasons.
- Synthetic-only fixtures: every dataset, board, XYZ record, payload
  and example structure is illustrative low-risk educational data
  (Apache-2.0); nothing is presented as a prediction, price, measured
  energy or toxicology result.

## What was exercised vs. pending (honest receipt)

This milestone's author host has Muse's Bash tool disabled (Bubblewrap
cannot start it), so no compiler, CMake, CTest, packaging, `nvidia-smi`,
engine or model command was run in this session. All builds, tests,
installs and packages below are pending the supervising runner on
Linux host (Linux shell) and Windows (Windows CMD with drive-letter paths);
file every receipt outside Git:

- Core-only offline build + `ctest` on Linux host and Windows (must pass
  incl. the new `test_release` cases and `--version`/`--release-check`).
- Qt 6 + RDKit native build on Windows with the isolated SDK (see above)
  incl. native round-trip CTest and offscreen `osp_gui` smoke.
- Local install + CPack TGZ/ZIP on Linux host and Windows; installed-tree
  `--version`/`--release-check` smoke.
- Native CUDA, live engines, live model and macOS stay optional with
  honest gaps: fallback/offline behavior gates the release, hardware
  and live runs are evidenced only when actually run. Unresolved
  verification flags are preserved in `docs/RELEASE-CHECKLIST.md` and
  `docs/RELEASE-VERIFICATION.md` and are not removed by this milestone.
