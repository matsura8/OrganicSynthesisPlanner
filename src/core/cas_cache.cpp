// Organic Synthesis Planner - persistent offline CAS cache implementation.
// SPDX-License-Identifier: Apache-2.0
//
// Dependency-free, CPU-only, fully offline. See cas_cache.hpp for the file
// format and contract.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS  // std::getenv() default-path probe is read-only.
#endif
#include "core/osp/cas_cache.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <sstream>

namespace osp {
namespace {

constexpr std::string_view kVersionPrefix = "# osp-cas-cache-v1";
constexpr std::string_view kVersionFamily = "# osp-cas-cache-";
constexpr std::size_t kColumnCount = 17;

std::string escape_field(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case ';': out += "\\;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string unescape_field(std::string_view s, bool& ok) {
    std::string out;
    out.reserve(s.size());
    ok = true;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\') {
            out.push_back(s[i]);
            continue;
        }
        if (i + 1 >= s.size()) {
            ok = false;
            return out;
        }
        const char e = s[i + 1];
        switch (e) {
            case '\\': out.push_back('\\'); break;
            case 't': out.push_back('\t'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case ';': out.push_back(';'); break;
            default: ok = false; return out;
        }
        ++i;
    }
    return out;
}

std::string join_list(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out.push_back(';');
        out += escape_field(items[i]);
    }
    return out;
}

std::vector<std::string> split_list(std::string_view s, bool& ok) {
    std::vector<std::string> raw;
    std::string cur;
    ok = true;
    if (s.empty()) return raw;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            cur.push_back(s[i]);
            cur.push_back(s[i + 1]);
            ++i;
            continue;
        }
        if (s[i] == ';') {
            raw.push_back(cur);
            cur.clear();
            continue;
        }
        cur.push_back(s[i]);
    }
    raw.push_back(cur);
    std::vector<std::string> out;
    out.reserve(raw.size());
    for (const auto& part : raw) {
        bool part_ok = true;
        std::string unesc = unescape_field(part, part_ok);
        if (!part_ok) {
            ok = false;
            return std::vector<std::string>{};
        }
        out.push_back(std::move(unesc));
    }
    return out;
}

bool parse_bool(std::string_view s, bool& out) {
    if (s == "1" || s == "true" || s == "True" || s == "TRUE") {
        out = true;
        return true;
    }
    if (s == "0" || s == "false" || s == "False" || s == "FALSE") {
        out = false;
        return true;
    }
    return false;
}

std::optional<MatchConfidence> parse_confidence(std::string_view s) {
    if (s == "exact") return MatchConfidence::Exact;
    if (s == "name-match") return MatchConfidence::NameMatch;
    if (s == "ambiguous") return MatchConfidence::Ambiguous;
    if (s == "confidence-unknown") return MatchConfidence::Unknown;
    return std::nullopt;
}

std::optional<LookupSource> parse_source(std::string_view s) {
    if (s == "synthetic-fixture") return LookupSource::SyntheticFixture;
    if (s == "cas-common-chemistry") return LookupSource::CasCommonChemistry;
    if (s == "pubchem") return LookupSource::PubChem;
    if (s == "dsstox") return LookupSource::Dsstox;
    if (s == "local-cache") return LookupSource::LocalCache;
    if (s == "user-entered") return LookupSource::UserEntered;
    return std::nullopt;
}

std::optional<StereoStatus> parse_stereo(std::string_view s) {
    if (s == "absent") return StereoStatus::Absent;
    if (s == "specified") return StereoStatus::Specified;
    if (s == "unspecified") return StereoStatus::Unspecified;
    if (s == "unknown") return StereoStatus::Unknown;
    return std::nullopt;
}

std::optional<std::size_t> parse_count(std::string_view s) {
    if (s.empty()) return std::nullopt;
    std::size_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + static_cast<std::size_t>(c - '0');
    }
    return v;
}

bool is_blank(std::string_view line) {
    for (char c : line) {
        if (c != ' ' && c != '\t') return false;
    }
    return true;
}

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() &&
           s.substr(0, prefix.size()) == prefix;
}

std::vector<std::string> split_tabs(std::string_view line) {
    std::vector<std::string> parts;
    std::string cur;
    for (char c : line) {
        if (c == '\t') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    parts.push_back(cur);
    return parts;
}

}  // namespace

