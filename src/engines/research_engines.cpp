// Organic Synthesis Planner - research engines with editable parameters
// (OSP-ENGINE-06): PySCF and tblite.
// SPDX-License-Identifier: Apache-2.0
#include "engines/osp/research_engines.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/osp/geometry.hpp"
#include "core/osp/json_lite.hpp"
#include "engines/osp/xtb_runner.hpp"

namespace fs = std::filesystem;

namespace osp {

namespace {

constexpr double kHartreeToKj = 2625.4996394799;

const char* const kElements[] = {
    "H",  "He", "Li", "Be", "B",  "C",  "N",  "O",  "F",  "Ne", "Na", "Mg", "Al", "Si", "P",
    "S",  "Cl", "Ar", "K",  "Ca", "Sc", "Ti", "V",  "Cr", "Mn", "Fe", "Co", "Ni", "Cu", "Zn",
    "Ga", "Ge", "As", "Se", "Br", "Kr", "Rb", "Sr", "Y",  "Zr", "Nb", "Mo", "Tc", "Ru", "Rh",
    "Pd", "Ag", "Cd", "In", "Sn", "Sb", "Te", "I",  "Xe", "Cs", "Ba", "La", "Ce", "Pr", "Nd",
    "Pm", "Sm", "Eu", "Gd", "Tb", "Dy", "Ho", "Er", "Tm", "Yb", "Lu", "Hf", "Ta", "W",  "Re",
    "Os", "Ir", "Pt", "Au", "Hg", "Tl", "Pb", "Bi", "Po", "At", "Rn"};

int element_z(std::string e) {
    if (e.empty()) return 0;
    e[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(e[0])));
    for (std::size_t i = 1; i < e.size(); ++i)
        e[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(e[i])));
    for (int z = 0; z < 86; ++z)
        if (e == kElements[z]) return z + 1;
    return 0;
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream o;
    o << f.rdbuf();
    return o.str();
}

bool write_file(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
    return static_cast<bool>(f);
}

std::string env_value(const char* name) {
#ifdef _WIN32
    char* v = nullptr;
    std::size_t n = 0;
    if (_dupenv_s(&v, &n, name) != 0 || !v) return {};
    std::string s(v);
    std::free(v);
    return s;
#else
    const char* v = std::getenv(name);
    return v ? v : "";
#endif
}

std::string tail_lines(const std::string& text, std::size_t n) {
    std::size_t at = text.size();
    for (std::size_t k = 0; k < n && at > 0; ++k) {
        const std::size_t nl = text.rfind('\n', at - 1);
        if (nl == std::string::npos) return text;
        at = nl;
    }
    return text.substr(at == text.size() ? at : at + 1);
}

std::string fmt(double v, const char* f = "%.10g") {
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return buf;
}

std::optional<double> to_real(const std::string& s) {
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<long long> to_int(const std::string& s) {
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (end != s.c_str() + s.size()) return std::nullopt;
    return v;
}

bool chars_ok(const std::string& s, std::string_view extra) {
    for (unsigned char c : s)
        if (!std::isalnum(c) && extra.find(static_cast<char>(c)) == std::string_view::npos)
            return false;
    return true;
}

bool truthy(const std::string& s) { return s == "true" || s == "1" || s == "yes" || s == "on"; }

EngineParam choice(std::string key, std::string label, std::string group, std::string def,
                   std::vector<std::string> choices, std::string help) {
    EngineParam p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.group = std::move(group);
    p.type = ParamType::Choice;
    p.default_value = std::move(def);
    p.choices = std::move(choices);
    p.help = std::move(help);
    return p;
}

EngineParam number(std::string key, std::string label, std::string group, ParamType t,
                   std::string def, double lo, double hi, std::string help, bool optional = false) {
    EngineParam p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.group = std::move(group);
    p.type = t;
    p.default_value = std::move(def);
    p.min = lo;
    p.max = hi;
    p.help = std::move(help);
    p.optional = optional;
    return p;
}

EngineParam boolean(std::string key, std::string label, std::string group, bool def,
                    std::string help) {
    EngineParam p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.group = std::move(group);
    p.type = ParamType::Bool;
    p.default_value = def ? "true" : "false";
    p.help = std::move(help);
    return p;
}

EngineParam text(std::string key, std::string label, std::string group, std::string def,
                 std::string help, bool optional = false, ParamType t = ParamType::Text) {
    EngineParam p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.group = std::move(group);
    p.type = t;
    p.default_value = std::move(def);
    p.help = std::move(help);
    p.optional = optional;
    return p;
}

std::vector<std::string> solvent_names(bool with_custom) {
    std::vector<std::string> v;
    for (const auto& s : research_solvents()) v.push_back(s.first);
    if (with_custom) v.push_back("custom");
    return v;
}

std::optional<double> solvent_eps(const ParamSet& p) {
    const auto it = p.find("solvent");
    if (it == p.end()) return std::nullopt;
    if (it->second == "custom") {
        const auto e = p.find("solvent_eps");
        return e == p.end() ? std::nullopt : to_real(e->second);
    }
    for (const auto& s : research_solvents())
        if (s.first == it->second) return s.second;
    return std::nullopt;
}

std::string get(const ParamSet& p, const std::string& key) {
    const auto it = p.find(key);
    return it == p.end() ? std::string() : it->second;
}

std::atomic<unsigned> g_job_counter{0};

fs::path make_job_dir(const ResearchRunOptions& opt, const std::string& engine, std::string& err) {
    const fs::path root = opt.scratch_root.empty() ? fs::path(default_xtb_scratch_root())
                                                   : fs::path(opt.scratch_root);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = root / (engine + "-" + std::to_string(stamp % 100000000) + "-" +
                                 std::to_string(g_job_counter.fetch_add(1)));
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) err = "cannot create scratch directory " + dir.string() + ": " + ec.message();
    return dir;
}

std::optional<std::string> on_path(const std::vector<std::string>& names) {
    const std::string path = env_value("PATH");
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::size_t at = 0;
    while (at <= path.size()) {
        const std::size_t end = std::min(path.find(sep, at), path.size());
        const std::string dir = path.substr(at, end - at);
        if (!dir.empty())
            for (const auto& n : names) {
                std::error_code ec;
                const fs::path cand = fs::path(dir) / n;
                if (fs::is_regular_file(cand, ec)) return fs::absolute(cand, ec).string();
            }
        at = end + 1;
    }
    return std::nullopt;
}

