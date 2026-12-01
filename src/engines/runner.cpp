// Organic Synthesis Planner - compute runner (OSP-COMPUTE-05).
// SPDX-License-Identifier: Apache-2.0
#include "engines/osp/runner.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

#include "core/osp/json_lite.hpp"
#include "core/osp/worker.hpp"
#include "core/osp/worker_net.hpp"

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace osp {

namespace {

constexpr double kHartreeToKj = 2625.4996394799;

std::string env(const char* name) {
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

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream o;
    o << f.rdbuf();
    return o.str();
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string hostname() {
#ifdef _WIN32
    std::string h = env("COMPUTERNAME");
#else
    char buf[256]{};
    std::string h = gethostname(buf, sizeof buf - 1) == 0 ? std::string(buf) : env("HOSTNAME");
#endif
    return h.empty() ? std::string("runner") : h;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool parse_charge_spin(const std::string& text, int& charge, int& mult) {
    std::istringstream is(text);
    std::string slash, word;
    if (!(is >> charge >> slash >> word) || slash != "/") return false;
    static const std::map<std::string, int> kMult = {
        {"singlet", 1}, {"doublet", 2}, {"triplet", 3}, {"quartet", 4}, {"quintet", 5}};
    const auto it = kMult.find(lower(word));
    if (it == kMult.end()) return false;
    mult = it->second;
    return true;
}

// Run a short helper program and return its stdout ("" on failure).
std::string capture(const std::string& exe, const std::vector<std::string>& argv,
                    const std::string& scratch_root, long long timeout_ms) {
    std::error_code ec;
    const fs::path root = scratch_root.empty() ? fs::path(default_xtb_scratch_root()) : fs::path(scratch_root);
    const fs::path dir = root / ("osp-probe-" + std::to_string(std::chrono::steady_clock::now()
                                                                   .time_since_epoch()
                                                                   .count() %
                                                               1000000000));
    fs::create_directories(dir, ec);
    if (ec) return {};
    ProcessSpec spec;
    spec.executable = exe;
    spec.argv = argv;
    spec.working_dir = dir.string();
    spec.stdout_path = (dir / "out.txt").string();
    spec.stderr_path = (dir / "err.txt").string();
    spec.timeout_ms = timeout_ms;
    spec.env = {{"PYTHONNOUSERSITE", "1"}};
    const ProcessOutcome po = run_process(spec);
    const std::string out = po.started && !po.timed_out ? read_text(dir / "out.txt") : std::string();
    fs::remove_all(dir, ec);
    return out;
}

std::string clean_field(std::string s) {
    for (char& c : s)
        if (c == ',' || c == '|' || c == ';' || c == '=') c = ' ';
    return trim(s);
}

}  // namespace

// ---------- GPUs ----------

std::optional<std::string> locate_nvidia_smi() {
    std::error_code ec;
    std::vector<std::string> candidates;
#ifdef _WIN32
    std::string root = env("SystemRoot");
    if (root.empty()) root = "C:\\Windows";
    candidates = {root + "\\System32\\nvidia-smi.exe",
                  "C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvidia-smi.exe"};
#else
    candidates = {"/usr/bin/nvidia-smi", "/usr/local/bin/nvidia-smi", "/usr/lib/wsl/lib/nvidia-smi"};
#endif
    for (const auto& c : candidates)
        if (fs::is_regular_file(c, ec)) return c;
    return std::nullopt;
}

std::vector<GpuInfo> query_nvidia_gpus(const std::string& scratch_root) {
    std::vector<GpuInfo> out;
    const auto smi = locate_nvidia_smi();
    if (!smi) return out;
    const std::string text =
        capture(*smi,
                {*smi, "--query-gpu=name,compute_cap,memory.total,memory.free", "--format=csv,noheader,nounits"},
                scratch_root, 20000);
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        std::vector<std::string> f;
        std::istringstream ls(line);
        std::string part;
        while (std::getline(ls, part, ',')) f.push_back(trim(part));
        if (f.size() < 3 || f[0].empty()) continue;
        GpuInfo g;
        g.name = clean_field(f[0]);
        g.compute_capability = f[1];
        try {
            g.memory_mib = std::stoll(f[2]);
            if (f.size() >= 4) g.free_mib = std::stoll(f[3]);
        } catch (const std::exception&) {
        }
        out.push_back(g);
    }
    return out;
}

// ---------- capabilities ----------

CapabilityMap detect_runner_capabilities(const RunnerProbeOptions& opt) {
    CapabilityMap caps;
    caps["host"] = hostname();
#if defined(_WIN32)
    caps["os"] = "windows";
#elif defined(__APPLE__)
    caps["os"] = "macos";
#else
    caps["os"] = "linux";
#endif
    caps["cpus"] = std::to_string(std::max(1u, std::thread::hardware_concurrency()));
    std::error_code ec;
    caps["container"] = (fs::exists("/.dockerenv", ec) || env("OSP_IN_CONTAINER") == "1") ? "1" : "0";
    caps["version"] = opt.version;

    const auto gpus = query_nvidia_gpus(opt.scratch_root);
    caps["cuda"] = gpus.empty() ? "0" : "1";
    std::string list;
    for (const auto& g : gpus) {
        std::string cc = g.compute_capability;
        cc.erase(std::remove(cc.begin(), cc.end(), '.'), cc.end());
        if (!list.empty()) list += ",";
        list += g.name + "|sm_" + cc + "|" + std::to_string(g.memory_mib);
        if (g.free_mib >= 0) list += "|" + std::to_string(g.free_mib);
    }
    if (!list.empty()) caps["gpus"] = list;

    std::vector<std::string> engines;
    if (!opt.xtb_path.empty()) engines.push_back("xtb");
    if (!opt.tblite_path.empty()) engines.push_back("tblite");
    if (!opt.pyscf_python.empty() && !opt.pyscf_runner.empty()) {
        const std::string out = capture(opt.pyscf_python, {opt.pyscf_python, opt.pyscf_runner, "--version"},
                                        opt.scratch_root, 120000);
        if (const auto j = parse_json(out); j && j->is(JsonValue::Kind::Object) && !j->str("pyscf").empty()) {
            engines.push_back("pyscf");
            const JsonValue* usable = j->get("gpu4pyscf_usable");
            if (usable && usable->is(JsonValue::Kind::Bool) && usable->boolean) engines.push_back("gpu4pyscf");
        }
    }
    std::string e;
    for (const auto& x : engines) e += (e.empty() ? "" : ",") + x;
    caps["engines"] = e;
    return caps;
}

// ---------- benchmark ----------

double cpu_benchmark_score(unsigned threads) {
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency());
    std::vector<double> rate(threads, 0.0);
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&rate, t] {
            // Mixed multiply-add / sqrt kernel, data-dependent so it cannot be
            // folded away; timed for ~0.4 s.
            volatile double sink = 0.0;
            double x = 1.0 + t * 1e-3, y = 0.5;
            long long iters = 0;
            const auto t0 = std::chrono::steady_clock::now();
            double elapsed = 0.0;
            while (elapsed < 0.4) {
                for (int k = 0; k < 20000; ++k) {
                    x = x * 1.0000001 + y;
                    y = std::sqrt(x) * 0.5;
                    if (x > 1e6) x = 1.0;
                }
                iters += 20000;
                elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
            sink = x + y;
            (void)sink;
            rate[t] = iters / elapsed / 1e6;
        });
    for (auto& th : pool) th.join();
    double total = 0.0;
    for (double r : rate) total += r;
    return total;
}

