// Organic Synthesis Planner - external-computation adapter implementation
// (OSP-CALIB-04).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/external_compute.hpp"

#include <algorithm>

#include <cmath>
#include <sstream>

namespace osp {
namespace {

bool contains_token(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

bool is_ascii_alnum(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9');
}

std::string trim_copy(std::string_view v) {
    std::size_t b = 0;
    while (b < v.size() &&
           (v[b] == ' ' || v[b] == '\t' || v[b] == '\r' || v[b] == '\n'))
        ++b;
    std::size_t e = v.size();
    while (e > b &&
           (v[e - 1] == ' ' || v[e - 1] == '\t' || v[e - 1] == '\r' ||
            v[e - 1] == '\n'))
        --e;
    return std::string(v.substr(b, e - b));
}

std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            lines.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur.push_back(c);
        }
    }
    lines.push_back(cur);
    return lines;
}

// Strict double parse: trims, then requires std::stod to consume a prefix
// that ends at whitespace or a unit letter. Returns nullopt on failure.
std::optional<double> parse_double_token(std::string_view token) {
    const std::string t = trim_copy(token);
    if (t.empty()) return std::nullopt;
    try {
        std::size_t used = 0;
        const double v = std::stod(t, &used);
        // stod also accepts "nan"/"inf"; engine output must give a real number.
        if (used == 0 || !std::isfinite(v)) return std::nullopt;
        return v;
    } catch (...) {
        return std::nullopt;
    }
}

// Find `marker` in `text`, then parse the first double that appears after
// it (skipping whitespace, ':' and '=' separators).
std::optional<double> extract_double_after(
    std::string_view text, std::string_view marker) {
    const std::size_t at = text.find(marker);
    if (at == std::string_view::npos) return std::nullopt;
    std::string_view rest = text.substr(at + marker.size());
    // Skip separators before the number.
    std::size_t i = 0;
    while (i < rest.size() &&
           (rest[i] == ' ' || rest[i] == '\t' || rest[i] == ':' ||
            rest[i] == '=' || rest[i] == '('))
        ++i;
    rest = rest.substr(i);
    // Take a numeric prefix: sign, digits, '.', 'e'/'E', '+/-' after e.
    std::size_t n = 0;
    bool seen_digit = false;
    bool seen_e = false;
    for (std::size_t k = 0; k < rest.size(); ++k) {
        const char c = rest[k];
        if ((c == '+' || c == '-') && (k == 0 || seen_e)) {
            ++n;
            seen_e = false;
            continue;
        }
        if (c >= '0' && c <= '9') {
            ++n;
            seen_digit = true;
            seen_e = false;
            continue;
        }
        if (c == '.' && !seen_e) {
            ++n;
            continue;
        }
        if ((c == 'e' || c == 'E') && seen_digit && !seen_e) {
            ++n;
            seen_e = true;
            continue;
        }
        break;
    }
    if (!seen_digit || n == 0) return std::nullopt;
    return parse_double_token(rest.substr(0, n));
}

// Extract a version token after a marker, e.g. "xtb version 6.7.0" ->
// "6.7.0". Takes the first whitespace-delimited token after the marker.
std::string extract_version_after(
    std::string_view text, std::string_view marker) {
    const std::size_t at = text.find(marker);
    if (at == std::string_view::npos) return "";
    std::string_view rest = text.substr(at + marker.size());
    std::size_t i = 0;
    while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t' ||
                              rest[i] == ':' || rest[i] == '=' ||
                              rest[i] == 'v' || rest[i] == 'V'))
        ++i;
    std::size_t j = i;
    while (j < rest.size() && rest[j] != ' ' && rest[j] != '\t' &&
           rest[j] != '\r' && rest[j] != '\n')
        ++j;
    return trim_copy(rest.substr(i, j - i));
}

bool in_list(std::string_view v, const std::vector<std::string>& allowed) {
    for (const auto& a : allowed)
        if (v == a) return true;
    return false;
}

std::string join_allowed(const std::vector<std::string>& allowed) {
    std::string s;
    for (std::size_t i = 0; i < allowed.size(); ++i) {
        if (i > 0) s += ", ";
        s += allowed[i];
    }
    return s;
}

}  // namespace

// ---------- supported native energy units ----------

std::vector<std::string> supported_energy_units() {
    return {"Hartree", "kJ/mol", "kcal/mol", "eV", "J/mol"};
}

bool is_supported_energy_unit(std::string_view units) noexcept {
    return units == "Hartree" || units == "kJ/mol" || units == "kcal/mol" ||
           units == "eV" || units == "J/mol";
}

std::optional<double> convert_to_kj_per_mol(
    double value, std::string_view from_units) noexcept {
    // Documented factors (CODATA-compatible, demo precision):
    //  Hartree -> 2625.499639 kJ/mol, kcal/mol -> 4.184,
    //  eV -> 96.48533212, J/mol -> 0.001, kJ/mol -> 1.
    if (from_units == "kJ/mol") return value;
    if (from_units == "Hartree") return value * 2625.499639;
    if (from_units == "kcal/mol") return value * 4.184;
    if (from_units == "eV") return value * 96.48533212;
    if (from_units == "J/mol") return value * 0.001;
    return std::nullopt;
}

// ---------- executable allowlists ----------

std::vector<std::string> allowlisted_executables(EngineKind engine) {
    switch (engine) {
        case EngineKind::Xtb:
            return {"xtb", "xtb.exe"};
        case EngineKind::Cp2k:
            return {"cp2k", "cp2k.exe", "cp2k.ssmp", "cp2k.ssmp.exe",
                    "cp2k.psmp", "cp2k.psmp.exe"};
        case EngineKind::Psi4:
            return {"psi4", "psi4.exe"};
        case EngineKind::Tblite:
        case EngineKind::Rdkit:
        case EngineKind::Pyscf:
        case EngineKind::XtbProps:
            return {};
    }
    return {};
}

bool is_allowlisted_executable(
    EngineKind engine, std::string_view executable) noexcept {
    switch (engine) {
        case EngineKind::Xtb:
            return executable == "xtb" || executable == "xtb.exe";
        case EngineKind::Cp2k:
            return executable == "cp2k" || executable == "cp2k.exe" ||
                   executable == "cp2k.ssmp" || executable == "cp2k.ssmp.exe" ||
                   executable == "cp2k.psmp" || executable == "cp2k.psmp.exe";
        case EngineKind::Psi4:
            return executable == "psi4" || executable == "psi4.exe";
        case EngineKind::Tblite:
        case EngineKind::Rdkit:
        case EngineKind::Pyscf:
        case EngineKind::XtbProps:
            return false;
    }
    return false;
}

std::string_view external_runner_provenance() noexcept {
    return "external-runner OSP-CALIB-04: allowlisted bare executables only "
           "(xtb, cp2k/cp2k.ssmp/cp2k.psmp, psi4; tblite/rdkit library-only), "
           "argv arrays never joined through a shell, isolated scratch "
           "paths, explicit timeouts, native-unit/engine/version provenance, "
           "explicit nonconvergence; offline by default, no execution in "
           "core or tests";
}

