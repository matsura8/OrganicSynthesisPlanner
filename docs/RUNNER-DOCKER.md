# Compute server, runners and the CUDA runner image (OSP-COMPUTE-05)

One computer runs the **compute coordinator**. Every other linked computer
runs a **runner**. Runners find the coordinator on the local network
without being told its address, join it with a shared token, report what
they can do (CPU count, NVIDIA CUDA GPUs, installed engines) and execute
the jobs they are given. The coordinator's Servers tab shows every runner
it has heard, including ones that have not joined yet, and marks those with
CUDA.

```
 coordinator (osp_cli --worker-serve ... --announce)        runners (osp_cli --runner / Docker)
   TCP 7411  <---------------- join + jobs (token) -----------------  gpu-node, GPU boxes, ...
   UDP 47811 ---- server beacon (name, port) ----------------------->  find the coordinator
   UDP 47811 <--- runner announcement (id, CPUs, CUDA, engines) -----  shown in the Servers tab
```

## Security

- **Announcements carry no secrets.** They contain a name, a port, the
  runner's capabilities and the coordinator it works for. Joining and
  every job message still need the coordinator token. A spoofed beacon can
  at most make a runner try a coordinator that refuses it.
- **The token never enters the repository, command lines or images.** It is
  read from `OSP_WORKER_TOKEN`, from a file named by `--token-file` or
  `OSP_WORKER_TOKEN_FILE`, or from the Docker secret
  `/run/secrets/osp_worker_token`. `.gitignore` and `.dockerignore`
  exclude `docker/runner/secrets/`, `worker-token`, `*.token` and `.env`.
- **The coordinator protocol has no TLS.** Use it on a trusted LAN or
  through a VPN or SSH tunnel. The Windows installers open the ports only
  to the local subnet, on the Domain and Private firewall profiles.

## Runner pool and work divided by speed (OSP-COMPUTE-07)

Active runners (joined, seen in the last 30 s) form the **pool**, which is
shown in **Servers → Computation server → Runner pool** and by
`osp_cli --worker-clients`.

**Speed of each runner**
- **At startup** each runner benchmarks the CPU threads it will use, and
  reports that score together with its number of **parallel slots**
  (default: CPUs / 4, from 1 to 8; set with `--slots N`). Each slot runs
  one job, and the threads are shared between slots.
- **After its first jobs** the coordinator measures the runner's real
  throughput: claim to result time per species, an exponential moving
  average, times its slots. This measured value replaces the benchmark.
  Runners that have no measurement yet are estimated from their benchmark,
  scaled by the pool's measured-to-benchmark ratio.
- **Per engine:** speed is measured separately for each engine, because a
  PySCF species takes far longer than a tblite one. A PySCF batch is
  divided by PySCF timings, and a tblite batch by tblite timings.
- **Restarts:** a runner that rejoins with other capabilities (new slots,
  threads or build) is measured afresh. Every runner also gets at least
  one item of any batch with two or more items per runner, so a runner
  whose measurement is stale or pessimistic keeps being measured.
- **Result uploads:** a runner retries a result upload when the transport
  fails (for example a connect timeout on a busy coordinator), with
  backoff, for about 30 s. Otherwise the part would stay leased until its
  15-minute lease expired.

**Divided jobs**
- **How to submit:** tick *Divide across pool* in the Jobs panel, or run
  `osp_cli --worker-submit <host> 7411 <id> xtb gfn2 sp1,sp2,... --split`.
- **How it is split:** the species list (up to 64) is shared among the
  runners that can execute the engine (their `jobs` capability), in
  proportion to their speed, using
  largest-remainder rounding. Each share is cut into parts of at most 8
  species, two per slot, so every slot works in parallel.
- **Claiming:** a runner takes its own parts first, then unassigned jobs.
  It takes over another runner's queued part only after that part has
  waited 15 s, or at once if its runner went quiet. This rebalances
  stragglers without overriding the plan. A runner never takes a part for
  an engine it cannot execute.
- **Progress:** `--worker-status <host> 7411 <id>` reports the plan, which
  runner ran how many species, and all the energies.

