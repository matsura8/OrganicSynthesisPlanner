// Organic Synthesis Planner - pinned ORD snapshot manifest reader/validator
// implementation (metadata only; see ord_snapshot.hpp for the contract).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/ord_snapshot.hpp"

#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <utility>

namespace osp {
namespace {

// ---------- minimal deterministic JSON parser (manifest shapes only) ----------

// Dependency-free JSON value: objects keep insertion order and allow
// duplicate keys so extraction can report duplicates explicitly instead of
// silently keeping one side.
struct JsonValue {
    enum class Type { Null, Bool, Int, Double, String, Array, Object };
    Type type{Type::Null};
    bool boolean{false};
    std::int64_t integer{0};
    std::string str;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::string, JsonValue>> object;
};

class JsonParser {
  public:
    explicit JsonParser(std::string_view text) : text_(text) {}

    bool parse(JsonValue& out) {
        skip_ws();
        if (!parse_value(out, 0)) return false;
        skip_ws();
        if (pos_ != text_.size()) {
            fail("trailing characters after JSON value");
            return false;
        }
        return true;
    }

    [[nodiscard]] const std::string& error() const { return error_; }
    [[nodiscard]] std::size_t error_offset() const { return error_offset_; }

  private:
    std::string_view text_;
    std::size_t pos_{0};
    std::string error_;
    std::size_t error_offset_{0};

    void fail(std::string msg) {
        if (error_.empty()) {  // first error wins (deterministic)
            error_ = std::move(msg);
            error_offset_ = pos_;
        }
    }

    [[nodiscard]] bool eof() const noexcept { return pos_ >= text_.size(); }
    [[nodiscard]] char peek() const noexcept {
        return eof() ? '\0' : text_[pos_];
    }

    void skip_ws() {
        while (!eof()) {
            const char c = text_[pos_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
            ++pos_;
        }
    }

    static bool is_digit(char c) noexcept {
        return c >= '0' && c <= '9';
    }

    static constexpr std::size_t max_nesting = 64;

    bool parse_value(JsonValue& out, std::size_t depth) {
        if (depth > max_nesting) {
            fail("JSON nesting limit exceeded");
            return false;
        }
        skip_ws();
        if (eof()) {
            fail("unexpected end of input");
            return false;
        }
        const char c = text_[pos_];
        switch (c) {
            case 'n': return parse_literal("null", JsonValue::Type::Null, out);
            case 't': return parse_literal("true", JsonValue::Type::Bool, out);
            case 'f': return parse_literal("false", JsonValue::Type::Bool, out);
            case '"': return parse_string_value(out);
            case '[': return parse_array(out, depth);
            case '{': return parse_object(out, depth);
            default: break;
        }
        if (c == '-' || is_digit(c)) return parse_number(out);
        fail(std::string("unexpected character '") + c + "'");
        return false;
    }

    bool parse_literal(const char* lit, JsonValue::Type type, JsonValue& out) {
        const std::string_view want(lit);
        if (text_.substr(pos_, want.size()) != want ||
            (pos_ + want.size() < text_.size() &&
             std::isalnum(static_cast<unsigned char>(
                 text_[pos_ + want.size()])))) {
            fail("invalid literal");
            return false;
        }
        pos_ += want.size();
        out = JsonValue{};
        out.type = type;
        out.boolean = (type == JsonValue::Type::Bool && want == "true");
        return true;
    }

    bool parse_hex4(std::uint32_t& cp) {
        if (pos_ + 4 > text_.size()) {
            fail("invalid \\u escape");
            return false;
        }
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const char c = text_[pos_ + i];
            v *= 16;
            if (c >= '0' && c <= '9') v += static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                v += static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                v += static_cast<std::uint32_t>(c - 'A' + 10);
            else {
                fail("invalid \\u escape");
                return false;
            }
        }
        pos_ += 4;
        cp = v;
        return true;
    }

    bool append_utf8(std::string& acc, std::uint32_t cp) {
        if (cp > 0x10FFFF) {
            fail("unicode code point out of range");
            return false;
        }
        if (cp < 0x80) {
            acc += static_cast<char>(cp);
        } else if (cp < 0x800) {
            acc += static_cast<char>(0xC0 | (cp >> 6));
            acc += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            acc += static_cast<char>(0xE0 | (cp >> 12));
            acc += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            acc += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            acc += static_cast<char>(0xF0 | (cp >> 18));
            acc += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            acc += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            acc += static_cast<char>(0x80 | (cp & 0x3F));
        }
        return true;
    }

