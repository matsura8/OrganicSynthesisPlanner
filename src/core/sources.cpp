// Organic Synthesis Planner - offline fixture data sources + optional
// transports implementation (OSP-APP-02).
// SPDX-License-Identifier: Apache-2.0
//
// The fixture tables below are SYNTHETIC educational records. They exist so
// the workbench can demonstrate a source-backed lookup flow (query ->
// labelled candidates -> explicit ambiguity) without any network access and
// without claiming real PubChem/DSSTox content. The optional transports
// (PubChem PUG, DSSTox/CCTE, CAS Common Chemistry) parse canned
// JSON-shaped payloads behind the same HttpGet seam; tests use doubles,
// never live requests.
#include "core/osp/sources.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iomanip>
#include <optional>
#include <sstream>
#include <utility>

namespace osp {
namespace {

constexpr const char* kPubChemProvenance =
    "pubchem-offline-v1: SYNTHETIC canned payload shaped like a PubChem name "
    "response; not real PubChem data, no network access";

constexpr const char* kDsstoxProvenance =
    "dsstox-offline-v1: SYNTHETIC canned payload shaped like an EPA DSSTox "
    "substance response; not real DSSTox data, no network access";

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(
                              static_cast<unsigned char>(c)));
    return s;
}

// One synthetic row of the offline PubChem-like name->SMILES table.
struct PcRow {
    const char* name;       // synthetic label
    const char* smiles;     // synthetic structure string
    const char* record_id;  // e.g. "syn-pc-001"
};

const std::vector<PcRow>& pc_table() {
    static const std::vector<PcRow> rows = {
        {"synthetic acid A", "CC(=O)O", "syn-pc-001"},
        {"synthetic amino acid B", "C[C@H](N)C(=O)O", "syn-pc-002"},
        {"synthetic ester C", "CC(=O)OC", "syn-pc-003"},
        {"synthetic ether D", "CC(C)OC", "syn-pc-004"},
        {"synthetic amine E", "CCNCC", "syn-pc-005"},
        {"synthetic amine F", "CCNCC", "syn-pc-006"},  // same SMILES, ambiguity
    };
    return rows;
}

// One synthetic row of the offline DSSTox-like name->CAS table.
struct DxRow {
    const char* name;       // synthetic label
    const char* cas;        // checksum-valid synthetic registry number
    const char* record_id;  // e.g. "syn-dx-001"
};

const std::vector<DxRow>& dx_table() {
    static const std::vector<DxRow> rows = {
        {"synthetic solvent G", "64-17-5", "syn-dx-001"},
        {"synthetic solvent H", "67-56-1", "syn-dx-002"},
        {"synthetic salt I", "7732-18-5", "syn-dx-003"},
        {"synthetic salt J", "7647-14-5", "syn-dx-004"},
        {"synthetic base K", "1310-73-2", "syn-dx-005"},
    };
    return rows;
}

}  // namespace

SourceResult<std::string> pubchem_smiles_lookup(std::string_view name,
                                                const HttpGet& http) {
    SourceResult<std::string> out;
    out.query = std::string(name);
    out.provenance = kPubChemProvenance;

    if (!http) {
        out.status = SourceStatus::Unreachable;
        return out;
    }
    // A live adapter would build a real URL here; the fixture source only
    // needs the hook to have been exercised, so the payload is canned.
    const std::optional<std::string> payload =
        http("fixture://pubchem-offline-v1/name/" + out.query);
    if (!payload) {
        out.status = SourceStatus::Unreachable;
        return out;
    }

    const std::string q = lower(out.query);
    for (const auto& r : pc_table()) {
        if (q == lower(r.name)) {
            out.hits.push_back({r.name, r.smiles,
                                "fixture:pubchem-offline-v1",
                                std::string("pubchem-offline-v1#") +
                                    r.record_id});
        }
    }
    std::sort(out.hits.begin(), out.hits.end(),
              [](const SourceHit& a, const SourceHit& b) {
                  return a.source_ref < b.source_ref;
              });
    out.hits.erase(std::unique(out.hits.begin(), out.hits.end(),
                               [](const SourceHit& a, const SourceHit& b) {
                                   return a.source_ref == b.source_ref;
                               }),
                   out.hits.end());

    if (out.hits.empty()) {
        out.status = SourceStatus::NotFound;
        return out;
    }
    // Several distinct records for one name: report ambiguity, never pick.
    out.status = out.hits.size() > 1 ? SourceStatus::Ambiguous
                                     : SourceStatus::Found;
    return out;
}

