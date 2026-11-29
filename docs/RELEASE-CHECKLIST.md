# Release acceptance checklist (OSP-RELEASE-01)

Cross-platform release readiness for Organic Synthesis Planner 0.1.0 on
branch `muse/osp-roadmap` (edits left in the working tree). This is the
acceptance gate: every required row must be evidenced by a supervisor
run on Linux host (Linux shell) or Windows (Windows CMD with drive-letter
paths); optional rows record honest gaps and never block on missing
hardware. The static code-side list is `make_release_checklist()` and is
printed by `osp_cli --release-check`; this document is the evidence log
the supervisor fills in. Packaging stays local (`cmake --install`,
`cpack` TGZ/ZIP); repository publication and hardware checks are out of
scope and stay flagged honestly. Unresolved verification flags below are
preserved and are not removed by this milestone.

## How to evidence

- Run each row's evidence command, file the output outside Git (receipts,
  logs, archives and install trees are ignored; see `.gitignore`), and
  mark the row with host, date and result.
- Required rows gate the release. Optional rows pass with an honest gap
  receipt (e.g. `NotInstalled` CUDA with CPU fallback, `ready-to-connect`
  model, `macOS untested - no host`).
- Never claim a build, test, package, GPU, engine or model run that has
  no receipt. `osp_cli --release-check` reports static code-side facts
  only; it never substitutes for a supervisor run.

## Install / packaging / license (required)

- [ ] `offline-build` - Core-only offline build passes on Linux host and
  Windows (see `docs/BUILD.md`). Evidence: configure + build logs.
- [ ] `ctest-core` - Offline CTest suite passes on Linux host and Windows
  (no Qt/RDKit/CUDA), incl. the new `test_release` cases (version,
  build honesty, inventory, layout, checklist, static assessment).
- [ ] `install-local` - `cmake --install build --prefix <local-prefix>`
  produces the `make_install_layout()` tree on Linux host and Windows;
  installed `osp_cli --version` and `--release-check` run offline.
- [ ] `package-local` - `cpack -G TGZ` and `cpack -G ZIP` succeed from
  the build directory; archives contain binaries, headers, docs and
  `LICENSE`/`NOTICE`; archives and install trees stay outside Git.
- [ ] `license-notices` - `LICENSE` (full Apache-2.0) + `NOTICE`
  installed; every project source file carries an SPDX header;
  `docs/LICENSE-MANIFEST.md` covers OSP-RELEASE-01 with no linked
  GPL/AGPL.
- [ ] `docs-build` - `docs/BUILD.md` steps reproduce the rows above on
  a clean checkout (pinned offline + native Qt/RDKit/CUDA/engine
  instructions for Linux/Windows/macOS).

## Example workflows (required, synthetic only)

- [ ] `example-cli` - CLI workflows over approved synthetic fixtures on
  Linux host and Windows: default ranking, `--objective energy`,
  `--prefer-safer-reagents`, `--list-targets`, `--list-workbench`,
  `--search-routes --target mol-target` (ranked) and `--target
  mol-blocked` (unsupported abstention), `--decode`/`--roundtrip`
  `smiles "CCO.CC"`, `--compute-capabilities`, `--compute-dispatch`,
  `--worker-net-demo`, `--inference-demo`, `--inference-eval`
  (10/10), `--inference-readiness`, `--version`, `--release-check`.
- [ ] `export-repro` - Two `osp_export_routes` runs are byte-identical
  (`cmp` / `fc /b`) on Linux host and Windows, for both the default v1 table
  and `--accounting --target mol-target`.
- [ ] `workbench-offline` - Workbench decode/round-trip over the fixture
  educational allowlist passes without RDKit; the RDKit gap reports
  `codec-unavailable` / `not-compiled` explicitly.
- [ ] `engines-offline` - External-adapter and dispatch suites pass with
  synthetic captured-output runners; no engine binary is spawned.
- [ ] `model-offline` - Inference doubles, `model-eval-v1` (10/10,
  precision 0.500), tuning-export staging (1 exported + 1
  training-denied skip) and the static readiness checklist pass with
  the endpoint never probed.
- [ ] `cuda-fallback` - Default `OSP_WITH_CUDA=OFF` build reports
  `not-compiled` / `not-probed` with explicit `cpu` fallback reasons
  and the synthetic batch still completes.

## Real Qt / RDKit on Windows (required)

