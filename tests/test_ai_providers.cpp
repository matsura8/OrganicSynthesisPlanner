// Organic Synthesis Planner - OSP-AI-01 AI server providers: presets,
// request shapes per provider, response/error parsing and key handling.
// Hermetic: no network.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <algorithm>
#include <string>

#include "core/osp/ai_providers.hpp"
#include "core/osp/json_lite.hpp"

using namespace osp;

namespace {

AiServerConfig cfg_for(const std::string& id, std::string key = "sk-test-0123456789abcd") {
    AiServerConfig c;
    c.preset = *ai_provider_preset(id);
    c.base_url = c.preset.base_url;
    c.model = c.preset.default_model;
    c.api_key = std::move(key);
    return c;
}

std::string header(const AiHttpRequest& r, const std::string& name) {
    for (const auto& [k, v] : r.headers)
        if (k == name) return v;
    return "<missing>";
}

}  // namespace

TEST_CASE(json_lite_parses_and_quotes) {
    const auto j = parse_json(R"({"a":[1,2.5e1,true,null],"s":"x\"\u00e9\ud83d\ude00\n"})");
    CHECK(j.has_value());
    CHECK_EQ(j->get("a")->items.size(), 4u);
    CHECK(j->get("a")->items[1].number == 25.0);
    CHECK_EQ(j->str("s"), std::string("x\"\xC3\xA9\xF0\x9F\x98\x80\n"));
    CHECK(!parse_json("{\"a\":1,}").has_value());
    CHECK(!parse_json("[1 2]").has_value());
    CHECK(!parse_json("\"\\ud800\"").has_value());  // lone surrogate
    CHECK(!parse_json("{} trailing").has_value());
    std::string deep(100, '[');
    CHECK(!parse_json(deep + std::string(100, ']')).has_value());
    const std::string q = json_quote("a\"b\\c\n\x01");
    CHECK_EQ(q, std::string("\"a\\\"b\\\\c\\n\\u0001\""));
    CHECK_EQ(parse_json(q)->text, std::string("a\"b\\c\n\x01"));
}

TEST_CASE(ai_presets_cover_local_openai_claude_muse_custom) {
    const auto all = ai_provider_presets();
    CHECK_EQ(all.size(), 5u);
    const auto claude = *ai_provider_preset("anthropic");
    CHECK(claude.style == AiApiStyle::AnthropicMessages);
    CHECK_EQ(claude.base_url, std::string("https://api.anthropic.com/v1"));
    CHECK_EQ(claude.default_model, std::string("claude-opus-5-5"));
    CHECK_EQ(claude.key_env, std::string("ANTHROPIC_API_KEY"));
    const auto muse = *ai_provider_preset("muse");
    CHECK_EQ(muse.base_url, std::string("https://api.meta.ai/v1"));
    CHECK(muse.style == AiApiStyle::OpenAICompatible);
    CHECK_EQ(muse.default_model, std::string("muse-spark-1.1"));
    CHECK(std::find(muse.models.begin(), muse.models.end(), "muse-spark-1.3-contributor") != muse.models.end());
    CHECK(std::find(muse.models.begin(), muse.models.end(), muse.default_model) != muse.models.end());
    const auto openai = *ai_provider_preset("openai");
    CHECK_EQ(openai.base_url, std::string("https://api.openai.com/v1"));
    CHECK(openai.default_model.empty());  // chosen from the account's model list
    CHECK(!ai_provider_preset("local")->needs_key);
    CHECK(!ai_provider_preset("local")->sends_data_off_host);
    CHECK(!ai_provider_preset("nope").has_value());
}