SourceResult<LookupRecord> dsstox_cas_lookup(std::string_view name,
                                             const HttpGet& http) {
    SourceResult<LookupRecord> out;
    out.query = std::string(name);
    out.provenance = kDsstoxProvenance;

    if (!http) {
        out.status = SourceStatus::Unreachable;
        return out;
    }
    const std::optional<std::string> payload =
        http("fixture://dsstox-offline-v1/name/" + out.query);
    if (!payload) {
        out.status = SourceStatus::Unreachable;
        return out;
    }

    const std::string q = lower(out.query);
    for (const auto& r : dx_table()) {
        if (q != lower(r.name)) continue;
        const std::optional<CasNumber> cas = parse_cas_number(r.cas).number;
        if (!cas) continue;  // fixture guard; table is checksum-valid
        LookupRecord rec;
        rec.record_id = r.record_id;
        rec.cas = *cas;
        rec.preferred_name = r.name;
        rec.confidence = MatchConfidence::NameMatch;  // synthetic fixture level
        rec.source = LookupSource::SyntheticFixture;
        rec.source_ref = std::string("dsstox-offline-v1#") + r.record_id;
        rec.provenance = kDsstoxProvenance;
        out.hits.push_back({rec.preferred_name, cas->dotted(),
                            "fixture:dsstox-offline-v1", rec.source_ref});
        // The typed record travels inside SourceHit.value only as text;
        // callers needing the full record use the lookup table path.
    }
    std::sort(out.hits.begin(), out.hits.end(),
              [](const SourceHit& a, const SourceHit& b) {
                  return a.source_ref < b.source_ref;
              });

    if (out.hits.empty()) {
        out.status = SourceStatus::NotFound;
        return out;
    }
    out.status = out.hits.size() > 1 ? SourceStatus::Ambiguous
                                     : SourceStatus::Found;
    return out;
}

std::string_view pubchem_offline_provenance() noexcept {
    return kPubChemProvenance;
}

std::string_view dsstox_offline_provenance() noexcept {
    return kDsstoxProvenance;
}