    bool parse_string_value(JsonValue& out) {
        // text_[pos_] == '"'
        ++pos_;
        std::string acc;
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c == '"') {
                ++pos_;
                out = JsonValue{};
                out.type = JsonValue::Type::String;
                out.str = std::move(acc);
                return true;
            }
            if (c == '\\') {
                ++pos_;
                if (pos_ >= text_.size()) break;
                const char e = text_[pos_++];
                switch (e) {
                    case '"': acc += '"'; break;
                    case '\\': acc += '\\'; break;
                    case '/': acc += '/'; break;
                    case 'b': acc += '\b'; break;
                    case 'f': acc += '\f'; break;
                    case 'n': acc += '\n'; break;
                    case 'r': acc += '\r'; break;
                    case 't': acc += '\t'; break;
                    case 'u': {
                        std::uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos_ + 1 >= text_.size() ||
                                text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                                fail("unpaired high surrogate in \\u escape");
                                return false;
                            }
                            pos_ += 2;
                            std::uint32_t lo = 0;
                            if (!parse_hex4(lo)) return false;
                            if (lo < 0xDC00 || lo > 0xDFFF) {
                                fail("invalid low surrogate in \\u escape");
                                return false;
                            }
                            cp = 0x10000U + ((cp - 0xD800U) << 10) +
                                 (lo - 0xDC00U);
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            fail("unpaired low surrogate in \\u escape");
                            return false;
                        }
                        if (!append_utf8(acc, cp)) return false;
                        break;
                    }
                    default:
                        fail(std::string("invalid escape '\\") + e + "'");
                        return false;
                }
                continue;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                fail("unescaped control character in string");
                return false;
            }
            acc += c;
            ++pos_;
        }
        fail("unterminated string");
        return false;
    }

    bool parse_number(JsonValue& out) {
        const std::size_t start = pos_;
        if (peek() == '-') ++pos_;
        if (eof()) {
            fail("truncated number");
            return false;
        }
        if (peek() == '0') {
            ++pos_;
            if (!eof() && is_digit(peek())) {
                fail("leading zeros are not allowed in JSON numbers");
                return false;
            }
        } else if (is_digit(peek())) {
            while (!eof() && is_digit(peek())) ++pos_;
        } else {
            fail("invalid number");
            return false;
        }
        bool is_double = false;
        if (!eof() && peek() == '.') {
            is_double = true;
            ++pos_;
            if (eof() || !is_digit(peek())) {
                fail("invalid number fraction");
                return false;
            }
            while (!eof() && is_digit(peek())) ++pos_;
        }
        if (!eof() && (peek() == 'e' || peek() == 'E')) {
            is_double = true;
            ++pos_;
            if (!eof() && (peek() == '+' || peek() == '-')) ++pos_;
            if (eof() || !is_digit(peek())) {
                fail("invalid number exponent");
                return false;
            }
            while (!eof() && is_digit(peek())) ++pos_;
        }
        const std::string_view tok = text_.substr(start, pos_ - start);
        out = JsonValue{};
        if (!is_double) {
            const bool neg = !tok.empty() && tok[0] == '-';
            const std::string_view digits = neg ? tok.substr(1) : tok;
            const std::uint64_t limit =
                neg ? static_cast<std::uint64_t>(INT64_MAX) + 1U
                    : static_cast<std::uint64_t>(INT64_MAX);
            std::uint64_t acc = 0;
            for (const char c : digits) {
                const auto d = static_cast<std::uint64_t>(c - '0');
                if (acc > (limit - d) / 10U) {
                    fail("integer out of range");
                    return false;
                }
                acc = acc * 10U + d;
            }
            out.type = JsonValue::Type::Int;
            if (neg)
                out.integer = (acc == limit)
                                  ? INT64_MIN
                                  : -static_cast<std::int64_t>(acc);
            else
                out.integer = static_cast<std::int64_t>(acc);
            return true;
        }
        // The lexical scan already checked the number syntax. The manifest
        // schema only distinguishes these values from integers.
        out.type = JsonValue::Type::Double;
        return true;
    }

    bool parse_array(JsonValue& out, std::size_t depth) {
        // text_[pos_] == '['
        ++pos_;
        JsonValue acc;
        acc.type = JsonValue::Type::Array;
        skip_ws();
        if (!eof() && peek() == ']') {
            ++pos_;
            out = std::move(acc);
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, depth + 1)) return false;
            acc.array.push_back(std::move(elem));
            skip_ws();
            if (eof()) {
                fail("unterminated array");
                return false;
            }
            if (peek() == ']') {
                ++pos_;
                out = std::move(acc);
                return true;
            }
            if (peek() != ',') {
                fail("expected ',' or ']' in array");
                return false;
            }
            ++pos_;
        }
    }

    bool parse_object(JsonValue& out, std::size_t depth) {
        // text_[pos_] == '{'
        ++pos_;
        JsonValue acc;
        acc.type = JsonValue::Type::Object;
        skip_ws();
        if (!eof() && peek() == '}') {
            ++pos_;
            out = std::move(acc);
            return true;
        }
        while (true) {
            skip_ws();
            if (eof() || peek() != '"') {
                fail("expected a string key in object");
                return false;
            }
            JsonValue key;
            if (!parse_string_value(key)) return false;
            skip_ws();
            if (eof() || peek() != ':') {
                fail("expected ':' after object key");
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parse_value(val, depth + 1)) return false;
            acc.object.emplace_back(std::move(key.str), std::move(val));
            skip_ws();
            if (eof()) {
                fail("unterminated object");
                return false;
            }
            if (peek() == '}') {
                ++pos_;
                out = std::move(acc);
                return true;
            }
            if (peek() != ',') {
                fail("expected ',' or '}' in object");
                return false;
            }
            ++pos_;
        }
    }
};