// ---------- engines for worker jobs ----------

EngineRun make_tblite_engine_run(const ResearchRunOptions& opt) {
    return [opt](const CalcRequest& req) -> CalcResult {
        CalcResult out;
        out.request_id = req.request_id;
        out.engine = req.engine;
        auto refuse = [&](std::string why) {
            out.status = CalcStatus::EngineUnavailable;
            out.detail = std::move(why);
            return out;
        };
        if (req.engine != EngineKind::Tblite) return refuse("not a tblite request");
        if (opt.program.empty()) return refuse("tblite is not installed on this runner");
        ParamSet params;
        params["method"] = lower(req.method);
        const std::string solvent = lower(req.solvent_model);
        if (solvent == "alpb(water)") {
            params["solvation"] = "alpb";
            params["solvent"] = "water";
            params["gas_reference"] = "false";
        } else if (solvent != "gas") {
            return refuse("solvent '" + req.solvent_model + "' is not supported for worker jobs");
        }
        int charge = 0, mult = 1;
        if (!parse_charge_spin(req.charge_spin, charge, mult))
            return refuse("charge/spin '" + req.charge_spin + "' not understood");
        double wall = 0.0;
        for (const auto& sp : req.species_ids) {
            const auto xyz = species_xyz(sp);
            if (!xyz) return refuse("no reference geometry for species '" + sp + "' on this runner");
            const ResearchInput in{*xyz, charge, mult, sp};
            const ResearchResult r = run_tblite(in, params, opt);
            wall += r.wall_seconds;
            if (!r.ok || !r.energy_eh) {
                out.status = CalcStatus::Failed;
                out.detail = "tblite failed for " + sp + ": " + r.detail;
                out.wall_seconds = wall;
                return out;
            }
            out.engine_version = r.program_version;
            CalcEnergy e;
            e.species_id = sp;
            e.energy_kj_per_mol.value = *r.energy_eh * kHartreeToKj;
            e.energy_kj_per_mol.source = "engine:" + out.engine_version;
            e.convergence = "scf-converged";
            out.energies.push_back(std::move(e));
        }
        out.status = CalcStatus::Completed;
        out.wall_seconds = wall;
        out.detail = "tblite " + out.engine_version + " " + params["method"] + "/" + solvent +
                     " single point(s) at reference geometries";
        return out;
    };
}