namespace {

constexpr const char* kPubChemTransportProv =
    "transport:pubchem-pug-v1 (optional, offline by default; canned payloads "
    "in tests are SYNTHETIC shaped like PUG PropertyTable JSON, not real "
    "PubChem data; live field mapping stays future work)";
constexpr const char* kDsstoxTransportProv =
    "transport:dsstox-ccte-v1 (optional, offline by default, API key via "
    "header outside the core; canned payloads in tests are SYNTHETIC shaped "
    "like CCTE JSON, not real DSSTox data; live field mapping future)";
constexpr const char* kCasCcProv =
    "transport:cas-cc-v1 (opt-in only: enabled + API-terms acceptance + API "
    "key required, otherwise Unreachable without calling HttpGet; canned "
    "payloads in tests are SYNTHETIC shaped like Common Chemistry JSON, not "
    "real CAS data)";
constexpr const char* kCasCcOptin =
    "cas-common-chemistry: opt-in pending (set enabled=true, "
    "terms_accepted=true after reviewing the CAS Common Chemistry API terms, "
    "and a non-empty api_key from $OSP_CAS_CC_API_KEY or a private file); no "
    "request was sent";

// --- Minimal JSON helpers for transport payloads (shapes only) ---

void skip_ws(std::string_view s, std::size_t& i) {
    while (i < s.size() &&
           (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r'))
        ++i;
}

// Finds `"key"` (exact, with quotes) at or after `from`. Returns npos when
// absent.
std::size_t find_quoted_key(std::string_view s, std::string_view key,
                            std::size_t from = 0) {
    const std::string needle = "\"" + std::string(key) + "\"";
    return s.find(needle, from);
}

struct StringField {
    bool found{false};
    bool malformed{false};
    std::string value;
};

// Extracts `"key": "<string>"` from one JSON object substring. Missing key
// yields found=false; a present-but-unparseable string yields
// malformed=true. Handles \" \\ \/ \b \f \n \r \t escapes; \uXXXX yields
// malformed (transport fixtures never use it; real mapping is future work).
StringField json_string_field(std::string_view obj, std::string_view key) {
    StringField out;
    const std::size_t kpos = find_quoted_key(obj, key);
    if (kpos == std::string_view::npos) return out;
    std::size_t i = kpos + key.size() + 2;
    skip_ws(obj, i);
    if (i >= obj.size() || obj[i] != ':') {
        out.found = true;
        out.malformed = true;
        return out;
    }
    ++i;
    skip_ws(obj, i);
    if (i >= obj.size() || obj[i] != '"') {
        out.found = true;
        out.malformed = true;
        return out;
    }
    ++i;
    out.found = true;
    std::string acc;
    while (i < obj.size()) {
        const char c = obj[i];
        if (c == '"') {
            out.value = std::move(acc);
            return out;
        }
        if (c == '\\') {
            if (i + 1 >= obj.size()) {
                out.malformed = true;
                return out;
            }
            const char e = obj[i + 1];
            switch (e) {
                case '"': acc.push_back('"'); break;
                case '\\': acc.push_back('\\'); break;
                case '/': acc.push_back('/'); break;
                case 'b': acc.push_back('\b'); break;
                case 'f': acc.push_back('\f'); break;
                case 'n': acc.push_back('\n'); break;
                case 'r': acc.push_back('\r'); break;
                case 't': acc.push_back('\t'); break;
                default: out.malformed = true; return out;
            }
            i += 2;
            continue;
        }
        if (static_cast<unsigned char>(c) < 0x20) {
            out.malformed = true;
            return out;
        }
        acc.push_back(c);
        ++i;
    }
    out.malformed = true;  // unterminated string
    return out;
}

struct BoolField {
    bool found{false};
    bool malformed{false};
    bool value{false};
};

BoolField json_bool_field(std::string_view obj, std::string_view key) {
    BoolField out;
    const std::size_t kpos = find_quoted_key(obj, key);
    if (kpos == std::string_view::npos) return out;
    std::size_t i = kpos + key.size() + 2;
    skip_ws(obj, i);
    if (i >= obj.size() || obj[i] != ':') {
        out.found = true;
        out.malformed = true;
        return out;
    }
    ++i;
    skip_ws(obj, i);
    if (obj.substr(i, 4) == "true") {
        out.found = true;
        out.value = true;
        return out;
    }
    if (obj.substr(i, 5) == "false") {
        out.found = true;
        out.value = false;
        return out;
    }
    out.found = true;
    out.malformed = true;
    return out;
}

struct ArrayField {
    bool found{false};
    bool malformed{false};
    // Inner text between '[' and the matching ']' (excluded).
    std::string_view inner;
};

// Extracts the array inner text for `"key": [...]`. Handles strings and
// escapes while scanning for the matching ']'.
ArrayField json_array_field(std::string_view s, std::string_view key) {
    ArrayField out;
    const std::size_t kpos = find_quoted_key(s, key);
    if (kpos == std::string_view::npos) return out;
    std::size_t i = kpos + key.size() + 2;
    skip_ws(s, i);
    if (i >= s.size() || s[i] != ':') {
        out.found = true;
        out.malformed = true;
        return out;
    }
    ++i;
    skip_ws(s, i);
    if (i >= s.size() || s[i] != '[') {
        out.found = true;
        out.malformed = true;
        return out;
    }
    out.found = true;
    const std::size_t open = i;
    bool in_string = false;
    bool escaped = false;
    int depth = 0;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '"') {
            in_string = true;
        } else if (c == '[') {
            ++depth;
        } else if (c == ']') {
            --depth;
            if (depth == 0) {
                out.inner = s.substr(open + 1, i - open - 1);
                return out;
            }
        }
    }
    out.malformed = true;  // no matching ']'
    return out;
}

// Splits array inner text into top-level {...} objects. Returns the objects
// and sets malformed when brackets are unbalanced or non-whitespace /
// non-comma text appears outside objects.
std::vector<std::string> split_top_objects(std::string_view inner,
                                           bool& malformed) {
    std::vector<std::string> objs;
    malformed = false;
    bool in_string = false;
    bool escaped = false;
    int brace_depth = 0;
    std::size_t obj_start = 0;
    std::string outside;
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const char c = inner[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '"') {
            in_string = true;
            continue;
        }
        if (c == '{') {
            if (brace_depth == 0) obj_start = i;
            ++brace_depth;
            continue;
        }
        if (c == '}') {
            if (brace_depth == 0) {
                malformed = true;
                return objs;
            }
            --brace_depth;
            if (brace_depth == 0) {
                objs.push_back(std::string(inner.substr(obj_start, i - obj_start + 1)));
            }
            continue;
        }
        if (brace_depth == 0) outside.push_back(c);
    }
    if (in_string || brace_depth != 0) {
        malformed = true;
        return objs;
    }
    for (char c : outside) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != ',') {
            malformed = true;
            return objs;
        }
    }
    return objs;
}