// ---------- isolated scratch paths ----------

namespace {

bool is_shell_metachar(char c) noexcept {
    switch (c) {
        case ';': case '|': case '&': case '$': case '`': case '>':
        case '<': case '*': case '?': case '"': case '\'': case '(':
        case ')': case '!': case '#': case '~':
            return true;
        default:
            return false;
    }
}

bool path_has_bad_chars(std::string_view p) noexcept {
    for (char c : p) {
        if (c == '\0' || c == '\n' || c == '\r') return true;
        if (is_shell_metachar(c)) return true;
    }
    return false;
}

// Normalise separators to '/' and strip trailing slashes (keeping a bare
// "/" or "C:/" intact for the prefix comparison).
std::string normalise_path(std::string_view p) {
    std::string n;
    n.reserve(p.size());
    for (char c : p) n.push_back(c == '\\' ? '/' : c);
    while (n.size() > 1 && n.back() == '/') {
        // Keep "C:/" (drive root) intact: it is 3 chars.
        if (n.size() == 3 && n[1] == ':') break;
        n.pop_back();
    }
    return n;
}

std::vector<std::string> split_segments(const std::string& norm) {
    std::vector<std::string> segs;
    std::string cur;
    for (char c : norm) {
        if (c == '/') {
            segs.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    segs.push_back(cur);
    return segs;
}

}  // namespace

bool is_safe_job_key(std::string_view key) noexcept {
    if (key.empty() || key.size() > 64u) return false;
    for (char c : key) {
        if (is_ascii_alnum(c) || c == '-' || c == '_') continue;
        return false;
    }
    return true;
}

std::vector<ExternalIssue> validate_job_key(std::string_view key) {
    std::vector<ExternalIssue> issues;
    if (key.empty())
        issues.push_back({"job_key", "job key must be non-empty"});
    else if (key.size() > 64u)
        issues.push_back({"job_key", "job key must be <= 64 chars"});
    else if (!is_safe_job_key(key))
        issues.push_back({"job_key",
                          "job key must use only [A-Za-z0-9-_] so the leaf "
                          "cannot escape the scratch root"});
    return issues;
}

std::string make_isolated_scratch_dir(
    std::string_view scratch_root, std::string_view job_key) {
    if (!is_safe_job_key(job_key)) return "";
    if (scratch_root.empty()) return "";
    std::string root(scratch_root);
    while (!root.empty() && (root.back() == '/' || root.back() == '\\'))
        root.pop_back();
    if (root.empty()) return "";
    return root + "/osp-ext-" + std::string(job_key);
}

std::vector<ExternalIssue> validate_scratch_path(
    std::string_view scratch_root, std::string_view scratch_dir) {
    std::vector<ExternalIssue> issues;
    if (scratch_root.empty())
        issues.push_back({"scratch_root", "scratch root must be non-empty"});
    if (scratch_dir.empty()) {
        issues.push_back({"scratch_dir", "scratch dir must be non-empty"});
        return issues;
    }
    if (!scratch_root.empty() && path_has_bad_chars(scratch_root))
        issues.push_back({"scratch_root",
                          "scratch root contains NUL/newline or shell "
                          "metacharacters"});
    if (path_has_bad_chars(scratch_dir))
        issues.push_back({"scratch_dir",
                          "scratch dir contains NUL/newline or shell "
                          "metacharacters"});
    if (!issues.empty()) return issues;

    const std::string nroot = normalise_path(scratch_root);
    const std::string ndir = normalise_path(scratch_dir);
    for (const auto& seg : split_segments(nroot)) {
        if (seg == ".." || seg == ".") {
            issues.push_back({"scratch_root",
                              "scratch root must not contain '.' or '..' "
                              "segments"});
            break;
        }
    }
    for (const auto& seg : split_segments(ndir)) {
        if (seg == ".." || seg == ".") {
            issues.push_back({"scratch_dir",
                              "scratch dir must not contain '.' or '..' "
                              "segments"});
            break;
        }
    }
    // Drive-letter sanity: a ':' may only appear as "C:" at the start.
    auto colon_ok = [](const std::string& n) {
        for (std::size_t i = 0; i < n.size(); ++i) {
            if (n[i] != ':') continue;
            if (i != 1) return false;
            if (n.size() < 3 || n[2] != '/') return false;
        }
        return true;
    };
    if (!colon_ok(nroot))
        issues.push_back({"scratch_root",
                          "drive prefix must look like 'C:/' when present"});
    if (!colon_ok(ndir))
        issues.push_back({"scratch_dir",
                          "drive prefix must look like 'C:/' when present"});
    if (!issues.empty()) return issues;

    if (ndir != nroot &&
        (ndir.size() <= nroot.size() ||
         ndir.compare(0, nroot.size(), nroot) != 0 ||
         ndir[nroot.size()] != '/')) {
        issues.push_back({"scratch_dir",
                          "scratch dir must equal the root or lie inside it "
                          "(isolated leaf required)"});
    }
    return issues;
}

// ---------- runner invocation ----------

bool invocation_has_timeout(const RunnerInvocation& inv) noexcept {
    return inv.timeout_ms > 0;
}

namespace {

bool is_safe_input_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64u) return false;
    if (name == "." || name == "..") return false;
    for (char c : name) {
        if (c == '/' || c == '\\') return false;
        if (is_ascii_alnum(c) || c == '-' || c == '_' || c == '.') continue;
        return false;
    }
    // No leading dot (hidden files) and no ".." anywhere.
    if (name.front() == '.') return false;
    if (name.find("..") != std::string_view::npos) return false;
    return true;
}

}  // namespace

