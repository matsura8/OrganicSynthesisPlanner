// Organic Synthesis Planner - opt-in remote compute worker implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/worker.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "core/osp/discovery.hpp"
#include "core/osp/sha256.hpp"

namespace osp {

// Wire codes for engine kinds and calc statuses (shared with the codec).
[[nodiscard]] std::string engine_kind_code(EngineKind e);
[[nodiscard]] std::optional<EngineKind> engine_kind_from_code(std::string_view s);
[[nodiscard]] std::string calc_status_code(CalcStatus s);
[[nodiscard]] std::optional<CalcStatus> calc_status_from_code(std::string_view s);

namespace {

// ---------- base64url (no padding) ----------

constexpr char kB64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string b64_encode(std::string_view in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    std::size_t i = 0;
    while (i + 3 <= in.size()) {
        const std::uint32_t v = (static_cast<unsigned char>(in[i]) << 16) |
                                (static_cast<unsigned char>(in[i + 1]) << 8) |
                                static_cast<unsigned char>(in[i + 2]);
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(kB64[(v >> 6) & 63]);
        out.push_back(kB64[v & 63]);
        i += 3;
    }
    const std::size_t rem = in.size() - i;
    if (rem == 1) {
        const std::uint32_t v = static_cast<unsigned char>(in[i]) << 16;
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
    } else if (rem == 2) {
        const std::uint32_t v = (static_cast<unsigned char>(in[i]) << 16) |
                                (static_cast<unsigned char>(in[i + 1]) << 8);
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(kB64[(v >> 6) & 63]);
    }
    return out;
}

// Whole-token, finite double parse for wire fields. std::stod alone accepts
// "nan", "inf" and trailing junk ("1.5xyz"), which would let a worker smuggle
// non-finite values past the "known energy" trust gate.
std::optional<double> parse_finite_double(std::string_view s) {
    if (s.empty()) return std::nullopt;
    try {
        const std::string t(s);
        std::size_t used = 0;
        const double v = std::stod(t, &used);
        if (used != t.size() || !std::isfinite(v)) return std::nullopt;
        return v;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

int b64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

std::optional<std::string> b64_decode(std::string_view in) {
    if (in.size() % 4 == 1) return std::nullopt;
    std::string out;
    out.reserve(in.size() / 4 * 3);
    std::uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        const int v = b64_value(c);
        if (v < 0) return std::nullopt;
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xFF));
        }
    }
    // A well-formed unpadded base64 stream leaves 0, 2 or 4 bits of trailing
    // padding in the last partial group, and those bits must be zero:
    // otherwise several encodings would decode to the same bytes.
    if (bits > 4) return std::nullopt;
    if (bits > 0 && (acc & ((1u << bits) - 1u)) != 0u) return std::nullopt;
    return out;
}

// Constant-time token comparison (length-hiding is not required for a
// shared secret of fixed length; the bytes are compared without early exit).
bool constant_time_equal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i]) ^
                static_cast<unsigned char>(b[i]);
    return diff == 0;
}

std::string tri_to_str(const TriValue<double>& t) {
    if (!t.known()) return std::string("u|") + b64_encode(t.source);
    std::ostringstream os;
    os.precision(17);
    os << *t.value;
    return std::string("k|") + os.str() + "|" + b64_encode(t.source);
}

std::optional<TriValue<double>> tri_from_str(std::string_view s) {
    TriValue<double> t;
    const auto bar = s.find('|');
    if (bar == std::string_view::npos || (s[0] != 'k' && s[0] != 'u'))
        return std::nullopt;
    const std::string_view rest = s.substr(bar + 1);
    if (s[0] == 'u') {
        auto src = b64_decode(rest);
        if (!src) return std::nullopt;
        t.source = std::move(*src);
        return t;  // value stays nullopt == unknown
    }
    const auto bar2 = rest.find('|');
    if (bar2 == std::string_view::npos) return std::nullopt;
    const auto v = parse_finite_double(rest.substr(0, bar2));
    if (!v) return std::nullopt;
    auto src = b64_decode(rest.substr(bar2 + 1));
    if (!src) return std::nullopt;
    t.value = *v;
    t.source = std::move(*src);
    return t;
}

std::string calc_to_str(const CalcResult& r) {
    std::ostringstream os;
    os.precision(17);
    os << b64_encode(r.request_id) << ';' << engine_kind_code(r.engine) << ';'
       << calc_status_code(r.status) << ';' << b64_encode(r.engine_version)
       << ';' << b64_encode(r.detail) << ';' << r.wall_seconds << ";energies:";
    for (std::size_t i = 0; i < r.energies.size(); ++i) {
        if (i) os << ',';
        os << b64_encode(r.energies[i].species_id) << ':'
           << tri_to_str(r.energies[i].energy_kj_per_mol) << ':'
           << b64_encode(r.energies[i].convergence);
        // OSP-COMPUTE-09: optional fourth token, per-species properties.
        if (!r.energies[i].properties.empty()) os << ':' << b64_encode(r.energies[i].properties);
    }
    return os.str();
}

std::optional<CalcResult> calc_from_str(std::string_view s) {
    // Split on ';' - exactly six scalar fields then the energies section.
    std::array<std::string_view, 7> parts{};
    std::size_t idx = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == ';') {
            if (idx >= parts.size()) return std::nullopt;
            parts[idx++] = s.substr(start, i - start);
            start = i + 1;
        }
    }
    if (idx != parts.size()) return std::nullopt;
    CalcResult r;
    auto rid = b64_decode(parts[0]);
    auto ver = b64_decode(parts[3]);
    auto det = b64_decode(parts[4]);
    if (!rid || !ver || !det) return std::nullopt;
    r.request_id = std::move(*rid);
    auto ekind = engine_kind_from_code(parts[1]);
    if (!ekind) return std::nullopt;
    r.engine = *ekind;
    auto status = calc_status_from_code(parts[2]);
    if (!status) return std::nullopt;
    r.status = *status;
    r.engine_version = std::move(*ver);
    r.detail = std::move(*det);
    const auto wall = parse_finite_double(parts[5]);
    if (!wall || *wall < 0.0) return std::nullopt;
    r.wall_seconds = *wall;
    constexpr std::string_view kPrefix = "energies:";
    if (parts[6].substr(0, kPrefix.size()) != kPrefix) return std::nullopt;
    std::string_view energies = parts[6].substr(kPrefix.size());
    if (!energies.empty()) {
        std::size_t epos = 0;
        while (epos <= energies.size()) {
            const auto comma = energies.find(',', epos);
            const std::string_view item = energies.substr(
                epos, comma == std::string_view::npos
                           ? std::string_view::npos : comma - epos);
            // item = species:trivalue:convergence[:properties]; ':' never
            // occurs inside a token (base64url and the '|'-joined trivalue).
            std::vector<std::string_view> tok;
            for (std::size_t a = 0;;) {
                const auto b = item.find(':', a);
                tok.push_back(item.substr(a, b == std::string_view::npos ? b : b - a));
                if (b == std::string_view::npos) break;
                a = b + 1;
            }
            if (tok.size() != 3 && tok.size() != 4) return std::nullopt;
            auto sp = b64_decode(tok[0]);
            auto conv = b64_decode(tok[2]);
            auto tri = tri_from_str(tok[1]);
            if (!sp || !conv || !tri) return std::nullopt;
            CalcEnergy e;
            if (tok.size() == 4) {
                auto props = b64_decode(tok[3]);
                if (!props || props->size() > kWorkerMaxPropertiesBytes) return std::nullopt;
                e.properties = std::move(*props);
            }
            e.species_id = std::move(*sp);
            e.energy_kj_per_mol = std::move(*tri);
            e.convergence = std::move(*conv);
            r.energies.push_back(std::move(e));
            if (comma == std::string_view::npos) break;
            epos = comma + 1;
        }
    }
    return r;
}

}  // namespace

// ---------- engine/calc status wire codes ----------

std::string engine_kind_code(EngineKind e) { return std::string(to_string(e)); }
std::optional<EngineKind> engine_kind_from_code(std::string_view s) {
    if (s == "rdkit") return EngineKind::Rdkit;
    if (s == "tblite") return EngineKind::Tblite;
    if (s == "xtb") return EngineKind::Xtb;
    if (s == "cp2k") return EngineKind::Cp2k;
    if (s == "psi4") return EngineKind::Psi4;
    if (s == "pyscf") return EngineKind::Pyscf;
    if (s == "xtbprops") return EngineKind::XtbProps;
    if (s == "pyscfprops") return EngineKind::PyscfProps;
    return std::nullopt;
}
std::string calc_status_code(CalcStatus s) { return std::string(to_string(s)); }
std::optional<CalcStatus> calc_status_from_code(std::string_view s) {
    if (s == "completed") return CalcStatus::Completed;
    if (s == "engine-unavailable") return CalcStatus::EngineUnavailable;
    if (s == "failed") return CalcStatus::Failed;
    if (s == "timeout") return CalcStatus::Timeout;
    if (s == "invalid-output") return CalcStatus::InvalidOutput;
    return std::nullopt;
}

// ---------- payload transfer codec (OSP-UI-02) ----------

std::string encode_calc_request(const CalcRequest& r) {
    std::string species;
    for (std::size_t i = 0; i < r.species_ids.size(); ++i) {
        if (i) species += ',';
        species += b64_encode(r.species_ids[i]);
    }
    std::string out = std::string(engine_kind_code(r.engine)) + ';' + b64_encode(r.method) +
                      ';' + b64_encode(r.charge_spin) + ';' + b64_encode(r.solvent_model) +
                      ';' + species + ';' + b64_encode(r.request_id);
    // OSP-COMPUTE-09: optional seventh part, the xtbprops structures.
    if (!r.structures.empty()) {
        out += ';';
        for (std::size_t i = 0; i < r.structures.size(); ++i) {
            if (i) out += ',';
            out += b64_encode(r.structures[i]);
        }
    }
    return out;
}

std::optional<CalcRequest> decode_calc_request(std::string_view s) {
    if (s.empty() || s.size() > kWorkerMaxPayloadBytes) return std::nullopt;
    std::array<std::string_view, 7> parts{};
    std::size_t idx = 0, start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == ';') {
            if (idx >= parts.size()) return std::nullopt;
            parts[idx++] = s.substr(start, i - start);
            start = i + 1;
        }
    }
    if (idx != 6 && idx != 7) return std::nullopt;
    CalcRequest r;
    if (idx == 7) {
        std::string_view st = parts[6];
        if (st.empty()) return std::nullopt;
        while (!st.empty()) {
            const auto comma = st.find(',');
            auto one = b64_decode(st.substr(0, comma));
            if (!one || one->empty() || one->size() > kWorkerMaxXyzBytes) return std::nullopt;
            r.structures.push_back(std::move(*one));
            if (comma == std::string_view::npos) break;
            st.remove_prefix(comma + 1);
            if (st.empty()) return std::nullopt;
        }
        if (r.structures.size() > 64) return std::nullopt;
    }
    const auto engine = engine_kind_from_code(parts[0]);
    auto method = b64_decode(parts[1]);
    auto cs = b64_decode(parts[2]);
    auto solvent = b64_decode(parts[3]);
    auto rid = b64_decode(parts[5]);
    if (!engine || !method || !cs || !solvent || !rid) return std::nullopt;
    r.engine = *engine;
    r.method = std::move(*method);
    r.charge_spin = std::move(*cs);
    r.solvent_model = std::move(*solvent);
    r.request_id = std::move(*rid);
    std::string_view sp = parts[4];
    while (!sp.empty()) {
        const auto comma = sp.find(',');
        auto one = b64_decode(sp.substr(0, comma));
        if (!one || one->empty()) return std::nullopt;
        r.species_ids.push_back(std::move(*one));
        if (comma == std::string_view::npos) break;
        sp.remove_prefix(comma + 1);
        if (sp.empty()) return std::nullopt;  // trailing comma
    }
    if (r.species_ids.size() > 64) return std::nullopt;
    return r;
}

// ---------- codec ----------

std::string encode_message(const WorkerMessage& msg) {
    std::string out = std::string(to_string(msg.type));
    out += '|'; out += b64_encode(msg.token);
    out += '|'; out += b64_encode(msg.client_id);
    out += '|'; out += b64_encode(msg.result ? calc_to_str(*msg.result) : "");
    out += '|';
    bool first = true;
    for (const auto& [k, v] : msg.fields) {
        if (!first) out += '&';  // separator BETWEEN pairs only: a trailing
                                 // '&' would decode as an empty pair
        first = false;
        out += b64_encode(k); out += '='; out += b64_encode(v);
    }
    return out;
}

std::optional<WorkerMessage> decode_message(std::string_view line) {
    return decode_message(line, kWorkerMaxFields);
}