TEST_CASE(ai_requests_match_each_wire_format) {
    // Claude: x-api-key + anthropic-version, /messages, fallbacks on opus-5-5.
    const auto c = cfg_for("anthropic");
    const auto cm = build_models_request(c);
    CHECK_EQ(cm.url, std::string("https://api.anthropic.com/v1/models?limit=100"));
    CHECK_EQ(header(cm, "x-api-key"), c.api_key);
    CHECK_EQ(header(cm, "anthropic-version"), std::string("2026-10-21"));
    const auto cc = build_chat_request(c, "Reply \"ready\"");
    CHECK_EQ(cc.url, std::string("https://api.anthropic.com/v1/messages"));
    CHECK_EQ(header(cc, "anthropic-beta"), std::string("server-side-fallback-2026-07-01"));
    const auto body = parse_json(cc.body);
    CHECK(body.has_value());
    CHECK_EQ(body->str("model"), std::string("claude-opus-5-5"));
    CHECK_EQ(body->str("fallbacks"), std::string("default"));
    CHECK(body->get("max_tokens")->number == 1024.0);
    CHECK_EQ(body->get("messages")->items[0].str("content"), std::string("Reply \"ready\""));
    CHECK(body->get("temperature") == nullptr);  // rejected by API version 2026-10-21
    // A model without server-side fallback gets neither the field nor the header.
    auto haiku = c;
    haiku.model = "claude-haiku-5-5";
    const auto hc = build_chat_request(haiku, "hi");
    CHECK(parse_json(hc.body)->get("fallbacks") == nullptr);
    CHECK_EQ(header(hc, "anthropic-beta"), std::string("<missing>"));
    // OpenAI: bearer, chat/completions, max_completion_tokens.
    auto o = cfg_for("openai");
    o.model = "some-model";
    const auto oc = build_chat_request(o, "hi", 64);
    CHECK_EQ(oc.url, std::string("https://api.openai.com/v1/chat/completions"));
    CHECK_EQ(header(oc, "Authorization"), "Bearer " + o.api_key);
    CHECK(parse_json(oc.body)->get("max_completion_tokens")->number == 64.0);
    // Muse: OpenAI-compatible against api.meta.ai, max_tokens.
    const auto mc = build_chat_request(cfg_for("muse"), "hi");
    CHECK_EQ(mc.url, std::string("https://api.meta.ai/v1/chat/completions"));
    CHECK(parse_json(mc.body)->get("max_tokens") != nullptr);
    // Trailing slashes in a user-entered base URL are tolerated.
    auto custom = cfg_for("custom", "k-123456789012");
    custom.base_url = "https://llm.example.org/v1/";
    custom.model = "m";
    CHECK_EQ(build_models_request(custom).url, std::string("https://llm.example.org/v1/models"));
}

TEST_CASE(ai_config_validation_protects_keys) {
    auto c = cfg_for("openai", "");
    auto issues = validate_ai_config(c, false);
    CHECK(!issues.empty());
    CHECK(issues.front().find("OPENAI_API_KEY") != std::string::npos);
    c = cfg_for("anthropic");
    c.base_url = "http://api.anthropic.com/v1";  // plain HTTP would leak the key
    CHECK(validate_ai_config(c, false).front().find("https://") != std::string::npos);
    c = cfg_for("anthropic");
    CHECK(validate_ai_config(c, true).empty());
    auto o = cfg_for("openai");
    CHECK(!validate_ai_config(o, true).empty());  // no model chosen yet
    CHECK(validate_ai_config(o, false).empty());  // listing models needs none
    auto local = cfg_for("local", "");
    local.base_url = "http://localhost:8080/v1";
    local.model = "ether0";
    CHECK(validate_ai_config(local, true).empty());  // private, no key, http ok
}

TEST_CASE(ai_responses_parse_text_models_and_errors) {
    const std::string key = "sk-live-SECRET-1234567890";
    const auto models = parse_models_response(
        AiApiStyle::OpenAICompatible, 200,
        R"({"object":"list","data":[{"id":"b-model"},{"id":"a-model"}]})", key);
    CHECK(models.ok);
    CHECK_EQ(models.models.front(), std::string("a-model"));
    const auto claude = parse_chat_response(
        AiApiStyle::AnthropicMessages, 200,
        R"({"model":"claude-opus-5-5","stop_reason":"end_turn","content":[{"type":"thinking","thinking":""},{"type":"text","text":"ready"}]})",
        key);
    CHECK(claude.ok);
    CHECK_EQ(claude.text, std::string("ready"));
    const auto refusal = parse_chat_response(AiApiStyle::AnthropicMessages, 200,
                                             R"({"stop_reason":"refusal","content":[]})", key);
    CHECK(!refusal.ok);
    CHECK(refusal.error.find("refusal") != std::string::npos);
    const auto openai = parse_chat_response(
        AiApiStyle::OpenAICompatible, 200,
        R"({"model":"m","choices":[{"finish_reason":"stop","message":{"role":"assistant","content":"ready"}}]})",
        key);
    CHECK(openai.ok);
    CHECK_EQ(openai.text, std::string("ready"));
    // Error bodies: message surfaced, status explained, key scrubbed.
    const auto bad = parse_models_response(
        AiApiStyle::OpenAICompatible, 401,
        R"({"error":{"message":"Incorrect API key provided: sk-live-SECRET-1234567890","type":"invalid_request_error"}})",
        key);
    CHECK(!bad.ok);
    CHECK(bad.error.find("HTTP 401") != std::string::npos);
    CHECK(bad.error.find("rejected") != std::string::npos);
    CHECK(bad.error.find("SECRET") == std::string::npos);
    CHECK(bad.error.find("sk-...7890") != std::string::npos);
    const auto junk = parse_chat_response(AiApiStyle::OpenAICompatible, 200, "<html>", key);
    CHECK(!junk.ok);
    CHECK_EQ(redact_secret(""), std::string());
    CHECK_EQ(redact_secret("short"), std::string("****"));
}