std::vector<ExternalIssue> validate_invocation(const RunnerInvocation& inv) {
    std::vector<ExternalIssue> issues;
    if (!runner_capable(inv.engine)) {
        issues.push_back({"engine",
                          std::string("engine '") +
                              std::string(to_string(inv.engine)) +
                              "' is library-only and has no executable "
                              "runner"});
        return issues;
    }
    if (!is_allowlisted_executable(inv.engine, inv.executable)) {
        std::string msg = "executable '" + inv.executable +
                          "' is not allowlisted for engine '" +
                          std::string(to_string(inv.engine)) + "' (allowed: ";
        msg += join_allowed(allowlisted_executables(inv.engine));
        msg += ")";
        issues.push_back({"executable", std::move(msg)});
    }
    if (inv.argv.empty()) {
        issues.push_back({"argv", "argv array must be non-empty"});
    } else {
        if (inv.argv.size() > 32u)
            issues.push_back({"argv", "argv array must hold <= 32 entries"});
        if (inv.argv[0] != inv.executable)
            issues.push_back({"argv",
                              "argv[0] must equal the executable (array, "
                              "never a shell string)"});
        for (std::size_t i = 0; i < inv.argv.size(); ++i) {
            const auto& a = inv.argv[i];
            if (a.empty() || a.size() > 1024u) {
                issues.push_back({"argv[" + std::to_string(i) + "]",
                                  "argument must be 1..1024 chars"});
                continue;
            }
            if (a.find('\0') != std::string::npos ||
                a.find('\n') != std::string::npos ||
                a.find('\r') != std::string::npos)
                issues.push_back({"argv[" + std::to_string(i) + "]",
                                  "argument must not contain NUL/newline"});
        }
    }
    auto scratch_issues =
        validate_scratch_path(inv.scratch_root, inv.scratch_dir);
    issues.insert(issues.end(), scratch_issues.begin(), scratch_issues.end());
    if (!is_safe_input_name(inv.input_name))
        issues.push_back({"input_name",
                          "input name must be a bare filename (1..64 chars, "
                          "[A-Za-z0-9-_.], no separators, no leading dot, no "
                          "'..')"});
    if (inv.input_text.empty())
        issues.push_back({"input_text", "input text must be non-empty"});
    else if (inv.input_text.size() > (1u << 20))
        issues.push_back({"input_text",
                          "input text must be <= 1 MiB for this milestone"});
    if (inv.timeout_ms < 0 || inv.timeout_ms > kMaxRunnerTimeoutMs)
        issues.push_back({"timeout_ms",
                          "timeout must be within [0, 86400000] ms (0 == "
                          "explicit no-timeout)"});
    if (!is_supported_energy_unit(inv.expected_units))
        issues.push_back({"expected_units",
                          "expected units '" + inv.expected_units +
                              "' not in closed set (allowed: " +
                              join_allowed(supported_energy_units()) + ")"});
    if (inv.method_label.empty())
        issues.push_back({"method_label", "method label must be non-empty"});
    if (inv.request_id.empty())
        issues.push_back({"request_id", "request id must be non-empty"});
    return issues;
}

// ---------- runner result ----------

bool external_result_trustworthy(const ExternalResult& result) noexcept {
    return result.status == RunnerStatus::Completed &&
           result.convergence == ConvergenceState::Converged &&
           result.energy.known() && is_supported_energy_unit(result.units);
}

ExternalResult finalize_external_result(ExternalResult result) {
    if (result.status == RunnerStatus::Completed) {
        if (!result.energy.known() ||
            !is_supported_energy_unit(result.units)) {
            result.status = RunnerStatus::InvalidOutput;
            result.energy = TriValue<double>{};
            result.detail =
                "completed result carries unknown energy or unsupported "
                "units - downgraded (never trusted)";
            return result;
        }
        if (result.convergence != ConvergenceState::Converged) {
            result.status = RunnerStatus::InvalidOutput;
            result.energy = TriValue<double>{};
            result.detail =
                "completed result is not converged ('" +
                std::string(to_string(result.convergence)) +
                "') - downgraded, energy kept unknown";
            return result;
        }
    }
    if (result.status == RunnerStatus::Failed &&
        result.convergence == ConvergenceState::Converged) {
        // A failure must never claim convergence: repair loudly.
        result.convergence = ConvergenceState::Unknown;
        if (result.detail.empty())
            result.detail = "failure result cannot claim convergence";
    }
    if (result.status != RunnerStatus::Completed && result.energy.known()) {
        // Non-completed numbers (failed, timeout, unavailable, invalid)
        // are never trusted downstream.
        result.energy = TriValue<double>{};
        if (result.detail.empty())
            result.detail = "non-completed result: energy kept unknown";
        else
            result.detail += " (energy kept unknown)";
    }
    return result;
}

CalcResult to_calc_result(
    const ExternalResult& result, std::string_view species_id) {
    CalcResult out;
    out.request_id = result.request_id;
    out.engine = result.engine;
    out.engine_version = result.engine_version;
    out.wall_seconds = result.wall_seconds;
    out.status = to_calc_status(result.status);
    if (!external_result_trustworthy(result)) {
        out.detail = result.detail.empty()
                         ? "external result not trustworthy - no number "
                           "converted"
                         : result.detail + " (no number converted)";
        return out;
    }
    const auto kj = convert_to_kj_per_mol(*result.energy.value, result.units);
    if (!kj) {
        out.status = CalcStatus::InvalidOutput;
        out.detail = "unsupported native units '" + result.units + "'";
        return out;
    }
    CalcEnergy e;
    e.species_id = std::string(species_id);
    std::string src = "engine:" + std::string(to_string(result.engine));
    src += "@";
    src += result.engine_version.empty() ? "unknown-version"
                                         : result.engine_version;
    src += " converted:" + result.units + "->kJ/mol";
    e.energy_kj_per_mol = TriValue<double>{*kj, std::move(src)};
    e.convergence = "scf-converged";
    out.energies.push_back(std::move(e));
    out.detail = result.detail;
    return out;
}

ExternalResult run_external(
    const RunnerInvocation& inv, const ExternalRunner& runner) {
    const auto issues = validate_invocation(inv);
    if (!issues.empty()) {
        ExternalResult r;
        r.request_id = inv.request_id;
        r.engine = inv.engine;
        r.status = RunnerStatus::InvalidOutput;
        r.convergence = ConvergenceState::Unknown;
        r.units = is_supported_energy_unit(inv.expected_units)
                      ? inv.expected_units
                      : "Hartree";
        std::string d = "invalid invocation (never executed): ";
        for (std::size_t i = 0; i < issues.size(); ++i) {
            if (i > 0) d += "; ";
            d += issues[i].field + ": " + issues[i].message;
        }
        r.detail = std::move(d);
        return r;
    }
    if (!runner) {
        ExternalResult r;
        r.request_id = inv.request_id;
        r.engine = inv.engine;
        r.status = RunnerStatus::EngineUnavailable;
        r.convergence = ConvergenceState::Unknown;
        r.units = inv.expected_units;
        r.detail =
            "no external runner hook injected - offline build, no fake numbers";
        return r;
    }
    ExternalResult r = runner(inv);
    r.request_id = inv.request_id;  // always echo
    r.engine = inv.engine;
    if (r.units.empty()) r.units = inv.expected_units;
    // Timeout enforcement: a result that overruns the explicit limit is a
    // Timeout however the runner labelled it.
    if (inv.timeout_ms > 0 &&
        r.wall_seconds * 1000.0 > static_cast<double>(inv.timeout_ms)) {
        r.status = RunnerStatus::Timeout;
        r.convergence = ConvergenceState::Unknown;
        r.energy = TriValue<double>{};
        r.detail = "wall time " + std::to_string(r.wall_seconds) +
                   "s exceeded timeout " + std::to_string(inv.timeout_ms) +
                   "ms - downgraded";
        return r;
    }
    return finalize_external_result(std::move(r));
}

// ---------- XYZ geometry validation ----------