struct WslSpec {
    std::string distro;
    std::string python;
};

std::optional<WslSpec> parse_wsl(const std::string& program) {
    if (program.rfind("wsl:", 0) != 0) return std::nullopt;
    const std::string rest = program.substr(4);
    const std::size_t colon = rest.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= rest.size()) return std::nullopt;
    WslSpec w{rest.substr(0, colon), rest.substr(colon + 1)};
    if (!chars_ok(w.distro, "-_.") || !chars_ok(w.python, "/-_.")) return std::nullopt;
    return w;
}

std::string wsl_executable() {
#ifdef _WIN32
    std::string root = env_value("SystemRoot");
    if (root.empty()) root = "C:\\Windows";
    return (fs::path(root) / "System32" / "wsl.exe").string();
#else
    return {};
#endif
}

// Build the process for `python runner args...`, natively or through WSL.
bool python_process(const ResearchRunOptions& opt, const std::vector<std::string>& args,
                    ProcessSpec& spec, std::string& err) {
    if (const auto w = parse_wsl(opt.program)) {
        spec.executable = wsl_executable();
        if (spec.executable.empty()) {
            err = "wsl: interpreters are only available on Windows";
            return false;
        }
        spec.argv = {"wsl.exe", "-d", w->distro, "--", w->python, to_wsl_path(opt.runner_script)};
        for (const auto& a : args) spec.argv.push_back(to_wsl_path(a));
        return true;
    }
    if (opt.program.empty()) {
        err = "no Python with PySCF configured (set OSP_PYSCF_PYTHON or choose one in the app)";
        return false;
    }
    spec.executable = opt.program;
    // Full path as argv[0]: a venv interpreter finds its environment from it.
    spec.argv = {opt.program, opt.runner_script};
    for (const auto& a : args) spec.argv.push_back(a);
    return true;
}

}  // namespace

// ---------- schema ----------

const std::vector<std::pair<std::string, double>>& research_solvents() {
    // Static dielectric constants (25 C) for PCM-type models in PySCF; the
    // names follow xtb/tblite's parametrized solvent list.
    static const std::vector<std::pair<std::string, double>> v = {
        {"water", 78.36},       {"methanol", 32.61},   {"acetonitrile", 35.69},
        {"dmso", 46.83},        {"dmf", 37.22},        {"acetone", 20.49},
        {"thf", 7.43},          {"ch2cl2", 8.93},      {"chcl3", 4.71},
        {"toluene", 2.37},      {"benzene", 2.27},     {"hexane", 1.88},
        {"ether", 4.24},        {"ethylacetate", 5.99}, {"dioxane", 2.21},
        {"octanol", 9.86},      {"nitromethane", 36.56}, {"cs2", 2.61},
        {"phenol", 12.40},      {"aniline", 6.89},     {"benzaldehyde", 18.22},
        {"furane", 2.94},       {"hexadecane", 2.04}};
    return v;
}

const ResearchEngineInfo& pyscf_engine_info() {
    static const ResearchEngineInfo info = [] {
        ResearchEngineInfo i;
        i.id = "pyscf";
        i.name = "PySCF";
        i.license = "Apache-2.0";
        i.summary = "Ab initio and DFT (HF, DFT, MP2, CCSD, CCSD(T)) with full control of method, "
                    "basis, grid, SCF and solvation";
        const ParamType I = ParamType::Integer, R = ParamType::Real;
        i.params = {
            choice("task", "Task", "General", "energy", {"energy", "optimize", "gradient"},
                   "single-point energy, geometry optimisation with geomeTRIC, or energy plus "
                   "analytic nuclear gradient"),
            choice("method", "Method", "General", "DFT", {"HF", "DFT", "MP2", "CCSD", "CCSD(T)"},
                   "electronic-structure method (MP2/CC use an HF reference)"),
            choice("reference", "Reference", "General", "auto",
                   {"auto", "restricted", "unrestricted", "restricted-open"},
                   "auto = restricted for singlets, unrestricted otherwise"),
            text("xc", "Functional", "DFT", "B3LYP",
                 "exchange-correlation functional, e.g. PBE0, wB97X-V, M06-2X, or a custom mix "
                 "such as '0.25*HF + 0.75*PBE, PBE'"),
            number("grid_level", "Grid level", "DFT", I, "3", 0, 9,
                   "integration grid size (0 coarse ... 9 very fine)"),
            choice("dispersion", "Dispersion", "DFT", "none",
                   {"none", "d3bj", "d3zero", "d3bjm", "d3zerom", "d4"},
                   "empirical dispersion correction (pyscf-dispersion)"),
            text("basis", "Basis set", "Basis", "def2-SVP",
                 "basis set name, e.g. sto-3g, 6-31G*, cc-pVTZ, def2-TZVP"),
            text("basis_overrides", "Per-element basis", "Basis", "",
                 "comma-separated Element=basis, e.g. 'O=aug-cc-pVDZ,H=cc-pVDZ'", true),
            boolean("density_fit", "Density fitting (RI)", "Basis", false,
                    "resolution-of-the-identity approximation for two-electron integrals"),
            text("auxbasis", "Auxiliary basis", "Basis", "",
                 "auxiliary basis for density fitting (empty = automatic)", true),
            number("conv_tol", "Energy convergence (Eh)", "SCF", R, "1e-9", 1e-14, 1e-3,
                   "SCF energy convergence threshold"),
            number("conv_tol_grad", "Gradient convergence", "SCF", R, "", 1e-10, 1e-2,
                   "SCF orbital-gradient threshold (empty = sqrt of the energy threshold)", true),
            number("max_cycle", "Max SCF cycles", "SCF", I, "100", 1, 2000, "SCF iteration limit"),
            choice("init_guess", "Initial guess", "SCF", "minao", {"minao", "atom", "huckel", "1e"},
                   "starting density"),
            number("level_shift", "Level shift (Eh)", "SCF", R, "0", 0, 5,
                   "virtual-orbital level shift; helps difficult convergence"),
            number("damp", "Damping", "SCF", R, "0", 0, 0.99, "Fock matrix damping factor"),
            choice("diis", "Convergence accelerator", "SCF", "cdiis",
                   {"cdiis", "adiis", "ediis", "none"}, "DIIS variant (none = plain iterations)"),
            number("diis_space", "DIIS space", "SCF", I, "8", 2, 50, "number of DIIS vectors"),
            boolean("newton", "Second-order SCF", "SCF", false,
                    "Newton (second-order) SCF solver"),
            boolean("symmetry", "Use point-group symmetry", "SCF", false,
                    "detect and use molecular symmetry"),
            boolean("mayer", "Mayer bond orders", "Analysis", false,
                    "report Mayer bond orders between atom pairs (order >= 0.05)"),
            boolean("frozen_core", "Frozen core", "Correlation", true,
                    "freeze core orbitals in MP2/CCSD"),
            choice("solvent_model", "Solvent model", "Solvation", "none",
                   {"none", "IEF-PCM", "C-PCM", "COSMO", "SS(V)PE", "ddCOSMO", "SMD"},
                   "implicit solvation applied to the mean-field (HF/DFT) part"),
            choice("solvent", "Solvent", "Solvation", "water", solvent_names(true),
                   "solvent (its dielectric constant is used unless 'custom')"),
            number("solvent_eps", "Dielectric constant", "Solvation", R, "", 1, 1000,
                   "used when the solvent is 'custom'", true),
            choice("opt_convergence", "Optimiser criteria", "Optimisation", "GAU",
                   {"GAU", "GAU_LOOSE", "GAU_TIGHT", "GAU_VERYTIGHT", "NWCHEM_LOOSE",
                    "TURBOMOLE", "INTERFRAG_TIGHT"},
                   "geomeTRIC convergence set"),
            number("opt_max_steps", "Max optimiser steps", "Optimisation", I, "100", 1, 1000,
                   "geometry optimisation step limit"),
            choice("device", "Device", "Resources", "cpu", {"cpu", "gpu", "auto"},
                   "gpu runs the SCF and gradients on an NVIDIA GPU with GPU4PySCF (CUDA); "
                   "properties and MP2/CC run on the CPU. auto uses the GPU only from "
                   "'GPU from basis size' basis functions up (smaller jobs are faster on "
                   "the CPU)"),
            number("gpu_min_basis", "GPU from basis size", "Resources", I, "150", 1, 100000,
                   "device=auto: the smallest number of basis functions run on the GPU"),
            number("threads", "Threads", "Resources", I, "4", 1, 256, "OpenMP threads"),
            number("memory_mb", "Memory (MB)", "Resources", I, "4000", 256, 1000000,
                   "PySCF max_memory"),
        };
        return i;
    }();
    return info;
}

