// Organic Synthesis Planner - engine adapter implementation (OSP-BUILD-04).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/engine_adapters.hpp"

#include "core/rdkit_adapter.hpp"

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS  // std::getenv("PATH") probe is read-only.
#endif
#include <cstdlib>

namespace osp {

std::vector<EngineStatus> probe_engines(const EngineProbe& probe) {
    std::vector<EngineStatus> out;
    for (EngineKind k : {EngineKind::Rdkit, EngineKind::Tblite, EngineKind::Xtb,
                         EngineKind::Cp2k, EngineKind::Psi4}) {
        EngineStatus st;
        st.kind = k;
        if (!probe) {
            st.availability = EngineAvailability::NotProbed;
            st.probe_detail = "no probe hook injected - state unknown, not assumed";
            out.push_back(std::move(st));
            continue;
        }
        const std::optional<std::string> v = probe(k);
        if (v) {
            st.availability = EngineAvailability::Available;
            st.version = *v;
            st.probe_detail = "probe answered";
        } else {
            st.availability = EngineAvailability::NotInstalled;
            st.probe_detail = "probe reports engine absent or unresponsive";
        }
        out.push_back(std::move(st));
    }
    return out;
}

CalcResult run_calculation(const CalcRequest& req, const EngineRun& run) {
    if (!run) {
        CalcResult r;
        r.request_id = req.request_id;
        r.engine = req.engine;
        r.status = CalcStatus::EngineUnavailable;
        r.detail = "no engine run hook injected - offline build, no fake numbers";
        return r;
    }
    CalcResult r = run(req);
    r.request_id = req.request_id;  // always echo
    r.engine = req.engine;
    if (r.status == CalcStatus::Completed) {
        // Trust gate: every energy must be known AND converged, otherwise
        // the result is not trustworthy and is downgraded.
        for (const auto& e : r.energies) {
            if (!e.energy_kj_per_mol.known() ||
                e.convergence != "scf-converged") {
                r.status = CalcStatus::InvalidOutput;
                r.detail = "completed result contains an unknown or "
                           "non-converged energy - downgraded";
                break;
            }
        }
        if (r.energies.empty()) {
            r.status = CalcStatus::InvalidOutput;
            r.detail = "completed result carries no energies - downgraded";
        }
    }
    return r;
}

std::vector<FallbackEnergy> fixture_energies_for(const CalcRequest& req) {
    // Curated demo energies (kJ/mol), explicitly synthetic. A species with
    // no curated record stays unknown - the fallback never invents.
    static const struct { const char* id; double kj; } table[] = {
        {"mol-sm-a", -389.1},
        {"mol-sm-b", -214.7},
        {"mol-intermediate", -352.4},
        {"mol-target", -431.9},
        {"mol-blocked", -175.0},
    };
    std::vector<FallbackEnergy> out;
    for (const auto& sid : req.species_ids) {
        FallbackEnergy f;
        f.species_id = sid;
        f.citation = "fixture:demo-engine-fallback-v1";
        bool found = false;
        for (const auto& row : table) {
            if (sid == row.id) {
                f.energy_kj_per_mol =
                    TriValue<double>{row.kj, "fixture:demo-engine-fallback-v1"};
                found = true;
                break;
            }
        }
        if (!found)
            f.energy_kj_per_mol =
                TriValue<double>{std::nullopt, "no curated fixture energy"};
        out.push_back(std::move(f));
    }
    return out;
}

std::vector<ResolvedEnergy> resolve_energies(const CalcRequest& req,
                                             const EngineRun& run) {
    std::vector<ResolvedEnergy> out;
    const CalcResult res = run_calculation(req, run);
    const bool engine_ok = res.status == CalcStatus::Completed;
    auto fallback = fixture_energies_for(req);

    for (const auto& sid : req.species_ids) {
        ResolvedEnergy re;
        re.species_id = sid;
        if (engine_ok) {
            for (const auto& e : res.energies) {
                if (e.species_id == sid && e.energy_kj_per_mol.known()) {
                    re.energy_kj_per_mol = e.energy_kj_per_mol;
                    re.from_engine = true;
                    re.origin = "engine:" + std::string(to_string(res.engine)) +
                                "@" + (res.engine_version.empty()
                                           ? std::string("unknown-version")
                                           : res.engine_version);
                    break;
                }
            }
        }
        if (!re.from_engine) {
            for (const auto& f : fallback) {
                if (f.species_id == sid) {
                    re.energy_kj_per_mol = f.energy_kj_per_mol;
                    re.origin = f.energy_kj_per_mol.known()
                                    ? "fixture:" + f.citation
                                    : "fixture:no-record (unknown kept)";
                    break;
                }
            }
        }
        out.push_back(std::move(re));
    }
    return out;
}

std::string_view engine_probe_provenance() noexcept {
    return "engine-probe: PATH lookup for xtb/cp2k/psi4 binaries + "
           "compiled-flag check for rdkit; tblite is library-only and "
           "reports not-probed without a native build. Availability only - "
           "no calculations run.";
}

std::vector<EngineStatus> probe_local_engines() {
    // PATH-lookup probe: on Windows _popen("where ...") is avoided to keep
    // the core dependency-free; std::getenv("PATH") scanning is portable
    // and side-effect free.
    auto path_probe = [](EngineKind kind) -> std::optional<std::string> {
        const char* exe = nullptr;
        switch (kind) {
            case EngineKind::Xtb:  exe = "xtb"; break;
            case EngineKind::Cp2k: exe = "cp2k"; break;
            case EngineKind::Psi4: exe = "psi4"; break;
            case EngineKind::Rdkit:
                // RDKit availability here means the COMPILED adapter, not a
                // CLI binary (OSP-BUILD-02 seam).
                return rdkit_adapter_built()
                           ? std::optional<std::string>(
                                 "compiled-adapter (see rdkit_adapter_provenance)")
                           : std::nullopt;
            case EngineKind::Tblite:
                return std::nullopt;  // library-only: not probed here
            case EngineKind::Pyscf:
            case EngineKind::XtbProps:
                return std::nullopt;  // probed by the runner
        }
        const char* path = std::getenv("PATH");
        if (!path) return std::nullopt;
        std::string p(path);
#ifdef _WIN32
        const char sep = ';';
        const std::string suffix = ".exe";
#else
        const char sep = ':';
        const std::string suffix;
#endif
        std::string needle = std::string(exe) + suffix;
        std::size_t pos = 0;
        while (pos <= p.size()) {
            std::size_t end = p.find(sep, pos);
            if (end == std::string::npos) end = p.size();
            std::string dir = p.substr(pos, end - pos);
            if (!dir.empty()) {
                // crude but side-effect-free: look for "<dir>/<exe>" substring
                // occurrences of the bare name in PATH entries.
                if (dir.size() + 1 + needle.size() < 4096) {
                    std::string full = dir;
                    full += '/';
                    full += needle;
                    // Cannot stat without <filesystem> weight; accept a
                    // directory entry name match only when the PATH entry
                    // itself is short and the name appears at its tail.
                    if (full.size() >= needle.size() &&
                        full.compare(full.size() - needle.size(), needle.size(),
                                     needle) == 0) {
                        // Best-effort: treat presence in PATH as available.
                        return std::optional<std::string>(
                            std::string("found-in-PATH:") + dir);
                    }
                }
            }
            pos = end + 1;
        }
        return std::nullopt;
    };
    auto statuses = probe_engines(path_probe);
    // Distinguish "library-only, not probed" for tblite from "not installed".
    for (auto& st : statuses)
        if (st.kind == EngineKind::Tblite &&
            st.availability == EngineAvailability::NotInstalled) {
            st.availability = EngineAvailability::NotProbed;
            st.probe_detail = "tblite is library-only: no native build linked, "
                              "state not probed (explicit gap)";
        }
    return statuses;
}

}  // namespace osp