std::vector<std::string> allowlisted_xyz_elements() {
    return {"H", "C", "N", "O"};
}

bool is_allowlisted_xyz_element(std::string_view element) noexcept {
    return element == "H" || element == "C" || element == "N" ||
           element == "O";
}

std::vector<ExternalIssue> validate_xyz(std::string_view xyz, int max_atoms) {
    std::vector<ExternalIssue> issues;
    if (xyz.empty()) {
        issues.push_back({"xyz", "XYZ document must be non-empty"});
        return issues;
    }
    if (xyz.size() > (64u << 10)) {
        issues.push_back({"xyz", "XYZ document must be <= 64 KiB"});
        return issues;
    }
    const auto lines = split_lines(xyz);
    if (lines.size() < 2) {
        issues.push_back({"xyz",
                          "XYZ must hold a count line and a comment line"});
        return issues;
    }
    const std::string count_tok = trim_copy(lines[0]);
    int natoms = -1;
    try {
        std::size_t used = 0;
        natoms = std::stoi(count_tok, &used);
        if (used != count_tok.size()) natoms = -1;
    } catch (...) {
        natoms = -1;
    }
    if (max_atoms < 1) max_atoms = kMaxXyzAtomsDefault;
    if (natoms < 1 || natoms > max_atoms) {
        issues.push_back({"xyz.count",
                          "atom count must be an integer within [1, " +
                              std::to_string(max_atoms) + "] (this molecule has " +
                              (natoms < 0 ? std::string("an invalid count")
                                          : std::to_string(natoms)) +
                              ")"});
        return issues;
    }
    // Atom lines follow the comment line; a single trailing empty line is
    // fine, anything else must be an atom record.
    std::vector<std::string> atoms;
    for (std::size_t i = 2; i < lines.size(); ++i) {
        if (i == lines.size() - 1 && trim_copy(lines[i]).empty()) continue;
        if (trim_copy(lines[i]).empty()) {
            issues.push_back({"xyz.line" + std::to_string(i + 1),
                              "blank atom line"});
            continue;
        }
        atoms.push_back(lines[i]);
    }
    if (static_cast<int>(atoms.size()) != natoms) {
        issues.push_back({"xyz.count",
                          "atom count " + std::to_string(natoms) +
                              " does not match " +
                              std::to_string(atoms.size()) + " atom lines"});
    }
    for (std::size_t i = 0; i < atoms.size(); ++i) {
        const std::string& ln = atoms[i];
        std::istringstream is(ln);
        std::string el;
        std::string sx, sy, sz, extra;
        const std::string field = "xyz.atom" + std::to_string(i + 1);
        if (!(is >> el >> sx >> sy >> sz)) {
            issues.push_back({field,
                              "atom line must be '<element> <x> <y> <z>'"});
            continue;
        }
        if (is >> extra)
            issues.push_back({field, "atom line carries trailing fields"});
        if (!is_allowlisted_xyz_element(el))
            issues.push_back({field,
                              "element '" + el +
                                  "' not allowlisted (allowed: H, C, N, O)"});
        if (!parse_double_token(sx) || !parse_double_token(sy) ||
            !parse_double_token(sz))
            issues.push_back({field, "coordinates must parse as doubles"});
    }
    return issues;
}

std::string format_charge_spin(int charge, int multiplicity) {
    std::string mult = "unknown";
    switch (multiplicity) {
        case 1: mult = "singlet"; break;
        case 2: mult = "doublet"; break;
        case 3: mult = "triplet"; break;
        case 4: mult = "quartet"; break;
        case 5: mult = "quintet"; break;
        default: break;
    }
    return std::to_string(charge) + " / " + mult;
}

// ---------- typed tblite interface ----------

std::vector<std::string> tblite_allowed_methods() { return {"gfn2", "gfn1"}; }
std::vector<std::string> tblite_allowed_solvents() {
    return {"gas", "alpb(water)"};
}

namespace {

void check_charge_mult(std::vector<ExternalIssue>& issues, int charge,
                       int mult) {
    if (charge < -5 || charge > 5)
        issues.push_back({"charge", "charge must be within [-5, 5]"});
    if (mult < 1 || mult > 5)
        issues.push_back({"spin_multiplicity",
                          "spin multiplicity must be within [1, 5]"});
}

void check_ids(std::vector<ExternalIssue>& issues,
               std::string_view species_id, std::string_view request_id) {
    if (species_id.empty())
        issues.push_back({"species_id", "species id must be non-empty"});
    if (request_id.empty())
        issues.push_back({"request_id", "request id must be non-empty"});
}

SolventModel solvent_from_label(std::string_view label) {
    if (label == "alpb(water)") return SolventModel::AlpbWater;
    if (label == "cpcm(water)") return SolventModel::CpcmWater;
    if (label == "cpcm(acetonitrile)")
        return SolventModel::CpcmAcetonitrile;
    return SolventModel::Gas;
}

DispersionModel dispersion_from_label(std::string_view label) {
    if (label == "grimme-d3") return DispersionModel::GrimmeD3;
    if (label == "grimme-d4") return DispersionModel::GrimmeD4;
    return DispersionModel::None;
}

CalculationRecipe base_external_recipe(
    std::string id, std::string engine, std::string method, std::string basis,
    DispersionModel disp, SolventModel solv, int charge, int mult) {
    CalculationRecipe r;
    r.id = std::move(id);
    r.version = "1.0.0";
    r.engine = std::move(engine);
    r.family = CalcFamily::ScfSinglePoint;
    r.method = std::move(method);
    r.basis = std::move(basis);
    r.dispersion = disp;
    r.solvent = solv;
    r.charge_spin = format_charge_spin(charge, mult);
    r.conformers = ConformerTreatment::SingleStructure;
    r.thermal = ThermalCorrection::None;
    r.standard_state = (solv == SolventModel::Gas) ? StandardState::OneBarGas
                                                  : StandardState::OneMolar;
    r.convergence = "SCF 1e-8 Eh";
    r.provenance =
        "derived:typed-external-config (OSP-CALIB-04), gas/CPU-only demo";
    return r;
}

}  // namespace

std::vector<ExternalIssue> validate_tblite_config(const TbliteConfig& cfg) {
    std::vector<ExternalIssue> issues;
    if (!in_list(cfg.method, tblite_allowed_methods()))
        issues.push_back({"method",
                          "tblite method '" + cfg.method + "' not allowlisted "
                          "(allowed: " +
                              join_allowed(tblite_allowed_methods()) + ")"});
    check_charge_mult(issues, cfg.charge, cfg.spin_multiplicity);
    if (!in_list(cfg.solvent, tblite_allowed_solvents()))
        issues.push_back({"solvent",
                          "tblite solvent '" + cfg.solvent +
                              "' not allowlisted (allowed: " +
                              join_allowed(tblite_allowed_solvents()) + ")"});
    for (const auto& e : validate_xyz(cfg.xyz)) issues.push_back(e);
    check_ids(issues, cfg.species_id, cfg.request_id);
    return issues;
}