const ResearchEngineInfo& tblite_engine_info() {
    static const ResearchEngineInfo info = [] {
        ResearchEngineInfo i;
        i.id = "tblite";
        i.name = "tblite (xTB)";
        i.license = "LGPL-3.0 (separate program)";
        i.summary = "GFN1/GFN2/IPEA1 tight binding with editable SCF settings, solvation models "
                    "(ALPB, GBSA, GBE, GB, COSMO, CPCM, PCM) and custom parametrization files";
        const ParamType I = ParamType::Integer, R = ParamType::Real;
        i.params = {
            choice("method", "Method", "General", "gfn2", {"gfn2", "gfn1", "ipea1"},
                   "xTB Hamiltonian parametrization"),
            text("param_file", "Parametrization file", "General", "",
                 "custom tblite parameter file (.toml) - overrides the method's parameters, "
                 "for tuning the Hamiltonian", true, ParamType::Path),
            number("acc", "SCF accuracy", "SCF", R, "1.0", 1e-4, 1000,
                   "convergence criterion multiplier (smaller = tighter)"),
            number("etemp", "Electronic temperature (K)", "SCF", R, "300", 0, 100000,
                   "Fermi smearing temperature"),
            number("iterations", "Max SCF iterations", "SCF", I, "250", 1, 10000, "SCF limit"),
            choice("guess", "Initial guess", "SCF", "sad", {"sad", "eeq", "eeqbc", "ceh"},
                   "initial populations (ceh = charge-extended Hueckel)"),
            number("mixer_damping", "Mixer damping", "SCF", R, "", 0, 1,
                   "Broyden mixer damping (empty = tblite default 0.4)", true),
            number("mixer_memory", "Mixer memory", "SCF", I, "", 0, 1000,
                   "previous SCF steps kept by the mixer (empty = default)", true),
            choice("solver", "Electronic solver", "SCF", "gvd", {"gvd", "gvr"},
                   "eigensolver"),
            boolean("spin_polarized", "Spin-polarized Hamiltonian", "SCF", false,
                    "use the spin-polarized xTB variant"),
            choice("solvation", "Solvation model", "Solvation", "none",
                   {"none", "alpb", "gbsa", "gbe", "gb", "cosmo", "cpcm", "pcm"},
                   "implicit solvent model (alpb/gbsa need a named, parametrized solvent)"),
            choice("solvent", "Solvent", "Solvation", "water", solvent_names(true),
                   "solvent name; 'custom' uses the dielectric constant (gbe, gb, cosmo, cpcm, pcm)"),
            number("solvent_eps", "Dielectric constant", "Solvation", R, "", 1, 1000,
                   "used when the solvent is 'custom'", true),
            choice("born_kernel", "Born kernel", "Solvation", "default", {"default", "p16", "still"},
                   "Born interaction kernel for ALPB/GBSA/GBE/GB"),
            choice("solv_state", "Solution state", "Solvation", "gsolv",
                   {"gsolv", "bar1mol", "reference"}, "standard-state correction"),
            boolean("gas_reference", "Also run gas phase", "Solvation", true,
                    "compute the gas-phase energy too and report the solvation energy"),
            text("efield", "Electric field (V/A)", "Field", "",
                 "homogeneous field 'x,y,z' in V/Angstrom", true),
        };
        return i;
    }();
    return info;
}

const ResearchEngineInfo* research_engine_info(std::string_view id) {
    if (id == "pyscf") return &pyscf_engine_info();
    if (id == "tblite") return &tblite_engine_info();
    return nullptr;
}

const EngineParam* find_param(const ResearchEngineInfo& info, std::string_view key) {
    for (const auto& p : info.params)
        if (p.key == key) return &p;
    return nullptr;
}

ParamSet default_params(const ResearchEngineInfo& info) {
    ParamSet out;
    for (const auto& p : info.params) out[p.key] = p.default_value;
    return out;
}