CasCache::CasCache(std::vector<LookupRecord> records, std::string provenance)
    : records_(std::move(records)), provenance_(std::move(provenance)) {}

CasCacheStats CasCache::stats() const {
    CasCacheStats st;
    st.records = records_.size();
    for (const auto& r : records_) {
        if (r.is_mixture) ++st.mixtures;
        if (r.is_salt) ++st.salts;
        if (r.stereo == StereoStatus::Unknown) ++st.unknown_stereo;
    }
    return st;
}

void CasCache::upsert(LookupRecord rec) {
    if (rec.source != LookupSource::LocalCache) {
        LookupRecord cached = rec;
        cached.source = LookupSource::LocalCache;
        cached.source_ref = "local-cache#" + rec.record_id;
        cached.provenance = "local-cache: cached from " +
                            std::string(to_string(rec.source)) + " (" +
                            rec.source_ref + "); " + rec.provenance;
        rec = std::move(cached);
    }
    bool replaced = false;
    std::vector<LookupRecord> kept;
    kept.reserve(records_.size() + 1);
    for (auto& existing : records_) {
        if (existing.record_id == rec.record_id) {
            if (!replaced) {
                kept.push_back(rec);
                replaced = true;
            }
            // Any further duplicates with the same id are dropped.
            continue;
        }
        kept.push_back(std::move(existing));
    }
    if (!replaced) kept.push_back(std::move(rec));
    records_ = std::move(kept);
}

LookupResult CasCache::lookup(std::string_view query) const {
    const LookupTable tmp(records_);
    return tmp.lookup(query);
}

LookupResult CasCache::lookup(const CasNumber& cas) const {
    const LookupTable tmp(records_);
    return tmp.lookup(cas);
}

std::string CasCache::serialize() const {
    std::ostringstream os;
    os << cas_cache_file_header(provenance_);
    os << "# columns: record_id, cas_dotted, preferred_name, synonyms, "
          "smiles_hint, confidence, source, source_ref, provenance, "
          "mixture_known, is_mixture, fragment_count, component_cas, "
          "salt_known, is_salt, stereo, substance_note\n";
    std::vector<LookupRecord> ordered = records_;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const LookupRecord& a, const LookupRecord& b) {
                         return a.record_id < b.record_id;
                     });
    for (const auto& r : ordered) {
        os << escape_field(r.record_id) << '\t'
           << escape_field(r.cas.dotted()) << '\t'
           << escape_field(r.preferred_name) << '\t'
           << join_list(r.synonyms) << '\t'
           << escape_field(r.smiles_hint) << '\t'
           << to_string(r.confidence) << '\t' << to_string(r.source) << '\t'
           << escape_field(r.source_ref) << '\t'
           << escape_field(r.provenance) << '\t'
           << (r.mixture_known ? "1" : "0") << '\t'
           << (r.is_mixture ? "1" : "0") << '\t' << r.fragment_count << '\t'
           << join_list(r.component_cas) << '\t'
           << (r.salt_known ? "1" : "0") << '\t'
           << (r.is_salt ? "1" : "0") << '\t' << to_string(r.stereo) << '\t'
           << escape_field(r.substance_note) << '\n';
    }
    return os.str();
}