std::optional<WorkerMessage> decode_message(std::string_view line, std::size_t max_fields) {
    // OSP-COMPUTE-02 bounds: oversize lines are rejected, never truncated.
    if (line.size() > kWorkerMaxMessageBytes) return std::nullopt;
    // Split into exactly 5 '|'-separated sections.
    std::array<std::string_view, 5> sec{};
    std::size_t idx = 0, start = 0;
    for (std::size_t i = 0; i <= line.size(); ++i) {
        if (i == line.size() || line[i] == '|') {
            if (idx >= sec.size()) return std::nullopt;
            sec[idx++] = line.substr(start, i - start);
            start = i + 1;
        }
    }
    if (idx != sec.size()) return std::nullopt;

    WorkerMessage msg;
    // A wire type the service never receives is still a *known* protocol
    // type: decode it and let handle() reject it with an explicit reason
    // (unknown-message-type), instead of dropping it as malformed.
    if (sec[0] == "hello")    msg.type = MessageType::Hello;
    else if (sec[0] == "submit")  msg.type = MessageType::Submit;
    else if (sec[0] == "claim")   msg.type = MessageType::Claim;
    else if (sec[0] == "renew")   msg.type = MessageType::Renew;
    else if (sec[0] == "cancel")  msg.type = MessageType::Cancel;
    else if (sec[0] == "status")  msg.type = MessageType::Status;
    else if (sec[0] == "result")  msg.type = MessageType::Result;
    else if (sec[0] == "ack")     msg.type = MessageType::Ack;
    else if (sec[0] == "rejected") msg.type = MessageType::Rejected;
    else if (sec[0] == "clients") msg.type = MessageType::Clients;
    else if (sec[0] == "pair")    msg.type = MessageType::Pair;
    else if (sec[0] == "pair-admin") msg.type = MessageType::PairAdmin;
    else return std::nullopt;  // not a protocol type at all -> malformed

    auto token = b64_decode(sec[1]);
    auto client = b64_decode(sec[2]);
    auto result_s = b64_decode(sec[3]);
    if (!token || !client || !result_s) return std::nullopt;
    if (token->size() > kWorkerMaxTokenBytes) return std::nullopt;
    if (client->size() > kWorkerMaxClientIdBytes) return std::nullopt;
    msg.token = std::move(*token);
    msg.client_id = std::move(*client);
    if (!result_s->empty()) {
        auto r = calc_from_str(*result_s);
        if (!r) return std::nullopt;
        if (r->energies.size() > kWorkerMaxEnergies) return std::nullopt;
        if (r->request_id.size() > kWorkerMaxJobIdBytes) return std::nullopt;
        if (r->engine_version.size() > kWorkerMaxFieldBytes) return std::nullopt;
        if (r->detail.size() > kWorkerMaxFieldBytes) return std::nullopt;
        for (const auto& e : r->energies) {
            if (e.species_id.size() > kWorkerMaxFieldBytes) return std::nullopt;
            if (e.convergence.size() > kWorkerMaxFieldBytes) return std::nullopt;
            if (e.energy_kj_per_mol.source.size() > kWorkerMaxFieldBytes)
                return std::nullopt;
        }
        msg.result = std::move(*r);
    }
    std::string_view fields = sec[4];
    if (!fields.empty()) {
        std::size_t pos = 0;
        while (pos <= fields.size()) {
            if (msg.fields.size() >= max_fields) return std::nullopt;
            const auto amp = fields.find('&', pos);
            const std::string_view pair = fields.substr(
                pos, amp == std::string_view::npos
                         ? std::string_view::npos : amp - pos);
            const auto eq = pair.find('=');
            if (eq == std::string_view::npos)
                return std::nullopt;  // empty pair (e.g. trailing '&')
            auto k = b64_decode(pair.substr(0, eq));
            auto v = b64_decode(pair.substr(eq + 1));
            if (!k || !v) return std::nullopt;
            if (k->size() > kWorkerMaxFieldBytes) return std::nullopt;
            if (v->size() > kWorkerMaxFieldBytes) return std::nullopt;
            msg.fields[std::move(*k)] = std::move(*v);
            if (amp == std::string_view::npos) break;
            pos = amp + 1;
        }
    }
    return msg;
}

// ---------- reviewed-calculation allowlist (OSP-COMPUTE-02) ----------

namespace {

bool ascii_alnum(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9');
}

bool is_kebab_tail(std::string_view s) noexcept {
    if (s.empty() || s.size() > 57u) return false;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')
            continue;
        return false;
    }
    return true;
}

}  // namespace

std::vector<EngineKind> worker_allowlisted_engines() {
    return {EngineKind::Tblite, EngineKind::Xtb, EngineKind::Cp2k,
            EngineKind::Psi4, EngineKind::Pyscf, EngineKind::XtbProps, EngineKind::PyscfProps};
}

bool worker_engine_allowlisted(EngineKind engine) noexcept {
    return engine == EngineKind::Tblite || engine == EngineKind::Xtb ||
           engine == EngineKind::Cp2k || engine == EngineKind::Psi4 ||
           engine == EngineKind::Pyscf || engine == EngineKind::XtbProps ||
           engine == EngineKind::PyscfProps;
}

// ---------- PySCF worker methods (OSP-COMPUTE-08) ----------

namespace {
std::string ascii_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
constexpr std::string_view kPyscfWavefunction[] = {"hf", "mp2", "ccsd"};
constexpr std::string_view kPyscfFunctionals[] = {"b3lyp", "pbe",     "pbe0",   "tpss",
                                                  "m06-2x", "wb97x-v", "r2scan", "b97-d", "wb97x-d3bj"};
constexpr std::string_view kPyscfBases[] = {"sto-3g",   "3-21g",    "6-31g*",  "6-31g**", "6-311g**",
                                            "def2-svp", "def2-tzvp", "cc-pvdz", "cc-pvtz", "aug-cc-pvdz",
                                            "def2-svpd", "def2-tzvpd"};
// OSP-COMPUTE-10: solvents for pyscfprops IEF-PCM (names as in tblite/xtb).
constexpr std::string_view kPyscfPropsSolvents[] = {"water",  "methanol", "acetonitrile", "dmso",
                                                    "dmf",    "acetone",  "thf",          "ch2cl2",
                                                    "chcl3",  "toluene",  "benzene",      "hexane"};
constexpr std::string_view kPyscfDispersion[] = {"d3bj", "d4"};
template <std::size_t N>
bool in_list(const std::string_view (&list)[N], std::string_view v) {
    for (auto x : list)
        if (x == v) return true;
    return false;
}
}  // namespace

std::optional<PyscfWorkerMethod> parse_pyscf_worker_method(std::string_view method) {
    if (method.empty() || method.size() > 64u) return std::nullopt;
    std::vector<std::string> parts;
    std::size_t at = 0;
    while (true) {
        const auto slash = method.find('/', at);
        parts.push_back(ascii_lower(method.substr(at, slash == std::string_view::npos ? slash : slash - at)));
        if (slash == std::string_view::npos) break;
        at = slash + 1;
    }
    if (parts.size() < 2 || parts.size() > 3) return std::nullopt;
    PyscfWorkerMethod m;
    if (in_list(kPyscfWavefunction, parts[0])) {
        m.method = parts[0] == "hf" ? "HF" : parts[0] == "mp2" ? "MP2" : "CCSD";
    } else if (in_list(kPyscfFunctionals, parts[0])) {
        m.method = "DFT";
        m.xc = parts[0];
    } else {
        return std::nullopt;
    }
    if (!in_list(kPyscfBases, parts[1])) return std::nullopt;
    m.basis = parts[1];
    if (parts.size() == 3) {
        // Dispersion corrections only make sense on a functional.
        if (m.method != "DFT" || !in_list(kPyscfDispersion, parts[2])) return std::nullopt;
        m.dispersion = parts[2];
    }
    return m;
}

std::optional<PyscfWorkerMethod> parse_pyscfprops_method(std::string_view method) {
    bool grad = false;
    constexpr std::string_view kGrad = "+grad";
    if (method.size() > kGrad.size() && method.substr(method.size() - kGrad.size()) == kGrad) {
        grad = true;
        method.remove_suffix(kGrad.size());
    }
    auto m = parse_pyscf_worker_method(method);
    if (!m || (m->method != "DFT" && m->method != "HF")) return std::nullopt;
    m->gradient = grad;
    return m;
}

std::optional<std::string> pyscfprops_solvent(std::string_view solvent) {
    const std::string s = ascii_lower(solvent);
    if (s == "gas") return std::string("gas");
    if (s.size() > 5 && s.substr(0, 4) == "pcm(" && s.back() == ')') {
        const std::string name = s.substr(4, s.size() - 5);
        if (in_list(kPyscfPropsSolvents, name)) return name;
    }
    return std::nullopt;
}

std::vector<std::string> worker_allowlisted_methods(EngineKind engine) {
    switch (engine) {
        case EngineKind::Tblite:
        case EngineKind::Xtb:
        case EngineKind::XtbProps:
            return {"gfn2", "gfn1"};
        case EngineKind::Cp2k:
            return {"B3LYP/def2-SVP", "B3LYP/DZVP-MOLOPT-SR-GTH",
                    "PBE/def2-SVP", "PBE/DZVP-MOLOPT-SR-GTH"};
        case EngineKind::Psi4:
            return {"scf", "b3lyp", "mp2"};
        case EngineKind::Pyscf:
            // Examples; the full vocabulary is parse_pyscf_worker_method.
            return {"HF/def2-SVP", "B3LYP/def2-SVP", "B3LYP/def2-SVP/d3bj", "PBE0/def2-TZVP",
                    "MP2/cc-pVDZ", "CCSD/cc-pVDZ"};
        case EngineKind::PyscfProps:
            // Examples; the full vocabulary is parse_pyscfprops_method.
            // wB97X-D3BJ is the Najibi-Goerigk functional (dispersion built in).
            return {"wB97X-D3BJ/def2-SVP", "wB97X-D3BJ/def2-SVPD", "wB97X-D3BJ/def2-SVPD+grad",
                    "B3LYP/def2-SVP/d3bj"};
        case EngineKind::Rdkit:
            return {};
    }
    return {};
}

bool worker_method_allowlisted(EngineKind engine,
                               std::string_view method) {
    if (method.empty() || method.size() > 128u) return false;
    switch (engine) {
        case EngineKind::Tblite:
        case EngineKind::Xtb:
        case EngineKind::XtbProps:
            return method == "gfn2" || method == "gfn1";
        case EngineKind::Cp2k: {
            // Bare functionals plus functional/basis with optional
            // /none|grimme-d3|grimme-d4 dispersion suffix (mirrors the
            // typed CP2K method_label vocabulary).
            if (method == "B3LYP" || method == "PBE") return true;
            const std::string_view bases[] = {"B3LYP/def2-SVP",
                                              "B3LYP/DZVP-MOLOPT-SR-GTH",
                                              "PBE/def2-SVP",
                                              "PBE/DZVP-MOLOPT-SR-GTH"};
            for (auto b : bases) {
                if (method == b) return true;
                if (method.size() == b.size() + 5 &&
                    method.substr(0, b.size()) == b &&
                    method.substr(b.size()) == "/none")
                    return true;
                if (method.size() == b.size() + 10 &&
                    method.substr(0, b.size()) == b &&
                    method.substr(b.size()) == "/grimme-d3")
                    return true;
                if (method.size() == b.size() + 10 &&
                    method.substr(0, b.size()) == b &&
                    method.substr(b.size()) == "/grimme-d4")
                    return true;
            }
            return false;
        }
        case EngineKind::Psi4: {
            // Bare methods plus method/basis with optional /gas suffix
            // (mirrors the typed Psi4 method_label vocabulary).
            const std::string_view bare[] = {"scf", "b3lyp", "mp2"};
            for (auto b : bare)
                if (method == b) return true;
            const std::string_view bases[] = {"sto-3g", "cc-pvdz",
                                              "def2-svp"};
            for (auto m : bare) {
                for (auto b : bases) {
                    std::string combo =
                        std::string(m) + "/" + std::string(b);
                    if (method == combo) return true;
                    if (method == combo + "/gas") return true;
                }
            }
            return false;
        }
        case EngineKind::Pyscf:
            return parse_pyscf_worker_method(method).has_value();
        case EngineKind::PyscfProps:
            return parse_pyscfprops_method(method).has_value();
        case EngineKind::Rdkit:
            return false;
    }
    return false;
}

std::vector<std::string> worker_allowlisted_solvents() {
    return {"gas", "alpb(water)", "cpcm(water)"};
}

bool worker_solvent_allowlisted(std::string_view solvent) noexcept {
    return solvent == "gas" || solvent == "alpb(water)" ||
           solvent == "ALPB(water)" || solvent == "cpcm(water)" ||
           solvent == "CPCM(water)";
}

bool worker_charge_spin_allowlisted(std::string_view cs) noexcept {
    // "<charge> / <mult>" with charge in [-5,5], mult singlet..quintet.
    const auto slash = cs.find('/');
    if (slash == std::string_view::npos) return false;
    std::string_view left = cs.substr(0, slash);
    std::string_view right = cs.substr(slash + 1);
    // Trim single spaces (format_charge_spin emits "0 / singlet").
    while (!left.empty() && left.back() == ' ') left.remove_suffix(1);
    while (!left.empty() && left.front() == ' ') left.remove_prefix(1);
    while (!right.empty() && right.back() == ' ') right.remove_suffix(1);
    while (!right.empty() && right.front() == ' ') right.remove_prefix(1);
    if (left.empty() || right.empty()) return false;
    if (left.size() > 3u) return false;
    int charge = 0;
    bool neg = false;
    std::string_view digits = left;
    if (digits.front() == '+' || digits.front() == '-') {
        neg = digits.front() == '-';
        digits.remove_prefix(1);
    }
    if (digits.empty() || digits.size() > 2u) return false;
    for (char c : digits) {
        if (c < '0' || c > '9') return false;
        charge = charge * 10 + (c - '0');
    }
    if (neg) charge = -charge;
    if (charge < -5 || charge > 5) return false;
    return right == "singlet" || right == "doublet" ||
           right == "triplet" || right == "quartet" || right == "quintet";
}