ParamSet complete_params(const ResearchEngineInfo& info, const ParamSet& p) {
    ParamSet out = default_params(info);
    for (const auto& [k, v] : p)
        if (find_param(info, k)) out[k] = v;
    return out;
}

std::vector<std::string> validate_params(const ResearchEngineInfo& info, const ParamSet& given) {
    std::vector<std::string> issues;
    for (const auto& [k, v] : given)
        if (!find_param(info, k)) issues.push_back(k + ": unknown parameter for " + info.name);
    const ParamSet p = complete_params(info, given);
    for (const auto& def : info.params) {
        const std::string& v = p.at(def.key);
        if (v.empty()) {
            if (!def.optional) issues.push_back(def.key + ": a value is required");
            continue;
        }
        if (v.size() > 300) {
            issues.push_back(def.key + ": value too long");
            continue;
        }
        switch (def.type) {
            case ParamType::Choice:
                if (std::find(def.choices.begin(), def.choices.end(), v) == def.choices.end())
                    issues.push_back(def.key + ": '" + v + "' is not one of the allowed values");
                break;
            case ParamType::Integer: {
                const auto n = to_int(v);
                if (!n || static_cast<double>(*n) < def.min || static_cast<double>(*n) > def.max)
                    issues.push_back(def.key + ": must be an integer from " + fmt(def.min) +
                                     " to " + fmt(def.max));
                break;
            }
            case ParamType::Real: {
                const auto x = to_real(v);
                if (!x || *x < def.min || *x > def.max)
                    issues.push_back(def.key + ": must be a number from " + fmt(def.min) + " to " +
                                     fmt(def.max));
                break;
            }
            case ParamType::Bool:
                if (v != "true" && v != "false") issues.push_back(def.key + ": must be true or false");
                break;
            case ParamType::Text: {
                std::string_view allowed = "_+-*().";
                if (def.key == "xc") allowed = "_+-*().,: ";
                else if (def.key == "basis_overrides") allowed = "_+-*().,=";
                else if (def.key == "efield") allowed = "+-.,eE";
                if (!chars_ok(v, allowed))
                    issues.push_back(def.key + ": contains characters that are not allowed");
                break;
            }
            case ParamType::Path: {
                for (unsigned char c : v)
                    if (c < 0x20 || c == '"' || c == '\'' || c == '`' || c == '$' || c == ';' ||
                        c == '|' || c == '&' || c == '<' || c == '>') {
                        issues.push_back(def.key + ": the path contains characters that are not allowed");
                        break;
                    }
                std::error_code ec;
                if (!fs::is_regular_file(v, ec))
                    issues.push_back(def.key + ": file not found: " + v);
                else if (fs::path(v).extension() != ".toml")
                    issues.push_back(def.key + ": must be a .toml parameter file");
                break;
            }
        }
    }
    // Cross-parameter rules.
    if (info.id == "pyscf") {
        const std::string method = get(p, "method"), model = get(p, "solvent_model");
        if (get(p, "task") == "optimize" && (method == "CCSD" || method == "CCSD(T)"))
            issues.push_back("task: geometry optimisation is available for HF, DFT and MP2");
        if (model != "none" && get(p, "solvent") == "custom") {
            if (model == "SMD") issues.push_back("solvent: SMD needs a named solvent");
            else if (!to_real(get(p, "solvent_eps")))
                issues.push_back("solvent_eps: give the dielectric constant for a custom solvent");
        }
        if (!get(p, "basis_overrides").empty()) {
            std::istringstream is(get(p, "basis_overrides"));
            std::string item;
            while (std::getline(is, item, ',')) {
                const std::size_t eq = item.find('=');
                if (eq == std::string::npos || !element_z(item.substr(0, eq)) || eq + 1 >= item.size())
                    issues.push_back("basis_overrides: '" + item + "' is not Element=basis");
            }
        }
    } else if (info.id == "tblite") {
        const std::string model = get(p, "solvation");
        if ((model == "alpb" || model == "gbsa") && get(p, "solvent") == "custom")
            issues.push_back("solvent: " + model + " needs a named (parametrized) solvent");
        if (model != "none" && model != "alpb" && model != "gbsa" && get(p, "solvent") == "custom" &&
            !to_real(get(p, "solvent_eps")))
            issues.push_back("solvent_eps: give the dielectric constant for a custom solvent");
        if (get(p, "born_kernel") != "default" &&
            !(model == "alpb" || model == "gbsa" || model == "gbe" || model == "gb"))
            issues.push_back("born_kernel: only used with alpb, gbsa, gbe or gb");
        if (const std::string f = get(p, "efield"); !f.empty()) {
            std::istringstream is(f);
            std::string part;
            int n = 0;
            bool ok = true;
            while (std::getline(is, part, ',')) {
                ++n;
                ok = ok && to_real(part).has_value();
            }
            if (!ok || n != 3) issues.push_back("efield: must be three numbers 'x,y,z'");
        }
    }
    return issues;
}

std::string params_to_json(const ParamSet& p) {
    std::string out = "{";
    bool first = true;
    for (const auto& [k, v] : p) {
        if (!first) out += ",";
        first = false;
        out += json_quote(k) + ":" + json_quote(v);
    }
    return out + "}";
}

std::optional<ParamSet> params_from_json(std::string_view json, std::string& error) {
    const auto j = parse_json(json);
    if (!j || !j->is(JsonValue::Kind::Object)) {
        error = "not a JSON object";
        return std::nullopt;
    }
    ParamSet out;
    for (const auto& [k, v] : j->members) {
        if (v.is(JsonValue::Kind::String)) out[k] = v.text;
        else if (v.is(JsonValue::Kind::Bool)) out[k] = v.boolean ? "true" : "false";
        else if (v.is(JsonValue::Kind::Number)) out[k] = fmt(v.number);
        else {
            error = k + ": values must be strings, numbers or booleans";
            return std::nullopt;
        }
    }
    return out;
}

std::optional<ParamSet> parse_param_assignments(const std::vector<std::string>& items,
                                                std::string& error) {
    ParamSet out;
    for (const auto& it : items) {
        const std::size_t eq = it.find('=');
        if (eq == std::string::npos || eq == 0) {
            error = "'" + it + "' is not key=value";
            return std::nullopt;
        }
        out[it.substr(0, eq)] = it.substr(eq + 1);
    }
    return out;
}