Example run on 2026-11-30 (Windows coordinator; runner-a with 6 slots and
gpu-node with 1 slot):
- **First batch:** the benchmarks (1520 vs 1000) gave a 24 : 16 plan, and
  each runner ran exactly its share.
- **Measured speed:** about 11,700 vs 240 items/min.
- **Next 64-species batch:** split 63 : 1.

The coordinator lease is 15 minutes. A part is requeued only if its runner
disappears.

## Adding runners without copying tokens (pairing, OSP-COMPUTE-06)

A runner started **without a token** pairs with the coordinator it finds,
and receives a token of its own:

- **Accept click.** The runner asks to join and prints a verification code,
  for example `join request sent to 192.0.2.120:7411 - verification code
  ZHB-JYP`.
  1. Open **Servers → Computation server → Join requests**.
  2. Check that the same code is shown, select the request and click
     **Accept** (or **Reject**).
  3. Headless alternative:
     `osp_cli --worker-pair <host> 7411 approve ZHB-JYP --token-file <coordinator token>`.
- **One-time PIN.** **Add runner (PIN)...** shows a 6-digit PIN, valid for
  10 minutes for one runner (`osp_cli --worker-pair <host> 7411 pin`
  does the same). On the new computer, run `osp_cli --runner --pair 482913`.
  For Docker, pass `-e OSP_PAIR_CODE=482913`. For the Windows installer, use
  `-Pin 482913`. The PIN stops working after one use, after 10 minutes, or
  after 5 wrong tries.

How runner tokens work:

- **Storage on the runner.** The token is saved owner-only to
  `--token-file` / `OSP_WORKER_TOKEN_FILE`. The defaults are
  `~/.config/osp/worker-token`,
  `%ProgramData%\OrganicSynthesisPlanner\runner\worker-token`, and in
  Docker the `/home/osp/.config/osp` volume. Later starts reuse it.
- **Scope.** Each token authenticates only that runner's own name and
  cannot approve other runners or issue PINs.
- **Storage on the coordinator.** It keeps only SHA-256 hashes, in
  `<token file>.runners` (or `--credentials-file`).
- **Revoking.** Use **Paired runners → Revoke**, or
  `osp_cli --worker-pair <host> 7411 revoke <runner>`.
- **The shared coordinator token still works** for scripts and for runners
  set up earlier.

There is no TLS, so pairing replies travel in clear text just like every
message. Pair on a trusted LAN.

## Coordinator on Windows (Windows)

On the coordinator computer, in an elevated PowerShell with the app
installed:

```bash
powershell -ExecutionPolicy Bypass -File deploy\windows\install-compute-server.ps1 -Name apache
```

The script:

- creates a random token in
  `%ProgramData%\OrganicSynthesisPlanner\compute\worker-token`, readable by
  Administrators and SYSTEM only;
- registers the startup task **OSP Compute Server**, which runs
  `osp_cli --worker-serve 0.0.0.0 7411 --payload-transfer --announce
  --name apache --token-file ...` and logs to `compute\server.log`;
- opens TCP 7411 and UDP 47811 to the local subnet.

`-Uninstall` removes the task and the firewall rules. The token file is
kept.

To see what the coordinator knows, use the app's **Servers → Computation
server** tab: *Find servers*, then enter the token and *Connect*. The
tables show *Clients* (with CUDA and engine columns) and *Discovered on
this network*. From any shell you can also run:

```bash
osp_cli --worker-clients 192.0.2.120 7411 --token-file <token file>
osp_cli --discover 10
```

## Runner in Docker (CUDA/GPU)

**Prebuilt image on Docker Hub:** `matsura787/osp-runner`. Tags are `latest`,
`cuda`, and the commit id it was built from. It holds no tokens and no
network settings: the runner pairs (PIN or *Accept*) or reads a mounted
token at run time.

```bash
docker pull matsura787/osp-runner:latest
docker run -d --name osp-runner --restart unless-stopped --gpus all \
  -v osp-runner-state:/home/osp/.config/osp -e OSP_PAIR_CODE=<PIN> matsura787/osp-runner:latest
```

