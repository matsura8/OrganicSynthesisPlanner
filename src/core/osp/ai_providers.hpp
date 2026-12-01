// Organic Synthesis Planner - AI server providers (OSP-AI-01).
// SPDX-License-Identifier: Apache-2.0
//
// Selection between the private local llama.cpp endpoint and externally
// hosted AI APIs reached with the user's own API key: OpenAI, Anthropic
// Claude, Meta Muse (Meta Model API) and any other OpenAI-compatible
// server. The core stays network-free: this module only describes the
// presets, builds the HTTP requests (method, URL, headers, JSON body) and
// parses the responses; the GUI sends them over HTTPS.
//
// Wire formats:
//  * OpenAI-compatible (OpenAI, Meta Muse, llama.cpp, custom):
//    GET {base}/models, POST {base}/chat/completions, "Authorization:
//    Bearer <key>".
//  * Anthropic Messages API: GET {base}/models, POST {base}/messages,
//    "x-api-key: <key>", "anthropic-version: 2026-10-21". Models with
//    server-side refusal fallback get `fallbacks: "default"` with the
//    `server-side-fallback-2026-07-01` beta header.
//
// Keys are never written into results or error text: every message that
// echoes server output is scrubbed of the key.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace osp {

enum class AiProviderKind { LocalLlamaCpp, OpenAI, Anthropic, MetaMuse, CustomOpenAI };
enum class AiApiStyle { OpenAICompatible, AnthropicMessages };

struct AiProviderPreset {
    AiProviderKind kind{AiProviderKind::LocalLlamaCpp};
    std::string id;              // stable settings key: "local", "openai", ...
    std::string name;            // shown in the GUI
    AiApiStyle style{AiApiStyle::OpenAICompatible};
    std::string base_url;        // e.g. "https://api.openai.com/v1" ("" for local)
    std::string default_model;   // "" = pick from the models list
    std::vector<std::string> models;  // offered in the model box before Test connection
    bool needs_key{true};
    std::string key_env;         // environment variable read as a default
    std::string key_hint;        // where to create a key
    std::string max_tokens_field{"max_tokens"};  // OpenAI: max_completion_tokens
    bool sends_data_off_host{true};
};

[[nodiscard]] std::vector<AiProviderPreset> ai_provider_presets();
[[nodiscard]] std::optional<AiProviderPreset> ai_provider_preset(std::string_view id);

// What the user configured (preset defaults overridden by their edits).
struct AiServerConfig {
    AiProviderPreset preset;
    std::string base_url;  // must be https:// for hosted providers
    std::string model;
    std::string api_key;   // never logged
};

struct AiHttpRequest {
    std::string method;    // "GET" | "POST"
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;      // JSON ("" for GET)
};

// Problems that stop a request before it is sent (missing key/model, a
// non-HTTPS URL for a hosted provider, ...). Empty == ready.
[[nodiscard]] std::vector<std::string> validate_ai_config(const AiServerConfig& cfg,
                                                          bool need_model);

[[nodiscard]] AiHttpRequest build_models_request(const AiServerConfig& cfg);
[[nodiscard]] AiHttpRequest build_chat_request(const AiServerConfig& cfg, std::string_view prompt,
                                               int max_tokens = 1024);

// True for Claude models that accept server-side refusal fallback.
[[nodiscard]] bool claude_supports_fallbacks(std::string_view model) noexcept;

struct AiModelsResult {
    bool ok{false};
    std::vector<std::string> models;
    std::string error;
};
struct AiChatResult {
    bool ok{false};
    std::string text;
    std::string stop_reason;
    std::string model;     // as reported by the server
    std::string error;
};

// Parse an HTTP response (status + body). Error text is scrubbed of `key`.
[[nodiscard]] AiModelsResult parse_models_response(AiApiStyle style, int status,
                                                   std::string_view body, std::string_view key);
[[nodiscard]] AiChatResult parse_chat_response(AiApiStyle style, int status, std::string_view body,
                                               std::string_view key);

// "sk-...wxyz" style display of a secret; "****" when short; "" when empty.
[[nodiscard]] std::string redact_secret(std::string_view secret);
// Replace every occurrence of `secret` in `text` with its redacted form.
[[nodiscard]] std::string scrub_secret(std::string text, std::string_view secret);

[[nodiscard]] std::string_view ai_providers_provenance() noexcept;

}  // namespace osp