std::string describe_params(const ResearchEngineInfo& info, const ParamSet& p, bool only_changed) {
    std::string out;
    const ParamSet c = complete_params(info, p);
    for (const auto& def : info.params) {
        const std::string& v = c.at(def.key);
        if (only_changed && v == def.default_value) continue;
        if (v.empty()) continue;
        out += (out.empty() ? "" : " ") + def.key + "=" + v;
    }
    return out.empty() ? std::string("defaults") : out;
}

// ---------- input ----------

std::vector<std::string> validate_research_input(const ResearchInput& in, int max_atoms) {
    std::vector<std::string> issues;
    std::istringstream is(in.xyz);
    std::string line;
    if (!std::getline(is, line)) return {"xyz: empty"};
    const auto n = to_int(std::string(line.begin(),
                                      std::find_if(line.begin(), line.end(), [](char c) {
                                          return c == ' ' || c == '\r' || c == '\t';
                                      })));
    if (!n || *n < 1 || *n > max_atoms)
        return {"xyz: the first line must be the atom count (1 to " + std::to_string(max_atoms) + ")"};
    std::getline(is, line);  // comment
    long long electrons = 0;
    for (long long k = 0; k < *n; ++k) {
        if (!std::getline(is, line)) {
            issues.push_back("xyz: declares " + std::to_string(*n) + " atoms but has " +
                             std::to_string(k));
            return issues;
        }
        std::istringstream ls(line);
        std::string el;
        double x = 0, y = 0, z = 0;
        if (!(ls >> el >> x >> y >> z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
            issues.push_back("xyz: atom " + std::to_string(k + 1) + " is not 'Element x y z'");
            continue;
        }
        const int zn = element_z(el);
        if (!zn) issues.push_back("xyz: unknown element '" + el + "' at atom " + std::to_string(k + 1));
        electrons += zn;
    }
    electrons -= in.charge;
    if (in.multiplicity < 1) issues.push_back("multiplicity: must be at least 1");
    else if (electrons < in.multiplicity - 1 || (electrons - (in.multiplicity - 1)) % 2 != 0)
        issues.push_back("multiplicity: " + std::to_string(in.multiplicity) + " is impossible with " +
                         std::to_string(electrons) + " electrons");
    return issues;
}

std::optional<ResearchInput> research_input_from_molecule(const Molecule& drawn,
                                                          const std::string& optimised_xyz,
                                                          std::string& error) {
    const XtbPrepared prep = prepare_xtb_input(drawn);
    if (!prep.ok) {
        error = prep.detail;
        return std::nullopt;
    }
    ResearchInput in;
    in.label = prep.id;
    in.charge = prep.charge;
    in.multiplicity = prep.multiplicity;
    if (!optimised_xyz.empty()) {
        const auto first = optimised_xyz.substr(0, optimised_xyz.find('\n'));
        const auto n = to_int(first.substr(0, first.find_first_of(" \r\t")));
        if (!n || static_cast<std::size_t>(*n) != prep.molecule.atoms.size()) {
            error = "the optimised geometry does not match the molecule (" +
                    std::to_string(prep.molecule.atoms.size()) + " atoms with hydrogens)";
            return std::nullopt;
        }
        in.xyz = optimised_xyz;
    } else {
        in.xyz = geometry_to_xyz(prep.start, "osp force-field geometry");
    }
    if (const auto issues = validate_research_input(in); !issues.empty()) {
        error = issues.front();
        return std::nullopt;
    }
    return in;
}

// ---------- tblite ----------

std::vector<std::string> tblite_arguments(const ParamSet& c, const ResearchInput& in,
                                          std::string_view xyz_file, std::string_view json_file,
                                          bool gas_phase) {
    std::vector<std::string> a = {"run", "--method", get(c, "method"), "--acc", get(c, "acc"),
                                  "--etemp", get(c, "etemp"), "--iterations", get(c, "iterations"),
                                  "--guess", get(c, "guess"), "--solver", get(c, "solver"),
                                  "--charge", std::to_string(in.charge), "--spin",
                                  std::to_string(in.multiplicity - 1)};
    if (!get(c, "param_file").empty()) {
        a.push_back("--param");
        a.push_back(get(c, "param_file"));
    }
    if (!get(c, "mixer_damping").empty()) {
        a.push_back("--mixer");
        a.push_back("damping=" + get(c, "mixer_damping"));
    }
    if (!get(c, "mixer_memory").empty()) {
        a.push_back("--mixer");
        a.push_back("memory=" + get(c, "mixer_memory"));
    }
    if (truthy(get(c, "spin_polarized"))) a.push_back("--spin-polarized");
    if (!get(c, "efield").empty()) {
        a.push_back("--efield");
        a.push_back(get(c, "efield"));
    }
    const std::string model = get(c, "solvation");
    if (!gas_phase && model != "none") {
        a.push_back("--" + model);
        const std::string solvent = get(c, "solvent");
        a.push_back(solvent == "custom" ? get(c, "solvent_eps") : solvent);
        if (get(c, "born_kernel") != "default") {
            a.push_back("--born-kernel");
            a.push_back(get(c, "born_kernel"));
        }
        if (get(c, "solv_state") != "gsolv") {
            a.push_back("--solv-state");
            a.push_back(get(c, "solv_state"));
        }
    }
    a.push_back("--json");
    a.push_back(std::string(json_file));
    a.push_back(std::string(xyz_file));
    return a;
}

ResearchResult parse_tblite_output(std::string_view json, std::string_view log, int exit_code) {
    ResearchResult r;
    r.engine = "tblite";
    r.log_tail = tail_lines(std::string(log), 25);
    // SCF cycles: rows of the iteration table ("  12   -5.07...").
    {
        std::istringstream is{std::string(log)};
        std::string line;
        bool in_table = false;
        int cycles = 0, dashes = 0;
        while (std::getline(is, line)) {
            if (line.find("cycle") != std::string::npos && line.find("total energy") != std::string::npos) {
                in_table = true;
                continue;
            }
            if (!in_table) continue;
            if (line.rfind("----", 0) == 0) {
                if (++dashes >= 2) break;
                continue;
            }
            std::istringstream ls(line);
            int k = 0;
            if (ls >> k) cycles = k;
        }
        if (cycles > 0) r.scf_cycles = cycles;
    }
    const auto j = parse_json(json);
    if (j && j->is(JsonValue::Kind::Object)) {
        if (const JsonValue* e = j->get("energy"); e && e->is(JsonValue::Kind::Number))
            r.energy_eh = e->number;
        r.program_version = j->str("version");
    }
    std::string err;
    if (const auto at = log.find("[Error]"); at != std::string_view::npos)
        err = std::string(log.substr(at, log.find('\n', at) - at));
    if (log.find("ddX solvation support is not available") != std::string_view::npos)
        err = "this tblite build has no ddX support, so CPCM, PCM and COSMO are unavailable - use "
              "ALPB, GBSA, GB or GBE with tblite, or the PCM/COSMO/SMD models of PySCF";
    if (exit_code == 0 && r.energy_eh) {
        r.ok = true;
        r.converged = true;
        r.detail = "E = " + fmt(*r.energy_eh, "%.10f") + " Eh";
    } else {
        r.detail = !err.empty() ? err
                   : exit_code != 0 ? "tblite exited with code " + std::to_string(exit_code)
                                    : "tblite wrote no energy";
    }
    return r;
}

ResearchResult run_tblite(const ResearchInput& in, const ParamSet& params,
                          const ResearchRunOptions& opt) {
    const ResearchEngineInfo& info = tblite_engine_info();
    ResearchResult fail;
    fail.engine = "tblite";
    fail.params = complete_params(info, params);
    if (const auto issues = validate_params(info, params); !issues.empty()) {
        fail.detail = issues.front();
        return fail;
    }
    if (const auto issues = validate_research_input(in); !issues.empty()) {
        fail.detail = issues.front();
        return fail;
    }
    if (opt.program.empty()) {
        fail.detail = "tblite not found (set OSP_TBLITE or install it next to xtb)";
        return fail;
    }
    std::string err;
    const fs::path dir = make_job_dir(opt, "osp-tblite", err);
    if (!err.empty()) {
        fail.detail = err;
        return fail;
    }
    write_file(dir / "input.xyz", in.xyz);
    auto run_once = [&](bool gas, const std::string& tag) {
        ProcessSpec spec;
        spec.executable = opt.program;
        spec.argv = {"tblite"};
        for (auto& a : tblite_arguments(fail.params, in, "input.xyz", tag + ".json", gas))
            spec.argv.push_back(a);
        spec.working_dir = dir.string();
        spec.stdout_path = (dir / (tag + ".out")).string();
        spec.stderr_path = (dir / (tag + ".err")).string();
        spec.timeout_ms = opt.timeout_ms;
        spec.env = {{"OMP_NUM_THREADS", std::to_string(std::max(1, opt.threads))}};
        const ProcessOutcome po = run_process(spec);
        ResearchResult r;
        if (!po.started) {
            r.engine = "tblite";
            r.detail = "tblite could not be started: " + po.error;
            return r;
        }
        r = parse_tblite_output(read_file(dir / (tag + ".json")),
                                read_file(dir / (tag + ".out")) + read_file(dir / (tag + ".err")),
                                po.timed_out ? -1 : po.exit_code);
        if (po.timed_out) {
            r.ok = false;
            r.detail = "tblite timed out";
        }
        r.wall_seconds = po.wall_seconds;
        return r;
    };
    ResearchResult r = run_once(false, "run");
    r.params = fail.params;
    if (r.ok && get(r.params, "solvation") != "none" && truthy(get(r.params, "gas_reference"))) {
        const ResearchResult gas = run_once(true, "gas");
        r.wall_seconds += gas.wall_seconds;
        if (gas.ok && gas.energy_eh) {
            r.gas_energy_eh = gas.energy_eh;
            r.solvation_kj = (*r.energy_eh - *gas.energy_eh) * kHartreeToKj;
            r.detail += ", solvation " + fmt(*r.solvation_kj, "%.2f") + " kJ/mol";
        } else {
            r.detail += " (gas-phase reference failed: " + gas.detail + ")";
        }
    }
    if (!opt.keep_scratch) {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    return r;
}

// ---------- PySCF ----------

std::string pyscf_job_json(const ResearchInput& in, const ParamSet& complete) {
    ParamSet p = complete;
    if (get(p, "solvent_model") != "none")
        if (const auto eps = solvent_eps(p)) p["solvent_eps"] = fmt(*eps);
    return "{\"xyz\":" + json_quote(in.xyz) + ",\"charge\":" + std::to_string(in.charge) +
           ",\"multiplicity\":" + std::to_string(in.multiplicity) + ",\"label\":" +
           json_quote(in.label) + ",\"params\":" + params_to_json(p) + "}";
}

ResearchResult parse_pyscf_output(std::string_view result_json, std::string_view log, int exit_code) {
    ResearchResult r;
    r.engine = "pyscf";
    r.log_tail = tail_lines(std::string(log), 30);
    const auto j = parse_json(result_json);
    if (!j || !j->is(JsonValue::Kind::Object)) {
        r.detail = exit_code == 0 ? "the PySCF runner wrote no result"
                                  : "the PySCF runner failed (exit code " + std::to_string(exit_code) +
                                        ")";
        return r;
    }
    auto real = [&](const char* k) -> std::optional<double> {
        const JsonValue* v = j->get(k);
        if (v && v->is(JsonValue::Kind::Number)) return v->number;
        return std::nullopt;
    };
    r.energy_eh = real("energy");
    r.homo_ev = real("homo_ev");
    r.lumo_ev = real("lumo_ev");
    r.dipole_debye = real("dipole_debye");
    if (auto c = real("scf_cycles")) r.scf_cycles = static_cast<int>(*c);
    if (auto c = real("opt_steps")) r.opt_steps = static_cast<int>(*c);
    if (auto c = real("nao")) r.basis_functions = static_cast<int>(*c);
    if (auto w = real("wall_seconds")) r.wall_seconds = *w;
    if (const JsonValue* c = j->get("converged"); c && c->is(JsonValue::Kind::Bool))
        r.converged = c->boolean;
    if (const JsonValue* m = j->get("mulliken"); m && m->is(JsonValue::Kind::Array))
        for (const auto& q : m->items)
            if (q.is(JsonValue::Kind::Number)) r.charges.push_back(q.number);
    r.optimised_xyz = j->str("optimised_xyz");
    if (const JsonValue* v = j->get("versions"))
        r.program_version = v->str("pyscf");
    r.device = j->str("device");
    r.device_reason = j->str("device_reason");
    r.raw_json = std::string(result_json);
    const JsonValue* ok = j->get("ok");
    r.ok = exit_code == 0 && ok && ok->is(JsonValue::Kind::Bool) && ok->boolean && r.energy_eh;
    if (r.ok) {
        r.detail = "E = " + fmt(*r.energy_eh, "%.10f") + " Eh";
    } else {
        r.detail = j->str("error");
        if (r.detail.empty())
            r.detail = "the PySCF run failed (exit code " + std::to_string(exit_code) + ")";
        if (log.find("out of memory") != std::string_view::npos && log.find("CUDA") != std::string_view::npos)
            r.detail += " - CUDA out of memory: the GPU is in use by another program or too small "
                        "for this job (try device=cpu)";
    }
    return r;
}

ResearchResult run_pyscf(const ResearchInput& in, const ParamSet& params,
                         const ResearchRunOptions& opt) {
    const ResearchEngineInfo& info = pyscf_engine_info();
    ResearchResult fail;
    fail.engine = "pyscf";
    fail.params = complete_params(info, params);
    if (const auto issues = validate_params(info, params); !issues.empty()) {
        fail.detail = issues.front();
        return fail;
    }
    if (const auto issues = validate_research_input(in); !issues.empty()) {
        fail.detail = issues.front();
        return fail;
    }
    std::error_code ec;
    if (opt.runner_script.empty() || !fs::is_regular_file(opt.runner_script, ec)) {
        fail.detail = "the PySCF runner script osp_pyscf_runner.py was not found";
        return fail;
    }
    std::string err;
    const fs::path dir = make_job_dir(opt, "osp-pyscf", err);
    if (!err.empty()) {
        fail.detail = err;
        return fail;
    }
    const ParamSet& run_params = fail.params;
    write_file(dir / "job.json", pyscf_job_json(in, run_params));
    ProcessSpec spec;
    if (!python_process(opt, {(dir / "job.json").string(), (dir / "result.json").string()}, spec,
                        err)) {
        fail.detail = err;
        fs::remove_all(dir, ec);
        return fail;
    }
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "pyscf.out").string();
    spec.stderr_path = (dir / "pyscf.err").string();
    spec.timeout_ms = opt.timeout_ms;
    spec.env = {{"OMP_NUM_THREADS", get(run_params, "threads")}, {"PYTHONNOUSERSITE", "1"}};
    const ProcessOutcome po = run_process(spec);
    ResearchResult r;
    if (!po.started) {
        r = fail;
        r.detail = "Python could not be started: " + po.error;
    } else {
        r = parse_pyscf_output(read_file(dir / "result.json"),
                               read_file(dir / "pyscf.out") + read_file(dir / "pyscf.err"),
                               po.timed_out ? -1 : po.exit_code);
        if (po.timed_out) {
            r.ok = false;
            r.detail = "PySCF timed out after " + std::to_string(opt.timeout_ms / 1000) + " s";
        }
        if (r.wall_seconds == 0.0) r.wall_seconds = po.wall_seconds;
    }
    r.params = fail.params;
    if (!opt.keep_scratch) fs::remove_all(dir, ec);
    return r;
}

// ---------- locating and probing ----------

// OSP-COMPUTE-10: "--version" of the PySCF runner through the same launcher as
// real jobs, so "wsl:<distro>:<python>" interpreters probe correctly too.
std::string pyscf_runner_version_json(const std::string& python, const std::string& runner_script,
                                      const std::string& scratch_root, long long timeout_ms) {
    ResearchRunOptions o;
    o.program = python;
    o.runner_script = runner_script;
    o.scratch_root = scratch_root;
    ProcessSpec spec;
    std::string err;
    if (!python_process(o, {"--version"}, spec, err)) return {};
    const fs::path dir = make_job_dir(o, "osp-pyscf-probe", err);
    if (!err.empty()) return {};
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "version.out").string();
    spec.stderr_path = (dir / "version.err").string();
    spec.timeout_ms = timeout_ms;
    spec.env = {{"PYTHONNOUSERSITE", "1"}};
    const ProcessOutcome po = run_process(spec);
    std::string out = po.started && !po.timed_out ? read_file(dir / "version.out") : std::string();
    std::error_code ec;
    fs::remove_all(dir, ec);
    return out;
}

