# Dependency and Data License Manifest

First-draft milestone. Status codes: **built** = compiled/linked in the
exercised build; **optional** = configure-time optional, not present on the
validation host; **planned** = later milestone, not linked yet.

## Project

| Item | License | Notes |
|---|---|---|
| Organic Synthesis Planner source | Apache-2.0 | `LICENSE`, SPDX headers |
| `synthetic-fixture-v1` dataset | Apache-2.0 (authored for this project) | entirely synthetic; no third-party chemistry data was copied |

## Toolchain used to build (not redistributed)

| Dependency | Version exercised | License | Status |
|---|---|---|---|
| CMake | 4.4.4 | BSD-3-Clause (tool, not linked) | built |
| Ninja | 1.12.1 | Apache-2.0 (tool, not linked) | built |
| MSVC (VS 2022 BuildTools) | 14.44.35207 | Microsoft license (tool, not linked) | built |
| Windows SDK | 10.0.26100 | Microsoft license (headers/libs) | built |
| C++ standard library | MSVC STL | Apache-2.0-with-LLVM-exception | built |

## Optional dependencies (not present on validation host)

| Dependency | License | Status |
|---|---|---|
| Qt 6 Widgets | LGPL-3.0 / commercial (dual) | optional - GUI shell guarded by `OSP_BUILD_GUI`; distribution implications documented before shipping GUI |
| RDKit C++ | BSD-3-Clause (with its own third-party notices) | optional/planned - parsing adapter is milestone 1 |
| CAS Common Chemistry API | terms of use respected, opt-in (terms + API key, never called without opt-in) | OSP-APP-02 transport (offline by default, doubles in tests; live mapping future) |
| DSSTox / PubChem | source-aware provenance required, keys outside Git | OSP-APP-02 transports (offline by default, doubles in tests; live mapping future) |
| ORD / Lowe / open literature corpora | per-dataset permissions, operation-specific | OSP-APP-03 licensed retrieval (synthetic demo records only, offline; no external corpora staged) |
| ether0 via llama.cpp (Q6_K) | MIT (llama.cpp); model license per release | planned (milestone 5, opt-in, private endpoint) |

No GPL/AGPL dependency is currently linked. The Qt LGPL obligation is
satisfied by dynamic linking when the GUI is enabled.

## ORD snapshot reader increment (metadata only)

The pinned ORD snapshot manifests (`SNAPSHOT.json`, `DATASETS.jsonl`) are
expected under license `CC BY-SA 4.0` (snapshot lock, enforced by the
reader) and are supplied out-of-tree - never committed. The repository
contains only synthetic manifest-shaped fixtures (in-code, Apache-2.0, no
ORD records), so no third-party data is redistributed by this increment.

## ORD reaction database increment (OSP-RXN-01/02, redistributed data)

`data/ord/ord_reactions.sqlite.tar.zst` (Git LFS) is a CC BY-SA 4.0
adaptation of the Open Reaction Database snapshot
`open-reaction-database/ord-data` (rev 69a17d69): deduplicated reactions,
functional-group masks and transformation statistics built by
`tools/ord/build_reaction_db.py`. It is the one third-party dataset the
repository redistributes. Attribution travels with it in `data/ord/README.md`,
`NOTICE`, the database `meta` table and the GUI Reactions tab; redistributions
must stay CC BY-SA 4.0. The SQLite amalgamation in `third_party/sqlite3` is
public domain.

## Evaluation-extract increment (OSP-CALIB-03, ingest contract only)

The ingest contract (`src/core/osp/eval_extract.hpp`,
`src/core/eval_extract.cpp`, `tests/test_eval_extract.cpp`) carries only
synthetic pre-reviewed-style extracts (in-code, Apache-2.0): illustrative
low-risk educational outcome/kinetics records pinned to the synthetic
manifest digests, plus a separately sourced synthetic numerical suite. No
real ORD records are opened, copied or redistributed; no sources are
downloaded.

## External-computation increment (OSP-CALIB-04, adapters only)

The typed adapters (`src/core/osp/external_compute.hpp`,
`src/core/external_compute.cpp`, `tests/test_external_compute.cpp`,
`docs/EXTERNAL-ENGINES.md`) are project source (Apache-2.0) and link no
engine. xTB, tblite, CP2K and Psi4 are optional external engines,
invoked only as separate processes through the allowlisted runner seam
(tblite stays library-only in this milestone): they are not present in
the offline build, carry their own upstream licenses (review upstream
terms before installing, especially CP2K), and no engine binaries,
parameter data, live logs or real computed numbers are committed.
Benchmark XYZ (H2/H2O/CH4) and captured-output fixtures are in-code
illustrative synthetic records (Apache-2.0).

## CAS lookup increment (OSP-APP-02, offline cache + transports)

