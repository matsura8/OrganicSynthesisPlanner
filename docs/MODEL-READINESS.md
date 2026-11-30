# Private inference and fine-tuning readiness (OSP-MODEL-01)

Finished local inference adapter plus offline evaluation and tuning-export
staging for a future fine-tune. Offline, CPU-only, Apache-2.0. All suite
queries, canned answers, prompts and records are synthetic low-risk
educational fixtures; no external corpora, credentials or staged data. The
core API is declared in `src/core/osp/inference.hpp` /
`src/core/osp/model_eval.hpp` and implemented in `src/core/inference.cpp` /
`src/core/model_eval.cpp`.

## What this milestone adds

- Model-side abstention as a first-class outcome: an `ABSTAIN: <reason>`
  answer with no `CLAIM` lines yields `InferenceStatus::Abstained`
  (distinct from `Malformed`), with the reason kept verbatim.
- Validated structured output: the lenient runtime parser (`parse_claims`)
  is unchanged, and a strict offline gate (`validate_structured_answer`)
  checks every line (CLAIM vs ABSTAIN), non-empty text/reason, offered
  sources only, no duplicates, and no CLAIM+ABSTAIN mixing.
- Citation checks: per-claim `check_citations` verdicts
  (`cited-known` / `uncited` / `unknown-source`) plus licensed-index
  validation (`validate_claims_against_index`) that additionally requires
  quote permission in the retrieval registry.
- Private endpoint configuration: host/port come from `OSP_INFERENCE_HOST`
  / `OSP_INFERENCE_PORT` (or stay on the pinned default); reports, eval
  receipts and tuning exports use the redacted label (profile only, never
  host:port). Nothing probes the endpoint.
- Richer deterministic test doubles: scripted multi-response doubles,
  abstaining doubles and prompt-recording wrappers, all offline.
- Offline evaluation suite (`model-eval-v1`, 10 synthetic cases) and a
  harness (`run_model_eval`) that builds its own doubles, so a live call
  cannot reach it. Canonical digest plus human-readable rendering.
- Tuning-export staging (`export_tuning_jsonl`): validated exchanges only,
  training permission required per cited source, JSONL for a FUTURE
  operator-run fine-tune. A staging-only interlock refuses to run when
  training was enabled; no training is performed here.
- Static readiness checklist (`assess_model_readiness`) with the operator
  smoke command and the real integration prerequisites below.

## Pinned live profile (operator workstation)

| Field | Pinned value | llama.cpp flag |
|---|---|---|
| Model | ether0 | `-m ether0-Q6_K.gguf` |
| Quantization | Q6_K | (weights file) |
| Runtime | llama.cpp server | `llama-server` |
| GPU layers | auto (all offloaded) | `-ngl -1` |
| Context | 16,384 (primary) | `-c 16384` |
| Slots | 1 | `-a 1` |
| Flash Attention | on | `--flash-attn on` |
| K/V cache | Q8_0 | `-ctk q8_0 -ctv q8_0` |
| Secondary | 32,768 (measured benchmark only) | `-c 32768` |
| Fine-tuning | disabled in this queue | n/a |

The profile is encoded by `InferenceEndpointConfig` defaults and asserted
by `tests/test_inference.cpp`
(`inference_endpoint_config_matches_required_profile`). The exact
copy-pasteable server command is `smoke_test_command()` (see
`--inference-readiness`); the default host is the operator workstation
(`localhost` by default) on port 8080, overridable via the environment.

## Endpoint privacy

- Host/port are configured via `OSP_INFERENCE_HOST` /
  `OSP_INFERENCE_PORT` and validated by `apply_endpoint_env` (empty host
  or non-decimal/out-of-range port yields an issue and keeps the default).
- `redacted_endpoint_label()` renders runtime/model/profile only; eval
  reports, readiness receipts and tuning JSONL never contain host:port.
- Endpoint files, env exports, tuning JSONL and eval receipts stay outside
  Git (see `.gitignore`: `osp-inference-endpoint.*`, `OSP_INFERENCE_*`,
  `*-tuning.jsonl`, `osp-eval-*.txt`).
- The adapter, harness, exporter and checklist never open a socket, read
  an endpoint file or probe for a server.

## Wire format and validation