// Parses an array inner text of JSON strings: ["a", "b"]. Used for
// "components". Sets malformed on any syntax problem.
std::vector<std::string> parse_string_array(std::string_view inner,
                                            bool& malformed) {
    std::vector<std::string> out;
    malformed = false;
    std::size_t i = 0;
    skip_ws(inner, i);
    if (i >= inner.size()) return out;  // empty array
    while (true) {
        skip_ws(inner, i);
        if (i >= inner.size()) {
            malformed = true;
            return out;
        }
        if (inner[i] != '"') {
            malformed = true;
            return out;
        }
        ++i;
        std::string acc;
        bool closed = false;
        while (i < inner.size()) {
            const char c = inner[i];
            if (c == '"') {
                closed = true;
                ++i;
                break;
            }
            if (c == '\\') {
                if (i + 1 >= inner.size()) {
                    malformed = true;
                    return out;
                }
                const char e = inner[i + 1];
                switch (e) {
                    case '"': acc.push_back('"'); break;
                    case '\\': acc.push_back('\\'); break;
                    case '/': acc.push_back('/'); break;
                    case 'n': acc.push_back('\n'); break;
                    case 't': acc.push_back('\t'); break;
                    default: malformed = true; return out;
                }
                i += 2;
                continue;
            }
            acc.push_back(c);
            ++i;
        }
        if (!closed) {
            malformed = true;
            return out;
        }
        out.push_back(std::move(acc));
        skip_ws(inner, i);
        if (i >= inner.size()) return out;
        if (inner[i] == ',') {
            ++i;
            continue;
        }
        malformed = true;
        return out;
    }
}

bool valid_stereo_token(std::string_view s) {
    return s == "absent" || s == "specified" || s == "unspecified" ||
           s == "unknown";
}