// ---------- schema extraction helpers ----------

std::string_view json_type_name(JsonValue::Type t) noexcept {
    switch (t) {
        case JsonValue::Type::Null: return "null";
        case JsonValue::Type::Bool: return "boolean";
        case JsonValue::Type::Int: return "integer";
        case JsonValue::Type::Double: return "number";
        case JsonValue::Type::String: return "string";
        case JsonValue::Type::Array: return "array";
        case JsonValue::Type::Object: return "object";
    }
    return "invalid";
}

const JsonValue* find_field(const JsonValue& obj, std::string_view key) {
    for (const auto& kv : obj.object)
        if (kv.first == key) return &kv.second;  // first wins; dups reported
    return nullptr;
}

void check_duplicate_keys(const JsonValue& obj, const std::string& file,
                           std::int64_t line, const std::string& ctx,
                           std::vector<OrdManifestIssue>& issues) {
    for (std::size_t i = 0; i < obj.object.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (obj.object[j].first == obj.object[i].first) {
                const std::string field =
                    ctx.empty() ? obj.object[i].first
                                : ctx + "." + obj.object[i].first;
                issues.push_back({file, line, field,
                                  "duplicate key '" + obj.object[i].first +
                                      "' (first occurrence kept)"});
                break;
            }
}

std::int64_t offset_to_line(std::string_view text, std::size_t off) {
    std::int64_t line = 1;
    for (std::size_t i = 0; i < off && i < text.size(); ++i)
        if (text[i] == '\n') ++line;
    return line;
}

bool is_hex64(std::string_view s) {
    if (s.size() != 64) return false;
    for (const char c : s)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

// Field extractor: reports missing keys and wrong JSON types. Every
// missing/type report is recorded in `reported` (as "line|field") so the
// caller can suppress the matching semantic re-report and each problem
// yields exactly one issue.
struct Ctx {
    const std::string* file{nullptr};
    std::vector<OrdManifestIssue>* issues{nullptr};
    std::set<std::string>* reported{nullptr};

    void note(std::int64_t line, const std::string& field) const {
        if (reported != nullptr)
            reported->insert(std::to_string(line) + "|" + field);
    }

    bool str(const JsonValue& obj, std::string_view key, std::int64_t line,
             const std::string& field, std::string& out) const {
        const JsonValue* v = find_field(obj, key);
        if (v == nullptr) {
            issues->push_back(
                {*file, line, field,
                 "missing required key '" + std::string(key) + "'"});
            note(line, field);
            return false;
        }
        if (v->type != JsonValue::Type::String) {
            issues->push_back(
                {*file, line, field,
                 "expected a JSON string for '" + std::string(key) +
                     "', got " + std::string(json_type_name(v->type))});
            note(line, field);
            return false;
        }
        out = v->str;
        return true;
    }

    bool integer(const JsonValue& obj, std::string_view key, std::int64_t line,
                 const std::string& field, std::int64_t& out) const {
        const JsonValue* v = find_field(obj, key);
        if (v == nullptr) {
            issues->push_back(
                {*file, line, field,
                 "missing required key '" + std::string(key) + "'"});
            note(line, field);
            return false;
        }
        if (v->type != JsonValue::Type::Int) {
            issues->push_back(
                {*file, line, field,
                 "expected a JSON integer for '" + std::string(key) +
                     "', got " + std::string(json_type_name(v->type))});
            note(line, field);
            return false;
        }
        out = v->integer;
        return true;
    }

    // Snapshot files' remote_lfs_sha256: the key must be present (per the
    // observed schema) with a string or an explicit null value.
    bool opt_sha(const JsonValue& obj, std::string_view key, std::int64_t line,
                 const std::string& field,
                 std::optional<std::string>& out) const {
        const JsonValue* v = find_field(obj, key);
        if (v == nullptr) {
            issues->push_back(
                {*file, line, field,
                 "missing required key '" + std::string(key) + "'"});
            note(line, field);
            return false;
        }
        if (v->type == JsonValue::Type::Null) {
            out.reset();
            return true;
        }
        if (v->type != JsonValue::Type::String) {
            issues->push_back(
                {*file, line, field,
                 "expected a JSON string or null for '" + std::string(key) +
                     "', got " + std::string(json_type_name(v->type))});
            note(line, field);
            return false;
        }
        out = v->str;
        return true;
    }
};

// Appends semantic issues, dropping ones already reported structurally for
// the same line+field, plus any issue under a `broken` prefix (a snapshot
// file entry that was not a JSON object at all keeps index alignment via a
// placeholder, and its placeholder empties must not double-report).
void append_filtered(std::vector<OrdManifestIssue>& dst,
                     std::vector<OrdManifestIssue>&& src,
                     const std::set<std::string>& reported,
                     const std::vector<std::string>& broken) {
    for (auto& i : src) {
        if (reported.count(std::to_string(i.line) + "|" + i.field) > 0)
            continue;
        bool under_broken = false;
        for (const auto& p : broken)
            if (i.field == p || i.field.rfind(p + ".", 0) == 0) {
                under_broken = true;
                break;
            }
        if (!under_broken) dst.push_back(std::move(i));
    }
}

std::string snapshot_provenance(const std::string& label,
                                const OrdSnapshotManifest& m) {
    std::ostringstream os;
    os << "ord-snapshot " << label << ": repository=" << m.repository
       << " hf_revision=" << m.hugging_face_revision << " github_revision="
       << m.github_revision << " license=" << m.license << " files="
       << m.files.size() << " (pinned manifest metadata only; no reaction "
       << "records read)";
    return os.str();
}

std::string datasets_provenance(const std::string& label,
                                const OrdDatasetCatalog& c) {
    std::ostringstream os;
    os << "ord-datasets " << label << ": rows=" << c.rows.size()
       << " (pinned manifest metadata only; no reaction records read)";
    return os.str();
}

// Row context shared by extraction and validation so both name the same
// field path: the dataset id when known, else the source line.
std::string dataset_ctx(const OrdDatasetRow& row, std::size_t index) {
    if (!row.dataset_id.empty()) return "datasets[" + row.dataset_id + "]";
    if (row.source_line > 0)
        return "datasets[line" + std::to_string(row.source_line) + "]";
    return "datasets[row" + std::to_string(index) + "]";
}

}  // namespace

std::vector<OrdManifestIssue> validate_ord_snapshot(
    const OrdSnapshotManifest& m, std::string_view source_label) {
    const std::string file(source_label);
    std::vector<OrdManifestIssue> issues;
    if (m.repository.empty())
        issues.push_back(
            {file, 0, "repository", "snapshot repository must be non-empty"});
    if (m.hugging_face_revision.empty())
        issues.push_back({file, 0, "hugging_face_revision",
                          "snapshot hugging_face_revision must be non-empty"});
    if (m.github_revision.empty())
        issues.push_back({file, 0, "github_revision",
                          "snapshot github_revision must be non-empty"});
    if (m.license.empty())
        issues.push_back(
            {file, 0, "license", "snapshot license must be non-empty"});
    else if (m.license != kOrdSnapshotExpectedLicense)
        issues.push_back({file, 0, "license",
                          "snapshot license '" + m.license +
                              "' does not match pinned lock '" +
                              std::string(kOrdSnapshotExpectedLicense) + "'"});
    for (std::size_t i = 0; i < m.files.size(); ++i) {
        const auto& e = m.files[i];
        const std::string ctx = "files[" + std::to_string(i) + "]";
        if (e.path.empty())
            issues.push_back(
                {file, 0, ctx + ".path", "file path must be non-empty"});
        if (e.bytes < 0)
            issues.push_back(
                {file, 0, ctx + ".bytes", "file bytes must be >= 0"});
        if (!is_hex64(e.sha256))
            issues.push_back({file, 0, ctx + ".sha256",
                              "sha256 must be 64 hex characters (got " +
                                  std::to_string(e.sha256.size()) +
                                  " characters)"});
        if (e.remote_lfs_sha256.has_value() &&
            !is_hex64(*e.remote_lfs_sha256))
            issues.push_back(
                {file, 0, ctx + ".remote_lfs_sha256",
                 "remote_lfs_sha256 must be 64 hex characters or null"});
        for (std::size_t j = 0; j < i; ++j)
            if (!e.path.empty() && m.files[j].path == e.path) {
                issues.push_back({file, 0, ctx + ".path",
                                  "duplicate file path '" + e.path + "'"});
                break;
            }
    }
    return issues;
}

std::vector<OrdManifestIssue> validate_ord_datasets(
    const OrdDatasetCatalog& c, std::string_view source_label) {
    const std::string file(source_label);
    std::vector<OrdManifestIssue> issues;
    for (std::size_t i = 0; i < c.rows.size(); ++i) {
        const auto& r = c.rows[i];
        const std::string ctx = dataset_ctx(r, i);
        if (r.dataset_id.empty())
            issues.push_back({file, r.source_line, ctx + ".dataset_id",
                              "dataset_id must be non-empty"});
        if (r.name.empty())
            issues.push_back({file, r.source_line, ctx + ".name",
                              "dataset name must be non-empty"});
        // r.description may be empty (documented): no check.
        if (r.path.empty())
            issues.push_back({file, r.source_line, ctx + ".path",
                              "dataset path must be non-empty"});
        if (r.source.empty())
            issues.push_back({file, r.source_line, ctx + ".source",
                              "dataset source must be non-empty"});
        if (r.bytes < 0)
            issues.push_back({file, r.source_line, ctx + ".bytes",
                              "dataset bytes must be >= 0"});
        if (r.records < 0)
            issues.push_back({file, r.source_line, ctx + ".records",
                              "dataset records must be >= 0"});
        if (!is_hex64(r.sha256))
            issues.push_back({file, r.source_line, ctx + ".sha256",
                              "sha256 must be 64 hex characters (got " +
                                  std::to_string(r.sha256.size()) +
                                  " characters)"});
        if (!is_hex64(r.remote_lfs_sha256))
            issues.push_back({file, r.source_line, ctx + ".remote_lfs_sha256",
                              "remote_lfs_sha256 must be 64 hex characters "
                              "(got " +
                                  std::to_string(r.remote_lfs_sha256.size()) +
                                  " characters)"});
        for (std::size_t j = 0; j < i; ++j) {
            if (!r.dataset_id.empty() &&
                c.rows[j].dataset_id == r.dataset_id) {
                issues.push_back({file, r.source_line, ctx + ".dataset_id",
                                  "duplicate dataset_id '" + r.dataset_id +
                                      "'"});
                break;
            }
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (!r.path.empty() && c.rows[j].path == r.path) {
                issues.push_back({file, r.source_line, ctx + ".path",
                                  "duplicate dataset path '" + r.path + "'"});
                break;
            }
        }
    }
    return issues;
}

OrdSnapshotParseResult parse_ord_snapshot_json(std::string_view text,
                                               std::string_view source_label) {
    OrdSnapshotParseResult res;
    const std::string file(source_label);
    JsonValue root;
    JsonParser parser(text);
    if (!parser.parse(root)) {
        res.manifest.provenance = snapshot_provenance(file, res.manifest);
        res.issues.push_back(
            {file, offset_to_line(text, parser.error_offset()), "",
             "invalid JSON in SNAPSHOT manifest: " + parser.error()});
        return res;
    }
    if (root.type != JsonValue::Type::Object) {
        res.manifest.provenance = snapshot_provenance(file, res.manifest);
        res.issues.push_back(
            {file, 1, "", "SNAPSHOT manifest must be a JSON object"});
        return res;
    }
    std::set<std::string> reported;
    std::vector<std::string> broken;
    const Ctx ctx{&file, &res.issues, &reported};
    check_duplicate_keys(root, file, 0, "", res.issues);
    ctx.str(root, "repository", 0, "repository", res.manifest.repository);
    ctx.str(root, "hugging_face_revision", 0, "hugging_face_revision",
            res.manifest.hugging_face_revision);
    ctx.str(root, "github_revision", 0, "github_revision",
            res.manifest.github_revision);
    ctx.str(root, "license", 0, "license", res.manifest.license);
    const JsonValue* files = find_field(root, "files");
    if (files == nullptr) {
        res.issues.push_back(
            {file, 0, "files", "missing required key 'files'"});
        reported.insert("0|files");
    } else if (files->type != JsonValue::Type::Array) {
        res.issues.push_back(
            {file, 0, "files",
             "expected a JSON array for 'files', got " +
                 std::string(json_type_name(files->type))});
        reported.insert("0|files");
    } else {
        for (std::size_t i = 0; i < files->array.size(); ++i) {
            const std::string ectx = "files[" + std::to_string(i) + "]";
            const JsonValue& e = files->array[i];
            OrdSnapshotFileEntry entry;
            if (e.type != JsonValue::Type::Object) {
                res.issues.push_back(
                    {file, 0, ectx, "expected a JSON object for file entry"});
                broken.push_back(ectx);
                res.manifest.files.push_back(std::move(entry));
                continue;
            }
            check_duplicate_keys(e, file, 0, ectx, res.issues);
            ctx.str(e, "path", 0, ectx + ".path", entry.path);
            ctx.integer(e, "bytes", 0, ectx + ".bytes", entry.bytes);
            ctx.str(e, "sha256", 0, ectx + ".sha256", entry.sha256);
            ctx.opt_sha(e, "remote_lfs_sha256", 0,
                        ectx + ".remote_lfs_sha256", entry.remote_lfs_sha256);
            res.manifest.files.push_back(std::move(entry));
        }
    }
    res.manifest.provenance = snapshot_provenance(file, res.manifest);
    append_filtered(res.issues, validate_ord_snapshot(res.manifest, file),
                    reported, broken);
    return res;
}

OrdDatasetParseResult parse_ord_datasets_jsonl(std::string_view text,
                                               std::string_view source_label) {
    OrdDatasetParseResult res;
    const std::string file(source_label);
    std::set<std::string> reported;
    const Ctx ctx{&file, &res.issues, &reported};
    const std::vector<std::string> no_broken;
    std::size_t start = 0;
    std::int64_t line_no = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = text.substr(start, end - start);
        ++line_no;
        bool blank = true;
        for (const char c : line)
            if (c != ' ' && c != '\t' && c != '\r') {
                blank = false;
                break;
            }
        if (!blank) {
            JsonValue v;
            JsonParser parser(line);
            const std::string line_ctx =
                "datasets[line" + std::to_string(line_no) + "]";
            if (!parser.parse(v)) {
                res.issues.push_back({file, line_no, line_ctx,
                                      "invalid JSON: " + parser.error()});
            } else if (v.type != JsonValue::Type::Object) {
                res.issues.push_back(
                    {file, line_no, line_ctx,
                     "each DATASETS.jsonl line must be a JSON object"});
            } else {
                // Peek the id first so extraction and validation name the
                // same field path for this row.
                std::string peek;
                if (const JsonValue* idv =
                        find_field(v, "dataset_id");
                    idv != nullptr &&
                    idv->type == JsonValue::Type::String)
                    peek = idv->str;
                const std::string rctx =
                    peek.empty() ? line_ctx : "datasets[" + peek + "]";
                OrdDatasetRow row;
                row.source_line = line_no;
                check_duplicate_keys(v, file, line_no, rctx, res.issues);
                ctx.str(v, "dataset_id", line_no, rctx + ".dataset_id",
                        row.dataset_id);
                ctx.str(v, "name", line_no, rctx + ".name", row.name);
                ctx.str(v, "description", line_no, rctx + ".description",
                        row.description);
                ctx.str(v, "path", line_no, rctx + ".path", row.path);
                ctx.str(v, "source", line_no, rctx + ".source", row.source);
                ctx.integer(v, "bytes", line_no, rctx + ".bytes", row.bytes);
                ctx.integer(v, "records", line_no, rctx + ".records",
                            row.records);
                ctx.str(v, "sha256", line_no, rctx + ".sha256", row.sha256);
                ctx.str(v, "remote_lfs_sha256", line_no,
                        rctx + ".remote_lfs_sha256", row.remote_lfs_sha256);
                res.catalog.rows.push_back(std::move(row));
            }
        }
        if (end == text.size()) break;
        start = end + 1;
    }
    res.catalog.provenance = datasets_provenance(file, res.catalog);
    append_filtered(res.issues, validate_ord_datasets(res.catalog, file),
                    reported, no_broken);
    return res;
}

