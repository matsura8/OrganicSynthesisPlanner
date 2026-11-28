// Organic Synthesis Planner - command-line demo (first draft + CAS lookup).
// SPDX-License-Identifier: Apache-2.0
//
// Demonstrates route comparison and the offline CAS Registry Number lookup
// over the synthetic fixture datasets only. No network, no live chemistry,
// no model. All numbers and substance labels are illustrative.
// Uses only <iostream>/<string> so the project builds under strict C++20
// on MSVC, clang and gcc without format-library availability differences.
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/cas.hpp"
#include "core/osp/cas_fixtures.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/ranking.hpp"
#include "core/osp/sources.hpp"
#include "core/osp/workbench.hpp"
#include "core/rdkit_adapter.hpp"
#include "core/osp/scheduler.hpp"
#include "core/osp/worker.hpp"

namespace {

void print_usage() {
    std::cout <<
        "osp_cli - synthetic route-comparison demo (fixture data only)\n"
        "usage: osp_cli [--target <molecule-id>] [--objective <name>]\n"
        "               [--prefer-safer-reagents] [--list-targets]\n"
        "               [--list-workbench] [--compute-demo]\n"
        "       osp_cli --cas-lookup <query>   (CAS number or substance name;\n"
        "               offline lookup over explicitly synthetic fixtures)\n"
        "objectives: reagent-cost | energy | step-count | safer-reagents\n"
        "All cost/energy/hazard values are SYNTHETIC fixtures, not predictions.\n";
}

std::string fmt_money(const osp::TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << *v.value << " USD";
    return os.str();
}

std::string fmt_energy(const osp::TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(1);
    os << *v.value << " kJ/mol";
    return os.str();
}

std::string num(int n) { std::ostringstream os; os << n; return os.str(); }

void print_route(const osp::RankedRoute& r, const osp::Dataset& ds, int rank) {
    std::cout << "#" << rank << " " << r.route_name << " [" << r.route_id
              << "]  steps=" << r.facts.step_count
              << "  cost=" << fmt_money(r.facts.total_cost_usd)
              << "  energy=" << fmt_energy(r.facts.total_energy_kj) << "\n";
    if (r.facts.unknown_cost_fields > 0)
        std::cout << "     unknown cost fields: " << r.facts.unknown_cost_fields
                  << " (kept explicit, not zero-filled)\n";
    if (r.facts.unknown_energy_fields > 0)
        std::cout << "     unknown energy fields: " << r.facts.unknown_energy_fields
                  << " (kept explicit, not zero-filled)\n";
    for (const auto& rid : r.facts.reagent_ids) {
        const osp::Reagent* re = ds.find_reagent(rid);
        if (!re) continue;
        std::cout << "     reagent " << re->name << "  hazard="
                  << osp::to_string(re->hazard);
        if (re->hazard == osp::HazardStatus::Unknown)
            std::cout << " (no hazard record - not assumed safe)";
        std::cout << "\n";
    }
}

// Offline CAS lookup demo. Prints every candidate with its source label and
// confidence; ambiguity is reported explicitly, never resolved silently.
int run_cas_lookup(std::string_view query) {
    const osp::LookupTable table = osp::make_synthetic_cas_lookup_table();
    const osp::LookupResult res = table.lookup(query);

    std::cout << "=== CAS lookup (offline, synthetic fixtures only) ===\n";
    std::cout << "query:      " << res.query << "\n";
    std::cout << "provenance: " << osp::synthetic_cas_provenance() << "\n";

    if (res.query_was_cas) {
        std::cout << "query parsed as a valid CAS Registry Number: "
                  << res.normalized_query << "\n";
    } else if (res.query_looked_cas) {
        std::cout << "query looked CAS-like (" << res.normalized_query
                  << ") but was rejected: " << osp::to_string(res.cas_reject)
                  << "\n";
    }

    if (res.candidates.empty()) {
        std::cout << "no candidates found (no match in the synthetic table)\n";
        return 0;
    }
    if (res.ambiguous)
        std::cout << "note: several equally-good candidates - review them, "
                     "the first one is not silently assumed correct.\n";

    int rank = 0;
    for (const auto& hit : res.candidates) {
        const auto& rec = hit.record;
        std::cout << "#" << ++rank << " " << rec.preferred_name << "  "
                  << rec.cas.dotted() << "  match="
                  << osp::to_string(hit.kind)
                  << "  confidence=" << osp::to_string(rec.confidence)
                  << "  source=" << osp::to_string(rec.source) << "\n";
        std::cout << "     ref: " << rec.source_ref << "\n";
        if (!rec.synonyms.empty()) {
            std::cout << "     synonyms:";
            for (const auto& s : rec.synonyms) std::cout << " '" << s << "'";
            std::cout << " (synthetic labels)\n";
        }
        if (!rec.smiles_hint.empty())
            std::cout << "     smiles hint: " << rec.smiles_hint
                      << " (human label only; core does not parse)\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const osp::Dataset ds = osp::make_synthetic_dataset();
    std::string target = "mol-target";
    std::string objective = "reagent-cost";
    bool prefer_safer = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto next = [&](std::string& out) {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << a << "\n";
                return false;
            }
            out = argv[++i];
            return true;
        };
        if (a == "--help" || a == "-h") { print_usage(); return 0; }
        if (a == "--cas-lookup") {
            std::string query;
            if (!next(query)) return 2;
            return run_cas_lookup(query);
        }
        if (a == "--target") { if (!next(target)) return 2; continue; }
        if (a == "--objective") { if (!next(objective)) return 2; continue; }
        if (a == "--prefer-safer-reagents") { prefer_safer = true; continue; }
        if (a == "--list-targets") {
            for (const auto& m : ds.molecules)
                std::cout << m.id << " (" << m.name << ")\n";
            return 0;
        }
        if (a == "--compute-demo") {
            // OSP-BUILD-05: multicore scheduler + CUDA capability receipt
            // + opt-in loopback worker, all over injected hooks and
            // synthetic demo payloads. No engine I/O, no sockets opened.
            std::cout << "compute demo (synthetic payloads, offline)\n";
            std::cout << "  workers: " << osp::default_worker_count() << " ("
                      << osp::worker_count_policy() << ")\n";
            osp::ComputeScheduler sched(osp::default_worker_count());
            for (int j = 0; j < 4; ++j) {
                osp::ComputeJob job;
                job.request.engine = osp::EngineKind::Tblite;
                job.request.method = "gfn2";
                job.request.charge_spin = "0 / singlet";
                job.request.solvent_model = "gas";
                job.request.species_ids = {"demo-mol-a", "demo-mol-b"};
                job.request.request_id = "demo-" + std::to_string(j);
                job.body = [](const osp::CalcRequest& r,
                              const osp::JobContext&) {
                    osp::CalcResult res;
                    res.request_id = r.request_id;
                    res.engine = r.engine;
                    res.status = osp::CalcStatus::Completed;
                    res.engine_version = "canned-1.0";
                    osp::CalcEnergy e;
                    e.species_id = r.species_ids[0];
                    e.energy_kj_per_mol =
                        osp::TriValue<double>{-100.0, "fixture:synthetic"};
                    e.convergence = "scf-converged";
                    res.energies.push_back(e);
                    return res;
                };
                sched.submit(std::move(job));
            }
            sched.wait_idle();
            for (const auto& o : sched.outcomes())
                std::cout << "  job " << o.request_id << ": "
                          << osp::to_string(o.status) << "\n";
            std::cout << "  cuda build: " << osp::cuda_support_detail()
                      << "\n";
            auto cuda = osp::probe_cuda(osp::CudaProbe{});
            std::cout << "  cuda probe: " << osp::to_string(cuda.availability)
                      << " - " << cuda.detail << "\n";
            auto xtb = osp::decide_acceleration(osp::EngineKind::Xtb, cuda);
            std::cout << "  xtb mode: " << xtb.mode << " (" << xtb.reason
                      << ")\n";
            osp::PayloadVault vault;
            osp::WorkerService::Config cfg;
            cfg.auth_token = "demo-token";
            osp::WorkerService svc(cfg, vault);
            osp::LoopbackTransport transport(svc);
            osp::WorkerClient client(transport, "demo-token", "cli-demo");
            std::cout << "  worker hello: "
                      << (client.hello() ? "ok" : "rejected") << "\n";
            std::cout << "  " << osp::worker_protocol_provenance() << "\n";
            return 0;
        }
        if (a == "--list-workbench") {
            for (const auto& e : osp::make_synthetic_workbench_entries())
                std::cout << e.molecule.id << " stereo="
                          << osp::to_string(e.molecule.stereo)
                          << " source=" << e.source << "\n";
            std::cout << "provenance: "
                      << osp::synthetic_workbench_provenance() << "\n";
            return 0;
        }
        std::cerr << "unknown argument: " << a << "\n";
        print_usage();
        return 2;
    }

