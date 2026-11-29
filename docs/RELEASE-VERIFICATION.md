# OSP-RELEASE-01 cross-platform release readiness (pending supervisor runs)

Local-only release gate on branch `muse/osp-roadmap` (edits left in the
working tree). Nothing published externally; packaging stays local
(`cmake --install`, `cpack` TGZ/ZIP); hardware is claimed only with
receipts. The author's host has Muse's Bash tool disabled (Bubblewrap
cannot start it), so no compiler, CMake, CTest, install, packaging,
`nvidia-smi`, engine or model command was run in this session: every
build, test, install, package and native run below is pending the
supervising runner on Linux host (Linux shell) and Windows (Windows CMD with
drive-letter paths), with receipts filed outside Git.

What this milestone adds (static, offline, CPU-only): `LICENSE` (full
Apache-2.0) + `NOTICE`, GNUInstallDirs install rules + local-only CPack
TGZ/ZIP, versioned release metadata (`src/core/osp/release.hpp`,
`src/core/release.cpp`: version 0.1.0, build honesty, license inventory,
install layout, acceptance checklist, static assessment), CLI
`--version` / `--release-check`, `tests/test_release.cpp` (9 cases),
`docs/BUILD.md` (reproducible offline + native instructions) and
`docs/RELEASE-CHECKLIST.md` (acceptance gate with platform matrix).
`osp_cli --release-check` reports code-side facts only and never
substitutes for a supervisor run.

Pending supervisor evidence (see `docs/RELEASE-CHECKLIST.md` for the
full gate): core-only offline build + `ctest` on Linux host and Windows
(incl. `test_release` + `--version`/`--release-check`); Qt 6.12.1 +
RDKit 2026.09.3 native build on Windows with the isolated SDK
(`OSP_BUILD_GUI=ON OSP_WITH_RDKIT=ON`, native round-trip CTest,
offscreen `osp_gui` smoke) re-evidenced fresh rather than relying on
the earlier integrated record below; local install + CPack TGZ/ZIP on
both hosts with installed-tree smoke; example CLI + export
reproducibility receipts. Native CUDA, live engines, live llama.cpp /
ether0 and macOS stay optional with honest gaps (fallback/offline
behavior gates the release; `ready-to-connect` model; macOS documented,
untested, no host). Unresolved verification flags are preserved (see
RELEASE-CHECKLIST § Unresolved verification flags) and are not removed
by this milestone.

# Integrated Windows verification

Steps 03 through 07 were recovered and verified together on Windows using MSVC and Ninja in Release mode. CTest passed and the suite reported 123 checks with zero failures. The synthetic search and loopback compute demos exited successfully. Two runs of the CMake-built route exporter produced identical CSV files.

For a resumed milestone, verify the predecessor commit and test receipt before changing the shared branch. If execution ends early, preserve the draft and complete or explicitly disposition that milestone before advancing. Verify the actual commit and build receipt rather than relying on an agent's terminal status.

A second Windows build enabled Qt 6.12.1 and RDKit 2026.09.3 and passed CTest, including native SMILES decoding. The Qt executable passed an offscreen startup smoke test. The isolated conda-forge SDK is at C:/osp/osp-deps/sdk/Library. Configure with OSP_BUILD_GUI=ON, OSP_WITH_RDKIT=ON and that SDK as CMAKE_PREFIX_PATH. Put its bin directory on PATH to run. Live ether0, native CUDA and platform packaging remain outside this verification.

## Historical isolated verification

The following record captures the earlier isolated run before integration.

# OSP-BUILD-07 release verification (2026-11-28)

Local-only verification record. Nothing published externally.

## Predecessor gate (required before editing)

- Required: a commit whose subject begins `OSP-BUILD-06` plus its test receipt.
- Actual on Windows `C:/osp/OrganicSynthesisPlanner`: **no such commit exists**
  (`git log --all`, `for-each-ref`, `git stash list`, `git worktree list` checked
  2026-11-28 12:20 local). Newest refs: `f9e732b` OSP-BUILD-05 (branch
  `osp-build-05`, worktree `C:/osp/osp-05`), `79bcc24` OSP-BUILD-04
  (branch `osp-build-04`, worktree `C:/osp/osp-04`), `main` at `165f226`
  (OSP-BUILD-02 chain).
- BUILD-06's work exists only **uncommitted in the shared `main` working tree**
  (modified `src/cli/main.cpp`, `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`;
  untracked `src/core/{evidence,inference,retrieval,search,search_fixtures}.cpp`,
  matching headers, `tests/{test_baselines,test_inference,test_retrieval,test_search}.cpp`,
  `READY_TO_CONNECT.md`). Last writes 12:06-12:12 local; no `.git` locks;
  `tasklist` is Access-denied for `example\dev`, so the BUILD-06 agent process
  state could not be proven from this account.