bool worker_species_allowlisted(std::string_view species) noexcept {
    if (species == "demo-mol-a" || species == "demo-mol-b") return true;
    constexpr std::string_view kPrefix = "bench-";
    if (species.size() <= kPrefix.size()) return false;
    if (species.substr(0, kPrefix.size()) != kPrefix) return false;
    if (species.size() > 64u) return false;
    return is_kebab_tail(species.substr(kPrefix.size()));
}

bool worker_request_id_wellformed(std::string_view id) noexcept {
    if (id.empty() || id.size() > kWorkerMaxJobIdBytes) return false;
    for (char c : id) {
        if (ascii_alnum(c) || c == '-' || c == '_' || c == '.') continue;
        return false;
    }
    return true;
}

bool worker_structure_label_ok(std::string_view label) noexcept {
    if (label.size() < 10 || label.size() > 66 || label.substr(0, 2) != "m-") return false;
    for (char c : label.substr(2))
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

std::string validate_worker_xyz(std::string_view xyz, bool extended_elements) {
    if (xyz.empty() || xyz.size() > kWorkerMaxXyzBytes) return "XYZ block missing or larger than 16 KiB";
    std::vector<std::string_view> lines;
    for (std::size_t a = 0; a < xyz.size();) {
        auto b = xyz.find('\n', a);
        if (b == std::string_view::npos) b = xyz.size();
        std::string_view ln = xyz.substr(a, b - a);
        if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
        lines.push_back(ln);
        a = b + 1;
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    if (lines.size() < 3) return "XYZ block too short";
    std::size_t n = 0;
    std::string_view first = lines[0];
    while (!first.empty() && first.front() == ' ') first.remove_prefix(1);
    while (!first.empty() && first.back() == ' ') first.remove_suffix(1);
    if (first.empty() || first.size() > 3) return "bad atom count line";
    for (char c : first) {
        if (c < '0' || c > '9') return "bad atom count line";
        n = n * 10 + static_cast<std::size_t>(c - '0');
    }
    if (n == 0 || n > kWorkerMaxXyzAtoms) return "atom count must be 1..200";
    if (lines.size() != n + 2) return "atom count does not match the coordinate lines";
    if (lines[1].size() > 120) return "comment line longer than 120 characters";
    for (char c : lines[1])
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e)
            return "comment line has non-printable characters";
    static const std::string_view kElements[] = {"H", "B", "C", "N", "O", "F", "Si", "P",
                                                 "S", "Cl", "Br", "I"};
    for (std::size_t k = 2; k < lines.size(); ++k) {
        std::vector<std::string_view> f;
        std::string_view ln = lines[k];
        for (std::size_t a = 0; a < ln.size();) {
            while (a < ln.size() && (ln[a] == ' ' || ln[a] == '\t')) ++a;
            if (a >= ln.size()) break;
            std::size_t b = a;
            while (b < ln.size() && ln[b] != ' ' && ln[b] != '\t') ++b;
            f.push_back(ln.substr(a, b - a));
            a = b;
        }
        if (f.size() != 4) return "coordinate line " + std::to_string(k - 1) + " is not 'Element x y z'";
        bool known = false;
        for (auto e : kElements) known = known || f[0] == e;
        // OSP-COMPUTE-10: counterions and Pd for DFT mechanism structures.
        if (extended_elements) known = known || f[0] == "Li" || f[0] == "Na" || f[0] == "K" || f[0] == "Pd";
        if (!known) return "element '" + std::string(f[0].substr(0, 4)) + "' is not allowed";
        for (int c = 1; c <= 3; ++c) {
            if (f[static_cast<std::size_t>(c)].size() > 24) return "coordinate too long";
            for (char ch : f[static_cast<std::size_t>(c)])
                if (!((ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '+' || ch == 'e' || ch == 'E'))
                    return "coordinate is not a number";
            const auto v = parse_finite_double(f[static_cast<std::size_t>(c)]);
            if (!v || *v < -1000.0 || *v > 1000.0) return "coordinate is not a finite number within 1000";
        }
    }
    return {};
}

std::string encode_calc_result(const CalcResult& result) { return calc_to_str(result); }
std::optional<CalcResult> decode_calc_result(std::string_view text) { return calc_from_str(text); }

std::vector<WorkerPolicyIssue> validate_worker_calc(
    const CalcRequest& req) {
    std::vector<WorkerPolicyIssue> issues;
    if (!worker_engine_allowlisted(req.engine)) {
        issues.push_back(
            {"engine", "engine '" + std::string(to_string(req.engine)) +
                           "' is not allowlisted for worker execution "
                           "(allowed: tblite, xtb, cp2k, psi4, pyscf, xtbprops, pyscfprops)"});
        return issues;  // method checks need an allowlisted engine
    }
    if (!worker_method_allowlisted(req.engine, req.method))
        issues.push_back({"method", "method '" + req.method +
                                        "' is not allowlisted for engine '" +
                                        std::string(to_string(req.engine)) +
                                        "'"});
    if (!worker_charge_spin_allowlisted(req.charge_spin))
        issues.push_back({"charge_spin", "charge/spin '" + req.charge_spin +
                                            "' is not in the allowlisted "
                                            "\"<charge> / <mult>\" vocabulary"});
    if (req.engine == EngineKind::PyscfProps) {
        if (!pyscfprops_solvent(req.solvent_model))
            issues.push_back({"solvent_model", "solvent '" + req.solvent_model +
                                                    "' is not allowlisted for pyscfprops "
                                                    "(gas or pcm(<water|methanol|acetonitrile|dmso|dmf|"
                                                    "acetone|thf|ch2cl2|chcl3|toluene|benzene|hexane>))"});
    } else if (!worker_solvent_allowlisted(req.solvent_model))
        issues.push_back({"solvent_model", "solvent '" + req.solvent_model +
                                                "' is not allowlisted "
                                                "(allowed: gas, alpb(water), "
                                                "cpcm(water))"});
    if (req.species_ids.empty())
        issues.push_back(
            {"species_ids", "at least one species id is required"});
    else if (req.species_ids.size() > 8u)
        issues.push_back(
            {"species_ids", "at most 8 species per worker job"});
    else if (req.engine == EngineKind::XtbProps || req.engine == EngineKind::PyscfProps) {
        // OSP-COMPUTE-09/10: submitted structures, one per label, all validated.
        const bool dft = req.engine == EngineKind::PyscfProps;
        const std::string eng(to_string(req.engine));
        if (req.structures.size() != req.species_ids.size())
            issues.push_back({"structures", eng + " needs exactly one XYZ structure per species label"});
        for (std::size_t k = 0; k < req.species_ids.size(); ++k) {
            if (!worker_structure_label_ok(req.species_ids[k])) {
                issues.push_back({"species_ids", eng + " labels must be m-<8..64 hex digits>"});
                break;
            }
            if (k < req.structures.size()) {
                std::string why = validate_worker_xyz(req.structures[k], dft);
                if (why.empty() && dft) {
                    const auto nl = req.structures[k].find('\n');
                    std::size_t n = 0;
                    for (char c : req.structures[k].substr(0, nl))
                        if (c >= '0' && c <= '9') n = n * 10 + static_cast<std::size_t>(c - '0');
                    if (n > kWorkerMaxDftAtoms) why = "pyscfprops structures are limited to 80 atoms";
                }
                if (!why.empty()) {
                    issues.push_back({"structures", req.species_ids[k] + ": " + why});
                    break;
                }
            }
        }
    } else if (!req.structures.empty()) {
        issues.push_back({"structures", "structures are only accepted for engines xtbprops and pyscfprops"});
    } else {
        for (const auto& s : req.species_ids) {
            if (!worker_species_allowlisted(s)) {
                issues.push_back(
                    {"species_ids",
                     "species '" + s +
                         "' is not in the low-risk educational allowlist "
                         "(demo-mol-a/b, bench-<kebab>)"});
                break;
            }
        }
    }
    if (!worker_request_id_wellformed(req.request_id))
        issues.push_back({"request_id",
                          "request id must be 1-128 chars of "
                          "[A-Za-z0-9-_.]"});
    return issues;
}

std::string_view worker_policy_provenance() noexcept {
    return "worker-policy-v1 (OSP-COMPUTE-02/08/09/10): engines tblite|xtb|cp2k|psi4|pyscf|xtbprops|pyscfprops "
           "(xtbprops: validated XYZ structures, H B C N O F Si P S Cl Br I, <= 200 atoms; "
           "pyscfprops: the same plus Li Na K Pd, <= 80 atoms, HF/DFT, gas or pcm(<solvent>)) "
           "(rdkit denied), reviewed method/solvent vocabularies, charge in "
           "[-5,5] with singlet..quintet, species demo-mol-a/b and bench-<kebab> "
           "educational ids only; every check explicit, never guessed";
}

std::string_view worker_bounds_provenance() noexcept {
    return "worker-bounds-v1 (OSP-COMPUTE-02): wire lines <= 64 KiB, fields "
           "<= 16 of <= 8 KiB, token <= 256 B, client <= 128 B, job ids <= "
           "128 B, payload refs <= 256 B, energies <= 32, jobs <= max_jobs "
           "(default 1024), deadlines <= 24 h; oversize rejected, never "
           "truncated";
}

// ---------- payload vault ----------

std::string PayloadVault::put(const std::string& job_key, CalcRequest request) {
    const std::string ref = "pay-" + job_key;
    std::lock_guard<std::mutex> lock(mutex_);
    by_ref_[ref] = std::move(request);
    return ref;
}

std::optional<CalcRequest> PayloadVault::get(std::string_view payload_ref) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = by_ref_.find(std::string(payload_ref));
    if (it == by_ref_.end()) return std::nullopt;
    return it->second;
}

void PayloadVault::erase(std::string_view payload_ref) {
    std::lock_guard<std::mutex> lock(mutex_);
    by_ref_.erase(std::string(payload_ref));
}

std::size_t PayloadVault::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return by_ref_.size();
}

// ---------- service ----------

WorkerService::WorkerService(Config cfg, PayloadVault& vault)
    : cfg_(std::move(cfg)), vault_(vault),
      scheduler_(cfg_.workers == 0 ? 1u : cfg_.workers) {
    (void)load_credentials();
}

void WorkerService::set_job_body_factory(JobBodyFactory factory) {
    std::lock_guard<std::mutex> lock(mutex_);
    body_factory_ = std::move(factory);
}

bool WorkerService::master_token(const WorkerMessage& msg) const {
    return constant_time_equal(msg.token, cfg_.auth_token);
}

bool WorkerService::authorised(const WorkerMessage& msg) const {
    if (master_token(msg)) return true;
    // OSP-COMPUTE-06: a paired runner's own token, bound to its client id.
    if (msg.token.empty() || credentials_.empty()) return false;
    const std::string digest = sha256_hex(msg.token);
    for (const auto& c : credentials_)
        if (c.runner_id == msg.client_id && constant_time_equal(digest, c.token_sha256)) return true;
    return false;
}

WorkerMessage WorkerService::ack(std::string_view client_id) const {
    WorkerMessage r;
    r.type = MessageType::Ack;
    r.client_id = std::string(client_id);
    return r;
}

WorkerMessage WorkerService::reject(std::string_view client_id,
                                    RejectReason reason,
                                    std::string detail) const {
    WorkerMessage r;
    r.type = MessageType::Rejected;
    r.client_id = std::string(client_id);
    r.fields["reason"] = std::string(to_string(reason));
    // OSP-COMPUTE-02 compat: emit both "Detail" (capital D, the
    // localhost acceptance contract in tests/test_worker_net.cpp) and
    // "detail" (lowercase, the OSP-BUILD-05 loopback contract in
    // tests/test_worker.cpp) with the same value so both suites pass.
    r.fields["Detail"] = detail;
    r.fields["detail"] = std::move(detail);
    return r;
}

WorkerService::TrackedJob* WorkerService::find_locked(std::string_view job_id) {
    auto it = jobs_.find(std::string(job_id));
    return it == jobs_.end() ? nullptr : &it->second;
}

void WorkerService::expire_leases_locked(std::chrono::steady_clock::time_point now) {
    for (auto& [id, job] : jobs_) {
        // Per-job deadline: enforced at every service touch, independent of
        // the cooperative scheduler path. Explicit, never silent.
        if ((job.state == TrackedState::WaitingPayload ||
             job.state == TrackedState::Queued ||
             job.state == TrackedState::Leased) &&
            job.has_deadline && now >= job.deadline) {
            job.state = TrackedState::Expired;
            job.lease.reset();
            job.detail = "per-job deadline passed - job not executed "
                         "further, result stays unknown";
            continue;
        }
        if (job.state == TrackedState::Leased && job.lease &&
            !job.lease->live(now)) {
            // Lease lapsed: the job returns to the queue for retry. The
            // stale lease id can no longer submit a result.
            job.state = TrackedState::Queued;
            job.lease.reset();
            job.detail = "lease expired - job requeued for retry";
        }
    }
}

