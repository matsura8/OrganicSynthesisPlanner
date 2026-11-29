# Multicore and optional CUDA (OSP-COMPUTE-01)

Completes real CPU scheduling and makes the optional CUDA build plus
compatible first-principles task dispatch testable. Core API: capability
snapshot and batch dispatch in `src/core/osp/compute_dispatch.hpp` /
`src/core/compute_dispatch.cpp`, hardened pool in
`src/core/osp/scheduler.hpp` / `src/core/scheduler.cpp`, native probe seam
in `src/core/osp/cuda_probe.hpp` with `src/core/cuda_probe.cpp` (CPU-only
fallback) and `src/core/cuda_probe.cu` (native, Toolkit only). Checks:
`tests/test_compute_dispatch.cpp` plus build-aware CUDA cases in
`tests/test_scheduler.cpp`. All offline and deterministic; no GPU required.

## What this milestone adds

- Hardened `ComputeScheduler`: every outcome mutation happens under the
  scheduler mutex together with the in-flight count update, so `wait_idle()`
  returns only after every submitted outcome is recorded. Submission-order
  reporting, cooperative deadlines/cancellation, echo checks and the
  Completed trust gate are unchanged.
- Optional native CUDA build behind `OSP_WITH_CUDA` (default `OFF`):
  `find_package(CUDAToolkit)` plus a CUDA compiler check, `OSP_WITH_CUDA`
  compile definition, `cuda_probe.cu` with
  `cudaGetDeviceCount`/`cudaGetDeviceProperties`, link to `CUDA::cudart`.
  Without a Toolkit the configure step warns and falls back to the CPU-only
  stub, so the build never fails on a GPU-less host.
- Portable capability discovery: `discover_compute_capabilities()` combines
  an injected `EngineProbe`, an injected `CudaProbe` and the worker policy
  (`default_worker_count()` or an explicit override). Empty hooks report
  `NotProbed`, never assumed.
- Deterministic first-principles dispatch: `dispatch_external_batch()` for
  xTB/CP2K/Psi4 `RunnerInvocation` tasks and `dispatch_calc_batch()` for
  `CalcRequest` tasks (tblite path) over the real pool. Invalid invocations
  never execute, every number passes the external plus scheduler trust
  gates, outcomes return in submission order, and each outcome records its
  `AccelerationDecision` with an explicit CPU-fallback reason.
- CUDA execution stays decision-only: only `xtb` has a CUDA path and only
  on probed devices with compute capability >= 3.5; `rdkit`, `tblite`,
  `cp2k` and `psi4` report `cpu` with `no CUDA path`. A qualifying xtb task
  records `mode=cuda` as an advisory for an out-of-core spawner, but the
  injected runner still executes (CPU in tests/CLI).
- CLI: `--compute-capabilities` (offline snapshot), `--compute-dispatch`
  (synthetic H2O batch over the pool) and an extended `--compute-demo`
  that appends both sections. All use synthetic captured-output runners.

## Default CPU-only offline build (supported)