- [ ] `qt-rdkit-native` - Windows CMD native build with the isolated SDK
  (`OSP_BUILD_GUI=ON OSP_WITH_RDKIT=ON`,
  `CMAKE_PREFIX_PATH=C:/osp/osp-deps/sdk/Library`, Qt 6.12.1 +
  RDKit 2026.09.3): `ctest` passes incl. native SMILES/MOL/SDF
  round trips, CLI `--roundtrip smiles "CCO.CC"` uses the RDKit codec,
  and `osp_gui` starts with `QT_QPA_PLATFORM=offscreen`. Prior
  integrated verification reported this passing; this milestone
  re-evidences it with fresh supervisor receipts (configure log,
  `ctest` output, CLI/GUI outputs filed outside Git) rather than
  relying on the earlier record.

## Platform matrix (what actually ran)

| Platform | Build | CTest | Install | Package | Status |
|---|---|---|---|---|---|
| Linux (Linux host) | pending supervisor | pending supervisor | pending supervisor | pending TGZ/ZIP | required, no run claimed here |
| Windows (Windows MSVC) | pending supervisor | pending supervisor | pending supervisor | pending ZIP | required, no run claimed here |
| macOS | documented, untested | documented, untested | n/a | n/a | optional (`macos-build`), no host claimed |

- [ ] `linux-strata` (required) - Linux host shell receipts filed outside
  Git.
- [ ] `windows-apache` (required) - Windows CMD receipts filed outside
  Git.
- [ ] `macos-build` (optional) - macOS receipts if a host is available;
  otherwise the honest gap (`documented, untested - no host`) stands.

## CUDA / engines / model (fallback required, hardware optional)

| Capability | Offline/fallback (required) | Native/live (optional) |
|---|---|---|
| CUDA | `cuda-fallback`: `NotProbed` + CPU fallback, suite passes | `cuda-native`: Toolkit + `nvidia-smi` + `-DOSP_WITH_CUDA=ON` build + `ctest` + CLI; `NotInstalled`/`ProbeFailed` with fallback is an honest pass |
| Engines | `engines-offline`: adapters + dispatch over synthetic runners | `engines-live`: manual allowlisted single-points under `osp-scratch` with per-invocation receipts outside Git |
| Model | `model-offline`: doubles/eval/export/readiness, never probed | `model-live`: operator starts pinned ether0 Q6_K server, health-probes it, runs reviewed live queries; `ready-to-connect` until then |

- [ ] `cuda-native` (optional) - Native receipts on Linux host and/or Windows
  if a Toolkit + GPU exist; otherwise the CPU-fallback receipt stands.
- [ ] `engines-live` (optional) - Manual receipts only when engines are
  installed; no live run is required to release.
- [ ] `model-live` (optional) - Operator-owned; the build never performs
  it. Live llama.cpp/ether0 stays `ready-to-connect` (see
  `READY_TO_CONNECT.md`): no install, port, process or weights on the
  operator workstation at last check.

## Publication and hardware honesty (required)

- [ ] `no-publication` - No repository publication step was run; no
  credentials, caches, weights, tuning exports, eval receipts, engine
  logs, install trees, packages or scratch CSVs are committed.
- [ ] `hardware-honesty` - GPU, engine and model presence is claimed only
  from `nvidia-smi` / `--version` / `/health` receipts filed outside
  Git. This session ran no hardware command (Bash disabled) and claims
  no hardware availability.

## Unresolved verification flags (preserved, not removed)

1. OSP-BUILD-06-era chain notes in `docs/RELEASE-VERIFICATION.md`
   (predecessor commit/test-receipt history) stay as written.
2. macOS build instructions are documented and untested (no host).
3. Native CUDA compile/probe needs a Toolkit + GPU receipt (Linux host
   and/or Windows); until then only CPU fallback is evidenced.
4. Live engine runs need operator installs plus per-invocation receipts;
   until then only offline adapters are evidenced.
5. Live llama.cpp/ether0 needs the operator workstation endpoint
   (install + weights + server + health probe); until then the
   integration stays `ready-to-connect`.
6. Repository publication is out of scope; packaging evidence is local
   archives only.
7. This milestone's own supervisor runs (builds, tests, installs,
   packages, Qt/RDKit native) are pending; nothing above is marked
   complete until their receipts exist outside Git.

## Supervisor commands (copy-paste)

Linux (Linux host shell):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --version
./build/src/cli/osp_cli --release-check
cmake --install build --prefix /tmp/osp-install
cpack -G TGZ
cpack -G ZIP
```

Windows CMD (Windows, drive-letter paths):

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --version
build\src\cli\osp_cli.exe --release-check
cmake --install build --prefix C:\Temp\osp-install
cpack -G ZIP
```

Qt 6 + RDKit native on Windows, native CUDA, engine discovery and model
readiness commands are in `docs/BUILD.md`. File every receipt outside
Git.