The cache (`src/core/osp/cas_cache.hpp`, `src/core/cas_cache.cpp`), the
resolver (`src/core/osp/cas_resolver.hpp`, `src/core/cas_resolver.cpp`),
the transport extensions (`src/core/osp/sources.hpp`,
`src/core/sources.cpp`), the workbench CAS annotations
(`src/core/osp/workbench.hpp`, `src/core/workbench.cpp`) and the new checks
(`tests/test_cas_cache.cpp`, `tests/test_cas_transport.cpp`,
`docs/CAS-LOOKUP.md`) are project source (Apache-2.0). Fixture substance
labels and canned transport payloads are in-code illustrative synthetic
records (Apache-2.0, no registry data copied); CAS *numbers* are
checksum-valid keys used to exercise validation. No live DSSTox/PubChem/CAS
requests are made by the build or tests, no API keys or cache files are
committed (see `.gitignore`), and CAS Common Chemistry stays opt-in pending
its API terms.

## Licensed retrieval increment (OSP-APP-03, synthetic only)

The licensed index (`src/core/osp/retrieval.hpp`,
`src/core/retrieval.cpp`), the licensed demo fixtures
(`make_licensed_demo_index`), the CLI verbs
(`--retrieve-licensed`, `--list-licensed-sources`), the checks
(`tests/test_licensed_retrieval.cpp`, `docs/LICENSED-RETRIEVAL.md`) and
the legacy-demo local-retrieval opt-in (`src/core/search_fixtures.cpp`)
are project source (Apache-2.0). All ORD/Lowe/permitted-literature
records, license labels, terms refs and review refs are in-code
illustrative synthetic fixtures (Apache-2.0, no third-party text
copied); quote, local-retrieval, training and redistribution permissions
default to deny, unknown sources are denied, and versioned provenance
plus review/attribution are enforced at import and query time. No
external corpora, credentials, cache files or generated artifacts are
staged or committed.

## Route search and comparison increment (OSP-APP-04, synthetic only)

The comparison layer (`src/core/osp/route_compare.hpp`,
`src/core/route_compare.cpp`), the CLI verbs (`--search-routes` over
approved fixtures with heat/provenance/abstentions,
`--list-supported-targets`), the Qt workbench route-search panel
(`src/gui/main.cpp`), the checks (`tests/test_route_compare.cpp`,
`docs/ROUTE-SEARCH.md`) and the build wiring (`src/core/CMakeLists.txt`,
`tests/CMakeLists.txt`) are project source (Apache-2.0). All corpus,
inventory, scenario, board and retrieval records are in-code illustrative
synthetic low-risk educational fixtures (Apache-2.0, no third-party
chemistry, prices, energetics or literature copied); unsupported targets
and missing review evidence abstain explicitly, unknown prices/energies/
hazards stay visible unknowns with provenance, and no network, GPU,
credentials, cache files or generated artifacts are used or committed.

## Per-step evidence and separations increment (OSP-APP-05, synthetic only)

The evidence layer (`src/core/osp/step_evidence.hpp`,
`src/core/step_evidence.cpp`), the comparison wiring
(`src/core/osp/route_compare.hpp`, `src/core/route_compare.cpp`), the CLI
verbs (`--step-evidence`, extended `--search-routes` with per-step
groups/conditions/byproducts/separations and `stepev-N` records), the Qt
workbench detail pane (`src/gui/main.cpp`), the checks
(`tests/test_step_evidence.cpp`, `docs/STEP-EVIDENCE.md`) and the build
wiring (`src/core/CMakeLists.txt`, `tests/CMakeLists.txt`) are project
source (Apache-2.0). All group, conditions, byproduct and separation
records, thresholds, amounts and review notes are in-code illustrative
synthetic low-risk educational fixtures (Apache-2.0, no third-party
chemistry, conditions, amounts or separations data copied); unknowns and
unsupported techniques stay explicit with provenance, evidence kinds stay
distinct, and no network, GPU, credentials, cache files or generated
artifacts are used or committed.

## Thermal and cost accounting increment (OSP-APP-06, synthetic only)

The accounting layer (`src/core/osp/accounting.hpp`,
`src/core/accounting.cpp`), the comparison wiring
(`src/core/osp/route_compare.hpp`, `src/core/route_compare.cpp`), the CLI
verbs (extended `--search-routes` with material/scaled-cost/utility/
energetics/assumptions plus `--batch-mol`, `--export-csv`,
`--export-step-csv`), the route exporter accounting mode
(`tools/export_routes.cpp --accounting`), the Qt workbench detail pane
(`src/gui/main.cpp`), the checks (`tests/test_accounting.cpp`,
`docs/ACCOUNTING.md`) and the build wiring (`src/core/CMakeLists.txt`,
`tests/CMakeLists.txt`) are project source (Apache-2.0). All energetics,
yield, separation-energy, cost and duty records are in-code illustrative
synthetic low-risk educational fixtures (Apache-2.0, no third-party
thermochemistry, prices, plant data or literature copied); barriers stay
separate from utility totals, unknowns stay explicit with provenance and
units, and no network, GPU, credentials, cache files or generated
artifacts are used or committed.

## Opt-in network compute worker increment (OSP-COMPUTE-02, synthetic only)