// ---------- PySCF worker jobs (OSP-COMPUTE-08) ----------

std::optional<ParamSet> pyscf_params_for_job(const CalcRequest& req, bool gpu, int threads, std::string& why) {
    // gpu: device=auto, so the script runs only larger jobs on the GPU.
    const auto m = parse_pyscf_worker_method(req.method);
    if (!m) {
        why = "method '" + req.method + "' is not an allowlisted PySCF worker method";
        return std::nullopt;
    }
    ParamSet p;
    p["task"] = "energy";
    p["method"] = m->method;
    if (m->method == "DFT") p["xc"] = m->xc;
    p["basis"] = m->basis;
    if (!m->dispersion.empty()) p["dispersion"] = m->dispersion;
    const std::string solvent = lower(req.solvent_model);
    if (solvent == "cpcm(water)") {
        p["solvent_model"] = "C-PCM";
        p["solvent"] = "water";
    } else if (solvent != "gas") {
        why = "solvent '" + req.solvent_model + "' is not supported for PySCF worker jobs (gas, CPCM(water))";
        return std::nullopt;
    }
    p["device"] = gpu ? "auto" : "cpu";
    p["threads"] = std::to_string(std::clamp(threads, 1, 256));
    return p;
}

EngineRun make_pyscf_engine_run(const ResearchRunOptions& opt, bool gpu_usable) {
    // One GPU per runner: the first slot to find it free runs on the GPU,
    // the others run on the CPU at the same time.
    auto gpu_lock = std::make_shared<std::mutex>();
    // GPU failures in a row whose CPU repeat worked: after two the GPU is
    // treated as unusable (e.g. no kernels for its architecture).
    auto gpu_failures = std::make_shared<std::atomic<int>>(0);
    return [opt, gpu_usable, gpu_lock, gpu_failures](const CalcRequest& req) -> CalcResult {
        CalcResult out;
        out.request_id = req.request_id;
        out.engine = req.engine;
        auto refuse = [&](std::string why) {
            out.status = CalcStatus::EngineUnavailable;
            out.detail = std::move(why);
            return out;
        };
        if (req.engine != EngineKind::Pyscf) return refuse("not a pyscf request");
        if (opt.program.empty() || opt.runner_script.empty())
            return refuse("PySCF is not installed on this runner");
        std::string why;
        if (!pyscf_params_for_job(req, false, opt.threads, why)) return refuse(why);
        int charge = 0, mult = 1;
        if (!parse_charge_spin(req.charge_spin, charge, mult))
            return refuse("charge/spin '" + req.charge_spin + "' not understood");
        double wall = 0.0;
        int on_gpu = 0;
        for (const auto& sp : req.species_ids) {
            const auto xyz = species_xyz(sp);
            if (!xyz) return refuse("no reference geometry for species '" + sp + "' on this runner");
            const ResearchInput in{*xyz, charge, mult, sp};
            std::unique_lock<std::mutex> gpu(*gpu_lock, std::defer_lock);
            const bool use_gpu = gpu_usable && gpu_failures->load() < 2 && gpu.try_lock();
            ResearchResult r = run_pyscf(in, *pyscf_params_for_job(req, use_gpu, opt.threads, why), opt);
            if (use_gpu && !r.ok && r.device != "cpu") {
                // GPU busy elsewhere, too small or unsupported: same job on the CPU.
                gpu.unlock();
                const double gpu_wall = r.wall_seconds;
                r = run_pyscf(in, *pyscf_params_for_job(req, false, opt.threads, why), opt);
                r.wall_seconds += gpu_wall;
                if (r.ok) ++*gpu_failures;
            } else if (use_gpu && r.device == "gpu") {
                ++on_gpu;
                gpu_failures->store(0);
            }
            wall += r.wall_seconds;
            if (!r.ok || !r.energy_eh) {
                out.status = CalcStatus::Failed;
                out.detail = "PySCF failed for " + sp + ": " + r.detail;
                out.wall_seconds = wall;
                return out;
            }
            out.engine_version = "pyscf " + r.program_version;
            CalcEnergy e;
            e.species_id = sp;
            e.energy_kj_per_mol.value = *r.energy_eh * kHartreeToKj;
            e.energy_kj_per_mol.source = "engine:" + out.engine_version;
            e.convergence = r.converged ? "scf-converged" : "not-converged";
            out.energies.push_back(std::move(e));
        }
        out.status = CalcStatus::Completed;
        out.wall_seconds = wall;
        out.detail = out.engine_version + " " + req.method + "/" + lower(req.solvent_model) +
                     " single point(s) at reference geometries, " + std::to_string(on_gpu) + " of " +
                     std::to_string(req.species_ids.size()) + " on the GPU";
        return out;
    };
}

