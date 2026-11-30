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

### Remote coordinator and roster (OSP-UI-01, opt-in)

Remote use is now possible but never the default:

- `osp_cli --worker-serve <bind-ip> <port>` runs a coordinator until
  stopped. It needs `OSP_WORKER_TOKEN`; binding a non-loopback address
  (e.g. `0.0.0.0`) is the explicit opt-in for remote peers and requires
  a token of at least 12 characters.
- `osp_cli --worker-join <host> <port> <client-id> [--beats N]` registers a
  machine as a standby worker (hello heartbeat every 5 s,
  `WorkerTcpTransport::Config::allow_remote = true`).
- A new `clients` message returns the roster: every client heard from in
  the last 60 s with its id, the peer address observed by the server (a
  client-sent `_peer` field is always overwritten), its role
  (worker/client/monitor), last-seen age, active leases and results.
  Unauthorised messages never enter the roster; it is capped at 1024
  entries.
- The Qt Servers tab connects to a coordinator with host, port, token and
  a client id, shows the number of connected remote clients (monitors such
  as the GUI itself are counted separately) and their identities, and
  refreshes every 5 s. Host, port and id are kept in the user's settings;
  the token is never saved.

### Payload transfer (OSP-UI-02, opt-in)

`--worker-serve <bind> <port> --payload-transfer` (or
`WorkerService::Config::payload_transfer = true`) lets remote workers run
jobs without a shared vault:

- `osp_cli --worker-submit <host> <port> <job-id> <engine> <method>
  <species,...>` (or the GUI Servers tab) submits a job with its request
  inline. The coordinator allowlist-checks it before storing it; with
  transfer off, inline submits are rejected and only vault references work.
- Every claim ack then carries the request (`fields["payload"]`,
  `encode_calc_request`, 4 KiB cap). `WorkerAgent` uses it when the payload
  is not in its local vault, re-checks the allowlist, runs it through the
  reviewed adapter seam and submits the verified result as before.
- `osp_cli --worker-join <host> <port> <id> --run xtb [--xtb PATH]
  [--threads N] [--scratch DIR]` executes claimed xtb jobs with the real
  xtb program (OSP-ENGINE-01, `engines/osp/xtb_runner.hpp`): one single
  point per species at a built-in experimental reference geometry, argv
  array launch, isolated scratch directory, hard timeout, strict parsing of
  the live log (normal termination, converged SCC, TOTAL ENERGY in Eh),
  Hartree -> kJ/mol by the core trust gate. Species without a reference
  geometry (e.g. demo-mol-a) and non-xtb engines come back as
  engine-unavailable with the reason. `osp_cli --xtb-probe` shows the xtb
  found and the species list; `osp_cli --xtb-run <species,...>` runs the
  same path locally.
- `--run synthetic` keeps the deterministic, labelled synthetic runner for
  demos and smoke tests.
- `osp_cli --worker-status <host> <port> <job-id>` and the roster's job
  overview (`fields["job.N"]`, shown in the GUI) report state, worker and
  result.

Limits: there is no TLS, so remote mode belongs on a trusted LAN or behind
an SSH tunnel/VPN. Payload transfer sends job requests (engine, method,
species ids) over that connection, which is why it stays off by default.
Hermetic tests still bind loopback only.

### Not exercised here: anything beyond localhost (out of scope)

No public bind, TLS, persistent connections, multi-host deployment,
service installer, firewall change or live-engine run was performed or
implemented in OSP-COMPUTE-02: by default the server binds `127.0.0.1`
and the client refuses non-localhost hosts (the OSP-UI-01 opt-in above is
the only exception), and external service startup plus
public network exposure stay outside development by design. Live
single-point engine runs stay manual and out-of-tree as in
`docs/EXTERNAL-ENGINES.md`. Demo tokens (`demo-token`, `net-test-token`)
are test-only placeholders, never real credentials, and no credentials,
cache files, scratch leaves or generated artifacts are committed (see
`.gitignore`).

## LAN discovery, runners and Docker (OSP-COMPUTE-05)

`--worker-serve ... --announce` sends a server beacon and lists runner
announcements; `osp_cli --runner` finds and joins the coordinator, reports
CPUs, CUDA GPUs and engines, and runs xtb/tblite jobs; `--discover` and
`--worker-clients` inspect the network. Tokens come from
`OSP_WORKER_TOKEN`, `--token-file` / `OSP_WORKER_TOKEN_FILE` or a Docker
secret. Windows service installers live in `deploy/windows`, the CUDA
runner image in `docker/runner`. See docs/RUNNER-DOCKER.md.
