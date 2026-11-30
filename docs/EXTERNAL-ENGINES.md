# External computation adapters (OSP-CALIB-04)

Typed tblite/xTB and CP2K interfaces plus the planned Psi4 reference
adapter, behind a portable C++ runner seam. Core API: declared in
`src/core/osp/external_compute.hpp`, implemented in
`src/core/external_compute.cpp`, exercised by
`tests/test_external_compute.cpp` (offline, deterministic).

## What the milestone adds

- `EngineKind::Psi4` on the OSP-BUILD-04 seam (`probe_engines` order is
  now rdkit, tblite, xtb, cp2k, psi4) with PATH-lookup probing for the
  `psi4` binary and CPU-only acceleration (no CUDA path).
- Typed configs with closed vocabularies, XYZ allowlisting (H/C/N/O,
  1-20 atoms) and deterministic rendering:
  `TbliteConfig` (library-only, renders `CalcRequest`),
  `XtbConfig` (`--gfn`, `--charge`, `--uhf`, `--alpb`),
  `Cp2kConfig` (minimal Quickstep ENERGY deck),
  `Psi4Config` (minimal molecule/set/energy deck).
- Portable runner interface: `RunnerInvocation` (allowlisted bare
  executable, `argv` array, isolated scratch root/leaf, bare input
  filename, explicit `timeout_ms`, closed `expected_units`, verbatim
  `method_label`) validated by `validate_invocation` without executing
  anything, executed through the injected `ExternalRunner` hook by
  `run_external`.
- Safety gates: executable allowlists per engine, argv arrays never joined
  through a shell, scratch isolation (`validate_scratch_path`,
  `make_isolated_scratch_dir`), timeout downgrade on wall-time overrun,
  native-unit/engine/version provenance on every `ExternalResult`, and a
  closed `ConvergenceState` trust gate (`finalize_external_result`,
  `to_calc_result` with explicit Hartree to kJ/mol conversion).
- Calibration linkage: `tblite/xtb/cp2k/psi4_config_recipe` derive
  schema-valid `CalculationRecipe` records for the ORD-calibration
  comparison path.
- Allowlisted benchmarks: H2, H2O, CH4 XYZ plus four pinned H2O cases
  (`external_benchmark_cases`) and illustrative synthetic captured logs
  with deterministic parsers (`parse_xtb/tblite/cp2k/psi4_output`).

## Installed-engine prerequisites (live runs only, never needed to build)

The default build is CPU-only and offline: no engine is linked, spawned
or probed by the build or tests. Install an engine only for live runs
outside CTest, then invoke it through an out-of-core spawner that honours
the validated invocation (bare executable from PATH, argv array, staged
input file under the isolated scratch leaf, timeout kill).

| Engine | Role | Bare executable allowlist | Notes |
|---|---|---|---|
| tblite | screening (library-only) | none (no runner) | link optionally in a later milestone; this milestone validates configs and parses library-shaped captures only |
| xTB | screening | `xtb`, `xtb.exe` | CPU-only `--gfn 1/2`, `--charge`, `--uhf`, `--alpb water`; needs the GFN parameter data the upstream `xtb` install ships |
| CP2K | DFT | `cp2k`, `cp2k.ssmp`, `cp2k.psmp` (plus `.exe`) | CPU-only Quickstep ENERGY deck; needs upstream `BASIS_SET`/`POTENTIAL` data files alongside the install |
| Psi4 | DFT/wavefunction reference | `psi4`, `psi4.exe` | gas-phase `scf`/`b3lyp`/`mp2` on `sto-3g`/`cc-pvdz`/`def2-svp`; reference use only where the host provides it |

Upstream sources and versions are operator choices; record the exact
`engine --version` string in any live-run receipt. Licenses are per
upstream (engines are never linked by the core, only invoked as separate
processes, except a future optional tblite link): review the upstream
terms before installing, especially CP2K (GPL-family). The core
distribution stays Apache-2.0.

