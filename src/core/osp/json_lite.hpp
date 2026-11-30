// Organic Synthesis Planner - minimal JSON reader/writer helpers
// (OSP-AI-01).
// SPDX-License-Identifier: Apache-2.0
//
// Just enough JSON for talking to hosted AI APIs from the dependency-free
// core: a strict recursive-descent parser (objects, arrays, strings with
// \uXXXX escapes incl. surrogate pairs, numbers, true/false/null) with depth
// and size limits, plus a string escaper for building request bodies.
// Malformed input yields nullopt - never a partial guess.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osp {

struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind{Kind::Null};
    bool boolean{false};
    double number{0.0};
    std::string text;                                  // String
    std::vector<JsonValue> items;                      // Array
    std::vector<std::pair<std::string, JsonValue>> members;  // Object, in order

    [[nodiscard]] bool is(Kind k) const noexcept { return kind == k; }
    // Object member lookup (first match); nullptr when absent or not an object.
    [[nodiscard]] const JsonValue* get(std::string_view key) const noexcept;
    // String member, or `fallback` when absent / not a string.
    [[nodiscard]] std::string str(std::string_view key, std::string fallback = {}) const;
};

// Parse a complete JSON document (surrounding whitespace allowed). Limits:
// 8 MiB input, nesting depth 64.
[[nodiscard]] std::optional<JsonValue> parse_json(std::string_view text);

// Quote and escape a string as a JSON string literal.
[[nodiscard]] std::string json_quote(std::string_view s);

}  // namespace osp
