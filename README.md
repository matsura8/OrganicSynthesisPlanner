# Organic Synthesis Planner

Organic Synthesis Planner (OSP) is a local-first C++20 research workbench for building and comparing organic synthesis routes. It combines a Qt desktop editor, a command-line interface, reaction precedents, and computational chemistry tools. The core builds offline. The editor, chemistry engines, AI services, and remote compute are optional.

## Purpose and scope

The primary research goal is to use AI to choose and combine open-source computational methods for a specific chemistry question. OSP records calculation settings, conditions, uncertainty, and cost so method choices can be benchmarked and reused.

- **Route planning** compares candidate disconnections and multistep routes using precedent, estimated cost, energy, step count, and reagent evidence.
- **Mechanism research** compares plausible paths, identifies candidate intermediates, and verifies transition states and their connections where the method and evidence support them.
- **Reaction feasibility** aims to rank products, sites, and competing pathways under stated conditions. Experimental observations and calculated support retain their provenance.
- **Process estimates** track heating, cooling, and purification evidence separately from molecular energies and activation barriers.

The current workbench includes stereo-aware structure editing with RDKit enabled, CAS and source lookups, ORD precedent-assisted route search, and local or distributed computation. AI-guided method selection and general reaction feasibility are research milestones. The examples in the offline demo use labeled synthetic fixtures.

## Build and run

Use CMake 3.22 or newer and a C++20 compiler. Install Qt 6 and RDKit C++ ahead of time for the native editor and real SMILES/MOL/SDF parsing. Use `-DOSP_BUNDLE_REACTION_DB=OFF` for an offline build without the optional large ORD package. For ORD-backed searches, see [reaction database setup](docs/REACTION-DB.md).

### Windows

Run in an x64 Visual Studio Developer Command Prompt with MSVC and Ninja available.

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSP_BUNDLE_REACTION_DB=OFF
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --list-workbench
```

For the Qt/RDKit build, add the SDK's `bin` directory to `PATH` before configuring. Configure a separate build directory with `-DOSP_BUILD_GUI=ON -DOSP_WITH_RDKIT=ON -DCMAKE_PREFIX_PATH=<sdk-library-directory>`. The editor executable is under `build-gui\src\gui\` when the build directory is `build-gui`.

### Linux and macOS

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOSP_BUNDLE_REACTION_DB=OFF
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --list-workbench
```

| CMake option | Default | Purpose |
| --- | --- | --- |
| `OSP_BUILD_GUI` | OFF | Build the Qt 6 Widgets editor when Qt is available |
| `OSP_WITH_RDKIT` | OFF | Enable the RDKit C++ structure codec |
| `OSP_WITH_CUDA` | OFF | Enable the native CUDA device probe when the toolkit is available |
| `OSP_BUILD_TESTS` | ON | Build and register the CTest suite |
| `OSP_BUNDLE_REACTION_DB` | ON | Include the prepared ORD database when the archive is available |

See the [full build, install, and packaging guide](docs/BUILD.md) and the [release verification checklist](docs/RELEASE-CHECKLIST.md).

## Distributed compute

**OSP runner pool.** A coordinator accepts typed jobs and assigns them to native or containerized runners. Runners report their engines, CPU capacity, slots, and GPU availability. Supported batches can be split by measured per-engine throughput, with leases, progress reporting, failed transport retries, and cancellation. Start the coordinator with `--announce` to enable discovery. It advertises its job endpoint over UDP port 47811, and runners announce their capabilities. Discovery messages carry no credentials. Runners with no `OSP_SERVER` set listen for the coordinator and then pair over the job connection. Jobs use TCP port 7411 by default. Use the pool on a trusted network or through a VPN or SSH tunnel because its protocol is unencrypted. See [coordinator and runner setup](docs/RUNNER-DOCKER.md).

### Build a Docker worker node

Run from the repository root. The image builds the headless CLI and installs the calculation engines. Docker needs network access during the image build to retrieve its base image and packages.

```sh
# CPU worker
docker build -f docker/runner/Dockerfile --build-arg WITH_GPU=0 -t osp-runner:cpu .

# NVIDIA GPU worker (requires a supported driver and container GPU runtime)
docker build -f docker/runner/Dockerfile --build-arg WITH_GPU=1 -t osp-runner:cuda .
```

On the coordinator, start the computation server and open **Servers → Computation server → Join requests**. On the worker, point the container at the coordinator's reachable address. The example uses a documentation IP that you replace with your coordinator address.

```sh
docker run -d --name osp-runner --restart unless-stopped \
  -e OSP_SERVER=192.0.2.10:7411 \
  -v osp-runner-state:/home/osp/.config/osp osp-runner:cpu
docker logs -f osp-runner
```

Use `--network host` and omit `OSP_SERVER` when LAN broadcasts can reach the container. On Docker Desktop this requires host networking to be enabled. Set `OSP_SERVER` explicitly when broadcasts are unavailable. Accept the join request after matching its verification code. The volume retains the paired credential for later starts. For the GPU image, use `osp-runner:cuda` and add `--gpus all`. The [runner guide](docs/RUNNER-DOCKER.md) covers PIN pairing, Docker Compose, discovery, and GPU compatibility.

**External Slurm clusters, including ACCESS resources that use Slurm.** The CLI uses the operator's existing OpenSSH access to probe the cluster, stage an explicit script and inputs, submit a batch job, and then check, cancel, or retrieve it. Configure the host and verify its SSH key before using the connector. See the [SSH and Slurm connector guide](docs/EXTERNAL-SLURM.md).

```sh
osp_cli --slurm-probe osp-anvil
```

## Milestones and progress

| Milestone | Progress |
| --- | --- |
| Desktop and CLI workbench | Structure editing, source lookup, route search, evidence, and batch accounting are implemented. See [workbench](docs/WORKBENCH.md) and [route search](docs/ROUTE-SEARCH.md). |
| Distributed compute | Native and Docker runner pools are implemented. The SSH/Slurm connector adds a CLI path for external clusters. Live verification under an ACCESS allocation is a deployment milestone. |
| M1 — Mechanism scans | Relaxed GFN2-xTB scans and textbook comparisons are implemented for the initial five reaction families. |
| M2 — Transition-state verification | xTB transition-state refinement and DFT/SAPT workflows are implemented. The benchmark documents which pathways and steps were verified. |
| M2b / M2c — Calibration and scaling | In progress. Includes DFT pathway provenance, bond tracking, experimental kinetics comparison, and an initial molecule-truncation pilot. |
| M3 — Competing pathways and feasibility | Planned. Compare substitution, elimination, and competing sites. Tie candidate products and method choices to benchmark evidence. |
| M4 / M5 — Integration and pathway visualization | Planned. Connect verified barriers to reaction ranking and use saved geometries and partial bonds for diagrams and future playback. |
| Model development | Planned after calculation and data refinement. The first ACCESS allocation supports benchmark calculations and evidence collection. |

See the [development plan](PLAN.md) for the detailed milestones, the [mechanism benchmark](docs/MECHANISM-SCAN.md) for methods and results, and the [run and verification log](docs/RUN-LOG.md) for the recorded tests and computations. Repository agents can start with [AGENTS.md](AGENTS.md).

## License

OSP source is [Apache 2.0](LICENSE). See the [dependency and data license manifest](docs/LICENSE-MANIFEST.md) for third-party components and datasets.