CalcRequest tblite_to_calc_request(const TbliteConfig& cfg) {
    CalcRequest q;
    q.engine = EngineKind::Tblite;
    q.method = cfg.method;
    q.charge_spin = format_charge_spin(cfg.charge, cfg.spin_multiplicity);
    q.solvent_model = cfg.solvent;
    q.species_ids = {cfg.species_id};
    q.request_id = cfg.request_id;
    return q;
}

CalculationRecipe tblite_config_recipe(const TbliteConfig& cfg) {
    // gfn2/gfn1 carry D3(BJ)-style dispersion in the Hamiltonian.
    return base_external_recipe("recipe-tblite-" + cfg.method + "-v1",
                                "tblite", cfg.method, "",
                                DispersionModel::GrimmeD3,
                                solvent_from_label(cfg.solvent), cfg.charge,
                                cfg.spin_multiplicity);
}

// ---------- typed xTB interface ----------

std::vector<std::string> xtb_allowed_methods() { return {"gfn2", "gfn1"}; }
std::vector<std::string> xtb_allowed_solvents() {
    return {"gas", "alpb(water)"};
}

std::vector<ExternalIssue> validate_xtb_config(const XtbConfig& cfg) {
    std::vector<ExternalIssue> issues;
    if (!in_list(cfg.method, xtb_allowed_methods()))
        issues.push_back({"method",
                          "xtb method '" + cfg.method + "' not allowlisted "
                          "(allowed: " + join_allowed(xtb_allowed_methods()) +
                              ")"});
    check_charge_mult(issues, cfg.charge, cfg.spin_multiplicity);
    if (!in_list(cfg.solvent, xtb_allowed_solvents()))
        issues.push_back({"solvent",
                          "xtb solvent '" + cfg.solvent + "' not allowlisted "
                          "(allowed: " + join_allowed(xtb_allowed_solvents()) +
                              ")"});
    if (cfg.max_atoms < 1 || cfg.max_atoms > kMaxXyzAtomsDrawn)
        issues.push_back({"max_atoms", "max_atoms must be within [1, " +
                                           std::to_string(kMaxXyzAtomsDrawn) + "]"});
    for (const auto& e : validate_xyz(cfg.xyz, std::clamp(cfg.max_atoms, 1, kMaxXyzAtomsDrawn)))
        issues.push_back(e);
    check_ids(issues, cfg.species_id, cfg.request_id);
    if (cfg.timeout_ms < 0 || cfg.timeout_ms > kMaxRunnerTimeoutMs)
        issues.push_back({"timeout_ms",
                          "timeout must be within [0, 86400000] ms"});
    if (cfg.scratch_root.empty())
        issues.push_back({"scratch_root", "scratch root must be non-empty"});
    return issues;
}

RunnerInvocation xtb_to_invocation(
    const XtbConfig& cfg, std::string_view job_key) {
    RunnerInvocation inv;
    inv.engine = EngineKind::Xtb;
    inv.executable = "xtb";
    inv.argv.push_back("xtb");
    inv.argv.push_back("input.xyz");
    inv.argv.push_back("--gfn");
    inv.argv.push_back(cfg.method == "gfn1" ? "1" : "2");
    if (cfg.charge != 0) {
        inv.argv.push_back("--charge");
        inv.argv.push_back(std::to_string(cfg.charge));
    }
    if (cfg.spin_multiplicity > 1) {
        inv.argv.push_back("--uhf");
        inv.argv.push_back(std::to_string(cfg.spin_multiplicity - 1));
    }
    if (cfg.solvent == "alpb(water)") {
        inv.argv.push_back("--alpb");
        inv.argv.push_back("water");
    }
    inv.scratch_root = cfg.scratch_root;
    inv.scratch_dir = make_isolated_scratch_dir(cfg.scratch_root, job_key);
    inv.input_name = "input.xyz";
    inv.input_text = cfg.xyz;
    inv.timeout_ms = cfg.timeout_ms;
    inv.expected_units = "Hartree";
    inv.method_label = cfg.method + "/" + cfg.solvent;
    inv.request_id = cfg.request_id;
    return inv;
}

CalculationRecipe xtb_config_recipe(const XtbConfig& cfg) {
    return base_external_recipe("recipe-xtb-" + cfg.method + "-v1", "xtb",
                                cfg.method, "", DispersionModel::GrimmeD3,
                                solvent_from_label(cfg.solvent), cfg.charge,
                                cfg.spin_multiplicity);
}

// ---------- typed CP2K interface ----------

std::vector<std::string> cp2k_allowed_functionals() {
    return {"B3LYP", "PBE"};
}
std::vector<std::string> cp2k_allowed_basis_sets() {
    return {"def2-SVP", "DZVP-MOLOPT-SR-GTH"};
}
std::vector<std::string> cp2k_allowed_dispersions() {
    return {"none", "grimme-d3", "grimme-d4"};
}
std::vector<std::string> cp2k_allowed_solvents() {
    return {"gas", "cpcm(water)"};
}

std::vector<ExternalIssue> validate_cp2k_config(const Cp2kConfig& cfg) {
    std::vector<ExternalIssue> issues;
    if (!in_list(cfg.functional, cp2k_allowed_functionals()))
        issues.push_back({"functional",
                          "cp2k functional '" + cfg.functional +
                              "' not allowlisted (allowed: " +
                              join_allowed(cp2k_allowed_functionals()) + ")"});
    if (!in_list(cfg.basis, cp2k_allowed_basis_sets()))
        issues.push_back({"basis",
                          "cp2k basis '" + cfg.basis + "' not allowlisted "
                          "(allowed: " +
                              join_allowed(cp2k_allowed_basis_sets()) + ")"});
    if (!in_list(cfg.dispersion, cp2k_allowed_dispersions()))
        issues.push_back({"dispersion",
                          "cp2k dispersion '" + cfg.dispersion +
                              "' not allowlisted (allowed: " +
                              join_allowed(cp2k_allowed_dispersions()) + ")"});
    if (!in_list(cfg.solvent, cp2k_allowed_solvents()))
        issues.push_back({"solvent",
                          "cp2k solvent '" + cfg.solvent + "' not allowlisted "
                          "(allowed: " +
                              join_allowed(cp2k_allowed_solvents()) + ")"});
    check_charge_mult(issues, cfg.charge, cfg.spin_multiplicity);
    for (const auto& e : validate_xyz(cfg.xyz)) issues.push_back(e);
    check_ids(issues, cfg.species_id, cfg.request_id);
    if (cfg.timeout_ms < 0 || cfg.timeout_ms > kMaxRunnerTimeoutMs)
        issues.push_back({"timeout_ms",
                          "timeout must be within [0, 86400000] ms"});
    if (cfg.scratch_root.empty())
        issues.push_back({"scratch_root", "scratch root must be non-empty"});
    return issues;
}