std::string substance_note_for(bool mixture_known, bool is_mixture,
                               std::size_t frags, bool salt_known, bool is_salt,
                               std::string_view stereo) {
    std::ostringstream os;
    if (!mixture_known) {
        os << "mixture unknown";
    } else if (is_mixture) {
        os << "mixture with " << frags << " fragments (not flattened)";
    } else {
        os << "single-component";
    }
    if (!salt_known) {
        os << ", salt unknown";
    } else {
        os << ", salt " << (is_salt ? "yes" : "no");
    }
    os << ", stereo " << stereo;
    return os.str();
}

void sort_dedup_hits(std::vector<SourceHit>& hits) {
    std::sort(hits.begin(), hits.end(),
              [](const SourceHit& a, const SourceHit& b) {
                  if (a.source_ref != b.source_ref)
                      return a.source_ref < b.source_ref;
                  if (a.display_name != b.display_name)
                      return a.display_name < b.display_name;
                  return a.value < b.value;
              });
    hits.erase(std::unique(hits.begin(), hits.end(),
                           [](const SourceHit& a, const SourceHit& b) {
                               return a.source_ref == b.source_ref &&
                                      a.display_name == b.display_name &&
                                      a.value == b.value;
                           }),
               hits.end());
}

}  // namespace

std::string url_encode(std::string_view raw) {
    std::ostringstream os;
    os << std::hex << std::uppercase << std::setfill('0');
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~') {
            os << static_cast<char>(c);
        } else {
            os << '%' << std::setw(2)
               << static_cast<unsigned int>(c);
        }
    }
    return os.str();
}

std::string pubchem_request_url(std::string_view query,
                                const PubChemTransportConfig& cfg) {
    std::string base = cfg.base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "/compound/name/" + url_encode(query) +
           "/property/Title,SMILES/JSON";
}

std::string dsstox_request_url(std::string_view query,
                               const DsstoxTransportConfig& cfg) {
    std::string base = cfg.base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "/search/by-name/" + url_encode(query);
}

std::string cas_common_chemistry_request_url(
    std::string_view query, const CasCommonChemistryConfig& cfg) {
    std::string base = cfg.base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "/search?q=" + url_encode(query);
}

HttpGet make_canned_http_double(std::optional<std::string> canned,
                                std::string* last_url_out, bool* called_out) {
    return [canned = std::move(canned), last_url_out,
            called_out](std::string_view url) -> std::optional<std::string> {
        if (called_out != nullptr) *called_out = true;
        if (last_url_out != nullptr) *last_url_out = std::string(url);
        return canned;
    };
}