std::vector<OrdManifestIssue> crosscheck_ord_manifests(
    const OrdSnapshotManifest& manifest, const OrdDatasetCatalog& catalog) {
    std::vector<OrdManifestIssue> issues;
    for (std::size_t i = 0; i < catalog.rows.size(); ++i) {
        const auto& r = catalog.rows[i];
        const std::string ctx = dataset_ctx(r, i);
        const OrdSnapshotFileEntry* match = nullptr;
        for (const auto& f : manifest.files)
            if (!f.path.empty() && f.path == r.path) {
                match = &f;  // first wins; duplicates are validate's job
                break;
            }
        if (match == nullptr) {
            issues.push_back({"crosscheck", r.source_line, ctx + ".path",
                              "dataset path '" + r.path +
                                  "' is not listed in SNAPSHOT.json files"});
            continue;
        }
        if (match->bytes != r.bytes)
            issues.push_back(
                {"crosscheck", r.source_line, ctx + ".bytes",
                 "dataset bytes " + std::to_string(r.bytes) +
                     " != snapshot bytes " + std::to_string(match->bytes) +
                     " for path '" + r.path + "'"});
        if (match->sha256 != r.sha256)
            issues.push_back({"crosscheck", r.source_line, ctx + ".sha256",
                              "dataset sha256 differs from snapshot sha256 "
                              "for path '" +
                                  r.path + "'"});
        // A snapshot null stays unknown and skips this comparison; two
        // stated values must match exactly.
        if (match->remote_lfs_sha256.has_value() &&
            *match->remote_lfs_sha256 != r.remote_lfs_sha256)
            issues.push_back({"crosscheck", r.source_line,
                              ctx + ".remote_lfs_sha256",
                              "dataset remote_lfs_sha256 differs from "
                              "snapshot value for path '" +
                                  r.path + "'"});
    }
    return issues;
}

