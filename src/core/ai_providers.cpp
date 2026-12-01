// Organic Synthesis Planner - AI server providers (OSP-AI-01).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/ai_providers.hpp"

#include <algorithm>

#include "core/osp/json_lite.hpp"

namespace osp {

std::vector<AiProviderPreset> ai_provider_presets() {
    std::vector<AiProviderPreset> out;
    {
        AiProviderPreset p;
        p.kind = AiProviderKind::LocalLlamaCpp;
        p.id = "local";
        p.name = "Local llama.cpp (private)";
        p.style = AiApiStyle::OpenAICompatible;
        p.needs_key = false;
        p.key_hint = "no key - runs on your own workstation";
        p.sends_data_off_host = false;
        out.push_back(p);
    }
    {
        AiProviderPreset p;
        p.kind = AiProviderKind::OpenAI;
        p.id = "openai";
        p.name = "OpenAI";
        p.base_url = "https://api.openai.com/v1";
        p.key_env = "OPENAI_API_KEY";
        p.key_hint = "create a key at platform.openai.com (API keys)";
        p.max_tokens_field = "max_completion_tokens";
        out.push_back(p);
    }
    {
        AiProviderPreset p;
        p.kind = AiProviderKind::Anthropic;
        p.id = "anthropic";
        p.name = "Anthropic Claude";
        p.style = AiApiStyle::AnthropicMessages;
        p.base_url = "https://api.anthropic.com/v1";
        p.default_model = "claude-opus-5-5";
        p.models = {"claude-opus-5-5"};
        p.key_env = "ANTHROPIC_API_KEY";
        p.key_hint = "create a key in the Claude Console (API keys)";
        out.push_back(p);
    }
    {
        AiProviderPreset p;
        p.kind = AiProviderKind::MetaMuse;
        p.id = "muse";
        p.name = "Meta Muse (Meta Model API)";
        p.base_url = "https://api.meta.ai/v1";
        p.default_model = "muse-spark-1.1";
        p.models = {"muse-spark-1.1", "muse-spark-1.3-contributor"};
        p.key_env = "MODEL_API_KEY";
        p.key_hint = "create a key at dev.meta.ai (API keys)";
        out.push_back(p);
    }
    {
        AiProviderPreset p;
        p.kind = AiProviderKind::CustomOpenAI;
        p.id = "custom";
        p.name = "Other OpenAI-compatible server";
        p.key_hint = "the server's own API key";
        out.push_back(p);
    }
    return out;
}

std::optional<AiProviderPreset> ai_provider_preset(std::string_view id) {
    for (auto& p : ai_provider_presets())
        if (p.id == id) return p;
    return std::nullopt;
}

namespace {

std::string trimmed_base(std::string b) {
    while (!b.empty() && (b.back() == '/' || b.back() == ' ')) b.pop_back();
    while (!b.empty() && b.front() == ' ') b.erase(b.begin());
    return b;
}

bool starts_with(std::string_view s, std::string_view p) {
    return s.substr(0, p.size()) == p;
}

std::vector<std::pair<std::string, std::string>> auth_headers(const AiServerConfig& cfg) {
    std::vector<std::pair<std::string, std::string>> h;
    if (cfg.preset.style == AiApiStyle::AnthropicMessages) {
        h.emplace_back("x-api-key", cfg.api_key);
        h.emplace_back("anthropic-version", "2026-10-21");
    } else if (!cfg.api_key.empty()) {
        h.emplace_back("Authorization", "Bearer " + cfg.api_key);
    }
    return h;
}

}  // namespace

std::vector<std::string> validate_ai_config(const AiServerConfig& cfg, bool need_model) {
    std::vector<std::string> issues;
    const std::string base = trimmed_base(cfg.base_url);
    if (base.empty()) {
        issues.push_back("enter the server's base URL");
    } else if (cfg.preset.sends_data_off_host && !starts_with(base, "https://")) {
        issues.push_back("hosted AI servers must use https:// (the API key would travel "
                         "unencrypted otherwise)");
    } else if (!starts_with(base, "https://") && !starts_with(base, "http://")) {
        issues.push_back("the base URL must start with http:// or https://");
    }
    if (cfg.preset.needs_key && cfg.api_key.empty())
        issues.push_back("enter an API key" +
                         (cfg.preset.key_env.empty()
                              ? std::string()
                              : " (or set " + cfg.preset.key_env + ")"));
    for (char c : cfg.api_key)
        if (c == '\r' || c == '\n' || static_cast<unsigned char>(c) < 0x20) {
            issues.push_back("the API key contains control characters");
            break;
        }
    if (need_model && cfg.model.empty())
        issues.push_back("choose a model (Test connection lists the ones your key can use)");
    return issues;
}

bool claude_supports_fallbacks(std::string_view model) noexcept {
    return model == "claude-fable-5-2" || model == "claude-fable-5-1" ||
           model == "claude-opus-5-5" || model == "claude-opus-5" ||
           model == "claude-sonnet-5-5";
}

AiHttpRequest build_models_request(const AiServerConfig& cfg) {
    AiHttpRequest r;
    r.method = "GET";
    r.url = trimmed_base(cfg.base_url) + "/models";
    if (cfg.preset.style == AiApiStyle::AnthropicMessages) r.url += "?limit=100";
    r.headers = auth_headers(cfg);
    return r;
}

AiHttpRequest build_chat_request(const AiServerConfig& cfg, std::string_view prompt,
                                 int max_tokens) {
    AiHttpRequest r;
    r.method = "POST";
    r.headers = auth_headers(cfg);
    r.headers.emplace_back("content-type", "application/json");
    const std::string messages =
        "[{\"role\":\"user\",\"content\":" + json_quote(prompt) + "}]";
    if (cfg.preset.style == AiApiStyle::AnthropicMessages) {
        r.url = trimmed_base(cfg.base_url) + "/messages";
        r.body = "{\"model\":" + json_quote(cfg.model) +
                 ",\"max_tokens\":" + std::to_string(max_tokens) + ",\"messages\":" + messages;
        if (claude_supports_fallbacks(cfg.model)) {
            // Server-side refusal fallback, routed by refusal category.
            r.headers.emplace_back("anthropic-beta", "server-side-fallback-2026-07-01");
            r.body += ",\"fallbacks\":\"default\"";
        }
        r.body += "}";
    } else {
        r.url = trimmed_base(cfg.base_url) + "/chat/completions";
        r.body = "{\"model\":" + json_quote(cfg.model) + ",\"messages\":" + messages + ",\"" +
                 cfg.preset.max_tokens_field + "\":" + std::to_string(max_tokens) + "}";
    }
    return r;
}

namespace {

// Server error message from a JSON error body (OpenAI and Anthropic both
// use {"error": {"message": ...}}), else a short raw excerpt.
std::string error_text(int status, std::string_view body, std::string_view key) {
    std::string msg;
    if (auto j = parse_json(body)) {
        if (const JsonValue* e = j->get("error")) {
            if (e->is(JsonValue::Kind::Object)) {
                msg = e->str("message");
                const std::string type = e->str("type");
                if (!type.empty()) msg = type + ": " + msg;
            } else if (e->is(JsonValue::Kind::String)) {
                msg = e->text;
            }
        }
        if (msg.empty()) msg = j->str("message");
    }
    if (msg.empty()) msg = std::string(body.substr(0, 200));
    std::string out = "HTTP " + std::to_string(status);
    if (status == 401 || status == 403) out += " (the API key was rejected)";
    else if (status == 404) out += " (wrong base URL or model)";
    else if (status == 429) out += " (rate limited or out of credit)";
    if (!msg.empty()) out += ": " + msg;
    return scrub_secret(out, key);
}

}  // namespace

AiModelsResult parse_models_response(AiApiStyle, int status, std::string_view body,
                                     std::string_view key) {
    AiModelsResult r;
    if (status < 200 || status >= 300) {
        r.error = error_text(status, body, key);
        return r;
    }
    const auto j = parse_json(body);
    const JsonValue* data = j ? j->get("data") : nullptr;
    if (!data || !data->is(JsonValue::Kind::Array)) {
        r.error = "the server answered, but not with a model list";
        return r;
    }
    for (const auto& m : data->items) {
        const std::string id = m.str("id");
        if (!id.empty()) r.models.push_back(id);
    }
    std::sort(r.models.begin(), r.models.end());
    r.ok = true;
    return r;
}

AiChatResult parse_chat_response(AiApiStyle style, int status, std::string_view body,
                                 std::string_view key) {
    AiChatResult r;
    if (status < 200 || status >= 300) {
        r.error = error_text(status, body, key);
        return r;
    }
    const auto j = parse_json(body);
    if (!j || !j->is(JsonValue::Kind::Object)) {
        r.error = "the reply was not valid JSON";
        return r;
    }
    r.model = j->str("model");
    if (style == AiApiStyle::AnthropicMessages) {
        r.stop_reason = j->str("stop_reason");
        if (const JsonValue* content = j->get("content");
            content && content->is(JsonValue::Kind::Array))
            for (const auto& block : content->items)
                if (block.str("type") == "text") r.text += block.str("text");
        if (r.stop_reason == "refusal") {
            r.error = "the model declined this request (stop_reason: refusal)";
            return r;
        }
    } else {
        const JsonValue* choices = j->get("choices");
        if (choices && choices->is(JsonValue::Kind::Array) && !choices->items.empty()) {
            const JsonValue& c0 = choices->items.front();
            r.stop_reason = c0.str("finish_reason");
            if (const JsonValue* msg = c0.get("message")) {
                if (const JsonValue* content = msg->get("content")) {
                    if (content->is(JsonValue::Kind::String)) {
                        r.text = content->text;
                    } else if (content->is(JsonValue::Kind::Array)) {
                        for (const auto& part : content->items) r.text += part.str("text");
                    }
                }
                if (r.text.empty()) {
                    const std::string refusal = msg->str("refusal");
                    if (!refusal.empty()) {
                        r.error = "the model declined: " + refusal;
                        return r;
                    }
                }
            }
        }
    }
    if (r.text.empty()) {
        r.error = r.stop_reason.empty() ? std::string("the reply contained no text")
                                        : "the reply contained no text (stop reason: " +
                                              r.stop_reason + ")";
        return r;
    }
    r.ok = true;
    return r;
}

std::string redact_secret(std::string_view s) {
    if (s.empty()) return {};
    if (s.size() < 12) return "****";
    return std::string(s.substr(0, 3)) + "..." + std::string(s.substr(s.size() - 4));
}

std::string scrub_secret(std::string text, std::string_view secret) {
    if (secret.size() < 4) return text;
    const std::string shown = redact_secret(secret);
    for (std::size_t at = text.find(secret); at != std::string::npos;
         at = text.find(secret, at + shown.size()))
        text.replace(at, secret.size(), shown);
    return text;
}

std::string_view ai_providers_provenance() noexcept {
    return "osp-ai-providers-v1 (OSP-AI-01): local llama.cpp (private) or hosted OpenAI, "
           "Anthropic Claude, Meta Muse and OpenAI-compatible servers with the user's own "
           "API key; HTTPS required for hosted servers; keys never logged";
}

}  // namespace osp