WorkerMessage WorkerService::handle(const WorkerMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    expire_leases_locked(std::chrono::steady_clock::now());

    // OSP-COMPUTE-06: a runner without a token may only ask to pair.
    if (msg.type == MessageType::Pair) return handle_pair_locked(msg);

    if (!authorised(msg))
        return reject(msg.client_id, RejectReason::Unauthorised,
                      "token check failed - message not processed");

    note_client_locked(msg);

    switch (msg.type) {
        case MessageType::Hello: {
            WorkerMessage r = ack(msg.client_id);
            r.fields["service"] = cfg_.service_name;
            r.fields["lease_ms"] = std::to_string(cfg_.lease_duration.count());
            return r;
        }
        case MessageType::Submit: {
            const auto it_id = msg.fields.find("job_id");
            const auto it_ref = msg.fields.find("payload_ref");
            const auto it_payload = msg.fields.find("payload");
            const auto it_dl = msg.fields.find("deadline_ms");
            const bool inline_payload = it_payload != msg.fields.end();
            if (it_id == msg.fields.end() ||
                (it_ref == msg.fields.end() && !inline_payload) ||
                it_dl == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "submit requires job_id, payload_ref (or an "
                              "inline payload), deadline_ms");
            if (!worker_request_id_wellformed(it_id->second))
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "job_id must be 1-128 chars of [A-Za-z0-9-_.]");
            std::optional<CalcRequest> inline_request;
            if (inline_payload) {
                // OSP-UI-02: inline payloads only on an opted-in coordinator,
                // and only allowlisted calculations are ever stored.
                if (!cfg_.payload_transfer)
                    return reject(msg.client_id, RejectReason::PolicyDenied,
                                  "payload transfer is disabled on this "
                                  "coordinator - submit a payload_ref");
                inline_request = decode_calc_request(it_payload->second);
                if (!inline_request)
                    return reject(msg.client_id, RejectReason::MalformedMessage,
                                  "inline payload did not decode");
                // OSP-COMPUTE-07: a pool batch may carry up to 64 species (each
                // chunk stays within the 8-species job limit); check each one.
                const auto it_sp = msg.fields.find("split");
                std::vector<WorkerPolicyIssue> policy;
                if (it_sp != msg.fields.end() && it_sp->second == "pool") {
                    CalcRequest one = *inline_request;
                    const auto& all_st = inline_request->structures;
                    if (!all_st.empty() && all_st.size() != inline_request->species_ids.size())
                        policy.push_back({"structures", "one XYZ structure per species label is required"});
                    for (std::size_t k = 0; policy.empty() && k < inline_request->species_ids.size(); ++k) {
                        one.species_ids = {inline_request->species_ids[k]};
                        if (!all_st.empty()) one.structures = {all_st[k]};
                        policy = validate_worker_calc(one);
                    }
                    if (inline_request->species_ids.empty()) policy = validate_worker_calc(*inline_request);
                } else {
                    policy = validate_worker_calc(*inline_request);
                }
                if (!policy.empty())
                    return reject(msg.client_id, RejectReason::PolicyDenied,
                                  "inline payload is not allowlisted: " +
                                      policy.front().field + ": " +
                                      policy.front().message);
            } else if (it_ref->second.empty() ||
                       it_ref->second.size() > kWorkerMaxPayloadRefBytes) {
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "payload_ref must be 1-256 bytes");
            }
            if (jobs_.count(it_id->second))
                return reject(msg.client_id, RejectReason::DuplicateJobId,
                              "job id already known: " + it_id->second);
            long long deadline_ms = 0;
            try {
                deadline_ms = std::stoll(it_dl->second);
            } catch (const std::exception&) {
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "deadline_ms is not an integer");
            }
            if (deadline_ms < 0)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "deadline_ms must be >= 0");
            if (deadline_ms > kWorkerMaxDeadlineMs)
                return reject(msg.client_id,
                              RejectReason::ResourceExhausted,
                              "deadline_ms exceeds the 24 h resource limit");
            const std::size_t max_jobs = cfg_.max_jobs == 0
                                             ? kWorkerMaxJobsDefault
                                             : cfg_.max_jobs;
            // OSP-COMPUTE-09: make room by forgetting old finished jobs.
            purge_finished_locked(64);
            if (jobs_.size() >= max_jobs)
                return reject(msg.client_id,
                              RejectReason::ResourceExhausted,
                              "tracked-job cap reached - coordinator not "
                              "accepting new jobs");
            // OSP-COMPUTE-07: divide across the runner pool by speed.
            const auto it_split = msg.fields.find("split");
            if (it_split != msg.fields.end() && it_split->second == "pool") {
                if (!inline_request)
                    return reject(msg.client_id, RejectReason::MalformedMessage,
                                  "split=pool needs an inline payload");
                if (batches_.count(it_id->second))
                    return reject(msg.client_id, RejectReason::DuplicateJobId,
                                  "batch id already known: " + it_id->second);
                const std::vector<PoolMember> members =
                    pool_locked(std::string(to_string(inline_request->engine)));
                const auto& species = inline_request->species_ids;
                const int n = static_cast<int>(species.size());
                if (members.empty() || n == 0)
                    return reject(msg.client_id, RejectReason::PolicyDenied,
                                  members.empty() ? "no active runner in the pool has " +
                                                        std::string(to_string(inline_request->engine))
                                                  : "the request names no species to divide");
                std::vector<double> weights;
                for (const auto& m : members) weights.push_back(m.weight);
                std::vector<int> share = proportional_split(n, weights);
                // Every runner gets at least one item when there are enough,
                // so a runner whose measured speed is stale or pessimistic
                // keeps being measured instead of being left out for good.
                if (n >= 2 * static_cast<int>(members.size()))
                    for (auto& sh : share)
                        if (sh == 0) {
                            auto big = std::max_element(share.begin(), share.end());
                            if (*big <= 1) break;
                            --*big;
                            sh = 1;
                        }
                int planned_parts = 0;
                for (std::size_t i = 0; i < members.size(); ++i)
                    if (share[i] > 0)
                        planned_parts += std::max(std::min(share[i], std::max(1, members[i].slots * 2)),
                                                  (share[i] + 7) / 8);
                if (jobs_.size() + static_cast<std::size_t>(planned_parts) > max_jobs)
                    return reject(msg.client_id, RejectReason::ResourceExhausted,
                                  "tracked-job cap reached - batch not accepted");
                Batch batch;
                batch.items = n;
                int next = 0;
                const auto now = std::chrono::steady_clock::now();
                for (std::size_t i = 0; i < members.size(); ++i) {
                    if (share[i] == 0) continue;
                    const PoolMember& m = members[i];
                    if (!batch.plan.empty()) batch.plan += ", ";
                    batch.plan += m.runner_id + ":" + std::to_string(share[i]);
                    std::string tag;
                    for (char ch : m.runner_id)
                        tag.push_back(std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' ? ch : '_');
                    const int chunks = std::max(std::min(share[i], std::max(1, m.slots * 2)), (share[i] + 7) / 8);
                    for (int c = 0; c < chunks; ++c) {
                        const int count = share[i] / chunks + (c < share[i] % chunks ? 1 : 0);
                        CalcRequest sub = *inline_request;
                        sub.species_ids.assign(species.begin() + next, species.begin() + next + count);
                        if (!inline_request->structures.empty())
                            sub.structures.assign(inline_request->structures.begin() + next,
                                                  inline_request->structures.begin() + next + count);
                        next += count;
                        TrackedJob job;
                        job.job_id = it_id->second + "." + tag.substr(0, 40) + "." + std::to_string(c + 1);
                        sub.request_id = job.job_id + "-req";
                        job.payload_ref = vault_.put("inline:" + job.job_id, sub);
                        job.state = TrackedState::WaitingPayload;
                        job.submitted = now;
                        job.deadline = now + std::chrono::milliseconds(deadline_ms);
                        job.has_deadline = deadline_ms > 0;
                        job.assigned_worker = m.runner_id;
                        job.batch_id = it_id->second;
                        job.item_count = count;
                        job.detail = "part of batch " + it_id->second + " for " + m.runner_id;
                        batch.parts.push_back(job.job_id);
                        jobs_.emplace(job.job_id, std::move(job));
                    }
                }
                WorkerMessage r = ack(msg.client_id);
                r.fields["batch"] = it_id->second;
                r.fields["parts"] = std::to_string(batch.parts.size());
                r.fields["plan"] = batch.plan;
                batches_.emplace(it_id->second, std::move(batch));
                return r;
            }
            TrackedJob job;
            job.job_id = it_id->second;
            job.payload_ref = inline_request
                                  ? vault_.put("inline:" + it_id->second,
                                               *inline_request)
                                  : it_ref->second;
            job.state = TrackedState::WaitingPayload;
            job.submitted = std::chrono::steady_clock::now();
            job.deadline = std::chrono::steady_clock::now() +
                           std::chrono::milliseconds(deadline_ms);
            job.has_deadline = deadline_ms > 0;
            job.detail = "deadline_ms=" + std::to_string(deadline_ms);
            jobs_.emplace(job.job_id, std::move(job));
            return ack(msg.client_id);
        }
        case MessageType::Claim: {
            // Optional targeted claim: fields["job_id"] names one job;
            // without it the oldest queued job (map order) is claimed.
            // OSP-COMPUTE-02: allowlisted calculations only. A job whose
            // payload fails validate_worker_calc is never leased: a
            // targeted claim is denied immediately, an untargeted claim
            // skips it (recording the denial) and tries the next job.
            const auto want = msg.fields.find("job_id");
            const bool targeted =
                want != msg.fields.end() && !want->second.empty();
            bool saw_policy_denied = false;
            std::string denied_detail;
            bool saw_payload_missing = false;
            std::string missing_id;
            // OSP-COMPUTE-07: own assigned chunks first, then unassigned jobs,
            // then other runners' queued chunks (work stealing).
            for (int pass = 0; pass < 3; ++pass) {
            if (targeted && pass > 0) break;
            for (auto& [id, job] : jobs_) {
                if (targeted && id != want->second) continue;
                if (!targeted) {
                    const std::string& as = job.assigned_worker;
                    if (pass == 0 && as != msg.client_id) continue;
                    if (pass == 1 && !as.empty()) continue;
                    if (pass == 2) {
                        if (as.empty() || as == msg.client_id) continue;
                        const auto now_c = std::chrono::steady_clock::now();
                        const auto owner = clients_.find(as);
                        const bool owner_quiet = owner == clients_.end() ||
                                                 now_c - owner->second.last_seen > std::chrono::seconds(30);
                        if (!owner_quiet && now_c - job.submitted < cfg_.steal_after) continue;
                    }
                }
                if (job.state == TrackedState::WaitingPayload) {
                    job.request = vault_.get(job.payload_ref);
                    if (!job.request) {
                        // Payload not in the vault: explicit, never guessed.
                        // The job stays waiting so the client can repair the
                        // payload and retry the claim.
                        if (targeted)
                            return reject(msg.client_id,
                                          RejectReason::PayloadMissing,
                                          "payload ref not found for job " +
                                              id);
                        saw_payload_missing = true;
                        missing_id = id;
                        continue;  // untargeted: skip, try the next job
                    }
                    job.state = TrackedState::Queued;
                }
                if (job.state != TrackedState::Queued) continue;
                if (job.request) {
                    const auto policy = validate_worker_calc(*job.request);
                    if (!policy.empty()) {
                        job.detail = "policy-denied: " + policy.front().field +
                                     ": " + policy.front().message +
                                     " - worker must not execute";
                        if (targeted)
                            return reject(msg.client_id,
                                          RejectReason::PolicyDenied,
                                          "job " + id + " is not allowlisted: " +
                                              policy.front().field + ": " +
                                              policy.front().message);
                        saw_policy_denied = true;
                        denied_detail = job.detail;
                        continue;
                    }
                }
                // OSP-COMPUTE-08: an untargeted claim only takes work the
                // runner can execute, after the policy check (a PySCF part never goes to a runner
                // that only has tblite, and vice versa).
                if (!targeted && job.request) {
                    const auto me = clients_.find(msg.client_id);
                    const std::string eng(to_string(job.request->engine));
                    if (me != clients_.end() && !runner_can_run_engine(me->second.caps, eng)) continue;
                    // OSP-COMPUTE-09: not again on a runner that failed it,
                    // and not on a runner quarantined for this engine.
                    if (std::find(job.failed_on.begin(), job.failed_on.end(), msg.client_id) !=
                        job.failed_on.end())
                        continue;
                    if (quarantined_locked(msg.client_id, eng)) continue;
                }
                JobLease lease;
                lease.job_id = job.job_id;
                lease.lease_id = "lsn-" + std::to_string(++lease_counter_);
                lease.worker_id = msg.client_id;
                lease.expires = std::chrono::steady_clock::now() +
                                cfg_.lease_duration;
                job.lease = lease;
                job.last_worker = msg.client_id;
                job.state = TrackedState::Leased;
                job.claimed_at = std::chrono::steady_clock::now();
                if (pass == 2)
                    job.detail = "rebalanced: " + msg.client_id + " took it over from " + job.assigned_worker;
                ++job.claim_count;
                WorkerMessage r = ack(msg.client_id);
                r.fields["job_id"] = job.job_id;
                r.fields["payload_ref"] = job.payload_ref;
                r.fields["lease_id"] = lease.lease_id;
                r.fields["lease_ms"] = std::to_string(cfg_.lease_duration.count());
                r.fields["claim_count"] = std::to_string(job.claim_count);
                // OSP-UI-02: ship the allowlisted request to remote workers
                // only when the coordinator opted in.
                if (cfg_.payload_transfer && job.request)
                    r.fields["payload"] = encode_calc_request(*job.request);
                return r;
            }
            }
            if (targeted)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job to claim: " + want->second);
            if (saw_policy_denied) {
                WorkerMessage r =
                    reject(msg.client_id, RejectReason::PolicyDenied,
                           "no allowlisted job available: " + denied_detail);
                return r;
            }
            if (saw_payload_missing)
                return reject(msg.client_id, RejectReason::PayloadMissing,
                              "payload ref not found for job " + missing_id);
            WorkerMessage r = ack(msg.client_id);
            r.fields["job_id"] = "";  // nothing available
            return r;
        }
        case MessageType::Renew: {
            const auto it_id = msg.fields.find("job_id");
            const auto it_ls = msg.fields.find("lease_id");
            if (it_id == msg.fields.end() || it_ls == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "renew requires job_id and lease_id");
            TrackedJob* job = find_locked(it_id->second);
            if (!job)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job: " + it_id->second);
            if (!job->lease)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "job is not currently leased");
            if (job->lease->lease_id != it_ls->second)
                return reject(msg.client_id, RejectReason::LeaseMismatch,
                              "lease id does not match the current lease");
            job->lease->expires = std::chrono::steady_clock::now() +
                                  cfg_.lease_duration;
            WorkerMessage r = ack(msg.client_id);
            r.fields["lease_ms"] =
                std::to_string(cfg_.lease_duration.count());
            return r;
        }
        case MessageType::Cancel: {
            const auto it_id = msg.fields.find("job_id");
            if (it_id == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "cancel requires job_id");
            TrackedJob* job = find_locked(it_id->second);
            if (!job)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job: " + it_id->second);
            if (job->state == TrackedState::Done)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "job already finished - cancellation too late");
            if (job->state == TrackedState::Expired)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "job already hit its per-job deadline");
            job->state = TrackedState::Cancelled;
            job->finished = std::chrono::steady_clock::now();
            job->lease.reset();
            job->detail = "cancelled by client";
            return ack(msg.client_id);
        }
        case MessageType::Status: {
            const auto it_id = msg.fields.find("job_id");
            if (it_id == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "status requires job_id");
            TrackedJob* job = find_locked(it_id->second);
            if (!job) {
                // OSP-COMPUTE-07: a divided batch reports its parts together.
                const auto bt = batches_.find(it_id->second);
                if (bt == batches_.end())
                    return reject(msg.client_id, RejectReason::UnknownJob,
                                  "no such job: " + it_id->second);
                WorkerMessage r = ack(msg.client_id);
                int done = 0, running = 0, failed = 0;
                std::string energies;
                std::map<std::string, int> by_runner;
                for (const auto& pid : bt->second.parts) {
                    const TrackedJob* p = find_locked(pid);
                    if (!p) continue;
                    if (p->state == TrackedState::Leased) ++running;
                    if (p->state != TrackedState::Done) continue;
                    ++done;
                    by_runner[p->last_worker] += p->item_count;
                    if (!p->result || p->result->status != CalcStatus::Completed) {
                        ++failed;
                        continue;
                    }
                    for (const auto& en : p->result->energies) {
                        if (!energies.empty()) energies += ", ";
                        std::ostringstream os;
                        os.setf(std::ios::fixed);
                        os.precision(2);
                        if (en.energy_kj_per_mol.known()) os << *en.energy_kj_per_mol.value << " kJ/mol";
                        else os << "unknown";
                        energies += en.species_id + "=" + os.str();
                    }
                }
                const int parts = static_cast<int>(bt->second.parts.size());
                r.fields["state"] = done == parts ? "done" : running > 0 || done > 0 ? "running" : "queued";
                r.fields["batch_parts"] = std::to_string(parts);
                r.fields["batch_done"] = std::to_string(done);
                r.fields["batch_failed"] = std::to_string(failed);
                r.fields["batch_items"] = std::to_string(bt->second.items);
                r.fields["batch_plan"] = bt->second.plan;
                {
                    std::string ids;
                    for (const auto& pid : bt->second.parts) ids += (ids.empty() ? "" : ",") + pid;
                    r.fields["batch_part_ids"] = ids;   // OSP-COMPUTE-09
                }
                std::string ran;
                for (const auto& [w, k] : by_runner) ran += (ran.empty() ? "" : ", ") + w + ":" + std::to_string(k);
                r.fields["batch_ran"] = ran;
                if (!energies.empty()) r.fields["result_energies"] = energies;
                r.fields["detail"] = "batch of " + std::to_string(parts) + " parts, " + std::to_string(done) + " done";
                return r;
            }
            WorkerMessage r = ack(msg.client_id);
            switch (job->state) {
                case TrackedState::WaitingPayload: r.fields["state"] = "waiting-payload"; break;
                case TrackedState::Queued:         r.fields["state"] = "queued"; break;
                case TrackedState::Leased:         r.fields["state"] = "leased"; break;
                case TrackedState::Done:           r.fields["state"] = "done"; break;
                case TrackedState::Cancelled:      r.fields["state"] = "cancelled"; break;
                case TrackedState::Expired:        r.fields["state"] = "expired"; break;
            }
            r.fields["Detail"] = job->detail;
            r.fields["detail"] = job->detail;
            r.fields["claim_count"] = std::to_string(job->claim_count);
            if (!job->last_worker.empty()) r.fields["worker"] = job->last_worker;   // OSP-COMPUTE-09
            if (job->result) {
                r.fields["result_status"] = to_string(job->result->status);
                // OSP-ENGINE-01: energies and engine detail for remote callers.
                std::string energies;
                for (const auto& en : job->result->energies) {
                    if (!energies.empty()) energies += ", ";
                    energies += en.species_id + "=";
                    if (en.energy_kj_per_mol.known()) {
                        std::ostringstream os;
                        os.setf(std::ios::fixed);
                        os.precision(2);
                        os << *en.energy_kj_per_mol.value;
                        energies += os.str() + " kJ/mol";
                    } else {
                        energies += "unknown";
                    }
                }
                if (!energies.empty()) r.fields["result_energies"] = energies;
                if (!job->result->engine_version.empty())
                    r.fields["result_engine"] = std::string(to_string(job->result->engine)) +
                                                " " + job->result->engine_version;
                if (!job->result->detail.empty())
                    r.fields["result_detail"] = job->result->detail;
                // OSP-COMPUTE-09: the full result (per-species properties).
                if (job->result->engine == EngineKind::XtbProps ||
                    job->result->engine == EngineKind::PyscfProps)
                    r.fields["result_codec"] = calc_to_str(*job->result);
            }
            return r;
        }
        case MessageType::Result: {
            const auto it_id = msg.fields.find("job_id");
            const auto it_ls = msg.fields.find("lease_id");
            if (it_id == msg.fields.end() || it_ls == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "result requires job_id and lease_id");
            if (!msg.result)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "result message carries no result payload");
            TrackedJob* job = find_locked(it_id->second);
            if (!job)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job: " + it_id->second);
            if (job->state == TrackedState::Cancelled)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "job was cancelled - result not accepted");
            if (job->state == TrackedState::Expired)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "job hit its per-job deadline - result not "
                              "accepted, value stays unknown");
            // A second result on a finished (Done) job must not overwrite
            // the first accepted result: require a live lease.
            if (!job->lease)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "no live lease - requeue happened, submit "
                              "again after re-claim");
            if (job->lease->lease_id != it_ls->second)
                return reject(msg.client_id, RejectReason::LeaseMismatch,
                              "stale lease id cannot submit a result");
            // Result validation: the payload must echo the job's request
            // (id + engine) and pass the trust gate (no unknown or
            // non-converged energies in a Completed payload).
            const CalcResult& res = *msg.result;
            // OSP-COMPUTE-09: an xtbprops result carries properties for
            // exactly the species it was asked about, each a bounded JSON object.
            if (job->request &&
                (job->request->engine == EngineKind::XtbProps ||
                 job->request->engine == EngineKind::PyscfProps) &&
                res.status == CalcStatus::Completed) {
                std::set<std::string> want(job->request->species_ids.begin(), job->request->species_ids.end());
                std::set<std::string> got;
                for (const auto& en : res.energies) {
                    if (en.properties.empty() || en.properties.front() != '{' ||
                        en.properties.size() > kWorkerMaxPropertiesBytes)
                        return reject(msg.client_id, RejectReason::MalformedMessage,
                                      "structure result without valid properties - not accepted");
                    got.insert(en.species_id);
                }
                if (got != want)
                    return reject(msg.client_id, RejectReason::MalformedMessage,
                                  "structure result does not cover the requested species - not accepted");
            }
            if (res.energies.size() > kWorkerMaxEnergies)
                return reject(msg.client_id,
                              RejectReason::ResourceExhausted,
                              "result carries too many energies - not accepted");
            if (!job->request || res.request_id != job->request->request_id ||
                res.engine != job->request->engine) {
                return reject(msg.client_id,
                              RejectReason::ResultValidationFailed,
                              "result did not echo the job's request_id/"
                              "engine - not accepted");
            }
            if (res.status == CalcStatus::Completed) {
                for (const auto& en : res.energies) {
                    if (!en.energy_kj_per_mol.known() ||
                        en.convergence != "scf-converged") {
                        return reject(msg.client_id,
                                      RejectReason::ResultValidationFailed,
                                      "completed result carries unknown or "
                                      "non-converged energies - not accepted");
                    }
                }
            }
            // OSP-COMPUTE-09: per-engine health of this runner, and a failed
            // job goes to a different runner while attempts remain.
            {
                const std::string eng =
                    job->request ? std::string(to_string(job->request->engine)) : std::string("unknown");
                PoolStat& hs = pool_stats_[msg.client_id][eng];
                const bool good = res.status == CalcStatus::Completed;
                hs.recent.push_back(good);
                if (hs.recent.size() > 10) hs.recent.erase(hs.recent.begin());
                if (!good) hs.last_failure = std::chrono::steady_clock::now();
                if (!good) {
                    if (std::find(job->failed_on.begin(), job->failed_on.end(), msg.client_id) ==
                        job->failed_on.end())
                        job->failed_on.push_back(msg.client_id);
                    // Only when some other active runner could still take it.
                    bool other = false;
                    const auto now_r = std::chrono::steady_clock::now();
                    for (const auto& [cid, rec] : clients_) {
                        if (rec.role != "worker" || now_r - rec.last_seen > std::chrono::seconds(30)) continue;
                        if (std::find(job->failed_on.begin(), job->failed_on.end(), cid) != job->failed_on.end())
                            continue;
                        if (!runner_can_run_engine(rec.caps, eng) || quarantined_locked(cid, eng)) continue;
                        other = true;
                        break;
                    }
                    if (other && static_cast<int>(job->failed_on.size()) < std::max(1, cfg_.max_attempts)) {
                        job->state = TrackedState::Queued;
                        job->lease.reset();
                        job->assigned_worker.clear();
                        job->detail = "failed on " + msg.client_id + " (" + res.detail.substr(0, 200) +
                                      "); retrying on another runner";
                        return ack(msg.client_id);
                    }
                }
            }
            job->result = res;
            job->state = TrackedState::Done;
            job->finished = std::chrono::steady_clock::now();
            job->detail = "result accepted after lease + validation checks";
            job->lease.reset();
            // OSP-COMPUTE-07: measured speed (claim -> result, per species).
            if (res.status == CalcStatus::Completed &&
                job->claimed_at != std::chrono::steady_clock::time_point{}) {
                const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                                                  job->claimed_at)
                                        .count();
                const int items = std::max(1, job->request ? static_cast<int>(job->request->species_ids.size())
                                                            : job->item_count);
                const std::string eng =
                    job->request ? std::string(to_string(job->request->engine)) : std::string("unknown");
                PoolStat& ps = pool_stats_[msg.client_id][eng];
                const double per_item = std::max(1e-3, secs / items);
                ps.ewma_seconds_per_item =
                    ps.ewma_seconds_per_item == 0.0 ? per_item : 0.7 * ps.ewma_seconds_per_item + 0.3 * per_item;
                ps.items_done += items;
            }
            return ack(msg.client_id);
        }
        case MessageType::Clients: {
            WorkerMessage r = ack(msg.client_id);
            r.fields["service"] = cfg_.service_name;
            std::chrono::seconds window{60};
            const auto it_w = msg.fields.find("window_s");
            if (it_w != msg.fields.end()) {
                try {
                    const long long w = std::stoll(it_w->second);
                    if (w >= 1 && w <= 86400) window = std::chrono::seconds(w);
                } catch (const std::exception&) {
                }
            }
            std::size_t jn = 0;
            for (const auto& [id, job] : jobs_) {
                if (jn >= 200) break;  // bounded overview
                std::string state;
                switch (job.state) {
                    case TrackedState::WaitingPayload: state = "waiting-payload"; break;
                    case TrackedState::Queued: state = "queued"; break;
                    case TrackedState::Leased: state = "leased"; break;
                    case TrackedState::Done: state = "done"; break;
                    case TrackedState::Cancelled: state = "cancelled"; break;
                    case TrackedState::Expired: state = "expired"; break;
                }
                std::string worker = job.lease ? job.lease->worker_id : job.last_worker;
                std::string rstatus, rtext;
                if (job.result) {
                    rstatus = std::string(to_string(job.result->status));
                    for (const auto& en : job.result->energies) {
                        if (!rtext.empty()) rtext += ", ";
                        rtext += en.species_id + "=";
                        if (en.energy_kj_per_mol.known()) {
                            std::ostringstream os;
                            os.setf(std::ios::fixed);
                            os.precision(1);
                            os << *en.energy_kj_per_mol.value;
                            rtext += os.str() + " kJ/mol";
                        } else {
                            rtext += "unknown";
                        }
                    }
                }
                for (std::string* f : {&worker, &rstatus, &rtext})
                    for (char& ch : *f)
                        if (ch == '\t') ch = ' ';
                r.fields["job." + std::to_string(jn++)] =
                    id + '\t' + state + '\t' + worker + '\t' + rstatus + '\t' + rtext;
            }
            r.fields["jobs"] = std::to_string(jn);
            const std::vector<ConnectedClient> roster = roster_locked(window);
            r.fields["count"] = std::to_string(roster.size());
            for (std::size_t i = 0; i < roster.size(); ++i) {
                const ConnectedClient& c = roster[i];
                r.fields["client." + std::to_string(i)] =
                    c.client_id + '\t' + c.peer + '\t' + c.role + '\t' +
                    std::to_string(c.seconds_since_seen) + '\t' +
                    std::to_string(c.messages) + '\t' +
                    std::to_string(c.active_leases) + '\t' +
                    std::to_string(c.results_submitted) + '\t' + c.capabilities;
            }
            {
                const auto now = std::chrono::steady_clock::now();
                std::size_t pn = 0;
                for (const auto& [nonce, pr] : pair_requests_) {
                    if (pr.state != PairRequest::State::Pending) continue;
                    r.fields["pending." + std::to_string(pn++)] =
                        pr.code + '\t' + pr.runner_id + '\t' + pr.address + '\t' + pr.caps + '\t' +
                        std::to_string(std::chrono::duration_cast<std::chrono::seconds>(now - pr.created).count());
                }
                r.fields["pending"] = std::to_string(pn);
                r.fields["paired"] = std::to_string(credentials_.size());
                for (std::size_t i = 0; i < credentials_.size(); ++i)
                    r.fields["paired." + std::to_string(i)] =
                        credentials_[i].runner_id + '\t' + std::to_string(credentials_[i].created_epoch);
            }
            {
                const auto members = pool_locked({});
                r.fields["pool"] = std::to_string(members.size());
                for (std::size_t i = 0; i < members.size(); ++i) {
                    const PoolMember& m = members[i];
                    std::ostringstream os;
                    os.setf(std::ios::fixed);
                    os.precision(3);
                    os << m.runner_id << '\t' << m.weight << '\t' << m.weight_source << '\t' << m.slots << '\t'
                       << m.bench << '\t' << m.seconds_per_item << '\t' << m.items_done << '\t' << m.queued
                       << '\t' << m.running << '\t' << m.share_pct;
                    r.fields["pool." + std::to_string(i)] = os.str();
                }
                std::size_t bn = 0;
                for (const auto& [bid, b] : batches_) {
                    int done = 0;
                    for (const auto& pid : b.parts) {
                        const auto it = jobs_.find(pid);
                        if (it != jobs_.end() && it->second.state == TrackedState::Done) ++done;
                    }
                    r.fields["batch." + std::to_string(bn++)] = bid + '\t' + std::to_string(b.parts.size()) + '\t' +
                                                                std::to_string(done) + '\t' +
                                                                std::to_string(b.items) + '\t' + b.plan;
                }
                r.fields["batches"] = std::to_string(bn);
            }
            const std::vector<DiscoveredRunner> found = discovered_locked(window);
            r.fields["discovered"] = std::to_string(found.size());
            for (std::size_t i = 0; i < found.size(); ++i) {
                const DiscoveredRunner& d = found[i];
                r.fields["discovered." + std::to_string(i)] =
                    d.runner_id + '\t' + d.address + '\t' + d.capabilities + '\t' + d.joined +
                    '\t' + std::to_string(d.seconds_since_seen);
            }
            return r;
        }
        case MessageType::Pair:
            return handle_pair_locked(msg);
        case MessageType::PairAdmin:
            if (!master_token(msg))
                return reject(msg.client_id, RejectReason::Unauthorised,
                              "pairing administration needs the coordinator token");
            return handle_pair_admin_locked(msg);
        case MessageType::Ack:
        case MessageType::Rejected:
            return reject(msg.client_id, RejectReason::UnknownMessageType,
                          "service does not accept reply-type messages");
    }
    return reject(msg.client_id, RejectReason::UnknownMessageType,
                  "unreachable message type");
}