std::optional<std::string> locate_tblite(std::string_view explicit_path, std::string_view xtb_path) {
    std::error_code ec;
    if (!explicit_path.empty())
        return fs::is_regular_file(explicit_path, ec) ? std::optional<std::string>(explicit_path)
                                                      : std::nullopt;
    if (const std::string e = env_value("OSP_TBLITE"); !e.empty() && fs::is_regular_file(e, ec))
        return e;
#ifdef _WIN32
    const char* name = "tblite.exe";
#else
    const char* name = "tblite";
#endif
    if (!xtb_path.empty()) {
        const fs::path cand = fs::path(xtb_path).parent_path() / name;
        if (fs::is_regular_file(cand, ec)) return cand.string();
    }
    return on_path({name});
}

std::optional<std::string> locate_pyscf_python(std::string_view explicit_value) {
    std::error_code ec;
    auto usable = [&](const std::string& v) {
        return parse_wsl(v).has_value() || fs::is_regular_file(v, ec);
    };
    if (!explicit_value.empty())
        return usable(std::string(explicit_value)) ? std::optional<std::string>(explicit_value)
                                                   : std::nullopt;
    if (const std::string e = env_value("OSP_PYSCF_PYTHON"); !e.empty() && usable(e)) return e;
#ifdef _WIN32
    return on_path({"python.exe"});
#else
    return on_path({"python3", "python"});
#endif
}