- BUILD-06 receipt (`READY_TO_CONNECT.md`): MSVC `cl` exit 0, throwaway
  `osp6-test.exe` 14 checks / 0 failed (inference-only), Linux g++ cross-check
  14/0; llama.cpp endpoint on gpu-node absent -> ready-to-connect. The receipt's own
  record says BUILD-06 deliberately did not commit and deferred CMake wiring of
  `inference.cpp`/`test_inference.cpp`.
- Per task rules and `C:/osp/AGENTS.md` (do not touch another agent's
  uncommitted changes), BUILD-07 **did not edit the shared `main` tree**.
  Escalated to Muse expert (request `d3af92fce53ca49f`): confirmed hard blocker
  for shared-tree edits; proceed isolated, report BUILD-06 as missing, do not
  mark the milestone chain complete.

## What BUILD-07 did instead (isolated, verified)

- Created isolated worktree `C:/osp/osp-07` from committed `165f226`
  (clean HEAD; shared tree untouched).
- **Clean build validation (CPU-only, MSVC):** `vcvars64` + `cmake -S . -B build
  -G Ninja -DCMAKE_BUILD_TYPE=Release` + `cmake --build build`: clean.
  `ctest --test-dir build --output-on-failure`: **100% tests passed out of 1**
  (`osp_tests`, 43 checks, 0 failed) - exit 0.
- **Reproducible route export:** added `tools/export_routes.cpp`
  (Apache-2.0 SPDX, offline, deterministic CSV over the synthetic fixture
  dataset; unknowns emitted as literal `unknown`, never zero-filled).
  - Linux g++ 13 `-std=c++20 -Wall -Wextra -Werror`: clean; two consecutive runs
    byte-identical (`cmp`).
  - Windows MSVC `/std:c++20 /EHsc /W4 /WX /utf-8`: `cl` exit 0; `fc /b` of two
    runs: **no differences encountered**. Export covers all 5 fixture routes,
    all four objectives, hazard and stereo columns, provenance line declaring
    synthetic data.
- **Source/data license check:** every file at HEAD carries Apache-2.0 SPDX
  headers; `docs/LICENSE-MANIFEST.md` present; export output embeds the
  synthetic-data provenance line; no third-party data introduced.
- **CPU-only workflow:** no CUDA/GPU code compiled or exercised in BUILD-07
  validation (OSP_WITH_CUDA not enabled; scheduler CUDA paths are probe-only).

## Completed capabilities (verified this run)

- Clean HEAD (165f226) builds and passes ctest on Windows MSVC and Linux g++
  (export tool cross-checked on both).
- Byte-stable route export on both platforms.
- License/SPDX and synthetic-provenance checks pass.

## Pending capabilities / precise gaps

1. **OSP-BUILD-06 commit missing** - blocker for the release chain; its work is
   uncommitted in the shared main tree (owner must commit/stash BUILD-03/06 and
   wire `inference.cpp`/`test_inference.cpp` into CMake).
2. Last recorded shared-tree ctest (09:25, BUILD-03-era): 67 checks, **6 failed**
   (4 in `test_baselines.cpp`, 2 in `test_search.cpp`) - predecessor-owned, not
   fixed by BUILD-07 (fixing them would edit another agent's uncommitted files).
3. Qt 6 GUI shell never compiled (Qt6 absent on Windows).
4. Real RDKit path never compiled (RDKit absent; verified fallback = core-only
   warning + 43/43).
5. Live llama.cpp/ether0 inference endpoint absent on gpu-node (ready-to-connect).
6. CUDA runtime never probed; TSAN gap on Linux host VM (from BUILD-05 receipt).
7. Cross-platform packaging: Linux g++ compile verified on Linux host VM; no macOS
   host available to BUILD-07 (macOS instructions documented, untested).
8. `tasklist` Access-denied for `dev` account: BUILD-06 process liveness
   unprovable from this account; Mac mini watchdog ledger not reachable from
   Linux host (no SSH alias configured).

## Artifacts (local only)

- `C:/osp/osp-07` worktree (detached at 165f226 + `tools/export_routes.cpp`).
- `C:/osp/osp_stage/osp07/`: `export_routes.cpp/.exe`, `r1.csv`, `r2.csv`.
- Logs: `C:/osp/b07.log`, `C:/osp/wt07.log`, `C:/osp/exp07.log`.
