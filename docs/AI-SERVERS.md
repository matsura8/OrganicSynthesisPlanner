# AI server selection (OSP-AI-01)

The Servers tab's **AI server** box chooses where AI requests go:

| Provider | Base URL | Wire format | Key |
|---|---|---|---|
| Local llama.cpp (private) | `http://<host>:<port>/v1` | OpenAI-compatible, plus `/health` | none - prompts stay on your workstation |
| OpenAI | `https://api.openai.com/v1` | `/models`, `/chat/completions`, `Authorization: Bearer` | `OPENAI_API_KEY` or typed |
| Anthropic Claude | `https://api.anthropic.com/v1` | `/models`, `/messages`, `x-api-key`, `anthropic-version: 2026-10-21` | `ANTHROPIC_API_KEY` or typed |
| Meta Muse (Meta Model API) | `https://api.meta.ai/v1` | OpenAI-compatible | `MODEL_API_KEY` or typed |
| Other OpenAI-compatible | user-entered | OpenAI-compatible | typed |

- **Defaults:** Claude `claude-opus-5-5`; Muse `muse-spark-1.1`; OpenAI has no
  preset model - "Test connection" lists the models your key can use and
  fills the model box. Every field stays editable.
- **Models offered before Test connection:** Claude `claude-opus-5-5`; Muse
  `muse-spark-1.1` and `muse-spark-1.3-contributor` (Muse Spark 1.3
  Contributor).
- **Test connection** calls `GET {base}/models` (verifies the key);
  **Send test prompt** sends a one-line chat request ("Reply with the single
  word: ready", up to 1024 output tokens) to the chosen model.
- **Claude requests** use the Messages API shape. For models with
  server-side refusal fallback (Fable 5.2/5.1, Opus 5.5/5, Sonnet 5.5) the
  request adds `fallbacks: "default"` with the
  `server-side-fallback-2026-07-01` beta header; `stop_reason: "refusal"`
  is reported as a decline. No sampling parameters are sent (API version
  2026-10-21 rejects them).
- **Keys:** typed into a hidden field (Show reveals it) or read from the
  provider's environment variable. "Remember on this computer" stores the
  key encrypted with the Windows login (DPAPI, current user only); on other
  systems keys are never stored. Hosted providers must use `https://`.
  Keys never appear in status text: server messages are scrubbed of the key
  before display.
- **Privacy:** for every hosted provider the panel states that prompts are
  processed by that provider under your account; the local llama.cpp option
  keeps data on your workstation.

Core pieces (network-free, unit-tested): `core/osp/ai_providers.hpp`
(presets, request builders, response/error parsers, key redaction) and
`core/osp/json_lite.hpp` (strict JSON reader/escaper). The GUI sends the
requests over HTTPS with Qt Network (Schannel TLS on Windows).

Checked on Windows: with a deliberately invalid key, OpenAI, Anthropic and
Meta each answered over HTTPS with HTTP 401, shown as "the API key was
rejected" plus the provider's message, with the key masked. A real key and
model are needed to see a test-prompt reply.