namespace {

// Parse validated XYZ atom lines for input-deck rendering. Returns the
// "<element> <x> <y> <z>" records in order; empty when the XYZ is invalid
// (rendering then emits a placeholder comment, never guessed coords).
std::vector<std::string> xyz_atom_records(std::string_view xyz) {
    std::vector<std::string> recs;
    if (!validate_xyz(xyz).empty()) return recs;
    const auto lines = split_lines(xyz);
    for (std::size_t i = 2; i < lines.size(); ++i) {
        if (i == lines.size() - 1 && trim_copy(lines[i]).empty()) continue;
        recs.push_back(trim_copy(lines[i]));
    }
    return recs;
}

std::vector<std::string> xyz_unique_elements(
    const std::vector<std::string>& recs) {
    std::vector<std::string> els;
    for (const auto& r : recs) {
        std::istringstream is(r);
        std::string el;
        is >> el;
        bool seen = false;
        for (const auto& e : els)
            if (e == el) seen = true;
        if (!seen) els.push_back(el);
    }
    return els;
}

}  // namespace

std::string cp2k_render_input(const Cp2kConfig& cfg) {
    std::ostringstream os;
    os << "# OSP-CALIB-04 synthetic demo CP2K input (CPU-only, ENERGY).\n";
    os << "# Functional=" << cfg.functional << " basis=" << cfg.basis
       << " dispersion=" << cfg.dispersion << " solvent=" << cfg.solvent
       << "\n";
    os << "# Illustrative deck for offline validation only; not a production "
          "recipe.\n";
    os << "&GLOBAL\n  PROJECT osp-demo\n  RUN_TYPE ENERGY\n  PRINT_LEVEL LOW\n"
          "&END GLOBAL\n";
    os << "&FORCE_EVAL\n  METHOD Quickstep\n";
    os << "  &DFT\n    BASIS_SET_FILE_NAME BASIS_SET\n";
    os << "    POTENTIAL_FILE_NAME POTENTIAL\n";
    os << "    CHARGE " << cfg.charge << "\n";
    os << "    MULTIPLICITY " << cfg.spin_multiplicity << "\n";
    os << "    &QS\n      METHOD GPW\n      EXTRAPOLATION USE_GUESS\n    "
          "&END QS\n";
    os << "    &SCF\n      MAX_SCF 50\n      EPS_SCF 1.0E-6\n";
    os << "      SCF_GUESS ATOMIC\n    &END SCF\n";
    os << "    &XC\n      &XC_FUNCTIONAL " << cfg.functional << "\n";
    os << "      &END XC_FUNCTIONAL\n";
    if (cfg.dispersion == "grimme-d3")
        os << "      &VDW_POTENTIAL\n        POTENTIAL_TYPE PAIR_POTENTIAL\n"
              "        &PAIR_POTENTIAL\n          TYPE DFTD3\n"
              "        &END PAIR_POTENTIAL\n      &END VDW_POTENTIAL\n";
    else if (cfg.dispersion == "grimme-d4")
        os << "      &VDW_POTENTIAL\n        POTENTIAL_TYPE PAIR_POTENTIAL\n"
              "        &PAIR_POTENTIAL\n          TYPE DFTD4\n"
              "        &END PAIR_POTENTIAL\n      &END VDW_POTENTIAL\n";
    os << "    &END XC\n";
    if (cfg.solvent == "cpcm(water)")
        os << "    &SCCS ON\n    &END SCCS\n";
    os << "  &END DFT\n";
    os << "  &SUBSYS\n";
    os << "    &CELL\n      ABC 12.0 12.0 12.0\n    &END CELL\n";
    os << "    &COORD\n";
    const auto recs = xyz_atom_records(cfg.xyz);
    if (recs.empty()) {
        os << "      # no valid XYZ records (config invalid; deck not "
              "runnable)\n";
    } else {
        for (const auto& r : recs) os << "      " << r << "\n";
    }
    os << "    &END COORD\n";
    for (const auto& el : xyz_unique_elements(recs)) {
        os << "    &KIND " << el << "\n      BASIS_SET " << cfg.basis << "\n";
        os << "      POTENTIAL GTH-" << cfg.functional << "\n    &END KIND\n";
    }
    os << "  &END SUBSYS\n&END FORCE_EVAL\n";
    return os.str();
}

RunnerInvocation cp2k_to_invocation(
    const Cp2kConfig& cfg, std::string_view job_key) {
    RunnerInvocation inv;
    inv.engine = EngineKind::Cp2k;
    inv.executable = "cp2k";
    inv.argv = {"cp2k", "-i", "cp2k.inp", "-o", "cp2k.out"};
    inv.scratch_root = cfg.scratch_root;
    inv.scratch_dir = make_isolated_scratch_dir(cfg.scratch_root, job_key);
    inv.input_name = "cp2k.inp";
    inv.input_text = cp2k_render_input(cfg);
    inv.timeout_ms = cfg.timeout_ms;
    inv.expected_units = "Hartree";
    inv.method_label =
        cfg.functional + "/" + cfg.basis + "/" + cfg.dispersion;
    inv.request_id = cfg.request_id;
    return inv;
}

CalculationRecipe cp2k_config_recipe(const Cp2kConfig& cfg) {
    return base_external_recipe("recipe-cp2k-" + cfg.functional + "-v1",
                                "cp2k", cfg.functional, cfg.basis,
                                dispersion_from_label(cfg.dispersion),
                                solvent_from_label(cfg.solvent), cfg.charge,
                                cfg.spin_multiplicity);
}

// ---------- typed Psi4 reference interface ----------

std::vector<std::string> psi4_allowed_methods() {
    return {"scf", "b3lyp", "mp2"};
}
std::vector<std::string> psi4_allowed_basis_sets() {
    return {"sto-3g", "cc-pvdz", "def2-svp"};
}

std::vector<ExternalIssue> validate_psi4_config(const Psi4Config& cfg) {
    std::vector<ExternalIssue> issues;
    if (!in_list(cfg.method, psi4_allowed_methods()))
        issues.push_back({"method",
                          "psi4 method '" + cfg.method + "' not allowlisted "
                          "(allowed: " +
                              join_allowed(psi4_allowed_methods()) + ")"});
    if (!in_list(cfg.basis, psi4_allowed_basis_sets()))
        issues.push_back({"basis",
                          "psi4 basis '" + cfg.basis + "' not allowlisted "
                          "(allowed: " +
                              join_allowed(psi4_allowed_basis_sets()) + ")"});
    check_charge_mult(issues, cfg.charge, cfg.spin_multiplicity);
    for (const auto& e : validate_xyz(cfg.xyz)) issues.push_back(e);
    check_ids(issues, cfg.species_id, cfg.request_id);
    if (cfg.timeout_ms < 0 || cfg.timeout_ms > kMaxRunnerTimeoutMs)
        issues.push_back({"timeout_ms",
                          "timeout must be within [0, 86400000] ms"});
    if (cfg.scratch_root.empty())
        issues.push_back({"scratch_root", "scratch root must be non-empty"});
    return issues;
}

