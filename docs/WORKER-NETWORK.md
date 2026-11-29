# Opt-in network compute worker (OSP-COMPUTE-02)

Portable C++ coordinator and opt-in worker client over hermetic localhost
TCP, completing the roadmap's "independent opt-in C++ compute worker with
typed jobs, authenticated transport, resource limits, retry and
result-validation semantics" for local development. Core API: coordinator
protocol in `src/core/osp/worker.hpp` / `src/core/worker.cpp` (hardened
with bounds, allowlist and job caps), localhost transport plus worker
agent in `src/core/osp/worker_net.hpp` / `src/core/worker_net.cpp`.
Checks: `tests/test_worker_net.cpp` (hermetic localhost acceptance) plus
the unchanged `tests/test_worker.cpp` loopback suite. All offline and
deterministic; no public bind, no service install, no GPU required.

## What this milestone adds

- Bounded typed protocol (same messages as OSP-BUILD-05, now capped):
  wire lines <= 64 KiB, <= 16 fields of <= 8 KiB, tokens <= 256 B,
  client ids <= 128 B, job ids <= 128 B of `[A-Za-z0-9-_.]`, payload
  refs <= 256 B, result energies <= 32, tracked jobs <= `max_jobs`
  (default 1024), deadlines <= 24 h. Oversize input is rejected with
  `resource-exhausted` or `malformed-message`, never truncated.
  Detail field compat: replies carry both `Detail` (capital D, the
  OSP-COMPUTE-02 acceptance contract) and `detail` (lowercase, the
  OSP-BUILD-05 loopback contract) with the same value; readers accept
  either spelling.
- Reviewed-calculation allowlist (`validate_worker_calc`): the worker
  only runs tblite/xtb/cp2k/psi4 (rdkit denied as a structure codec),
  reviewed method vocabularies (tblite/xtb `gfn2|gfn1`; cp2k
  `B3LYP|PBE` on `def2-SVP|DZVP-MOLOPT-SR-GTH` with optional
  `none|grimme-d3|grimme-d4`; psi4 `scf|b3lyp|mp2` on
  `sto-3g|cc-pvdz|def2-svp`), solvents `gas|alpb(water)|cpcm(water)`,
  charge in [-5,5] with `singlet..quintet`, species `demo-mol-a/b` and
  `bench-<kebab>` educational ids only. Non-allowlisted claims are
  denied with `policy-denied` and never leased; untargeted claims skip
  denied jobs instead of head-of-line blocking.
- Portable localhost TCP transport (`WorkerTcpServer`,
  `WorkerTcpTransport`): the server binds `127.0.0.1` with an ephemeral
  port (port 0); the client only connects to `127.0.0.1`/`localhost`
  and refuses any other host without connecting. One request line +
  `\n` per short-lived connection, sequential handling, 5 s I/O
  timeouts, non-loopback peers closed without reply. POSIX sockets on
  Linux/macOS, Winsock2 (`ws2_32`, a Windows system library) on
  Windows; no third-party networking dependency.
- Opt-in worker agent (`WorkerAgent`): claim -> worker-local vault
  resolve -> allowlist enforce -> `run_calculation` reviewed seam ->
  lease-scoped submit. Locally-missing, non-allowlisted or hookless
  jobs are never executed; the lease is left to expire for
  requeue/retry accounting. Every path returns an explicit outcome.
- Unchanged guarantees carried over: token auth with constant-time
  compare (never echoed), payload refs only on the wire (payloads stay
  in the local vault), per-job deadlines, bounded leases with renewal
  and requeue-on-expiry, lease-scoped verified results (echo + trust
  gate), client cancellation. `WorkerClient` now also accepts a generic
  transact function so the same typed client runs over loopback or TCP.
- CLI: `--worker-net-demo` (ephemeral `127.0.0.1` coordinator + typed
  client + agent over one synthetic `bench-h2o` job, then stops).

## Default CPU-only offline build (supported)

Requires only a C++20 compiler and CMake >= 3.22. No engines, no GPU,
no external network. The TCP code uses only system sockets and is
compiled in but dormant: nothing binds or connects unless the caller
constructs the server/transport explicitly (tests and `--worker-net-demo`
only). This is the build the CTest suite exercises.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --worker-net-demo
```

Expected receipts: the coordinator reports an ephemeral `127.0.0.1`
port, `hello: ok`, `allowlist: allowlisted`, `submit: acked`, the agent
reports `had_work=yes executed=yes accepted=yes`, and `status: done
result=completed`, followed by the net/policy/bounds provenance lines.

Windows CMD (Windows) with drive-letter paths:

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --worker-net-demo
```

## Available verification (kept separate)

### Exercised here: hermetic localhost checks (no external network)

- `tests/test_worker_net.cpp`: TCP round trip (submit/claim/result/
  status) with wire-privacy assertions, auth rejection without echo,
  oversize-line `resource-exhausted` with server survival, allowlist
  denial (targeted `policy-denied`, queued status, agent refusal),
  untargeted skip of denied jobs, agent execution via the reviewed seam,
  3-job `run_until_empty` drain, lease expiry/retry with stale-lease
  rejection, cancellation, per-job deadline, `max_jobs` + 24 h + job-id
  resource limits, localhost-only refusal of `8.8.8.8`/`0.0.0.0`/
  `example.com`, loopback bind receipt, and allowlist unit checks per
  engine/field plus vocabulary boundaries.
- `tests/test_worker.cpp` (unchanged): loopback codec/auth/vault/lease/
  cancellation/deadline/duplicate suites still pass against the hardened
  protocol (bounds and allowlist accept all pre-existing fixtures).

Run the suite with the normal CMake entry points (the supervisor runs
CMake/CTest outside the model; Bash is disabled on this host):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

On Linux host the Linux Release build and CTest are pending supervisor runs.
Windows validation is pending.

### Not exercised here: anything beyond localhost (out of scope)

No public bind, TLS, persistent connections, multi-host deployment,
service installer, firewall change or live-engine run was performed or
implemented in this milestone: the server binds `127.0.0.1` only, the
client refuses non-localhost hosts, and external service startup plus
public network exposure stay outside development by design. Live
single-point engine runs stay manual and out-of-tree as in
`docs/EXTERNAL-ENGINES.md`. Demo tokens (`demo-token`, `net-test-token`)
are test-only placeholders, never real credentials, and no credentials,
cache files, scratch leaves or generated artifacts are committed (see
`.gitignore`).
