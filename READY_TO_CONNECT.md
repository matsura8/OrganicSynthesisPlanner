# OSP-BUILD-06 - local evidence assistant: ready-to-connect status

## Live endpoint status (verified 2026-11-28)

The private llama.cpp endpoint required by PLAN.md roadmap item 5 is **not yet
available** on the operator's current Windows workstation (`localhost` by default):

- No `llama.cpp` install found (`C:\llama.cpp`, Program Files, ProgramData,
  Downloads: absent; no `.gguf` files located).
- No inference port listening (checked 80/8000/8080/11434/1234/5000).
- No `llama*`/`ether0` server process running.

Per the milestone rules this is reported as **ready-to-connect**: the
deterministic adapter, test double and CTest coverage are complete and pass
offline; live inference stays disabled until the operator starts the endpoint.

## Exact operator smoke test (run on localhost once llama.cpp + ether0 Q6_K are installed)

```bat
llama-server -m ether0-Q6_K.gguf --host 0.0.0.0 --port 8080 -ngl -1 -c 16384 -a 1 --flash-attn on -ctk q8_0 -ctv q8_0
```

Profile encoded by `osp::InferenceEndpointConfig` (asserted by
`tests/test_inference.cpp`): ether0 Q6_K, llama.cpp, GPU layers auto (-ngl -1),
16,384 context, one slot (-a 1), Flash Attention on, Q8_0 K/V cache
(-ctk q8_0 -ctv q8_0), 32,768 context as measured secondary benchmark,
no fine-tuning.

Health probe after the server is up:

```bat
curl http://localhost:8080/health
```

The endpoint stays private and configurable; the adapter never probes it from
the build or tests.

## Deterministic build receipt (Windows, MSVC)

- Compiler: MSVC (vcvars64, VS 2022 BuildTools), `/std:c++20 /EHsc /W4 /WX`.
- `cl` exit 0; `osp6-test.exe` exit 0: **14 checks, 0 failed** (all
  `inference_*` cases).
- Linux cross-check (g++ 13, `-std=c++20 -Wall -Wextra -Werror`): same 14/0.
- No network, no GPU, no live model used in any test.