namespace {

void digest_field(std::string& out, std::string_view name,
                  std::string_view v) {
    out += name;
    out += '=';
    out += std::to_string(v.size());
    out += ':';
    out += v;
    out += ';';
}

void digest_int(std::string& out, std::string_view name, std::int64_t v) {
    out += name;
    out += '=';
    out += std::to_string(v);
    out += ';';
}

bool read_whole_file(const std::string& path, std::string& out,
                     std::string& why) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        why = "cannot open file for reading";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
        why = "error while reading file";
        return false;
    }
    out = ss.str();
    return true;
}

}  // namespace

std::string ord_snapshot_digest(const OrdSnapshotManifest& m) {
    std::string d;
    digest_field(d, "repository", m.repository);
    digest_field(d, "hf", m.hugging_face_revision);
    digest_field(d, "github", m.github_revision);
    digest_field(d, "license", m.license);
    digest_int(d, "nfiles", static_cast<std::int64_t>(m.files.size()));
    for (const auto& f : m.files) {
        digest_field(d, "path", f.path);
        digest_int(d, "bytes", f.bytes);
        digest_field(d, "sha256", f.sha256);
        if (f.remote_lfs_sha256.has_value())
            digest_field(d, "lfs", *f.remote_lfs_sha256);
        else
            d += "lfs=null;";
    }
    return d;
}