std::string psi4_render_input(const Psi4Config& cfg) {
    std::ostringstream os;
    os << "# OSP-CALIB-04 synthetic demo Psi4 input (gas-phase reference).\n";
    os << "# Method=" << cfg.method << " basis=" << cfg.basis << "\n";
    os << "# Illustrative deck for offline validation only; not a production "
          "recipe.\n";
    os << "molecule {\n";
    os << cfg.charge << " " << cfg.spin_multiplicity << "\n";
    const auto recs = xyz_atom_records(cfg.xyz);
    if (recs.empty()) {
        os << "# no valid XYZ records (config invalid; deck not runnable)\n";
    } else {
        for (const auto& r : recs) os << r << "\n";
    }
    os << "}\n\nset {\n  basis " << cfg.basis << "\n  scf_type pk\n";
    os << "  e_convergence 1e-8\n  d_convergence 1e-8\n}\n\nenergy('"
       << cfg.method << "')\n";
    return os.str();
}

RunnerInvocation psi4_to_invocation(
    const Psi4Config& cfg, std::string_view job_key) {
    RunnerInvocation inv;
    inv.engine = EngineKind::Psi4;
    inv.executable = "psi4";
    inv.argv = {"psi4", "input.dat", "output.dat"};
    inv.scratch_root = cfg.scratch_root;
    inv.scratch_dir = make_isolated_scratch_dir(cfg.scratch_root, job_key);
    inv.input_name = "input.dat";
    inv.input_text = psi4_render_input(cfg);
    inv.timeout_ms = cfg.timeout_ms;
    inv.expected_units = "Hartree";
    inv.method_label = cfg.method + "/" + cfg.basis + "/gas";
    inv.request_id = cfg.request_id;
    return inv;
}

CalculationRecipe psi4_config_recipe(const Psi4Config& cfg) {
    // Reference adapter: bare gas-phase single points, no dispersion claim.
    return base_external_recipe("recipe-psi4-" + cfg.method + "-v1", "psi4",
                                cfg.method, cfg.basis, DispersionModel::None,
                                SolventModel::Gas, cfg.charge,
                                cfg.spin_multiplicity);
}

// ---------- allowlisted benchmark inputs ----------

std::string benchmark_xyz_h2() {
    return "2\n"
           "H2 illustrative geometry (bond 0.74 A, not optimised)\n"
           "H 0.000000 0.000000 -0.370000\n"
           "H 0.000000 0.000000 0.370000\n";
}

std::string benchmark_xyz_h2o() {
    return "3\n"
           "H2O illustrative geometry (r=0.96 A, angle 104.5 deg, not "
           "optimised)\n"
           "O 0.000000 0.000000 0.000000\n"
           "H 0.757000 0.586000 0.000000\n"
           "H -0.757000 0.586000 0.000000\n";
}

std::string benchmark_xyz_ch4() {
    return "5\n"
           "CH4 illustrative geometry (r=1.09 A tetrahedral, not optimised)\n"
           "C 0.000000 0.000000 0.000000\n"
           "H 0.629000 0.629000 0.629000\n"
           "H 0.629000 -0.629000 -0.629000\n"
           "H -0.629000 0.629000 -0.629000\n"
           "H -0.629000 -0.629000 0.629000\n";
}

std::string_view external_benchmark_provenance() noexcept {
    return "external-benchmark-v1: allowlisted low-risk educational "
           "geometries only (H2, H2O, CH4 XYZ, H/C/N/O, illustrative "
           "coordinates, not optimised); synthetic demo inputs, never real "
           "predictions";
}

std::vector<BenchmarkCase> external_benchmark_cases() {
    const std::string prov(external_benchmark_provenance());
    const std::string h2o = benchmark_xyz_h2o();
    std::vector<BenchmarkCase> out;
    BenchmarkCase xtb;
    xtb.case_id = "bench-xtb-h2o-gfn2-v1";
    xtb.description = "xTB/gfn2 single point on illustrative H2O";
    xtb.engine = EngineKind::Xtb;
    xtb.xyz = h2o;
    xtb.charge_spin = "0 / singlet";
    xtb.method_label = "gfn2/gas";
    xtb.provenance = prov;
    out.push_back(xtb);
    BenchmarkCase tbl = xtb;
    tbl.case_id = "bench-tblite-h2o-gfn2-v1";
    tbl.description = "tblite/gfn2 single point on illustrative H2O";
    tbl.engine = EngineKind::Tblite;
    out.push_back(tbl);
    BenchmarkCase cp2k = xtb;
    cp2k.case_id = "bench-cp2k-h2o-b3lyp-v1";
    cp2k.description = "CP2K/B3LYP/def2-SVP single point on illustrative H2O";
    cp2k.engine = EngineKind::Cp2k;
    cp2k.method_label = "B3LYP/def2-SVP/none";
    out.push_back(cp2k);
    BenchmarkCase psi = xtb;
    psi.case_id = "bench-psi4-h2o-scf-v1";
    psi.description = "Psi4/scf/sto-3g reference on illustrative H2O";
    psi.engine = EngineKind::Psi4;
    psi.method_label = "scf/sto-3g/gas";
    out.push_back(psi);
    return out;
}

// ---------- captured-output fixtures and parsers ----------

std::string_view captured_output_provenance() noexcept {
    return "captured-output-fixtures-v1: illustrative synthetic engine logs "
           "shaped like xtb/tblite/cp2k/psi4 outputs for parser tests only; "
           "illustrative numbers, never real engine results";
}

std::string captured_xtb_h2o_output() {
    return "xtb version 6.7.0 (synthetic illustrative capture)\n"
           "program : xtb 6.7.0\n"
           "input   : input.xyz\n"
           "method  : gfn2, charge 0, uhf 0, gas\n"
           " :: SCF calculation ::\n"
           " SCF CONVERGED after 12 cycles\n"
           " | TOTAL ENERGY  -5.123456789012 Hartree |\n"
           " wall time 0.42 s\n";
}

std::string captured_tblite_h2o_output() {
    return "tblite version 0.4.0 (synthetic illustrative capture)\n"
           "method : gfn2, charge 0, singlet, gas\n"
           "tblite energy: -5.123456789012 Hartree\n"
           "converged: true\n";
}

std::string captured_cp2k_h2o_output() {
    return "CP2K version 2024.1 (synthetic illustrative capture)\n"
           " PROJECT osp-demo  RUN_TYPE ENERGY\n"
           " SCF RUN CONVERGED in 9 steps\n"
           " ENERGY| Total FORCE_EVAL ( QS ) energy (a.u.):  "
           "-75.123456789012\n"
           " wall time 3.10 s\n";
}

std::string captured_psi4_h2o_output() {
    return "Psi4 version 1.8.2 (synthetic illustrative capture)\n"
           " ==> Energetics <==\n"
           " SCF CONVERGED\n"
           " Final Energy:  -74.965432109876\n"
           " wall time 1.05 s\n";
}