SourceResult<std::string> pubchem_transport_lookup(
    std::string_view query, const HttpGet& http,
    const PubChemTransportConfig& cfg) {
    SourceResult<std::string> out;
    out.query = std::string(query);
    out.provenance = std::string(kPubChemTransportProv) +
                     " terms=" + cfg.terms_ref;
    if (!cfg.enabled) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (disabled by config; no request sent)";
        return out;
    }
    if (!http) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (no HttpGet injected; offline)";
        return out;
    }
    const std::string url = pubchem_request_url(query, cfg);
    const std::optional<std::string> payload = http(url);
    if (!payload) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (fetch failed: offline/timeout/non-2xx)";
        return out;
    }
    if (payload->empty()) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (empty payload)";
        return out;
    }
    const ArrayField props = json_array_field(*payload, "Properties");
    if (!props.found || props.malformed) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (missing or malformed \"Properties\" array)";
        return out;
    }
    bool split_bad = false;
    const std::vector<std::string> objs =
        split_top_objects(props.inner, split_bad);
    if (split_bad) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (malformed \"Properties\" array)";
        return out;
    }
    if (objs.empty()) {
        out.status = SourceStatus::NotFound;
        return out;
    }
    std::vector<SourceHit> hits;
    for (std::size_t i = 0; i < objs.size(); ++i) {
        const StringField title = json_string_field(objs[i], "Title");
        StringField smiles = json_string_field(objs[i], "SMILES");
        if (!smiles.found && !smiles.malformed)
            smiles = json_string_field(objs[i], "IsomericSMILES");
        if (title.malformed || smiles.malformed) {
            out.status = SourceStatus::MalformedPayload;
            out.provenance += " (malformed Title/SMILES string)";
            out.hits.clear();
            return out;
        }
        if (!title.found || title.value.empty() || !smiles.found ||
            smiles.value.empty()) {
            continue;  // entry without usable fields: skipped
        }
        SourceHit h;
        h.display_name = title.value;
        h.value = smiles.value;
        h.source = "transport:pubchem-pug-v1";
        std::ostringstream ref;
        ref << "pubchem-transport#hit-" << std::setw(4) << std::setfill('0')
            << i;
        h.source_ref = ref.str();
        h.mixture_known = false;
        h.is_mixture = false;
        h.fragment_count = 0;
        h.salt_known = false;
        h.is_salt = false;
        h.stereo = "unknown";
        h.substance_note = substance_note_for(
            h.mixture_known, h.is_mixture, h.fragment_count, h.salt_known,
            h.is_salt, h.stereo);
        h.confidence = MatchConfidence::NameMatch;
        h.source_kind = LookupSource::PubChem;
        hits.push_back(std::move(h));
    }
    if (hits.empty()) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance +=
            " (Properties present but no entry carried Title+SMILES)";
        return out;
    }
    sort_dedup_hits(hits);
    out.hits = std::move(hits);
    out.status = out.hits.size() > 1 ? SourceStatus::Ambiguous
                                     : SourceStatus::Found;
    return out;
}

namespace {

// Shared DSSTox/CC object parsing: required CAS key + name key, optional
// smiles/mixture/salt/stereo/components. Returns true with a hit on success,
// sets `saw_invalid_cas` when a present CAS fails checksum validation
// (whole payload malformed), and `skipped` when the object lacked required
// fields (skipped, not malformed by itself).
struct CasPayloadHit {
    bool produced{false};
    bool saw_invalid_cas{false};
    bool malformed_field{false};
    SourceHit hit;
};

CasPayloadHit parse_cas_payload_object(
    std::string_view obj, std::string_view cas_key, std::string_view name_key,
    std::string_view id_prefix, LookupSource kind, std::string_view source,
    bool query_was_cas, const std::optional<CasNumber>& query_cas) {
    CasPayloadHit out;
    const StringField cas = json_string_field(obj, cas_key);
    const StringField name = json_string_field(obj, name_key);
    const StringField smiles = json_string_field(obj, "smiles");
    const BoolField mixture = json_bool_field(obj, "mixture");
    const BoolField salt = json_bool_field(obj, "salt");
    const StringField stereo = json_string_field(obj, "stereo");
    if (cas.malformed || name.malformed || smiles.malformed ||
        mixture.malformed || salt.malformed || stereo.malformed) {
        out.malformed_field = true;
        return out;
    }
    if (!cas.found || cas.value.empty() || !name.found ||
        name.value.empty()) {
        return out;  // missing required fields: skipped
    }
    const CasParseResult parsed = parse_cas_number(cas.value);
    if (!parsed.ok()) {
        out.saw_invalid_cas = true;
        return out;
    }
    if (query_was_cas && query_cas && !(*parsed.number == *query_cas)) {
        return out;  // CAS query keeps only exact matches
    }
    if (!stereo.value.empty() && stereo.found &&
        !valid_stereo_token(stereo.value)) {
        out.malformed_field = true;
        return out;
    }
    SourceHit h;
    h.display_name = name.value;
    h.value = parsed.number->dotted();
    h.source = std::string(source);
    h.source_ref = std::string(id_prefix) + parsed.number->dotted();
    if (smiles.found) h.smiles_hint = smiles.value;
    if (mixture.found) {
        h.mixture_known = true;
        h.is_mixture = mixture.value;
        h.fragment_count = mixture.value ? 2 : 1;
    } else {
        h.mixture_known = false;
        h.is_mixture = false;
        h.fragment_count = 0;
    }
    if (salt.found) {
        h.salt_known = true;
        h.is_salt = salt.value;
    } else {
        h.salt_known = false;
        h.is_salt = false;
    }
    h.stereo = stereo.found ? stereo.value : "unknown";
    // Optional components array (DSSTox mixtures): missing == unknown
    // components (empty list kept), present == parsed + validated.
    const ArrayField comps = json_array_field(obj, "components");
    if (comps.malformed) {
        out.malformed_field = true;
        return out;
    }
    if (comps.found) {
        bool arr_bad = false;
        const std::vector<std::string> vals =
            parse_string_array(comps.inner, arr_bad);
        if (arr_bad) {
            out.malformed_field = true;
            return out;
        }
        for (const auto& v : vals) {
            if (!is_valid_cas_number(v)) {
                out.saw_invalid_cas = true;
                return out;
            }
            const CasParseResult cp = parse_cas_number(v);
            h.component_cas.push_back(cp.number->dotted());
        }
        if (h.mixture_known && h.is_mixture && !h.component_cas.empty()) {
            h.fragment_count = h.component_cas.size() > 1
                                   ? h.component_cas.size()
                                   : 2;
        }
    }
    h.substance_note = substance_note_for(h.mixture_known, h.is_mixture,
                                          h.fragment_count, h.salt_known,
                                          h.is_salt, h.stereo);
    if (query_was_cas) {
        h.confidence = MatchConfidence::Exact;
    } else {
        h.confidence = MatchConfidence::NameMatch;
    }
    h.source_kind = kind;
    out.produced = true;
    out.hit = std::move(h);
    return out;
}

}  // namespace