std::string ord_datasets_digest(const OrdDatasetCatalog& c) {
    std::string d;
    digest_int(d, "nrows", static_cast<std::int64_t>(c.rows.size()));
    for (const auto& r : c.rows) {
        digest_field(d, "dataset_id", r.dataset_id);
        digest_field(d, "name", r.name);
        digest_field(d, "description", r.description);
        digest_field(d, "path", r.path);
        digest_field(d, "source", r.source);
        digest_int(d, "bytes", r.bytes);
        digest_int(d, "records", r.records);
        digest_field(d, "sha256", r.sha256);
        digest_field(d, "lfs", r.remote_lfs_sha256);
    }
    return d;
}

OrdSnapshotParseResult load_ord_snapshot_file(const std::string& path) {
    std::string text;
    std::string why;
    if (!read_whole_file(path, text, why)) {
        OrdSnapshotParseResult res;
        res.manifest.provenance =
            "ord-snapshot " + path + ": unreadable (" + why + ")";
        res.issues.push_back(
            {path, 0, "", "cannot read SNAPSHOT manifest: " + why});
        return res;
    }
    return parse_ord_snapshot_json(text, path);
}

OrdDatasetParseResult load_ord_datasets_file(const std::string& path) {
    std::string text;
    std::string why;
    if (!read_whole_file(path, text, why)) {
        OrdDatasetParseResult res;
        res.catalog.provenance =
            "ord-datasets " + path + ": unreadable (" + why + ")";
        res.issues.push_back(
            {path, 0, "", "cannot read DATASETS manifest: " + why});
        return res;
    }
    return parse_ord_datasets_jsonl(text, path);
}