void WorkerService::run_until_idle() { scheduler_.wait_idle(); }

void WorkerService::note_client_locked(const WorkerMessage& msg) {
    if (msg.client_id.empty()) return;
    auto rank = [](std::string_view role) {
        if (role == "worker") return 3;
        if (role == "client") return 2;
        if (role == "monitor") return 1;
        return 0;
    };
    std::string role;
    switch (msg.type) {
        case MessageType::Claim:
        case MessageType::Renew:
        case MessageType::Result:
            role = "worker";
            break;
        case MessageType::Submit:
        case MessageType::Cancel:
        case MessageType::Status:
            role = "client";
            break;
        case MessageType::Hello: {
            // A hello may declare its intended role (e.g. a standby worker
            // heartbeat); anything else counts as a monitor.
            const auto it_role = msg.fields.find("role");
            role = (it_role != msg.fields.end() &&
                    (it_role->second == "worker" || it_role->second == "client"))
                       ? it_role->second
                       : std::string("monitor");
            break;
        }
        default:
            role = "monitor";
            break;
    }
    // Bound the roster so a flood of distinct ids cannot grow it forever:
    // drop the stalest record once the cap is reached.
    constexpr std::size_t kMaxClients = 1024;
    if (clients_.size() >= kMaxClients && !clients_.count(msg.client_id)) {
        auto oldest = clients_.begin();
        for (auto it = clients_.begin(); it != clients_.end(); ++it)
            if (it->second.last_seen < oldest->second.last_seen) oldest = it;
        clients_.erase(oldest);
    }
    ClientRecord& rec = clients_[msg.client_id];
    const auto it_peer = msg.fields.find(std::string(kWorkerPeerField));
    rec.peer = it_peer != msg.fields.end() && !it_peer->second.empty()
                   ? it_peer->second
                   : std::string("local");
    if (rank(role) > rank(rec.role)) rec.role = role;
    if (const auto it_caps = msg.fields.find(std::string(kWorkerCapsField));
        it_caps != msg.fields.end()) {
        std::string caps;
        for (char ch : it_caps->second) {
            if (caps.size() >= 768) break;
            if (static_cast<unsigned char>(ch) >= 0x20) caps.push_back(ch);
        }
        // A runner that restarted with other capabilities (new slots,
        // threads or build) gets measured afresh: its old speed no longer
        // applies, and a stale slow figure would starve it of parts forever.
        if (!rec.caps.empty() && rec.caps != caps) pool_stats_.erase(msg.client_id);
        rec.caps = std::move(caps);
    }
    rec.last_seen = std::chrono::steady_clock::now();
    ++rec.messages;
    if (msg.type == MessageType::Result) ++rec.results;
}