To build it yourself, start from the repository root. The build context leaves out `data/`
(the reaction database) and all secrets.

```bash
docker build -f docker/runner/Dockerfile -t osp-runner:cuda .
docker build -f docker/runner/Dockerfile --build-arg WITH_GPU=0 -t osp-runner:cpu .
```

The image has two stages:

1. **Build:** Ubuntu 24.04 builds `osp_cli` (core, engines, CLI; no GUI,
   no RDKit) from this repo.
2. **Runtime:** `nvidia/cuda:12.6.3-runtime-ubuntu24.04` with conda-forge
   xtb, tblite, PySCF and geomeTRIC, pip pyscf-dispersion, and, with
   `WITH_GPU=1`, GPU4PySCF and CuPy using the image's CUDA libraries. The
   container runs as the unprivileged user `osp`.

Licensing: the `nvidia/cuda` base image is covered by NVIDIA's container
license, and the engines keep their own licenses (xtb and tblite LGPL-3.0,
PySCF and GPU4PySCF Apache-2.0). The repository ships only the Dockerfile.
If you publish built images, review those terms first.

Build arguments: `CUDA_VERSION` (default 12.6.3, which still supports
Maxwell `sm_52` GPUs; CUDA 13 does not), `UBUNTU_VERSION`, `WITH_GPU`,
`MICROMAMBA_VERSION`.

Run it and pair it, either with a PIN or by accepting its code in the
Servers tab. The volume keeps its token:

```bash
OSP_PAIR_CODE=482913 docker compose -f docker/runner/compose.yaml up -d
docker compose -f docker/runner/compose.yaml logs -f
```

Or with plain `docker run`:

```bash
docker run -d --name osp-runner --restart unless-stopped --gpus all --network host \
  -v osp-runner-state:/home/osp/.config/osp -e OSP_PAIR_CODE=482913 \
  -e OSP_RUNNER_ID=gpu-node osp-runner:cuda
```

To use the coordinator token directly instead, mount it as
`/run/secrets/osp_worker_token:ro`.

Environment variables:

| Variable | Meaning |
|---|---|
| `OSP_SERVER` | coordinator `host:port`; empty = find it by its beacon |
| `OSP_RUNNER_ID` | name shown on the coordinator (default: container hostname) |
| `OSP_ANNOUNCE_TO` | extra unicast targets for announcements, e.g. the coordinator's IP |
| `OSP_THREADS` | CPU threads for calculations (default: all) |
| `OSP_PAIR_CODE` | one-time PIN from *Add runner* (otherwise the runner waits for *Accept*) |
| `OSP_WORKER_TOKEN_FILE` | token file (default: the secret if mounted, else the paired token in the volume) |

**Networking.** LAN discovery needs the container to send and receive
broadcasts, so use `--network host`. On Linux this works directly. On
Docker Desktop (Windows or macOS), host networking has to be enabled in
Docker Desktop's settings. Otherwise run with the default bridge network
and set `OSP_SERVER=<coordinator-ip>:7411`; add
`OSP_ANNOUNCE_TO=<coordinator-ip>` so the runner still appears under
*Discovered*.

**GPUs.** `--gpus all` needs the NVIDIA driver on the host. Linux also needs
the NVIDIA Container Toolkit; on Windows, Docker Desktop with the WSL 2
backend passes GPUs through. The runner reports each GPU's name, compute
capability, memory and free memory (via `nvidia-smi`). It lists
`gpu4pyscf` as an engine only when CuPy can use a device. PySCF
calculations use the GPU with the parameter `device=gpu`. The GPU4PySCF
wheels need compute capability 7.0 or newer (Volta or later). On a Pascal
GPU such as a Quadro P4000 (sm_61) they stop with "no kernel image is
available for execution on the device". Older GPUs are therefore reported
with CUDA, but without `gpu4pyscf`, and PySCF runs on the CPU there.

## Native runners (no Docker)