namespace {

// Distinct synthetic checksums (all valid 64-hex). Values are illustrative
// only and shared by the struct and JSON fixtures so both describe the same
// data.
std::string syn_hex(char c) { return std::string(64, c); }

constexpr std::string_view kSynPath1 =
    "datasets/synthetic-demo/syn-demo-001.json";
constexpr std::string_view kSynPath2 =
    "datasets/synthetic-demo/syn-demo-002.json";

}  // namespace

std::string_view ord_snapshot_fixture_provenance() noexcept {
    return "synthetic-ord-manifest-v1: SYNTHETIC pinned-manifest-shaped "
           "fixtures (illustrative ids/paths/checksums only, no real ORD "
           "data, no reaction records)";
}

std::string make_synthetic_datasets_jsonl() {
    // Keys in alphabetical order (as observed); values contain no JSON
    // metacharacters so no escaping is needed. Row 2 keeps an empty
    // description on purpose: allowed by the schema, still a JSON string.
    std::ostringstream os;
    os << "{\"bytes\":2048,\"dataset_id\":\"syn-demo-001\","
       << "\"description\":\"SYNTHETIC fixture row for manifest-reader "
       << "tests; not real ORD data\","
       << "\"name\":\"synthetic demo esterification\",\"path\":\"" << kSynPath1
       << "\",\"records\":3,\"remote_lfs_sha256\":\"" << syn_hex('c')
       << "\",\"sha256\":\"" << syn_hex('b')
       << "\",\"source\":\"synthetic-fixture\"}\n";
    os << "{\"bytes\":4096,\"dataset_id\":\"syn-demo-002\","
       << "\"description\":\"\","
       << "\"name\":\"synthetic demo coupling\",\"path\":\"" << kSynPath2
       << "\",\"records\":5,\"remote_lfs_sha256\":\"" << syn_hex('e')
       << "\",\"sha256\":\"" << syn_hex('d')
       << "\",\"source\":\"synthetic-fixture\"}\n";
    return os.str();
}