std::string captured_xtb_nonconverged_output() {
    return "xtb version 6.7.0 (synthetic illustrative capture)\n"
           "method  : gfn2, charge 0, uhf 0, gas\n"
           " SCF NOT CONVERGED after 200 cycles\n"
           " | TOTAL ENERGY  -5.000000000000 Hartree |\n"
           " detail: illustrative non-converged number, must not be trusted\n";
}

std::string captured_tblite_nonconverged_output() {
    return "tblite version 0.4.0 (synthetic illustrative capture)\n"
           "method : gfn2, charge 0, singlet, gas\n"
           "tblite energy: -5.000000000000 Hartree\n"
           "converged: false\n";
}

std::string captured_cp2k_nonconverged_output() {
    return "CP2K version 2024.1 (synthetic illustrative capture)\n"
           " SCF RUN NOT CONVERGED in 50 steps\n"
           " ENERGY| Total FORCE_EVAL ( QS ) energy (a.u.):  "
           "-75.000000000000\n";
}

std::string captured_psi4_nonconverged_output() {
    return "Psi4 version 1.8.2 (synthetic illustrative capture)\n"
           " SCF DID NOT CONVERGE in 100 iterations\n"
           " Final Energy:  -74.000000000000\n";
}

namespace {

ExternalResult base_parsed(EngineKind engine, std::string_view request_id,
                           std::string_view stdout_text) {
    ExternalResult r;
    r.request_id = std::string(request_id);
    r.engine = engine;
    r.units = "Hartree";
    r.stdout_text = std::string(stdout_text);
    r.wall_seconds = 0.0;
    return r;
}

}  // namespace

ExternalResult parse_xtb_output(
    std::string_view stdout_text, std::string_view request_id) {
    ExternalResult r = base_parsed(EngineKind::Xtb, request_id, stdout_text);
    r.engine_version = extract_version_after(stdout_text, "xtb version");
    if (contains_token(stdout_text, "SCF NOT CONVERGED") ||
        contains_token(stdout_text, "NOT CONVERGED")) {
        r.status = RunnerStatus::Failed;
        r.convergence = ConvergenceState::NotConverged;
        r.detail = "xtb reports SCF NOT CONVERGED - energy kept unknown";
        return r;
    }
    const auto energy = extract_double_after(stdout_text, "TOTAL ENERGY");
    const bool converged = contains_token(stdout_text, "SCF CONVERGED");
    if (converged && energy) {
        r.status = RunnerStatus::Completed;
        r.convergence = ConvergenceState::Converged;
        r.energy = TriValue<double>{
            *energy, "engine:xtb captured:illustrative-fixture"};
        r.detail = "xtb total energy parsed (Hartree, illustrative)";
        return r;
    }
    r.status = RunnerStatus::InvalidOutput;
    r.convergence = ConvergenceState::Unknown;
    r.detail =
        "xtb output lacks a converged TOTAL ENERGY line - unparseable";
    return r;
}

ExternalResult parse_tblite_output(
    std::string_view stdout_text, std::string_view request_id) {
    ExternalResult r =
        base_parsed(EngineKind::Tblite, request_id, stdout_text);
    r.engine_version = extract_version_after(stdout_text, "tblite version");
    if (contains_token(stdout_text, "converged: false")) {
        r.status = RunnerStatus::Failed;
        r.convergence = ConvergenceState::NotConverged;
        r.detail = "tblite reports converged:false - energy kept unknown";
        return r;
    }
    const auto energy = extract_double_after(stdout_text, "tblite energy:");
    const bool converged = contains_token(stdout_text, "converged: true");
    if (converged && energy) {
        r.status = RunnerStatus::Completed;
        r.convergence = ConvergenceState::Converged;
        r.energy = TriValue<double>{
            *energy, "engine:tblite captured:illustrative-fixture"};
        r.detail = "tblite energy parsed (Hartree, illustrative)";
        return r;
    }
    r.status = RunnerStatus::InvalidOutput;
    r.convergence = ConvergenceState::Unknown;
    r.detail = "tblite output lacks a converged energy line - unparseable";
    return r;
}

ExternalResult parse_cp2k_output(
    std::string_view stdout_text, std::string_view request_id) {
    ExternalResult r = base_parsed(EngineKind::Cp2k, request_id, stdout_text);
    r.engine_version = extract_version_after(stdout_text, "CP2K version");
    if (contains_token(stdout_text, "SCF RUN NOT CONVERGED")) {
        r.status = RunnerStatus::Failed;
        r.convergence = ConvergenceState::NotConverged;
        r.detail =
            "cp2k reports SCF RUN NOT CONVERGED - energy kept unknown";
        return r;
    }
    const auto energy = extract_double_after(stdout_text, "energy (a.u.):");
    const bool converged =
        contains_token(stdout_text, "SCF RUN CONVERGED");
    if (converged && energy) {
        r.status = RunnerStatus::Completed;
        r.convergence = ConvergenceState::Converged;
        r.energy = TriValue<double>{
            *energy, "engine:cp2k captured:illustrative-fixture"};
        r.detail = "cp2k total energy parsed (Hartree/a.u., illustrative)";
        return r;
    }
    r.status = RunnerStatus::InvalidOutput;
    r.convergence = ConvergenceState::Unknown;
    r.detail = "cp2k output lacks a converged FORCE_EVAL energy - unparseable";
    return r;
}

ExternalResult parse_psi4_output(
    std::string_view stdout_text, std::string_view request_id) {
    ExternalResult r = base_parsed(EngineKind::Psi4, request_id, stdout_text);
    std::string v = extract_version_after(stdout_text, "Psi4 version");
    if (v.empty()) v = extract_version_after(stdout_text, "psi4 version");
    r.engine_version = v;
    if (contains_token(stdout_text, "DID NOT CONVERGE") ||
        contains_token(stdout_text, "NOT CONVERGED") ||
        contains_token(stdout_text, "did not converge")) {
        r.status = RunnerStatus::Failed;
        r.convergence = ConvergenceState::NotConverged;
        r.detail = "psi4 reports non-convergence - energy kept unknown";
        return r;
    }
    const auto energy = extract_double_after(stdout_text, "Final Energy:");
    const bool converged = contains_token(stdout_text, "SCF CONVERGED");
    if (converged && energy) {
        r.status = RunnerStatus::Completed;
        r.convergence = ConvergenceState::Converged;
        r.energy = TriValue<double>{
            *energy, "engine:psi4 captured:illustrative-fixture"};
        r.detail = "psi4 final energy parsed (Hartree, illustrative)";
        return r;
    }
    r.status = RunnerStatus::InvalidOutput;
    r.convergence = ConvergenceState::Unknown;
    r.detail = "psi4 output lacks a converged Final Energy - unparseable";
    return r;
}

}  // namespace osp