EngineRun make_runner_engine_run(const XtbRunnerOptions& xtb, const ResearchRunOptions& tblite,
                                 const EngineRun& pyscf) {
    EngineRun xtb_run = xtb.xtb_path.empty() ? EngineRun{} : make_xtb_engine_run(xtb);
    EngineRun tblite_run = tblite.program.empty() ? EngineRun{} : make_tblite_engine_run(tblite);
    return [xtb_run, tblite_run, pyscf](const CalcRequest& req) -> CalcResult {
        if (req.engine == EngineKind::Xtb && xtb_run) return xtb_run(req);
        if (req.engine == EngineKind::Tblite && tblite_run) return tblite_run(req);
        if (req.engine == EngineKind::Pyscf && pyscf) return pyscf(req);
        CalcResult out;
        out.request_id = req.request_id;
        out.engine = req.engine;
        out.status = CalcStatus::EngineUnavailable;
        out.detail = "this runner has no " + std::string(to_string(req.engine)) + " installed";
        return out;
    };
}

// ---------- token ----------

std::string read_worker_token(const std::string& file) {
    if (const std::string t = env("OSP_WORKER_TOKEN"); !t.empty()) return t;
    const std::string path = file.empty() ? env("OSP_WORKER_TOKEN_FILE") : file;
    if (path.empty()) return {};
    std::ifstream f(path);
    std::string line;
    std::getline(f, line);
    return trim(line);
}