- **Windows:**
  `deploy\windows\install-runner.ps1 [-Pin 482913 | -TokenFile <token>] [-Server host:7411] [-Xtb C:\path\xtb.exe]`
  registers the startup task **OSP Compute Runner**. With neither `-Pin`
  nor `-TokenFile` it waits for *Accept*.
- **Linux / macOS:** run `osp_cli --runner --pair <PIN>` once, or plain
  `osp_cli --runner` and *Accept* it. The token is kept in
  `~/.config/osp/worker-token`.
  Set `OSP_PYSCF_PYTHON` for PySCF, and `OSP_XTB` / `OSP_TBLITE` if they
  are not on PATH.

## What runners execute

Jobs are single points at the built-in reference geometries, submitted with
`osp_cli --worker-submit ...` or the Servers tab *Jobs* panel. Each runner
reports the engines it executes in its `jobs` capability.

| Engine | Methods | Solvent |
|---|---|---|
| xtb, tblite | `gfn1`, `gfn2` | gas, ALPB(water) |
| pyscf (OSP-COMPUTE-08) | `<method>/<basis>[/<dispersion>]` | gas, CPCM(water) |
| xtbprops (OSP-COMPUTE-09) | `gfn2`, `gfn1` | gas, ALPB(water) |
| pyscfprops (OSP-COMPUTE-10) | `<method>/<basis>[/<dispersion>][+grad]` (HF or a functional) | gas, `pcm(<solvent>)` |