The hardened protocol (`src/core/osp/worker.hpp`,
`src/core/worker.cpp`), the localhost transport plus worker agent
(`src/core/osp/worker_net.hpp`, `src/core/worker_net.cpp`), the CLI verb
(`--worker-net-demo` in `src/cli/main.cpp`), the checks
(`tests/test_worker_net.cpp`, unchanged `tests/test_worker.cpp`,
`docs/WORKER-NETWORK.md`) and the build wiring
(`src/core/CMakeLists.txt`, `tests/CMakeLists.txt`) are project source
(Apache-2.0). All job payloads are in-code illustrative synthetic
low-risk educational records (bench/demo species, `gfn2` methods,
Apache-2.0, no third-party chemistry copied). Winsock2 (`ws2_32`) on
Windows is a system library, not a redistributed dependency; POSIX hosts
use libc sockets. No public bind, service install, TLS, live engines,
credentials, cache files or generated artifacts are used or committed.

## Private inference and fine-tuning readiness increment (OSP-MODEL-01, synthetic only)

The hardened adapter (`src/core/osp/inference.hpp`,
`src/core/inference.cpp`: abstention, strict structured validation,
citation checks, private env-based endpoint config with redacted
labels, scripted/abstaining/recording doubles), the offline
evaluation/export/readiness layer (`src/core/osp/model_eval.hpp`,
`src/core/model_eval.cpp`: `model-eval-v1` suite + harness,
licensed-index citation gate, tuning-JSONL staging with a
training-permission gate and a staging-only interlock, static
readiness checklist), the CLI verbs (`--inference-demo`,
`--inference-eval`, `--inference-export`, `--inference-readiness` in
`src/cli/main.cpp`), the checks (`tests/test_model_eval.cpp`,
extended `tests/test_inference.cpp`, `docs/MODEL-READINESS.md`) and
the build wiring (`src/core/CMakeLists.txt`,
`tests/CMakeLists.txt`, `.gitignore`) are project source
(Apache-2.0). All suite queries, canned answers, prompts, records
and labels are in-code illustrative synthetic low-risk educational
fixtures (Apache-2.0, no third-party chemistry, prices or
literature copied). No live model calls, weights downloads, hosted
endpoints, GPU use, training runs, credentials, endpoint files,
exports or generated artifacts are staged or committed; llama.cpp
(MIT) and the ether0 weights (model license per release) stay
operator-provided prerequisites outside the repository.

## Multicore and optional CUDA increment (OSP-COMPUTE-01, synthetic only)

The dispatch layer (`src/core/osp/compute_dispatch.hpp`,
`src/core/compute_dispatch.cpp`), the scheduler hardening
(`src/core/osp/scheduler.hpp`, `src/core/scheduler.cpp`), the CUDA probe
seam (`src/core/osp/cuda_probe.hpp`, `src/core/cuda_probe.cpp` CPU-only
fallback, `src/core/cuda_probe.cu` native), the CLI verbs
(`--compute-capabilities`, `--compute-dispatch`, extended `--compute-demo`
in `src/cli/main.cpp`), the checks
(`tests/test_compute_dispatch.cpp`, build-aware `tests/test_scheduler.cpp`,
`docs/CUDA.md`) and the build wiring (`CMakeLists.txt`,
`src/core/CMakeLists.txt`, `tests/CMakeLists.txt`) are project source
(Apache-2.0). All benchmark XYZ (H2O) and captured-output runner fixtures
are in-code illustrative synthetic records (Apache-2.0, no third-party
chemistry or engine output copied). The CUDA Toolkit plus `nvcc`/`cudart`
are an optional operator install under NVIDIA's own license, used only
when `OSP_WITH_CUDA=ON` is configured explicitly: the default build links
no CUDA, and no Toolkit, driver, GPU, engine binary, live log, credential,
cache file or generated artifact is staged or committed.

## Cross-platform release readiness increment (OSP-RELEASE-01, synthetic only)

The release layer (`src/core/osp/release.hpp`, `src/core/release.cpp`),
the CLI verbs (`--version`, `--release-check` in `src/cli/main.cpp`),
the checks (`tests/test_release.cpp`, `docs/BUILD.md`,
`docs/RELEASE-CHECKLIST.md`), the installation/packaging wiring
(`CMakeLists.txt` GNUInstallDirs install rules + local-only CPack
TGZ/ZIP, `src/core/CMakeLists.txt` version definitions and
BUILD/INSTALL include interfaces) and the notices (`LICENSE` full
Apache-2.0 text, `NOTICE` attribution, `.gitignore` packaging entries)
are project source (Apache-2.0). The static inventory
(`make_release_inventory`), install layout (`make_install_layout`) and
acceptance checklist (`make_release_checklist`) are in-code data with
deterministic validators and formatters; they probe no filesystem,
network, GPU or model endpoint. All version, dependency and example
references are synthetic low-risk educational records (Apache-2.0, no
third-party chemistry, prices, energetics or literature copied). No
GPL/AGPL row is linked (CP2K stays an optional external process); Qt,
RDKit, CUDA, engines, llama.cpp/ether0 and ORD/DSSTox/PubChem/CAS data
(except the CC BY-SA ORD reaction database above) stay optional, planned or external-data operator prerequisites that are
never redistributed from this repository. Install trees, CPack archives
and supervisor receipts stay outside Git; no repository publication is
performed.