std::string default_runner_token_path() {
#ifdef _WIN32
    std::string pd = env("ProgramData");
    if (pd.empty()) pd = "C:\\ProgramData";
    return (fs::path(pd) / "OrganicSynthesisPlanner" / "runner" / "worker-token").string();
#else
    std::string home = env("HOME");
    if (home.empty()) home = ".";
    return (fs::path(home) / ".config" / "osp" / "worker-token").string();
#endif
}

namespace {

// Save a paired runner's token where only its owner can read it.
bool save_token(const std::string& path, const std::string& token, std::string& err) {
    std::error_code ec;
    const fs::path p(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
#ifndef _WIN32
    const mode_t old = umask(077);
#endif
    bool ok = false;
    {
        std::ofstream f(path, std::ios::trunc);
        f << token << "\n";
        ok = static_cast<bool>(f);
    }
#ifndef _WIN32
    umask(old);
    if (ok) ::chmod(path.c_str(), 0600);
#endif
    if (!ok) err = "cannot write " + path;
    return ok;
}

}  // namespace

// ---------- runner loop ----------

int run_runner(RunnerConfig cfg, const std::atomic<bool>& stop, std::ostream& log) {
    if (cfg.id.empty()) cfg.id = hostname();
    if (cfg.token_file.empty()) cfg.token_file = default_runner_token_path();
    CapabilityMap caps = detect_runner_capabilities(cfg.probe);
    // OSP-COMPUTE-07: parallel slots and a speed estimate for the pool.
    const int cpus = std::max(1, std::atoi(caps["cpus"].c_str()));
    if (cfg.slots <= 0) cfg.slots = std::clamp(cpus / 4, 1, 8);
    caps["slots"] = std::to_string(cfg.slots);
    // OSP-COMPUTE-08: the engines this runner executes worker jobs for.
    auto has_engine = [&](std::string_view e) {
        return ("," + caps["engines"] + ",").find("," + std::string(e) + ",") != std::string::npos;
    };
    EngineRun pyscf_run;
    if (has_engine("pyscf") && !cfg.pyscf.program.empty() && !cfg.pyscf.runner_script.empty())
        pyscf_run = make_pyscf_engine_run(cfg.pyscf, has_engine("gpu4pyscf"));
    {
        std::string jobs;
        auto add = [&](const char* e) { jobs += (jobs.empty() ? "" : ",") + std::string(e); };
        if (!cfg.xtb.xtb_path.empty()) add("xtb");
        if (!cfg.tblite.program.empty()) add("tblite");
        if (pyscf_run) add("pyscf");
        caps["jobs"] = jobs;
    }
    if (cfg.benchmark) {
        char buf[32];
        // Only the threads this runner will use (slots x threads per job).
        const int used = std::clamp(cfg.slots * std::max(1, cfg.xtb.threads), 1, cpus);
        std::snprintf(buf, sizeof buf, "%.0f", cpu_benchmark_score(static_cast<unsigned>(used)));
        caps["bench"] = buf;
    }
    const std::string caps_text = encode_capabilities(caps);
    log << "runner " << cfg.id << ": " << caps.at("cpus") << " CPUs, " << cfg.slots << " parallel slot"
        << (cfg.slots == 1 ? "" : "s") << (caps.count("bench") ? ", speed " + caps.at("bench") : std::string())
        << ", " << describe_cuda(caps)
        << ", engines: " << (caps.at("engines").empty() ? "none" : caps.at("engines"))
        << (caps.at("container") == "1" ? ", in a container" : "") << "\n"
        << std::flush;

    std::mutex mu;
    std::string joined;
    std::optional<std::pair<std::string, int>> found;  // coordinator from a beacon

    DiscoveryBeacon::Config bc;
    bc.port = cfg.announce_port;
    bc.broadcast = cfg.broadcast;
    bc.extra_targets = cfg.announce_to;
    DiscoveryBeacon beacon(bc, [&] {
        DiscoveryAnnouncement a;
        a.kind = "runner";
        a.id = cfg.id;
        a.caps = caps_text;
        a.version = cfg.probe.version;
        std::lock_guard<std::mutex> l(mu);
        a.joined = joined;
        return a;
    });
    if (cfg.announce && !beacon.start())
        log << "announcements unavailable: " << beacon.last_error() << "\n";

    const bool discovering = cfg.server_host.empty();
    DiscoveryListener::Config lc;
    lc.port = cfg.discovery_port;
    DiscoveryListener listener(lc, [&](const DiscoveryAnnouncement& a, const std::string& from) {
        if (a.kind != "server") return;
        std::lock_guard<std::mutex> l(mu);
        if (!found) found = std::make_pair(from, a.port);
    });
    if (discovering) {
        if (!listener.start()) {
            log << "cannot listen for coordinators: " << listener.last_error()
                << " (give --server host:port instead)\n";
            return 2;
        }
        log << "waiting for a coordinator beacon on UDP " << listener.port() << "...\n" << std::flush;
    }

    const EngineRun run = make_runner_engine_run(cfg.xtb, cfg.tblite, pyscf_run);
    std::string host = cfg.server_host;
    int port = cfg.server_port;
    int cycles = 0;
    auto more = [&] { return !stop && (cfg.max_cycles <= 0 || cycles < cfg.max_cycles); };
    auto nap = [&](int ms) {
        for (int t = 0; t < ms && !stop; t += 100) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    };

    while (more()) {
        if (host.empty()) {
            ++cycles;
            {
                std::lock_guard<std::mutex> l(mu);
                if (found) {
                    host = found->first;
                    port = found->second;
                    found.reset();
                }
            }
            if (host.empty()) {
                nap(500);
                continue;
            }
            log << "found coordinator at " << host << ":" << port << "\n" << std::flush;
        }
        WorkerTcpTransport::Config tc;
        tc.host = host;
        tc.port = port;
        tc.allow_remote = true;
        tc.io_timeout = std::chrono::seconds(5);
        WorkerTcpTransport transport(tc);
        if (cfg.token.empty()) {
            // OSP-COMPUTE-06: pair - one-time PIN, else ask and wait for Accept.
            const std::string nonce = random_token(24);
            const std::string code = pairing_code(nonce);
            bool announced = false;
            int failures = 0;
            while (more() && cfg.token.empty()) {
                ++cycles;
                WorkerMessage pr;
                pr.type = MessageType::Pair;
                pr.client_id = cfg.id;
                pr.fields["nonce"] = nonce;
                pr.fields[std::string(kWorkerCapsField)] = caps_text;
                if (!cfg.pair_pin.empty()) pr.fields["pin"] = cfg.pair_pin;
                const WorkerMessage r = transport.send(pr);
                auto f = [&](const char* k) {
                    const auto it = r.fields.find(k);
                    return it == r.fields.end() ? std::string() : it->second;
                };
                if (r.type == MessageType::Ack && f("state") == "approved" && !f("runner_token").empty()) {
                    cfg.token = f("runner_token");
                    std::string err;
                    if (save_token(cfg.token_file, cfg.token, err))
                        log << "paired with " << host << ":" << port << " as " << cfg.id << "; token saved to "
                            << cfg.token_file << "\n" << std::flush;
                    else
                        log << "paired, but the token could not be saved (" << err
                            << ") - it is kept for this session only\n" << std::flush;
                    break;
                }
                if (r.type == MessageType::Ack && f("state") == "pending") {
                    failures = 0;
                    if (!announced) {
                        announced = true;
                        log << "join request sent to " << host << ":" << port
                            << " - verification code " << code
                            << ". Accept it in OSP: Servers > Computation server > Join requests (or: osp_cli "
                               "--worker-pair "
                            << host << " " << port << " approve " << code << ")\n" << std::flush;
                    }
                    nap(3000);
                    continue;
                }
                const std::string why = f("detail");
                if (r.type == MessageType::Rejected && why.find("PIN") != std::string::npos) {
                    log << "pairing PIN refused (" << why << ") - asking to join instead\n" << std::flush;
                    cfg.pair_pin.clear();
                    continue;
                }
                if (r.type == MessageType::Rejected && why.find("rejected by the coordinator") != std::string::npos) {
                    log << "the join request was rejected; asking again in 5 minutes\n" << std::flush;
                    nap(300000);
                    break;
                }
                log << "pairing with " << host << ":" << port << " failed: " << (why.empty() ? "no reply" : why)
                    << "\n" << std::flush;
                if (++failures >= 3) break;
                nap(5000);
            }
            if (cfg.token.empty()) {
                if (discovering) host.clear();
                else nap(10000);
                continue;
            }
        }
        WorkerMessage hello;
        hello.type = MessageType::Hello;
        hello.token = cfg.token;
        hello.client_id = cfg.id;
        hello.fields["role"] = "worker";
        hello.fields[std::string(kWorkerCapsField)] = caps_text;
        int failures = 0;
        bool joined_now = false;
        PayloadVault vault;
        WorkerAgent agent([&transport](const WorkerMessage& m) { return transport.send(m); },
                          cfg.token, cfg.id, vault, run);
        // OSP-COMPUTE-07: extra slots claim and run jobs in parallel.
        std::atomic<bool> session_stop{false};
        std::vector<std::thread> slot_threads;
        std::mutex log_mu;
        for (int sl = 1; sl < cfg.slots; ++sl)
            slot_threads.emplace_back([&, sl] {
                PayloadVault slot_vault;
                WorkerAgent slot_agent([&transport](const WorkerMessage& m) { return transport.send(m); },
                                       cfg.token, cfg.id, slot_vault, run);
                while (!stop && !session_stop) {
                    const auto out = slot_agent.poll_once();
                    if (out.had_work) {
                        std::lock_guard<std::mutex> l(log_mu);
                        log << "[slot " << sl + 1 << "] " << out.detail << "\n" << std::flush;
                    } else {
                        for (int t = 0; t < cfg.idle_sleep_ms && !stop && !session_stop; t += 100)
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                }
            });
        auto last_hello = std::chrono::steady_clock::time_point{};
        while (more()) {
            ++cycles;
            if (std::chrono::steady_clock::now() - last_hello > std::chrono::seconds(15)) {
                last_hello = std::chrono::steady_clock::now();
                const WorkerMessage r = transport.send(hello);
                if (r.type == MessageType::Ack) {
                    failures = 0;
                    if (!joined_now) {
                        joined_now = true;
                        std::lock_guard<std::mutex> l(mu);
                        joined = host + ":" + std::to_string(port);
                        log << "joined " << joined << " as " << cfg.id << "\n" << std::flush;
                    }
                } else {
                    auto it = r.fields.find("detail");
                    log << "coordinator " << host << ":" << port << " refused/unreachable: "
                        << (it != r.fields.end() ? it->second : std::string("no reply")) << "\n"
                        << std::flush;
                    if (++failures >= 3) break;
                    nap(5000);
                    continue;
                }
            }
            const auto out = agent.poll_once();
            if (out.had_work) {
                std::lock_guard<std::mutex> l(log_mu);
                log << (cfg.slots > 1 ? "[slot 1] " : "") << out.detail << "\n" << std::flush;
            }
            if (!out.had_work) nap(cfg.idle_sleep_ms);
        }
        session_stop = true;
        for (auto& th : slot_threads) th.join();
        {
            std::lock_guard<std::mutex> l(mu);
            joined.clear();
        }
        if (!more()) break;
        if (discovering) {
            log << "lost the coordinator - listening for beacons again\n" << std::flush;
            host.clear();
        } else {
            nap(10000);
        }
    }
    beacon.stop();
    listener.stop();
    return 0;
}

}  // namespace osp