SourceResult<LookupRecord> dsstox_transport_lookup(
    std::string_view query, const HttpGet& http,
    const DsstoxTransportConfig& cfg) {
    SourceResult<LookupRecord> out;
    out.query = std::string(query);
    out.provenance = std::string(kDsstoxTransportProv) +
                     " terms=" + cfg.terms_ref;
    if (!cfg.enabled) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (disabled by config; no request sent)";
        return out;
    }
    if (cfg.api_key.empty()) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (missing API key: set " + cfg.api_key_env +
                          " outside Git; no request sent)";
        return out;
    }
    if (!http) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (no HttpGet injected; offline)";
        return out;
    }
    const std::string url = dsstox_request_url(query, cfg);
    const std::optional<std::string> payload = http(url);
    if (!payload) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (fetch failed: offline/timeout/non-2xx)";
        return out;
    }
    if (payload->empty()) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (empty payload)";
        return out;
    }
    const ArrayField results = json_array_field(*payload, "results");
    if (!results.found || results.malformed) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (missing or malformed \"results\" array)";
        return out;
    }
    bool split_bad = false;
    const std::vector<std::string> objs =
        split_top_objects(results.inner, split_bad);
    if (split_bad) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (malformed \"results\" array)";
        return out;
    }
    if (objs.empty()) {
        out.status = SourceStatus::NotFound;
        return out;
    }
    const CasParseResult qcas = parse_cas_number(query);
    const bool query_was_cas = qcas.ok();
    std::vector<SourceHit> hits;
    for (const auto& obj : objs) {
        CasPayloadHit ph = parse_cas_payload_object(
            obj, "casrn", "preferredName", "dsstox-transport#",
            LookupSource::Dsstox, "transport:dsstox-ccte-v1", query_was_cas,
            qcas.number);
        if (ph.malformed_field || ph.saw_invalid_cas) {
            out.status = SourceStatus::MalformedPayload;
            out.provenance += ph.saw_invalid_cas
                                  ? " (CAS field failed checksum validation)"
                                  : " (malformed result object)";
            out.hits.clear();
            return out;
        }
        if (ph.produced) hits.push_back(std::move(ph.hit));
    }
    if (hits.empty()) {
        // Objects existed but none survived (missing fields or CAS-filtered).
        // CAS-filtered emptiness is NotFound (no match for this CAS);
        // otherwise the payload claimed results but none were usable.
        if (query_was_cas) {
            out.status = SourceStatus::NotFound;
        } else {
            out.status = SourceStatus::MalformedPayload;
            out.provenance +=
                " (results present but no entry carried casrn+name)";
        }
        return out;
    }
    sort_dedup_hits(hits);
    out.hits = std::move(hits);
    out.status = out.hits.size() > 1 ? SourceStatus::Ambiguous
                                     : SourceStatus::Found;
    return out;
}