Runtime exchange order (fixed, deterministic): scope gate -> source gate
-> budget gate -> transport -> abstention -> parse -> Ok. Pre-flight
`Refused` / `OverBudget` never call the model (proven by the recording
double in tests and in the eval harness's `model-called` column).

```
CLAIM: <statement> | SOURCE: <source-id>
ABSTAIN: <reason>
```

- `parse_claims` stays lenient (ignores non-CLAIM lines, counts them in
  `note`); `run_evidence_assist` maps ABSTAIN-only answers to
  `Abstained` and claimless non-abstaining answers to `Malformed`.
- `validate_structured_answer` is the strict conformance gate for eval
  and export readiness (offered sources, no duplicates, no mixing).
- `validate_claims` promotes only cited, caller-held sources;
  `validate_claims_against_index` additionally requires quote permission
  (`permitted-lit-v1` and `ord-snapshot-v1` quote; `lowe-v1` does not;
  `unknown-lit-v1` is unregistered). Nothing is ever presented as a
  scientific statement until `all_claims_validated()` holds.

## Offline evaluation

`make_model_eval_suite()` (`model-eval-v1`) ships 10 synthetic cases:

| Case | Expectation | Exercises |
|---|---|---|
| `eval-amide-cited` | ok-validated | 2 cited claims validate |
| `eval-ester-abstain` | abstained | explicit ABSTAIN path |
| `eval-out-of-scope` | refused | scope gate, model never called |
| `eval-empty-query` | refused | empty-query gate |
| `eval-no-sources` | refused | no-source-ids gate |
| `eval-uncited` | ok-unvalidated | uncited claim never validates |
| `eval-unknown-source` | ok-unvalidated | unknown source never validates |
| `eval-malformed` | malformed | prose-only payload |
| `eval-over-budget` | over-budget | budget gate, model never called |
| `eval-unreachable` | unreachable | nullopt double |

`run_model_eval` scores each case against its expectation (refusals and
over-budget additionally require `model-called=no`), aggregates
refused/abstained/malformed counts plus citation precision over Ok cases
(2/4 = 0.500 on the shipped suite), and renders via `format_model_eval`
with a canonical `model_eval_digest`.

## Tuning-export staging (no training)

`export_tuning_jsonl(exchanges, index, config)` stages one JSON object per
line (`id`, `prompt`, `completion`, `sources`, `provenance`, fixed key
order, deterministic escaping). A row is exported only when the result is
`Ok`, every claim is validated, the rebuilt record is valid, and every
cited source permits `Training` in the licensed index (`permitted-lit-v1`
permits; `ord-snapshot-v1` denies; unknown sources deny). Every skip is
reported as `<id>: <reason>`; when `fine_tuning_allowed` is true the
exporter refuses every row (staging-only interlock). The staged prompt is
byte-identical to the transport prompt (`rebuild_adapter_prompt`, proven
by test 8). Staged files are operator scratch for a future reviewed
training run and stay outside Git.

## Readiness checklist and operator prerequisites

`assess_model_readiness` reports `READY-TO-CONNECT` when the code side is
done; the live endpoint and the secondary profile stay explicit pending
items. Real integration prerequisites for the operator:

1. Install llama.cpp on the workstation (operator's own install; MIT
   upstream) with a CUDA-enabled build for GPU offload.
2. Provide the operator's own `ether0-Q6_K.gguf` weights file (model
   license per release; never committed, never downloaded by the build).
3. Start the private server exactly as printed by
   `osp_cli --inference-readiness` (16,384 context, one slot, Flash
   Attention, Q8_0 K/V, GPU layers auto).
4. Health-probe the private endpoint (example for the default host/port):
   `curl http://localhost:8080/health` - expect HTTP 200.
5. If the host/port differ, export `OSP_INFERENCE_HOST` /
   `OSP_INFERENCE_PORT` in the operator shell (never commit them).
6. Re-run the offline receipts below, then (only then) point a reviewed
   live transport at the endpoint; keep the first live queries inside the
   supported-chemistry scope and require `all_claims_validated()`.
7. Measure the 32,768-context secondary profile separately after the
   16K profile passes; record the receipt outside Git.
8. GPU/driver notes: GPU offload auto needs a working NVIDIA driver +
   CUDA runtime on the workstation; without them llama.cpp falls back to
   CPU (slower, still functional). No GPU is needed for any CTest check.

## CLI (offline, synthetic only)

- `osp_cli --inference-demo` - one canned exchange: status, claims,
  validation, strict-schema verdict, redacted label.
- `osp_cli --inference-eval` - full `model-eval-v1` suite: per-case
  PASS/FAIL, aggregates, precision, digest.
- `osp_cli --inference-export <path>` - stage tuning JSONL (1 exported
  `permitted-lit-v1` row + 1 skipped `ord-snapshot-v1` row demonstrating
  the training gate); keep `<path>` outside Git.
- `osp_cli --inference-readiness` - static checklist + smoke command;
  never probes.

## Default CPU-only offline build (supported)

Requires only a C++20 compiler and CMake >= 3.22. No model, no GPU, no
network. This is the build the CTest suite exercises.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/src/cli/osp_cli --inference-demo
./build/src/cli/osp_cli --inference-eval
./build/src/cli/osp_cli --inference-readiness
./build/src/cli/osp_cli --inference-export /tmp/osp-tuning.jsonl
```

Windows CMD (Windows) with drive-letter paths:

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
build\src\cli\osp_cli.exe --inference-demo
build\src\cli\osp_cli.exe --inference-eval
build\src\cli\osp_cli.exe --inference-readiness
build\src\cli\osp_cli.exe --inference-export C:\Temp\osp-tuning.jsonl
```

## Available verification (kept separate)

### Exercised here: offline checks (no live model)

- `tests/test_inference.cpp` (extended 15-25): abstention status and
  parsing, mixed-path leniency, scripted/abstaining/recording doubles,
  redacted label, env overrides, strict validator battery, citation
  checks. The original 14 cases are unchanged.
- `tests/test_model_eval.cpp` (new, 15 cases): suite validity and
  mutation checks, harness 10/10 with exact aggregates, never-called
  gates, digest determinism, redacted reports, index-gated validation,
  prompt rebuild, export happy path/skips/interlock/escaping, record
  validation, readiness static checks.
- CLI receipts above (doubles only; the live endpoint is never called).

Run the suite with the normal CMake entry points (the supervisor runs
CMake/CTest outside the model; Bash is disabled on this host).

### Not exercised here: live inference (out of scope)

No live llama.cpp call, no weights download, no hosted endpoint, no GPU
query and no training was performed or implemented: the harness builds
its own doubles, the exporter stages data only, and readiness never
probes. Live integration stays an operator step per the prerequisites
above. The Qt GUI is untouched by this milestone (no inference panel);
a future milestone may surface the same `run_model_eval` /
`assess_model_readiness` entry points in the workbench.