std::vector<ConnectedClient> WorkerService::roster_locked(
    std::chrono::seconds window) const {
    const auto now = std::chrono::steady_clock::now();
    std::vector<ConnectedClient> out;
    for (const auto& [id, rec] : clients_) {
        const auto age = std::chrono::duration_cast<std::chrono::seconds>(
            now - rec.last_seen);
        if (age > window) continue;
        ConnectedClient c;
        c.client_id = id;
        c.peer = rec.peer;
        c.role = rec.role;
        c.seconds_since_seen = age.count();
        c.messages = rec.messages;
        c.results_submitted = rec.results;
        c.capabilities = rec.caps;
        for (const auto& [job_id, job] : jobs_)
            if (job.lease && job.lease->worker_id == id && job.lease->live(now))
                ++c.active_leases;
        out.push_back(std::move(c));
    }
    std::sort(out.begin(), out.end(),
              [](const ConnectedClient& a, const ConnectedClient& b) {
                  if (a.role != b.role) return a.role > b.role;  // worker first
                  return a.client_id < b.client_id;
              });
    return out;
}

std::vector<ConnectedClient> WorkerService::connected_clients(
    std::chrono::seconds window) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return roster_locked(window);
}

void WorkerService::note_discovered(const std::string& runner_id, const std::string& address,
                                    const std::string& capabilities, const std::string& joined) {
    if (runner_id.empty()) return;
    auto clean = [](const std::string& s, std::size_t max) {
        std::string out;
        for (char ch : s) {
            if (out.size() >= max) break;
            if (static_cast<unsigned char>(ch) >= 0x20) out.push_back(ch);
        }
        return out;
    };
    std::lock_guard<std::mutex> lock(mutex_);
    constexpr std::size_t kMaxDiscovered = 512;
    const std::string id = clean(runner_id, 64);
    if (discovered_.size() >= kMaxDiscovered && !discovered_.count(id)) {
        auto oldest = discovered_.begin();
        for (auto it = discovered_.begin(); it != discovered_.end(); ++it)
            if (it->second.last_seen < oldest->second.last_seen) oldest = it;
        discovered_.erase(oldest);
    }
    DiscoveredRecord& rec = discovered_[id];
    rec.address = clean(address, 64);
    rec.caps = clean(capabilities, 768);
    rec.joined = clean(joined, 128);
    rec.last_seen = std::chrono::steady_clock::now();
}

std::vector<DiscoveredRunner> WorkerService::discovered_locked(std::chrono::seconds window) const {
    const auto now = std::chrono::steady_clock::now();
    std::vector<DiscoveredRunner> out;
    for (const auto& [id, rec] : discovered_) {
        const auto age = std::chrono::duration_cast<std::chrono::seconds>(now - rec.last_seen);
        if (age > window) continue;
        out.push_back({id, rec.address, rec.caps, rec.joined, age.count()});
    }
    return out;
}

std::vector<DiscoveredRunner> WorkerService::discovered_runners(std::chrono::seconds window) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return discovered_locked(window);
}

// ---------- runner health (OSP-COMPUTE-09) ----------

bool WorkerService::quarantined_locked(const std::string& runner, const std::string& engine) const {
    const auto r = pool_stats_.find(runner);
    if (r == pool_stats_.end()) return false;
    const auto e = r->second.find(engine);
    if (e == r->second.end()) return false;
    const auto& st = e->second;
    const int fails = static_cast<int>(std::count(st.recent.begin(), st.recent.end(), false));
    return fails >= cfg_.quarantine_failures &&
           std::chrono::steady_clock::now() - st.last_failure < cfg_.quarantine_for;
}

// ---------- retention of finished jobs (OSP-COMPUTE-09) ----------

void WorkerService::purge_finished_locked(std::size_t need_free) {
    const auto now = std::chrono::steady_clock::now();
    const std::size_t cap = cfg_.max_jobs == 0 ? kWorkerMaxJobsDefault : cfg_.max_jobs;
    auto finished = [](const TrackedJob& j) {
        return j.state == TrackedState::Done || j.state == TrackedState::Cancelled;
    };
    // A batch goes as a whole, once every part has finished.
    std::map<std::string, std::chrono::steady_clock::time_point> batch_done;
    for (const auto& [bid, b] : batches_) {
        std::chrono::steady_clock::time_point last{};
        bool all = true;
        for (const auto& pid : b.parts) {
            const auto it = jobs_.find(pid);
            if (it == jobs_.end()) continue;
            if (!finished(it->second)) { all = false; break; }
            last = std::max(last, it->second.finished);
        }
        if (all) batch_done[bid] = last;
    }
    // Candidates: (finished time, job id or batch id, is batch).
    std::vector<std::tuple<std::chrono::steady_clock::time_point, std::string, bool>> cand;
    for (const auto& [id, j] : jobs_)
        if (j.batch_id.empty() && finished(j)) cand.emplace_back(j.finished, id, false);
    for (const auto& [bid, t] : batch_done) cand.emplace_back(t, bid, true);
    std::sort(cand.begin(), cand.end());
    auto drop = [&](const std::string& id, bool batch) {
        auto drop_job = [&](const std::string& jid) {
            const auto it = jobs_.find(jid);
            if (it == jobs_.end()) return;
            if (it->second.payload_ref.rfind("pay-inline:", 0) == 0) vault_.erase(it->second.payload_ref);
            jobs_.erase(it);
        };
        if (!batch) { drop_job(id); return; }
        for (const auto& pid : batches_[id].parts) drop_job(pid);
        batches_.erase(id);
    };
    for (const auto& [t, id, batch] : cand) {
        const auto age = now - t;
        const bool expired = age > cfg_.finished_retention;
        const bool crowded = jobs_.size() + need_free > cap && age > cfg_.min_retention;
        if (!expired && !crowded) continue;
        drop(id, batch);
    }
}

// ---------- runner pool (OSP-COMPUTE-07) ----------

bool runner_can_run_engine(std::string_view caps_text, std::string_view engine) {
    const CapabilityMap caps = parse_capabilities(caps_text);
    auto listed = [](const std::string& list, std::string_view e) {
        return ("," + list + ",").find("," + std::string(e) + ",") != std::string::npos;
    };
    if (const auto it = caps.find("jobs"); it != caps.end()) return listed(it->second, engine);
    // Runners from before OSP-COMPUTE-08 execute only xtb and tblite, even
    // when they report PySCF among their engines.
    if (engine != "xtb" && engine != "tblite") return false;
    const auto it = caps.find("engines");
    return it == caps.end() || listed(it->second, engine);
}