    const auto obj = osp::parse_objective(objective);
    if (!obj) {
        std::cerr << "unknown objective: " << objective << "\n";
        print_usage();
        return 2;
    }

    // Validate the fixture world before using it; issues go to stderr so the
    // ranked table on stdout stays clean.
    for (const auto& issue : osp::validate_molecules(ds.molecules))
        std::cerr << "[validate:molecule] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    for (const auto& issue : osp::validate_dataset(ds))
        std::cerr << "[validate:dataset] " << issue.molecule_id << ": "
                  << issue.message << "\n";

    osp::RankingRequest req;
    req.primary = *obj;
    req.prefer_safer_reagents = prefer_safer;

    const osp::RankingResult res = osp::rank_routes(ds, target, req);

    std::cout << "=== Organic Synthesis Planner (first draft) ===\n";
    std::cout << "dataset:    " << ds.name << "\n";
    std::cout << "provenance: " << ds.provenance << "\n";
    std::cout << "target:     " << target << "\n";
    std::cout << "objective:  " << objective << "\n";
    std::cout << "safer-reagents filter: "
              << (prefer_safer ? "ON (caution and unknown hazards excluded)" : "OFF")
              << "\n\n";

    if (res.ranked.empty()) {
        switch (res.empty_reason) {
            case osp::NoRouteReason::FilteredOut:
                std::cout << "No eligible routes: the safer-reagents filter removed "
                          << res.filtered_out_count << " candidate route(s).\n";
                break;
            case osp::NoRouteReason::NoCandidateRoutes:
                std::cout << "No routes found for target '" << target << "'.\n";
                break;
            default:
                std::cout << "No routes.\n";
        }
        return 0;
    }

    int rank = 0;
    for (const auto& r : res.ranked) print_route(r, ds, ++rank);

    if (res.ties_present)
        std::cout << "\nnote: at least two routes tie on every objective; "
                     "ordering between them is by route id (stable).\n";
    if (res.filtered_out_count > 0)
        std::cout << "\nfiltered out by safer-reagents toggle: "
                  << res.filtered_out_count << " route(s).\n";
    return 0;
}