std::optional<std::string> locate_rxnmodel_python() {
    std::error_code ec;
    if (const std::string e = env_value("OSP_RXNMODEL_PYTHON"); !e.empty() && fs::is_regular_file(e, ec))
        return e;
#ifdef _WIN32
    return on_path({"python.exe"});
#else
    return on_path({"python3", "python"});
#endif
}

std::optional<std::string> locate_rxnmodel_script(const std::vector<std::string>& candidates) {
    std::error_code ec;
    if (const std::string e = env_value("OSP_RXNMODEL_SCRIPT"); !e.empty() && fs::is_regular_file(e, ec))
        return e;
    for (const auto& c : candidates)
        if (fs::is_regular_file(c, ec)) return fs::weakly_canonical(c, ec).string();
    return std::nullopt;
}

std::optional<std::string> locate_pyscf_runner(const std::vector<std::string>& candidates) {
    std::error_code ec;
    if (const std::string e = env_value("OSP_PYSCF_RUNNER"); !e.empty() && fs::is_regular_file(e, ec))
        return e;
    for (const auto& c : candidates)
        if (fs::is_regular_file(c, ec)) return fs::weakly_canonical(c, ec).string();
    return std::nullopt;
}

std::string probe_tblite(const ResearchRunOptions& opt, bool* ok) {
    if (ok) *ok = false;
    if (opt.program.empty()) return "tblite not found (set OSP_TBLITE or install it next to xtb)";
    std::string err;
    const fs::path dir = make_job_dir(opt, "osp-tblite-probe", err);
    if (!err.empty()) return err;
    ProcessSpec spec;
    spec.executable = opt.program;
    spec.argv = {"tblite", "--version"};
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "v.out").string();
    spec.stderr_path = (dir / "v.err").string();
    spec.timeout_ms = 30000;
    const ProcessOutcome po = run_process(spec);
    const std::string out = read_file(dir / "v.out");
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (!po.started) return "tblite at " + opt.program + " could not be started: " + po.error;
    const std::size_t at = out.find("tblite version");
    if (at == std::string::npos) return "tblite at " + opt.program + " did not report a version";
    if (ok) *ok = true;
    std::string s = out.substr(at, out.find('\n', at) - at) + " at " + opt.program;
    if (out.find("ddX support: disabled") != std::string::npos)
        s += " (built without ddX: CPCM, PCM and COSMO unavailable)";
    return s;
}