Requires only a C++20 compiler and CMake >= 3.22. No CUDA, no engines, no
network. This is the build the CTest suite exercises.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --compute-capabilities
./build/src/cli/osp_cli --compute-dispatch
```

Expected CPU-only receipts: `cuda build` reports `OSP_WITH_CUDA=OFF`,
`cuda native` reports `not compiled`, the native probe reports `not-probed`,
engines report local PATH states (tblite stays `not-probed` as
library-only), and the synthetic H2O batch completes 3/3 runner tasks plus
the tblite Calc task with xtb falling back to `cpu (cuda-not-probed)`.

## Optional native CUDA build (requires a Toolkit)

Install only for native verification, never for the default build:

- NVIDIA driver for your GPU plus a CUDA Toolkit that ships `nvcc` and
  `cudart` (any recent Toolkit that supports your driver; record the exact
  `nvcc --version` and `nvidia-smi` strings in the receipt).
- `nvidia-smi` must list at least one GPU for an `Available` probe; a host
  with a Toolkit but no GPU reports `NotInstalled` (zero devices), and a
  host with a broken runtime reports `ProbeFailed`. All three are honest
  non-fatal states with CPU fallback.
- The core distribution stays Apache-2.0; the Toolkit is an optional
  operator install under NVIDIA's own license and is never redistributed
  from this repository.

## Native verification (kept separate)

### Exercised here: offline deterministic checks (no GPU)

- `tests/test_compute_dispatch.cpp`: capability discovery (injected and
  empty probes), benchmark task validity (shared H2O allowlisted; xtb
  stages XYZ verbatim, cp2k/psi4 stage rendered decks embedding the H2O
  records), runner happy
  path with xtb-cuda / cp2k-cpu / psi4-cpu decisions and Hartree to kJ/mol
  conversion, NotProbed and too-old-GPU CPU fallbacks, invalid-never-runs,
  offline `EngineUnavailable`, non-converged and timeout downgrades,
  determinism across runs, 6-task ordering, worker-0 clamping, Calc batch
  (tblite CPU-only, xtb CUDA), and 20-job `wait_idle()` determinism under
  concurrent `outcomes()` polling.
- `tests/test_scheduler.cpp`: existing pool/validation/cancel/deadline
  cases plus build-aware `cuda_support_compiled()` assertions and the
  `native_cuda_probe_reports_honestly_without_throwing` case (empty hook
  and `NotProbed` when CPU-only; `Available`/`NotInstalled`/`ProbeFailed`
  explicitly when native).

Run the offline suite with the normal CMake entry points (the supervisor
runs CMake/CTest outside the model; Bash is disabled on this host):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

On Linux host the Linux Release build and CTest are pending supervisor runs.
Windows validation is pending.

### Not exercised here: native CUDA runs (require a Toolkit + GPU)

No native CUDA compile or `nvidia-smi` probe was performed in this
milestone: the author's host has Muse's Bash tool disabled (Bubblewrap
cannot start it), so no compiler, CMake, CTest, `nvidia-smi` or GPU query
was run in this session, and no GPU availability is claimed. The steps
below are for the supervising runner on Linux host (Linux shell) and Windows
(Windows CMD with drive-letter paths).

Linux (Linux host) native check:

```sh
nvidia-smi
nvcc --version
cmake -S . -B build-cuda -DCMAKE_BUILD_TYPE=Release -DOSP_WITH_CUDA=ON
cmake --build build-cuda
ctest --test-dir build-cuda --output-on-failure
./build-cuda/src/cli/osp_cli --compute-capabilities
./build-cuda/src/cli/osp_cli --compute-dispatch
```

Windows CMD (Windows) native check with drive-letter paths:

```bat
nvidia-smi
nvcc --version
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build-cuda -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSP_WITH_CUDA=ON
cmake --build build-cuda
ctest --test-dir build-cuda --output-on-failure
build-cuda\src\cli\osp_cli.exe --compute-capabilities
build-cuda\src\cli\osp_cli.exe --compute-dispatch
```

File the native receipt outside Git: Toolkit version (`nvcc --version`),
driver/GPU list (`nvidia-smi`), CMake configure log (native probe enabled
vs. CPU-only fallback warning), `ctest` output, and the two CLI outputs.
On a GPU-less host the honest receipt is `NotInstalled`/`ProbeFailed` with
CPU fallback and the same 3/3 synthetic batch completing; that is a pass
for fallback, not a failure.

Live single-point engine runs stay manual and out-of-tree as in
`docs/EXTERNAL-ENGINES.md`: stage a rendered deck under an `osp-scratch`
leaf, run the allowlisted binary with the validated argv array and timeout,
then parse the log with the matching `parse_*_output` helper. Scratch
leaves, engine logs and credentials stay outside Git (see `.gitignore`).