CasCache CasCache::parse(std::string_view text, std::string_view source_label,
                         std::vector<CasCacheIssue>& issues_out) {
    std::vector<LookupRecord> records;
    std::string file_prov = std::string(cas_cache_provenance());
    bool version_seen = false;
    bool unsupported = false;

    // Split into physical lines (1-based), stripping a trailing CR for
    // Windows CRLF inputs.
    std::vector<std::string> lines;
    {
        std::string cur;
        for (char c : text) {
            if (c == '\n') {
                if (!cur.empty() && cur.back() == '\r') cur.pop_back();
                lines.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        if (!cur.empty() || (!text.empty() && text.back() == '\n')) {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            // A trailing newline yields no extra data line; an unterminated
            // tail is still a line.
            if (!cur.empty()) lines.push_back(cur);
        }
        // Empty input yields zero lines; the missing-version issue below
        // still fires.
    }

    for (std::size_t li = 0; li < lines.size(); ++li) {
        const std::size_t lineno = li + 1;
        const std::string& line = lines[li];
        if (is_blank(line)) continue;
        if (!line.empty() && line[0] == '#') {
            if (starts_with(line, kVersionPrefix)) {
                version_seen = true;
                const std::size_t pos = line.find("provenance=");
                if (pos != std::string::npos) {
                    const std::string_view esc =
                        std::string_view(line).substr(pos + 11);
                    bool ok = true;
                    std::string unesc = unescape_field(esc, ok);
                    if (ok) {
                        file_prov = std::move(unesc);
                    } else {
                        issues_out.push_back(
                            {"provenance",
                             "cache header provenance has a bad escape "
                             "(using default provenance)",
                             lineno});
                    }
                }
            } else if (starts_with(line, kVersionFamily)) {
                issues_out.push_back(
                    {"version",
                     "unsupported cache version in '" + line +
                         "' (expected '# osp-cas-cache-v1'); cache not loaded",
                     lineno});
                unsupported = true;
                break;
            }
            // Other '#' lines are human comments; ignored.
            continue;
        }
        if (unsupported) break;
        const std::vector<std::string> cols = split_tabs(line);
        if (cols.size() != kColumnCount) {
            issues_out.push_back(
                {"columns",
                 "expected 17 tab-separated fields, got " +
                     std::to_string(cols.size()) + " (line skipped)",
                 lineno});
            continue;
        }
        bool ok = true;
        const std::string record_id = unescape_field(cols[0], ok);
        if (!ok || record_id.empty()) {
            issues_out.push_back({"record_id",
                                  "bad or empty record_id (line skipped)",
                                  lineno});
            continue;
        }
        bool cas_ok = true;
        const std::string cas_dotted = unescape_field(cols[1], cas_ok);
        const CasParseResult parsed =
            cas_ok ? parse_cas_number(cas_dotted) : CasParseResult{};
        if (!cas_ok || !parsed.ok()) {
            issues_out.push_back(
                {"cas",
                 "invalid CAS '" + cols[1] + "' (line skipped; source: " +
                     std::string(source_label) + ")",
                 lineno});
            continue;
        }
        bool f_ok = true;
        const std::string preferred = unescape_field(cols[2], f_ok);
        if (!f_ok) {
            issues_out.push_back(
                {"preferred_name", "bad escape (line skipped)", lineno});
            continue;
        }
        bool list_ok = true;
        const std::vector<std::string> synonyms =
            split_list(cols[3], list_ok);
        if (!list_ok) {
            issues_out.push_back(
                {"synonyms", "bad escape in synonym list (line skipped)",
                 lineno});
            continue;
        }
        const std::string smiles = unescape_field(cols[4], f_ok);
        if (!f_ok) {
            issues_out.push_back(
                {"smiles_hint", "bad escape (line skipped)", lineno});
            continue;
        }
        const std::optional<MatchConfidence> conf =
            parse_confidence(cols[5]);
        if (!conf) {
            issues_out.push_back({"confidence",
                                  "unknown confidence '" + cols[5] +
                                      "' (line skipped)",
                                  lineno});
            continue;
        }
        const std::optional<LookupSource> src = parse_source(cols[6]);
        if (!src) {
            issues_out.push_back({"source",
                                  "unknown source '" + cols[6] +
                                      "' (line skipped)",
                                  lineno});
            continue;
        }
        const std::string source_ref = unescape_field(cols[7], f_ok);
        if (!f_ok) {
            issues_out.push_back(
                {"source_ref", "bad escape (line skipped)", lineno});
            continue;
        }
        const std::string provenance = unescape_field(cols[8], f_ok);
        if (!f_ok) {
            issues_out.push_back(
                {"provenance", "bad escape (line skipped)", lineno});
            continue;
        }
        bool mixture_known = true, is_mixture = false;
        bool salt_known = true, is_salt = false;
        if (!parse_bool(cols[9], mixture_known)) {
            issues_out.push_back({"mixture_known",
                                  "expected 1/0 for mixture_known, got '" +
                                      cols[9] + "' (line skipped)",
                                  lineno});
            continue;
        }
        if (!parse_bool(cols[10], is_mixture)) {
            issues_out.push_back({"is_mixture",
                                  "expected 1/0 for is_mixture, got '" +
                                      cols[10] + "' (line skipped)",
                                  lineno});
            continue;
        }
        const std::optional<std::size_t> frags = parse_count(cols[11]);
        if (!frags) {
            issues_out.push_back({"fragment_count",
                                  "expected a non-negative integer for "
                                  "fragment_count, got '" +
                                      cols[11] + "' (line skipped)",
                                  lineno});
            continue;
        }
        const std::vector<std::string> components =
            split_list(cols[12], list_ok);
        if (!list_ok) {
            issues_out.push_back(
                {"component_cas",
                 "bad escape in component list (line skipped)", lineno});
            continue;
        }
        if (!parse_bool(cols[13], salt_known)) {
            issues_out.push_back({"salt_known",
                                  "expected 1/0 for salt_known, got '" +
                                      cols[13] + "' (line skipped)",
                                  lineno});
            continue;
        }
        if (!parse_bool(cols[14], is_salt)) {
            issues_out.push_back({"is_salt",
                                  "expected 1/0 for is_salt, got '" +
                                      cols[14] + "' (line skipped)",
                                  lineno});
            continue;
        }
        const std::optional<StereoStatus> stereo = parse_stereo(cols[15]);
        if (!stereo) {
            issues_out.push_back({"stereo",
                                  "unknown stereo '" + cols[15] +
                                      "' (line skipped)",
                                  lineno});
            continue;
        }
        const std::string note = unescape_field(cols[16], f_ok);
        if (!f_ok) {
            issues_out.push_back(
                {"substance_note", "bad escape (line skipped)", lineno});
            continue;
        }

        LookupRecord rec;
        rec.record_id = record_id;
        rec.cas = *parsed.number;
        rec.preferred_name = preferred;
        rec.synonyms = synonyms;
        rec.smiles_hint = smiles;
        rec.confidence = *conf;
        rec.source = *src;
        rec.source_ref = source_ref;
        rec.provenance = provenance;
        rec.mixture_known = mixture_known;
        rec.is_mixture = is_mixture;
        rec.fragment_count = *frags;
        rec.component_cas = components;
        rec.salt_known = salt_known;
        rec.is_salt = is_salt;
        rec.stereo = *stereo;
        rec.substance_note = note;

        const std::vector<std::string> problems = validate_lookup_record(rec);
        if (!problems.empty()) {
            for (const auto& p : problems) {
                issues_out.push_back(
                    {"record", p + " (record_id=" + record_id + ")", lineno});
            }
            continue;
        }
        records.push_back(std::move(rec));
    }

    if (unsupported) return CasCache({}, file_prov);
    if (!version_seen) {
        issues_out.push_back({"version",
                              "missing version header '# osp-cas-cache-v1' "
                              "(data lines still attempted; source: " +
                                  std::string(source_label) + ")",
                              0});
    }
    return CasCache(std::move(records), std::move(file_prov));
}

CasCache CasCache::load_file(const std::string& path,
                             std::vector<CasCacheIssue>& issues_out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        issues_out.push_back({"file",
                              "cannot open cache file '" + path +
                                  "' (no cache loaded; offline)",
                              0});
        return CasCache();
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    return parse(buf.str(), path, issues_out);
}

bool CasCache::save_file(const std::string& path,
                         std::string& error_out) const {
    // Write a sibling temp file, then rename it over the cache, so a crash or
    // full disk mid-write never leaves a truncated cache behind.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error_out = "cannot open cache file '" + tmp + "' for writing";
            return false;
        }
        out << serialize();
        out.flush();
        if (!out) {
            out.close();
            std::error_code ignore;
            std::filesystem::remove(tmp, ignore);
            error_out = "failed writing cache file '" + tmp + "'";
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);  // replaces an existing cache
    if (ec) {
        std::error_code ignore;
        std::filesystem::remove(tmp, ignore);
        error_out = "cannot replace cache file '" + path + "': " + ec.message();
        return false;
    }
    return true;
}

std::string_view cas_cache_provenance() noexcept {
    return "osp-cas-cache-v1: persistent offline TSV cache (no network, no "
           "credentials in file; see docs/CAS-LOOKUP.md)";
}

std::string cas_cache_default_path() {
    const char* env = std::getenv("OSP_CAS_CACHE_PATH");
    if (env != nullptr && std::string(env).empty() == false) return std::string(env);
    return "osp-cas-cache.tsv";
}

std::string cas_cache_file_header(const std::string& provenance) {
    return "# osp-cas-cache-v1 provenance=" + escape_field(provenance) + "\n";
}

}  // namespace osp