SourceResult<LookupRecord> cas_common_chemistry_lookup(
    std::string_view query, const HttpGet& http,
    const CasCommonChemistryConfig& cfg) {
    SourceResult<LookupRecord> out;
    out.query = std::string(query);
    out.provenance = std::string(kCasCcProv) + " terms=" + cfg.terms_ref;
    if (!cfg.enabled || !cfg.terms_accepted || cfg.api_key.empty()) {
        out.status = SourceStatus::Unreachable;
        out.provenance += std::string(" (") + kCasCcOptin + ")";
        return out;
    }
    if (!http) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (no HttpGet injected; offline)";
        return out;
    }
    const std::string url = cas_common_chemistry_request_url(query, cfg);
    const std::optional<std::string> payload = http(url);
    if (!payload) {
        out.status = SourceStatus::Unreachable;
        out.provenance += " (fetch failed: offline/timeout/non-2xx)";
        return out;
    }
    if (payload->empty()) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (empty payload)";
        return out;
    }
    const ArrayField results = json_array_field(*payload, "results");
    if (!results.found || results.malformed) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (missing or malformed \"results\" array)";
        return out;
    }
    bool split_bad = false;
    const std::vector<std::string> objs =
        split_top_objects(results.inner, split_bad);
    if (split_bad) {
        out.status = SourceStatus::MalformedPayload;
        out.provenance += " (malformed \"results\" array)";
        return out;
    }
    if (objs.empty()) {
        out.status = SourceStatus::NotFound;
        return out;
    }
    const CasParseResult qcas = parse_cas_number(query);
    const bool query_was_cas = qcas.ok();
    std::vector<SourceHit> hits;
    for (const auto& obj : objs) {
        CasPayloadHit ph = parse_cas_payload_object(
            obj, "rn", "name", "cas-cc-transport#",
            LookupSource::CasCommonChemistry, "transport:cas-cc-v1",
            query_was_cas, qcas.number);
        if (ph.malformed_field || ph.saw_invalid_cas) {
            out.status = SourceStatus::MalformedPayload;
            out.provenance += ph.saw_invalid_cas
                                  ? " (CAS field failed checksum validation)"
                                  : " (malformed result object)";
            out.hits.clear();
            return out;
        }
        if (ph.produced) hits.push_back(std::move(ph.hit));
    }
    if (hits.empty()) {
        if (query_was_cas) {
            out.status = SourceStatus::NotFound;
        } else {
            out.status = SourceStatus::MalformedPayload;
            out.provenance +=
                " (results present but no entry carried rn+name)";
        }
        return out;
    }
    sort_dedup_hits(hits);
    out.hits = std::move(hits);
    out.status = out.hits.size() > 1 ? SourceStatus::Ambiguous
                                     : SourceStatus::Found;
    return out;
}

std::string_view pubchem_transport_provenance() noexcept {
    return kPubChemTransportProv;
}

std::string_view dsstox_transport_provenance() noexcept {
    return kDsstoxTransportProv;
}

std::string_view cas_common_chemistry_provenance() noexcept {
    return kCasCcProv;
}

std::string_view cas_common_chemistry_optin_note() noexcept {
    return kCasCcOptin;
}

}  // namespace osp
