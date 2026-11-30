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

Build from the repository root. The build context leaves out `data/`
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

Run it with the token as a Docker secret (Compose):

```bash
mkdir -p docker/runner/secrets
# copy the coordinator's worker-token file here as docker/runner/secrets/worker-token
docker compose -f docker/runner/compose.yaml up -d
docker compose -f docker/runner/compose.yaml logs -f
```

Or run it with plain `docker run`:

```bash
docker run -d --name osp-runner --restart unless-stopped --gpus all --network host \
  -v /path/to/worker-token:/run/secrets/osp_worker_token:ro \
  -e OSP_RUNNER_ID=gpu-node osp-runner:cuda
```

Environment variables:

| Variable | Meaning |
|---|---|
| `OSP_SERVER` | coordinator `host:port`; empty = find it by its beacon |
| `OSP_RUNNER_ID` | name shown on the coordinator (default: container hostname) |
| `OSP_ANNOUNCE_TO` | extra unicast targets for announcements, e.g. the coordinator's IP |
| `OSP_THREADS` | CPU threads for calculations (default: all) |
| `OSP_WORKER_TOKEN_FILE` | token file (the secret is used automatically) |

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
calculations use the GPU with the parameter `device=gpu`. GPU4PySCF needs compute
capability 6.0 or newer (Pascal or later): older CUDA GPUs are reported with
CUDA, but without `gpu4pyscf`.

## Native runners (no Docker)

- **Windows:**
  `deploy\windows\install-runner.ps1 -TokenFile <token> [-Server host:7411] [-Xtb C:\path\xtb.exe]`
  registers the startup task **OSP Compute Runner**.
- **Linux:**
  `OSP_WORKER_TOKEN_FILE=~/.config/osp/worker-token osp_cli --runner`.
  Set `OSP_PYSCF_PYTHON` for PySCF, and `OSP_XTB` / `OSP_TBLITE` if they
  are not on PATH.

## What runners execute

Jobs submitted to the coordinator can be xtb or tblite single points
(GFN1/GFN2, gas or ALPB water) at the built-in reference geometries
(`osp_cli --worker-submit ...`, or the Servers tab *Jobs* panel). PySCF and
GPU4PySCF are installed in the image and are listed in the capabilities;
the Calculations tab runs them locally. Sending PySCF research jobs to
remote runners is not part of the job protocol yet.

## Verified (2026-11-30)

- **Windows:** coordinator installed as a startup task (TCP 7411, beacon on
  UDP 47811).
- **Linux build VM (RTX A4000, 16 GB):**
  - `osp_cli --discover` heard `apache at 192.0.2.120:7411`.
  - `osp_cli --runner`, with no address given, found Windows by its beacon
    and joined. The coordinator lists it as a worker with
    `CUDA: NVIDIA RTX A4000 (sm_86, 16 GB, 15.6 GB free)`,
    `engines=pyscf,gpu4pyscf`, and under *Discovered* as joined.
  - GPU4PySCF B3LYP/def2-TZVP with RI on ibuprofen (573 basis functions)
    took 23.9 s on the GPU versus 71.6 s on 24 CPU threads, with identical
    energies. GPU runs need free GPU memory; a CUDA out-of-memory error is
    reported as such.
- **Docker image on Windows** (`docker build` with Docker Desktop, 6.2 GB;
  GTX 970M passed through with `--gpus all`):
  - Inside the container: xtb 6.8.0, tblite 0.8.0, PySCF 2.15.1 and
    GPU4PySCF 1.9.3. CuPy sees the GPU.
  - The runner container (`OSP_SERVER` + `OSP_ANNOUNCE_TO`) joined the
    coordinator as `docker-runner` with
    `CUDA: NVIDIA GeForce GTX 970M (sm_52, 3 GB)` and
    `engines=xtb,tblite,pyscf`, and appears under *Discovered*.
  - Submitted xtb and tblite jobs ran in the container and their verified
    results were accepted.
  - The GTX 970M is Maxwell (sm_52). GPU4PySCF needs sm_60 or newer, so the
    runner reports CUDA but not `gpu4pyscf`, and `device=gpu` explains why.
- **Tests:** `tests/test_discovery.cpp` covers the codec, capabilities,
  loopback beacon to listener, roster and discovered runners, and a runner
  that discovers and joins a coordinator.