std::string make_synthetic_snapshot_json() {
    const std::string jsonl = make_synthetic_datasets_jsonl();
    std::ostringstream os;
    os << "{\"repository\":\"synthetic-ord-mirror\","
       << "\"hugging_face_revision\":\"synthetic-hf-revision-001\","
       << "\"github_revision\":\"synthetic-github-revision-001\","
       << "\"license\":\"" << kOrdSnapshotExpectedLicense << "\","
       << "\"files\":["
       << "{\"path\":\"DATASETS.jsonl\",\"bytes\":" << jsonl.size()
       << ",\"sha256\":\"" << syn_hex('a')
       << "\",\"remote_lfs_sha256\":null},"
       << "{\"path\":\"" << kSynPath1 << "\",\"bytes\":2048,\"sha256\":\""
       << syn_hex('b') << "\",\"remote_lfs_sha256\":\"" << syn_hex('c')
       << "\"},"
       << "{\"path\":\"" << kSynPath2 << "\",\"bytes\":4096,\"sha256\":\""
       << syn_hex('d') << "\",\"remote_lfs_sha256\":null}"
       << "]}";
    return os.str();
}

OrdSnapshotManifest make_synthetic_ord_snapshot() {
    OrdSnapshotManifest m;
    m.repository = "synthetic-ord-mirror";
    m.hugging_face_revision = "synthetic-hf-revision-001";
    m.github_revision = "synthetic-github-revision-001";
    m.license = std::string(kOrdSnapshotExpectedLicense);
    OrdSnapshotFileEntry index;
    index.path = "DATASETS.jsonl";
    index.bytes =
        static_cast<std::int64_t>(make_synthetic_datasets_jsonl().size());
    index.sha256 = syn_hex('a');
    index.remote_lfs_sha256.reset();  // explicit null, as observed
    m.files.push_back(std::move(index));
    OrdSnapshotFileEntry e1;
    e1.path = std::string(kSynPath1);
    e1.bytes = 2048;
    e1.sha256 = syn_hex('b');
    e1.remote_lfs_sha256 = syn_hex('c');
    m.files.push_back(std::move(e1));
    OrdSnapshotFileEntry e2;
    e2.path = std::string(kSynPath2);
    e2.bytes = 4096;
    e2.sha256 = syn_hex('d');
    e2.remote_lfs_sha256.reset();  // explicit null: skips LFS crosscheck
    m.files.push_back(std::move(e2));
    m.provenance = std::string(ord_snapshot_fixture_provenance());
    return m;
}

OrdDatasetCatalog make_synthetic_ord_datasets() {
    OrdDatasetCatalog c;
    OrdDatasetRow r1;
    r1.dataset_id = "syn-demo-001";
    r1.name = "synthetic demo esterification";
    r1.description =
        "SYNTHETIC fixture row for manifest-reader tests; not real ORD data";
    r1.path = std::string(kSynPath1);
    r1.source = "synthetic-fixture";
    r1.bytes = 2048;
    r1.records = 3;
    r1.sha256 = syn_hex('b');
    r1.remote_lfs_sha256 = syn_hex('c');
    c.rows.push_back(std::move(r1));
    OrdDatasetRow r2;
    r2.dataset_id = "syn-demo-002";
    r2.name = "synthetic demo coupling";
    r2.description.clear();  // empty description is allowed
    r2.path = std::string(kSynPath2);
    r2.source = "synthetic-fixture";
    r2.bytes = 4096;
    r2.records = 5;
    r2.sha256 = syn_hex('d');
    r2.remote_lfs_sha256 = syn_hex('e');
    c.rows.push_back(std::move(r2));
    c.provenance = std::string(ord_snapshot_fixture_provenance());
    return c;
}

}  // namespace osp