std::string probe_pyscf(const ResearchRunOptions& opt, bool* ok) {
    if (ok) *ok = false;
    std::error_code ec;
    if (opt.runner_script.empty() || !fs::is_regular_file(opt.runner_script, ec))
        return "the PySCF runner script osp_pyscf_runner.py was not found";
    std::string err;
    const fs::path dir = make_job_dir(opt, "osp-pyscf-probe", err);
    if (!err.empty()) return err;
    ProcessSpec spec;
    if (!python_process(opt, {"--version"}, spec, err)) {
        fs::remove_all(dir, ec);
        return err;
    }
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "v.out").string();
    spec.stderr_path = (dir / "v.err").string();
    spec.timeout_ms = 120000;
    spec.env = {{"PYTHONNOUSERSITE", "1"}};
    const ProcessOutcome po = run_process(spec);
    const std::string out = read_file(dir / "v.out"), errtext = read_file(dir / "v.err");
    fs::remove_all(dir, ec);
    if (!po.started) return "Python at " + opt.program + " could not be started: " + po.error;
    const auto j = parse_json(out);
    if (!j || !j->is(JsonValue::Kind::Object))
        return "Python at " + opt.program + " did not run the PySCF runner: " +
               tail_lines(errtext.empty() ? out : errtext, 3);
    if (!j->str("error").empty()) return j->str("error") + " (Python at " + opt.program + ")";
    if (ok) *ok = true;
    std::string s = "PySCF " + j->str("pyscf") + " (Python " + j->str("python") + " at " +
                    opt.program + ")";
    if (const JsonValue* d = j->get("dispersion"); d && d->is(JsonValue::Kind::Bool) && !d->boolean)
        s += "; dispersion corrections unavailable (pip install pyscf-dispersion)";
    if (j->str("geometric").empty()) s += "; optimisation unavailable (pip install geometric)";
    return s;
}

std::string to_wsl_path(std::string_view path) {
    if (path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':' &&
        (path[2] == '\\' || path[2] == '/')) {
        std::string out = "/mnt/";
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(path[0]))));
        for (std::size_t i = 2; i < path.size(); ++i) out.push_back(path[i] == '\\' ? '/' : path[i]);
        return out;
    }
    return std::string(path);
}

std::string format_research_result(const ResearchResult& r) {
    std::ostringstream o;
    const ResearchEngineInfo* info = research_engine_info(r.engine);
    o << (info ? info->name : r.engine);
    if (!r.program_version.empty()) o << " " << r.program_version;
    o << ": " << (r.ok ? "OK" : "FAILED") << " - " << r.detail << "\n";
    if (info) o << "  settings: " << describe_params(*info, r.params) << "\n";
    if (r.energy_eh) o << "  energy: " << fmt(*r.energy_eh, "%.10f") << " Eh\n";
    if (r.gas_energy_eh) o << "  gas-phase energy: " << fmt(*r.gas_energy_eh, "%.10f") << " Eh\n";
    if (r.solvation_kj) o << "  solvation energy: " << fmt(*r.solvation_kj, "%.2f") << " kJ/mol\n";
    if (r.homo_ev && r.lumo_ev)
        o << "  HOMO / LUMO: " << fmt(*r.homo_ev, "%.3f") << " / " << fmt(*r.lumo_ev, "%.3f")
          << " eV (gap " << fmt(*r.lumo_ev - *r.homo_ev, "%.3f") << " eV)\n";
    if (r.dipole_debye) o << "  dipole: " << fmt(*r.dipole_debye, "%.3f") << " D\n";
    if (r.basis_functions) o << "  basis functions: " << *r.basis_functions << "\n";
    if (r.scf_cycles) o << "  SCF cycles: " << *r.scf_cycles << "\n";
    if (r.opt_steps) o << "  optimisation steps: " << *r.opt_steps << "\n";
    o << "  wall time: " << fmt(r.wall_seconds, "%.2f") << " s\n";
    if (!r.optimised_xyz.empty()) o << "  optimised geometry:\n" << r.optimised_xyz;
    if (!r.ok && !r.log_tail.empty()) o << "  last output:\n" << r.log_tail << "\n";
    return o.str();
}

std::string_view research_engines_provenance() noexcept {
    return "osp-research-engines-v1 (OSP-ENGINE-06): PySCF (Apache-2.0, runner script, JSON in/out) "
           "and tblite (LGPL-3.0 executable) as separate processes with schema-validated, "
           "user-editable parameters recorded with every result";
}

}  // namespace osp