std::vector<int> proportional_split(int n, const std::vector<double>& weights) {
    std::vector<int> out(weights.size(), 0);
    if (n <= 0 || weights.empty()) return out;
    double total = 0.0;
    for (double w : weights) total += std::max(0.0, w);
    if (total <= 0.0) {
        for (int i = 0; i < n; ++i) ++out[static_cast<std::size_t>(i) % out.size()];
        return out;
    }
    std::vector<std::pair<double, std::size_t>> rest;
    int given = 0;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        const double q = n * std::max(0.0, weights[i]) / total;
        out[i] = static_cast<int>(std::floor(q));
        given += out[i];
        rest.emplace_back(q - out[i], i);
    }
    std::stable_sort(rest.begin(), rest.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (std::size_t k = 0; given < n; ++k, ++given) ++out[rest[k % rest.size()].second];
    return out;
}

std::vector<PoolMember> WorkerService::pool_locked(const std::string& engine) const {
    const auto now = std::chrono::steady_clock::now();
    std::vector<PoolMember> out;
    for (const auto& [id, rec] : clients_) {
        if (rec.role != "worker" || now - rec.last_seen > std::chrono::seconds(30)) continue;
        const CapabilityMap caps = parse_capabilities(rec.caps);
        if (!engine.empty() && !runner_can_run_engine(rec.caps, engine)) continue;
        if (!engine.empty() && quarantined_locked(id, engine)) continue;   // OSP-COMPUTE-09
        PoolMember m;
        m.runner_id = id;
        try {
            if (caps.count("bench")) m.bench = std::stod(caps.at("bench"));
            if (caps.count("slots")) m.slots = std::max(1, std::stoi(caps.at("slots")));
        } catch (const std::exception&) {
        }
        if (m.bench <= 0.0) m.bench = 1000.0;
        // OSP-COMPUTE-08: speed is measured per engine (a PySCF item takes
        // far longer than a tblite one). Without an engine (the roster), the
        // engine this runner has done most work with.
        if (const auto ps = pool_stats_.find(id); ps != pool_stats_.end()) {
            const PoolStat* best = nullptr;
            if (!engine.empty()) {
                if (const auto pe = ps->second.find(engine); pe != ps->second.end()) best = &pe->second;
            } else {
                for (const auto& [eng, st] : ps->second)
                    if (!best || st.items_done > best->items_done) best = &st;
            }
            if (best) {
                m.seconds_per_item = best->ewma_seconds_per_item;
                m.items_done = best->items_done;
            }
        }
        for (const auto& [jid, job] : jobs_) {
            if (job.assigned_worker == id && (job.state == TrackedState::Queued ||
                                              job.state == TrackedState::WaitingPayload))
                ++m.queued;
            if (job.state == TrackedState::Leased && job.lease && job.lease->worker_id == id) ++m.running;
        }
        out.push_back(m);
    }
    // Measured items/min where available; the rest scaled from their
    // benchmark by the median measured/benchmark ratio.
    std::vector<double> ratios;
    for (auto& m : out)
        if (m.seconds_per_item > 0.0) ratios.push_back(m.slots * 60.0 / m.seconds_per_item / m.bench);
    double k = 0.0;
    if (!ratios.empty()) {
        std::sort(ratios.begin(), ratios.end());
        k = ratios[ratios.size() / 2];
    }
    double total = 0.0;
    for (auto& m : out) {
        if (m.seconds_per_item > 0.0) {
            m.weight = m.slots * 60.0 / m.seconds_per_item;
            m.weight_source = "measured";
        } else {
            m.weight = k > 0.0 ? m.bench * k : m.bench;
            m.weight_source = "benchmark";
        }
        total += m.weight;
    }
    for (auto& m : out) m.share_pct = total > 0.0 ? 100.0 * m.weight / total : 0.0;
    std::sort(out.begin(), out.end(), [](const PoolMember& a, const PoolMember& b) {
        return a.weight != b.weight ? a.weight > b.weight : a.runner_id < b.runner_id;
    });
    return out;
}

std::vector<PoolMember> WorkerService::pool(const std::string& engine) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pool_locked(engine);
}

std::vector<PoolMember> decode_pool_reply(const WorkerMessage& reply) {
    std::vector<PoolMember> out;
    const auto it = reply.fields.find("pool");
    if (reply.type != MessageType::Ack || it == reply.fields.end()) return out;
    long long n = 0;
    try {
        n = std::stoll(it->second);
    } catch (const std::exception&) {
        return out;
    }
    for (long long i = 0; i < n && i < 1024; ++i) {
        const auto e = reply.fields.find("pool." + std::to_string(i));
        if (e == reply.fields.end()) break;
        std::vector<std::string> p(1);
        for (char ch : e->second) {
            if (ch == '\t') p.emplace_back();
            else p.back().push_back(ch);
        }
        if (p.size() != 10) continue;
        PoolMember m;
        m.runner_id = p[0];
        m.weight_source = p[2];
        try {
            m.weight = std::stod(p[1]);
            m.slots = std::stoi(p[3]);
            m.bench = std::stod(p[4]);
            m.seconds_per_item = std::stod(p[5]);
            m.items_done = std::stoll(p[6]);
            m.queued = std::stoi(p[7]);
            m.running = std::stoi(p[8]);
            m.share_pct = std::stod(p[9]);
        } catch (const std::exception&) {
            continue;
        }
        out.push_back(m);
    }
    return out;
}

std::vector<BatchSummary> decode_batches_reply(const WorkerMessage& reply) {
    std::vector<BatchSummary> out;
    const auto it = reply.fields.find("batches");
    if (reply.type != MessageType::Ack || it == reply.fields.end()) return out;
    long long n = 0;
    try {
        n = std::stoll(it->second);
    } catch (const std::exception&) {
        return out;
    }
    for (long long i = 0; i < n && i < 1024; ++i) {
        const auto e = reply.fields.find("batch." + std::to_string(i));
        if (e == reply.fields.end()) break;
        std::vector<std::string> p(1);
        for (char ch : e->second) {
            if (ch == '\t') p.emplace_back();
            else p.back().push_back(ch);
        }
        if (p.size() != 5) continue;
        BatchSummary b;
        b.batch_id = p[0];
        b.plan = p[4];
        try {
            b.parts = std::stoi(p[1]);
            b.done = std::stoi(p[2]);
            b.items = std::stoi(p[3]);
        } catch (const std::exception&) {
            continue;
        }
        out.push_back(b);
    }
    return out;
}

// ---------- runner pairing (OSP-COMPUTE-06) ----------

namespace {
constexpr std::string_view kCodeAlphabet = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";  // no 0/O/1/I

std::vector<std::string> split_tabs(const std::string& s) {
    std::vector<std::string> parts(1);
    for (char ch : s) {
        if (ch == '\t') parts.emplace_back();
        else parts.back().push_back(ch);
    }
    return parts;
}
}  // namespace

std::string pairing_code(std::string_view nonce) {
    const auto h = sha256(std::string("osp-pair-v1:") + std::string(nonce));
    std::string code;
    for (int i = 0; i < 6; ++i) {
        if (i == 3) code.push_back('-');
        code.push_back(kCodeAlphabet[h[static_cast<std::size_t>(i)] % kCodeAlphabet.size()]);
    }
    return code;
}

std::string random_token(std::size_t length) {
    static constexpr std::string_view kAlnum =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::random_device rd;  // OS random source (rand_s / getrandom)
    std::uniform_int_distribution<std::size_t> pick(0, kAlnum.size() - 1);
    std::string out;
    for (std::size_t i = 0; i < length; ++i) out.push_back(kAlnum[pick(rd)]);
    return out;
}

bool WorkerService::load_credentials() {
    std::lock_guard<std::mutex> lock(mutex_);
    credentials_.clear();
    if (cfg_.credentials_path.empty()) return true;
    std::error_code ec;
    if (!std::filesystem::exists(cfg_.credentials_path, ec)) return true;
    std::ifstream f(cfg_.credentials_path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto p = split_tabs(line);
        if (p.size() != 3 || p[0].empty() || p[1].size() != 64) continue;
        Credential c;
        c.runner_id = p[0];
        c.token_sha256 = p[1];
        try {
            c.created_epoch = std::stoll(p[2]);
        } catch (const std::exception&) {
        }
        credentials_.push_back(c);
    }
    return true;
}

void WorkerService::save_credentials_locked() const {
    if (cfg_.credentials_path.empty()) return;
    const std::string tmp = cfg_.credentials_path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << "# osp-runner-credentials-v1: runner id, SHA-256 of its token, issued (epoch s)\n";
        for (const auto& c : credentials_)
            f << c.runner_id << '\t' << c.token_sha256 << '\t' << c.created_epoch << '\n';
    }
    std::error_code ec;
    std::filesystem::permissions(tmp, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace, ec);
    std::filesystem::rename(tmp, cfg_.credentials_path, ec);
    if (ec) {
        std::filesystem::copy_file(tmp, cfg_.credentials_path,
                                   std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp, ec);
    }
}

std::string WorkerService::issue_credential_locked(const std::string& runner_id) {
    credentials_.erase(std::remove_if(credentials_.begin(), credentials_.end(),
                                      [&](const Credential& c) { return c.runner_id == runner_id; }),
                       credentials_.end());
    const std::string token = random_token(40);
    credentials_.push_back({runner_id, sha256_hex(token), static_cast<long long>(std::time(nullptr))});
    save_credentials_locked();
    return token;
}

WorkerMessage WorkerService::handle_pair_locked(const WorkerMessage& msg) {
    const auto now = std::chrono::steady_clock::now();
    for (auto it = pair_requests_.begin(); it != pair_requests_.end();)
        it = now - it->second.created > cfg_.pair_request_ttl ? pair_requests_.erase(it) : std::next(it);
    const auto it_n = msg.fields.find("nonce");
    const bool nonce_ok = it_n != msg.fields.end() && it_n->second.size() >= 16 &&
                          it_n->second.size() <= 64 &&
                          std::all_of(it_n->second.begin(), it_n->second.end(), [](char c) {
                              return std::isalnum(static_cast<unsigned char>(c)) != 0;
                          });
    if (!nonce_ok || msg.client_id.empty())
        return reject(msg.client_id, RejectReason::MalformedMessage,
                      "pair needs a runner id and a 16-64 character alphanumeric nonce");
    const std::string& nonce = it_n->second;
    if (auto it = pair_requests_.find(nonce); it != pair_requests_.end()) {
        PairRequest& pr = it->second;
        if (pr.runner_id != msg.client_id)
            return reject(msg.client_id, RejectReason::Unauthorised, "this request belongs to another runner");
        if (pr.state == PairRequest::State::Rejected) {
            pair_requests_.erase(it);
            return reject(msg.client_id, RejectReason::Unauthorised, "join request rejected by the coordinator");
        }
        WorkerMessage r = ack(msg.client_id);
        r.fields["code"] = pr.code;
        if (pr.state == PairRequest::State::Approved) {
            r.fields["state"] = "approved";
            r.fields["runner_token"] = pr.token;
            pair_requests_.erase(it);
        } else {
            r.fields["state"] = "pending";
        }
        return r;
    }
    const auto it_pin = msg.fields.find("pin");
    if (it_pin != msg.fields.end() && !it_pin->second.empty()) {
        if (!pin_ || now > pin_->expires) {
            pin_.reset();
            return reject(msg.client_id, RejectReason::Unauthorised,
                          "no valid pairing PIN (create one with Add runner in the Servers tab)");
        }
        if (!constant_time_equal(it_pin->second, pin_->code)) {
            if (++pin_->attempts >= cfg_.pin_max_attempts) pin_.reset();
            return reject(msg.client_id, RejectReason::Unauthorised, "wrong pairing PIN");
        }
        pin_.reset();  // one-time
        WorkerMessage r = ack(msg.client_id);
        r.fields["state"] = "approved";
        r.fields["runner_token"] = issue_credential_locked(msg.client_id);
        return r;
    }
    if (pair_requests_.size() >= 32)
        return reject(msg.client_id, RejectReason::ResourceExhausted, "too many pending join requests");
    PairRequest pr;
    pr.runner_id = msg.client_id.substr(0, 64);
    const auto it_peer = msg.fields.find(std::string(kWorkerPeerField));
    pr.address = it_peer != msg.fields.end() && !it_peer->second.empty() ? it_peer->second : "local";
    if (const auto it_caps = msg.fields.find(std::string(kWorkerCapsField)); it_caps != msg.fields.end())
        for (char ch : it_caps->second)
            if (pr.caps.size() < 768 && static_cast<unsigned char>(ch) >= 0x20) pr.caps.push_back(ch);
    pr.code = pairing_code(nonce);
    pr.created = now;
    WorkerMessage r = ack(msg.client_id);
    r.fields["state"] = "pending";
    r.fields["code"] = pr.code;
    pair_requests_[nonce] = std::move(pr);
    return r;
}