**PySCF methods** (case-insensitive; anything else is refused by the
coordinator's policy):
- *Method:* HF, MP2, CCSD, or a functional: B3LYP, PBE, PBE0, TPSS, M06-2X,
  wB97X-V, r2SCAN, B97-D.
- *Basis:* STO-3G, 3-21G, 6-31G\*, 6-31G\*\*, 6-311G\*\*, def2-SVP,
  def2-TZVP, cc-pVDZ, cc-pVTZ, aug-cc-pVDZ.
- *Dispersion* (functionals only): `d3bj` or `d4`. These need the
  pyscf-dispersion package on the runner.
- *Examples:* `B3LYP/def2-SVP`, `PBE0/def2-TZVP/d3bj`, `MP2/cc-pVDZ`.

```bash
osp_cli --worker-submit <host> 7411 dft1 pyscf B3LYP/def2-SVP bench-h2o,bench-nh3,bench-ch4 --split
```

**GPU:** on a runner with a usable GPU (GPU4PySCF, compute capability 7.0 or
newer), one slot at a time may use the GPU, and the other slots run on the
CPU. That slot runs with `device=auto`, which uses the GPU only for jobs of
at least 150 basis functions (the `gpu_min_basis` parameter). Below that,
CUDA start-up costs more than the whole calculation.

Measured on an RTX A4000 against 2 CPU threads (one runner slot), B3LYP,
time for the whole run:

| Job | Basis functions | CPU | GPU |
|---|---|---|---|
| water, def2-SVP | 24 | 1.2 s | 6.8 s |
| 4 waters, def2-SVP | 96 | 6.9 s | 8.8 s |
| 4 waters, def2-TZVP | 172 | 16.9 s | 22.6 s |
| 8 waters, def2-SVP | 192 | 34.9 s | 14.2 s |
| 16 waters, def2-SVP | 384 | 403 s | 41 s |

A GPU run that fails, for example when it runs out of memory, is repeated on
the CPU. After two GPU failures in a row whose CPU repeat succeeded, the
runner stops using the GPU until it is restarted. The part's `result_detail`
says how many species ran on the GPU.

**xtbprops: xtb for any molecule.** Unlike the other engines, an xtbprops job
carries its own 3D structures: one XYZ block per label `m-<hex>`. For each
structure the runner runs a GFN2-xTB optimisation, then a single point with
Fukui indices. It returns the energy, HOMO, LUMO, dipole and per-atom
charges and Fukui indices.

The coordinator checks every structure before accepting the job:
- at most 200 atoms;
- elements H B C N O F Si P S Cl Br I only;
- `Element x y z` lines with finite coordinates within 1000 Å;
- a printable comment line;
- nothing else in the block.

Results must cover exactly the requested labels. Runners with xtb list
`xtbprops` in their `jobs` capability. A runner runs the structures of a part
in parallel, one xtb thread each, as many at once as the part's thread
share: small molecules run far faster this way than one at a time with
OpenMP threads.

```bash
osp_cli --worker-submit-xyz <host> 7411 job1 molecules.json --split   # {"molecules":[{"id","xyz"}]}
osp_cli --worker-result <host> 7411 job1                              # JSON results
```

`tools/rxnmodel/compute.py --pool <host>:7411` uses this to divide the
reaction-model calculations across the pool (see
[REACTION-COMPUTE-MODEL.md](REACTION-COMPUTE-MODEL.md)). It embeds the 3D
structures locally and submits each batch of 64 as soon as it is ready.

Measured on 3,774 molecules (2026-12-01): 10 local xtb processes took
514 s. The pool took 206 s end to end: three runners, about 85 % of the
work on the fastest, none recomputed locally. Energies matched the local
results to a median of 1e-5 kJ/mol. 25 flexible molecules optimised to a
slightly different minimum (at most 4.5 kJ/mol apart).

**pyscfprops: PySCF for any molecule (OSP-COMPUTE-10).** Like xtbprops, a
pyscfprops job carries its own structures (`m-<hex>` labels), but each one gets a
PySCF single point instead of xtb. The mechanism scans
([MECHANISM-SCAN.md](MECHANISM-SCAN.md)) use it for their DFT points and, with
`+grad`, for DFT transition-state searches.

- *Methods:* HF or a functional from the PySCF worker list, with these
  additions: `wB97X-D3BJ` (the Najibi-Goerigk functional, dispersion built in)
  and the diffuse bases `def2-SVPD` and `def2-TZVPD`. MP2 and CCSD are refused
  (no gradients or properties there). Plain `wB97X` is not offered, because
  `wB97X/.../d3bj` is a different functional from `wB97X-D3BJ` (0.18 Eh apart
  for phenoxide).
- *`+grad`* adds the analytic nuclear gradient, for example
  `wB97X-D3BJ/def2-SVPD+grad`.
- *Solvents:* `gas` or IEF-PCM as `pcm(<name>)`, with the solvent's dielectric
  constant. Names: water, methanol, acetonitrile, dmso, dmf, acetone, thf,
  ch2cl2, chcl3, toluene, benzene, hexane.
- *Structures:* the xtbprops checks, plus Li, Na, K and Pd (counterions and
  palladium catalysts; def2 bases use effective core potentials beyond Kr).
  At most 80 atoms.
- *Charge:* any allowlisted `"<charge> / <mult>"`, the same for every
  structure in a job.
- *Result per structure:* the PySCF runner's JSON document. It holds
  `energy` (Eh), `converged`, `homo_ev`, `lumo_ev`, `dipole_debye`,
  `mulliken`, `mayer` (`[[i, j, order], ...]`, 0-based, order >= 0.05),
  `gradient` (Eh/bohr, atom-major, `+grad` only), `nao`, `device` and
  `wall_seconds`.
- *Execution:* structures run one after another, each with the job's whole
  thread budget. GPU runners use GPU4PySCF for jobs of 150 or more basis
  functions, as for pyscf jobs.

Runners with PySCF list `pyscfprops` in their `jobs` capability. A runner can
also use a PySCF in WSL (`OSP_PYSCF_PYTHON=wsl:<distro>:<python>`): the
capability probe now launches the runner script the same way as real jobs.

```bash
osp_cli --worker-submit-xyz <host> 7411 dft1 molecules.json --engine pyscfprops         --method "wB97X-D3BJ/def2-SVPD+grad" --solvent "pcm(dmf)" --charge-spin "-1 / singlet" --split
osp_cli --worker-result <host> 7411 dft1
```

Verified (2026-12-01) on a private test coordinator on Apache with one
runner using the WSL PySCF environment:
- Two neutral structures in a divided job: energies, orbitals, dipoles,
  charges and Mayer orders (O-H 0.9996 for water).
- Phenoxide anion, `wB97X-D3BJ/def2-SVPD+grad` in `pcm(dmf)`: a converged
  energy, a 36-component gradient and Mulliken charges summing to -1.000. The
  energy matches a local PySCF run of the same input to within 1e-10 Eh. It
  took 155 s on Apache's CPU.
- Refusals: MP2, unknown solvents, non-allowlisted elements, more than 80
  atoms, and submissions when no active runner has pyscfprops.

**Failed parts and unreliable runners.** A part that fails goes back into
the queue for a *different* runner, up to 3 attempts in total, as long as
another active runner can take it. A runner with 5 failures among its last
10 results for an engine is quarantined: it gets no work for that engine
for 10 minutes and is left out of new divisions.

This came up in testing. The Apple Silicon build of xtb 6.8.0 aborts
optimisations of larger molecules ("mctc_lapack_potrf: Factorisation of
matrix failed"). Because each failure took only a fraction of a second, the
Mac kept taking parts from the other runners and failing them, until these
rules stopped it.

**Limits and retention.** To fit batches of structures, OSP-COMPUTE-09
raised the limits:

| Limit | Before | Now |
|---|---|---|
| Message | 64 KiB | 1 MiB |
| Field | 8 KiB | 512 KiB |
| Job payload | 4 KiB | 384 KiB |

The coordinator also forgets finished jobs and batches after 60 minutes.
When the cap of 1,024 tracked jobs is near, it forgets the oldest finished
ones sooner, but never within 2 minutes of finishing. Before this change, a
coordinator that had tracked 1,024 jobs stopped accepting new ones until it
was restarted.

**Older runners** (built before OSP-COMPUTE-08) report no `jobs` capability.
They are only given xtb and tblite work, even if they list PySCF among their
engines. Update them to take PySCF parts.

The Calculations tab still runs PySCF and tblite locally with every
parameter editable (see [RESEARCH-ENGINES.md](RESEARCH-ENGINES.md)).

## Verified (2026-11-30)

- **Windows:** coordinator installed as a startup task (TCP 7411, beacon on
  UDP 47811).
- **Linux build VM (RTX A4000, 16 GB):**
  - `osp_cli --discover` heard `coordinator at 192.0.2.120:7411`.
  - `osp_cli --runner`, with no address given, found Windows by its beacon
    and joined. The coordinator lists it as a worker with
    `CUDA: NVIDIA RTX A4000 (sm_86, 16 GB, 15.6 GB free)`,
    `engines=pyscf,gpu4pyscf`, and under *Discovered* as joined.
  - GPU4PySCF B3LYP/def2-TZVP with RI on ibuprofen (573 basis functions)
    took 23.9 s on the GPU versus 71.6 s on 24 CPU threads, with identical
    energies. GPU runs need free GPU memory; a CUDA out-of-memory error is
    reported as such.
- **Docker image on the Windows host** (`docker build` with Docker Desktop, 6.2 GB;
  GTX 970M passed through with `--gpus all`):
  - Inside the container: xtb 6.8.0, tblite 0.8.0, PySCF 2.15.1 and
    GPU4PySCF 1.9.3. CuPy sees the GPU.
  - The runner container (`OSP_SERVER` + `OSP_ANNOUNCE_TO`) joined the
    coordinator as `docker-runner` with
    `CUDA: NVIDIA GeForce GTX 970M (sm_52, 3 GB)` and
    `engines=xtb,tblite,pyscf`, and appears under *Discovered*.
  - Submitted xtb and tblite jobs ran in the container and their verified
    results were accepted.
  - The GTX 970M is Maxwell (sm_52). GPU4PySCF needs sm_70 or newer, so the
    runner reports CUDA but not `gpu4pyscf`, and `device=gpu` explains why.
- **Tests:** `tests/test_discovery.cpp` covers the codec, capabilities,
  loopback beacon to listener, roster and discovered runners, and a runner
  that discovers and joins a coordinator.