Suggested CPU-only installs are documented upstream (conda-forge
`xtb`, `cp2k`, `psi4` builds are the usual portable route). Keep engine
binaries on PATH and keep basis/potential data with the engine install,
never in this repository.

## Available verification (kept separate)

### Exercised here: offline deterministic checks (no engines)

- `tests/test_external_compute.cpp`: allowlists, argv shape, scratch
  isolation (POSIX and `C:/` drive-letter paths), job keys, invocation
  validation, offline `EngineUnavailable`, invalid-never-executes,
  timeout downgrade, trust gate, Hartree to kJ/mol conversion,
  XYZ allowlisting, typed config vocabularies and deck rendering,
  recipe schema validity, benchmark determinism, captured-output
  completed/non-converged/invalid parser paths, Psi4 compatibility and
  provenance labels.
- Existing suites updated for the five-engine seam:
  `test_engine_adapters` (probe size/order) and `test_scheduler`
  (Psi4 CPU-only acceleration).

Run the offline suite with the normal CMake entry points (supervisor
runs CMake/CTest outside the model; Bash is disabled on this host):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

On Linux host, the Linux Release build and CTest are pending supervisor
runs. Windows validation is pending.

### Not exercised here: live-engine runs (require installs)

No live `xtb`, `cp2k`, `psi4` or native `tblite` run was performed in
this milestone: no such binaries were assumed present, no process was
spawned from the core or tests, and no captured live output is stored in
Git. A live-run receipt must record, per invocation, the allowlisted
executable, argv array, scratch leaf, timeout, native units, engine
version, convergence statement and wall time, and must keep
non-converged energies unknown.

When engines are installed, the supervisor can smoke-test discovery
without running calculations (Windows CMD on Windows, drive-letter
paths; Linux shell on Linux host):

```bat
where xtb & where cp2k & where psi4
build\src\cli\osp_cli.exe --compute-demo
```

```sh
command -v xtb; command -v cp2k; command -v psi4
./build/src/cli/osp_cli --compute-demo
```

Live single-point runs stay manual and out-of-tree: stage the rendered
deck from `xtb/cp2k/psi4_to_invocation` under an `osp-scratch` leaf,
run the allowlisted binary with the validated argv array and timeout,
then parse the log with the matching `parse_*_output` helper and file
the receipt outside Git. Scratch leaves, engine logs and credentials
stay outside Git (see `.gitignore`).

## Live xtb runner for workers (OSP-ENGINE-01)

The core still never spawns processes. The separate `osp_engines` library
(`src/engines/`) provides the injected pieces for xtb:

- `run_process`: argv-array launch (CreateProcessW / fork+execv), captured
  stdout/stderr, per-child environment (OMP_NUM_THREADS), hard timeout
  that kills the child, launch errors reported explicitly.
- `locate_xtb`: explicit path, `OSP_XTB`, then PATH; the file name must be
  on the core executable allowlist.
- `make_process_runner`: the real `ExternalRunner` - isolated scratch
  directory (default: canonical temp dir + `osp-xtb`, which passes the core
  path rules even with Windows 8.3 names), input staging, parse, cleanup.
- `parse_xtb_run_output`: accepts a result only with exit code 0, "normal
  termination", "convergence criteria satisfied" and a TOTAL ENERGY line
  in Eh (checked against real xtb 6.8.0 output); non-convergence and
  abnormal termination keep the energy unknown.
- `make_xtb_engine_run`: worker `EngineRun` mapping CalcRequest (gfn1/gfn2,
  gas or ALPB(water), charge/spin) to one single point per species using
  built-in experimental reference geometries with explicit hydrogens
  (bench-h2, -h2o, -nh3, -ch4, -co2, -hcn, -formaldehyde, -ethene, -ethyne,
  -ethane, -methanol).

Verified on Windows with xtb 6.8.0 (conda-forge, isolated environment
C:\osp-deps\xtb): GFN2 single points through a remote worker
gave water -13312.26, ammonia -11620.82 and methane -10961.87 kJ/mol
(-5.0704, -4.4262, -4.1752 Eh). The live CTest case runs whenever xtb is
found and returns early otherwise.