WorkerMessage WorkerService::handle_pair_admin_locked(const WorkerMessage& msg) {
    const auto it_a = msg.fields.find("action");
    const std::string action = it_a == msg.fields.end() ? std::string() : it_a->second;
    auto field = [&](const char* k) {
        const auto it = msg.fields.find(k);
        return it == msg.fields.end() ? std::string() : it->second;
    };
    if (action == "approve" || action == "reject") {
        const std::string code = field("code");
        for (auto& [nonce, pr] : pair_requests_) {
            if (pr.code != code || pr.state != PairRequest::State::Pending) continue;
            WorkerMessage r = ack(msg.client_id);
            r.fields["runner_id"] = pr.runner_id;
            if (action == "approve") {
                pr.token = issue_credential_locked(pr.runner_id);
                pr.state = PairRequest::State::Approved;
                r.fields["state"] = "approved";
            } else {
                pr.state = PairRequest::State::Rejected;
                r.fields["state"] = "rejected";
            }
            return r;
        }
        return reject(msg.client_id, RejectReason::UnknownJob, "no pending join request with code " + code);
    }
    if (action == "pin") {
        std::random_device rd;
        std::uniform_int_distribution<int> digit(0, 9);
        Pin pin;
        for (int i = 0; i < 6; ++i) pin.code.push_back(static_cast<char>('0' + digit(rd)));
        pin.expires = std::chrono::steady_clock::now() + cfg_.pin_ttl;
        pin_ = pin;
        WorkerMessage r = ack(msg.client_id);
        r.fields["pin"] = pin.code;
        r.fields["expires_s"] = std::to_string(cfg_.pin_ttl.count());
        return r;
    }
    if (action == "revoke") {
        const std::string id = field("runner_id");
        const auto before = credentials_.size();
        credentials_.erase(std::remove_if(credentials_.begin(), credentials_.end(),
                                          [&](const Credential& c) { return c.runner_id == id; }),
                           credentials_.end());
        if (credentials_.size() == before)
            return reject(msg.client_id, RejectReason::UnknownJob, "no paired runner named " + id);
        save_credentials_locked();
        WorkerMessage r = ack(msg.client_id);
        r.fields["revoked"] = id;
        return r;
    }
    return reject(msg.client_id, RejectReason::MalformedMessage,
                  "pair-admin action must be approve, reject, pin or revoke");
}

std::vector<PendingPairing> WorkerService::pending_pairings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<PendingPairing> out;
    const auto now = std::chrono::steady_clock::now();
    for (const auto& [nonce, pr] : pair_requests_)
        if (pr.state == PairRequest::State::Pending)
            out.push_back({pr.code, pr.runner_id, pr.address, pr.caps,
                           std::chrono::duration_cast<std::chrono::seconds>(now - pr.created).count()});
    return out;
}

std::vector<PairedRunner> WorkerService::paired_runners() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<PairedRunner> out;
    for (const auto& c : credentials_) out.push_back({c.runner_id, c.created_epoch});
    return out;
}

std::vector<PendingPairing> decode_pending_reply(const WorkerMessage& reply) {
    std::vector<PendingPairing> out;
    const auto it = reply.fields.find("pending");
    if (reply.type != MessageType::Ack || it == reply.fields.end()) return out;
    long long n = 0;
    try {
        n = std::stoll(it->second);
    } catch (const std::exception&) {
        return out;
    }
    for (long long i = 0; i < n && i < 64; ++i) {
        const auto e = reply.fields.find("pending." + std::to_string(i));
        if (e == reply.fields.end()) break;
        const auto p = split_tabs(e->second);
        if (p.size() != 5) continue;
        PendingPairing pp{p[0], p[1], p[2], p[3], 0};
        try {
            pp.seconds_waiting = std::stoll(p[4]);
        } catch (const std::exception&) {
        }
        out.push_back(std::move(pp));
    }
    return out;
}

std::vector<PairedRunner> decode_paired_reply(const WorkerMessage& reply) {
    std::vector<PairedRunner> out;
    const auto it = reply.fields.find("paired");
    if (reply.type != MessageType::Ack || it == reply.fields.end()) return out;
    long long n = 0;
    try {
        n = std::stoll(it->second);
    } catch (const std::exception&) {
        return out;
    }
    for (long long i = 0; i < n && i < 1024; ++i) {
        const auto e = reply.fields.find("paired." + std::to_string(i));
        if (e == reply.fields.end()) break;
        const auto p = split_tabs(e->second);
        if (p.size() != 2) continue;
        PairedRunner pr{p[0], 0};
        try {
            pr.created_epoch = std::stoll(p[1]);
        } catch (const std::exception&) {
        }
        out.push_back(std::move(pr));
    }
    return out;
}

std::vector<DiscoveredRunner> decode_discovered_reply(const WorkerMessage& reply) {
    std::vector<DiscoveredRunner> out;
    if (reply.type != MessageType::Ack) return out;
    const auto it = reply.fields.find("discovered");
    if (it == reply.fields.end()) return out;
    long long n = 0;
    try {
        n = std::stoll(it->second);
    } catch (const std::exception&) {
        return out;
    }
    for (long long i = 0; i < n && i < 512; ++i) {
        const auto e = reply.fields.find("discovered." + std::to_string(i));
        if (e == reply.fields.end()) break;
        std::vector<std::string> parts;
        std::string cur;
        for (char ch : e->second) {
            if (ch == '\t') {
                parts.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(ch);
            }
        }
        parts.push_back(cur);
        if (parts.size() != 5) continue;
        DiscoveredRunner d{parts[0], parts[1], parts[2], parts[3], 0};
        try {
            d.seconds_since_seen = std::stoll(parts[4]);
        } catch (const std::exception&) {
        }
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<JobSummary> decode_jobs_reply(const WorkerMessage& reply) {
    std::vector<JobSummary> out;
    if (reply.type != MessageType::Ack) return out;
    const auto it = reply.fields.find("jobs");
    if (it == reply.fields.end()) return out;
    long long n = 0;
    try {
        n = std::stoll(it->second);
    } catch (const std::exception&) {
        return out;
    }
    for (long long i = 0; i < n && i < 200; ++i) {
        const auto f = reply.fields.find("job." + std::to_string(i));
        if (f == reply.fields.end()) break;
        std::vector<std::string> parts(1);
        for (char ch : f->second) {
            if (ch == '\t')
                parts.emplace_back();
            else
                parts.back().push_back(ch);
        }
        if (parts.size() != 5) continue;
        out.push_back({parts[0], parts[1], parts[2], parts[3], parts[4]});
    }
    return out;
}

std::optional<std::vector<ConnectedClient>> decode_clients_reply(
    const WorkerMessage& reply) {
    if (reply.type != MessageType::Ack) return std::nullopt;
    const auto it_count = reply.fields.find("count");
    if (it_count == reply.fields.end()) return std::nullopt;
    std::size_t count = 0;
    try {
        const long long n = std::stoll(it_count->second);
        if (n < 0 || n > 4096) return std::nullopt;
        count = static_cast<std::size_t>(n);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    std::vector<ConnectedClient> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto it = reply.fields.find("client." + std::to_string(i));
        if (it == reply.fields.end()) return std::nullopt;
        std::vector<std::string> parts;
        std::string cur;
        for (char ch : it->second) {
            if (ch == '\t') {
                parts.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(ch);
            }
        }
        parts.push_back(cur);
        // 7 fields (older coordinators) or 8 with the capability string.
        if (parts.size() != 7 && parts.size() != 8) return std::nullopt;
        ConnectedClient c;
        c.client_id = parts[0];
        c.peer = parts[1];
        c.role = parts[2];
        try {
            c.seconds_since_seen = std::stoll(parts[3]);
            c.messages = std::stoull(parts[4]);
            c.active_leases = std::stoull(parts[5]);
            c.results_submitted = std::stoull(parts[6]);
        } catch (const std::exception&) {
            return std::nullopt;
        }
        if (parts.size() == 8) c.capabilities = parts[7];
        out.push_back(std::move(c));
    }
    return out;
}

std::optional<JobLease> WorkerService::lease_for(std::string_view job_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = jobs_.find(std::string(job_id));
    if (it == jobs_.end()) return std::nullopt;
    return it->second.lease;
}

// ---------- loopback transport ----------

WorkerMessage LoopbackTransport::send(const WorkerMessage& msg) {
    const std::string wire = encode_message(msg);
    const std::string reply_wire = send_line(wire);
    auto reply = decode_message(reply_wire, kWorkerMaxReplyFields);
    if (!reply) {
        WorkerMessage bad;
        bad.type = MessageType::Rejected;
        bad.fields["reason"] = "malformed-message";
        bad.fields["Detail"] = "service reply failed to decode";
        bad.fields["detail"] = "service reply failed to decode";
        return bad;
    }
    return *reply;
}

std::string LoopbackTransport::send_line(std::string_view encoded) {
    if (encoded.size() > kWorkerMaxMessageBytes) {
        WorkerMessage bad;
        bad.type = MessageType::Rejected;
        bad.fields["reason"] =
            std::string(to_string(RejectReason::ResourceExhausted));
        bad.fields["Detail"] =
            "request line exceeds the 64 KiB bound - rejected, never "
            "truncated";
        bad.fields["detail"] =
            "request line exceeds the 64 KiB bound - rejected, never "
            "truncated";
        return encode_message(bad);
    }
    auto msg = decode_message(encoded);
    if (!msg) {
        // A line that decodes structurally but names no protocol type is
        // reported as unknown-message-type (the codec cannot tell the two
        // apart, and the explicit reason keeps the audit trail honest);
        // structurally broken lines stay malformed-message.
        const std::string head(encoded.substr(0, encoded.find('|')));
        static const std::array<std::string_view, 12> kKnown = {
            "hello", "submit", "claim", "renew", "cancel",
            "status", "result", "ack", "rejected", "clients",
            "pair", "pair-admin"};
        const bool known_type =
            std::find(kKnown.begin(), kKnown.end(), head) != kKnown.end();
        WorkerMessage bad;
        bad.type = MessageType::Rejected;
        bad.fields["reason"] = std::string(to_string(
            known_type ? RejectReason::UnknownMessageType
                       : RejectReason::MalformedMessage));
        const std::string compat_detail =
            known_type ? "wire names no protocol message type"
                       : "request line did not decode";
        bad.fields["Detail"] = compat_detail;
        bad.fields["detail"] = compat_detail;
        return encode_message(bad);
    }
    return encode_message(service_.handle(*msg));
}

// ---------- client ----------

WorkerMessage WorkerClient::base(MessageType type) const {
    WorkerMessage m;
    m.type = type;
    m.token = token_;
    m.client_id = client_id_;
    return m;
}

WorkerMessage WorkerClient::transact(WorkerMessage msg) const {
    if (send_fn_) return send_fn_(msg);
    if (transport_) return transport_->send(msg);
    WorkerMessage bad;
    bad.type = MessageType::Rejected;
    bad.fields["reason"] = std::string(to_string(RejectReason::MalformedMessage));
    bad.fields["Detail"] = "client has no transport - programming error";
    bad.fields["detail"] = "client has no transport - programming error";
    return bad;
}

bool WorkerClient::hello() {
    auto r = transact(base(MessageType::Hello));
    return r.type == MessageType::Ack;
}

WorkerMessage WorkerClient::submit(std::string job_id, std::string payload_ref,
                                   long long deadline_ms) {
    WorkerMessage m = base(MessageType::Submit);
    m.fields["job_id"] = std::move(job_id);
    m.fields["payload_ref"] = std::move(payload_ref);
    m.fields["deadline_ms"] = std::to_string(deadline_ms);
    return transact(std::move(m));
}

WorkerMessage WorkerClient::submit_inline(std::string job_id,
                                          const CalcRequest& request,
                                          long long deadline_ms) {
    WorkerMessage m = base(MessageType::Submit);
    m.fields["job_id"] = std::move(job_id);
    m.fields["payload"] = encode_calc_request(request);
    m.fields["deadline_ms"] = std::to_string(deadline_ms);
    return transact(std::move(m));
}

WorkerMessage WorkerClient::submit_divided(std::string batch_id, const CalcRequest& request,
                                           long long deadline_ms) {
    WorkerMessage m = base(MessageType::Submit);
    m.fields["job_id"] = std::move(batch_id);
    m.fields["payload"] = encode_calc_request(request);
    m.fields["deadline_ms"] = std::to_string(deadline_ms);
    m.fields["split"] = "pool";
    return transact(std::move(m));
}

WorkerMessage WorkerClient::claim() { return transact(base(MessageType::Claim)); }

WorkerMessage WorkerClient::renew(std::string job_id, std::string lease_id) {
    WorkerMessage m = base(MessageType::Renew);
    m.fields["job_id"] = std::move(job_id);
    m.fields["lease_id"] = std::move(lease_id);
    return transact(std::move(m));
}

WorkerMessage WorkerClient::submit_result(std::string job_id,
                                          std::string lease_id,
                                          const CalcResult& result) {
    WorkerMessage m = base(MessageType::Result);
    m.fields["job_id"] = std::move(job_id);
    m.fields["lease_id"] = std::move(lease_id);
    m.result = result;
    return transact(std::move(m));
}

WorkerMessage WorkerClient::cancel(std::string job_id) {
    WorkerMessage m = base(MessageType::Cancel);
    m.fields["job_id"] = std::move(job_id);
    return transact(std::move(m));
}

WorkerMessage WorkerClient::status(std::string job_id) {
    WorkerMessage m = base(MessageType::Status);
    m.fields["job_id"] = std::move(job_id);
    return transact(std::move(m));
}

std::string_view worker_protocol_provenance() noexcept {
    return "osp-worker-protocol-v1: loopback transport (no sockets opened; "
           "localhost TCP in osp/worker_net.hpp carries the same messages), "
           "token auth with constant-time compare, bounded wire (64 KiB "
           "lines, 16 fields, tracked-job cap), payload refs only on the "
           "wire (calculation payloads stay in the local vault), "
           "allowlisted calculations only (policy-denied otherwise), "
           "per-job deadline, bounded leases with renewal and "
           "requeue-on-expiry, lease-scoped verified results";
}

}  // namespace osp
