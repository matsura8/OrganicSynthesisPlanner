// Organic Synthesis Planner - command-line demo (first draft + CAS lookup).
// SPDX-License-Identifier: Apache-2.0
//
// Demonstrates route comparison and the offline CAS Registry Number lookup
// over the synthetic fixture datasets only. No network, no live chemistry,
// no model. All numbers and substance labels are illustrative.
// Uses only <iostream>/<string> so the project builds under strict C++20
// on MSVC, clang and gcc without format-library availability differences.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <charconv>
#include <csignal>
#include <map>
#include <mutex>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "core/osp/json_lite.hpp"
#include "core/osp/cas.hpp"
#include "core/osp/cas_cache.hpp"
#include "core/osp/cas_fixtures.hpp"
#include "core/osp/cas_resolver.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/evidence.hpp"
#include "core/osp/ranking.hpp"
#include "core/osp/route_compare.hpp"
#include "core/osp/search_fixtures.hpp"
#include "core/osp/sources.hpp"
#include "core/osp/workbench.hpp"
#include "core/rdkit_adapter.hpp"
#include "core/osp/scheduler.hpp"
#include "core/osp/cuda_probe.hpp"
#include "core/osp/compute_dispatch.hpp"
#include "core/osp/worker.hpp"
#include "core/osp/worker_net.hpp"
#include "core/osp/calibration_compare.hpp"
#include "core/osp/engine_adapters.hpp"
#include "core/osp/external_compute.hpp"
#include "core/osp/eval_extract.hpp"
#include "core/osp/inference.hpp"
#include "core/osp/model_eval.hpp"
#include "core/osp/recipe_ladder.hpp"
#include "core/osp/release.hpp"
#include "core/osp/geometry.hpp"
#include "core/osp/structure_check.hpp"
#include "engines/osp/xtb_runner.hpp"
#include "core/osp/discovery.hpp"
#include "engines/osp/research_engines.hpp"
#include "engines/osp/runner.hpp"
#include "engines/osp/slurm.hpp"
#include "reactions/osp/precedent_routes.hpp"
#include "reactions/osp/reaction_db.hpp"
#include <filesystem>

namespace {

int run_slurm_cli(int argc, char** argv) {
    const std::string_view command = argv[0];
    auto usage = [] {
        std::cerr << "Invalid Slurm command. See osp_cli --help or docs/EXTERNAL-SLURM.md.\n";
        return 2;
    };
    if (argc < 2) return usage();
    if (command == "--slurm-probe" ? argc != 2 : argc < 4) return usage();
    const osp::SlurmConnector connector({argv[1], argc >= 4 ? argv[2] : ""});
    osp::SlurmResult result;
    if (command == "--slurm-probe") {
        result = connector.probe();
    } else if (command == "--slurm-submit") {
        if (argc < 5) return usage();
        osp::SlurmSubmission request;
        request.key = argv[3];
        request.script = argv[4];
        auto positive = [](std::string_view value, int& number) {
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
            return parsed.ec == std::errc() && parsed.ptr == value.data() + value.size() && number > 0;
        };
        for (int i = 5; i < argc; i += 2) {
            if (i + 1 == argc) return usage();
            const std::string_view flag = argv[i];
            const char* value = argv[i + 1];
            if (flag == "--account") request.account = value;
            else if (flag == "--partition") request.partition = value;
            else if (flag == "--input") request.inputs.emplace_back(value);
            else if (flag == "--time") {
                if (!positive(value, request.wall_minutes)) return usage();
            } else if (flag == "--cpus") {
                if (!positive(value, request.cpus_per_task)) return usage();
            } else {
                return usage();
            }
        }
        result = connector.submit(request);
    } else if (command == "--slurm-status" && argc == 4) {
        result = connector.status(argv[3]);
    } else if (command == "--slurm-cancel" && argc == 4) {
        result = connector.cancel(argv[3]);
    } else if (command == "--slurm-fetch" && argc == 6) {
        result = connector.fetch(argv[3], argv[4], argv[5]);
    } else {
        return usage();
    }
    if (!result.ok) {
        std::cerr << result.detail << '\n';
        return 1;
    }
    std::cout << "{\"state\":" << osp::json_quote(result.state);
    auto field = [](std::string_view name, const std::string& value) {
        if (!value.empty()) std::cout << ',' << osp::json_quote(name) << ':' << osp::json_quote(value);
    };
    field("job_id", result.job_id);
    field("exit_code", result.exit_code);
    field("elapsed_seconds", result.elapsed_seconds);
    field("allocated_cpus", result.allocated_cpus);
    field("detail", result.detail);
    std::cout << "}\n";
    return 0;
}


void print_usage() {
    std::cout <<
        "osp_cli - synthetic route-comparison demo (fixture data only)\n"
        "usage: osp_cli [--target <molecule-id>] [--objective <name>]\n"
        "               [--prefer-safer-reagents] [--list-targets]\n"
        "               [--list-workbench] [--search-routes] [--retrieve <query>]\n"
        "               [--compute-demo] [--recipe-ladder [--holdout <dim>]]\n"
        "       osp_cli --cas-lookup <query>   (CAS number or substance name;\n"
        "               cache-first offline resolution over fixtures + local\n"
        "               cache; shows cached/source choice, provenance,\n"
        "               ambiguity and mixture/salt/stereo explicitly)\n"
        "       osp_cli --cas-resolve <query> --select <N> [--cache <path>]\n"
        "               (explicitly selects candidate N, never auto-picks\n"
        "               when ambiguous; --cache loads a persistent TSV cache)\n"
        "       osp_cli --cas-cache-path       (prints $OSP_CAS_CACHE_PATH or\n"
        "               the default osp-cas-cache.tsv path)\n"
        "       osp_cli --cas-cache-init <path>  (writes the synthetic fixture\n"
        "               table into a persistent cache file for offline demos)\n"
        "       osp_cli --cas-cache-stats <path> (loads a cache file and prints\n"
        "               record/mixture/salt/unknown-stereo counts + issues)\n"
        "       osp_cli --search-routes        (bounded search over the approved\n"
        "               reviewed low-risk route graph + inventory, with all four\n"
        "               objectives, batch heat/energy, inventory price provenance,\n"
        "               yield-scaled accounting, evidence and abstentions;\n"
        "               --objective, --prefer-safer-reagents, --target,\n"
        "               --batch-mol, --export-csv, --export-step-csv apply)\n"
        "       osp_cli --list-supported-targets (approved search targets with\n"
        "               buyable/synthesis support detail; unsupported targets\n"
        "               abstain explicitly under --search-routes)\n"
        "       osp_cli --step-evidence [--target <id>]  (per-step groups,\n"
        "               conditions/solvent, byproducts and LC/distillation\n"
        "               feasibility with source evidence and uncertainty;\n"
        "               unknowns and unsupported options explicit)\n"
        "       osp_cli --retrieve <query>     (local demo retrieval index with\n"
        "               source/operation permission metadata)\n"
        "       osp_cli --retrieve-licensed <query>  (licensed ORD/Lowe/\n"
        "               permitted-lit demo index with versioned provenance,\n"
        "               review/attribution and training/redistribution flags)\n"
        "       osp_cli --list-licensed-sources  (approved retrieval sources\n"
        "               with permissions, version, license and provenance)\n"
        "       osp_cli --recipe-ladder [--holdout <dim>]  (fixed semi/DFT/wavefunction\n"
        "               baselines vs interpretable selector on synthetic molecular\n"
        "               fixtures; grouped holdout metrics + actual engine availability)\n"
        "       osp_cli --compute-capabilities  (portable host snapshot: local\n"
        "               engines via PATH lookup, CUDA via native probe when\n"
        "               compiled else NotProbed, worker policy; offline)\n"
        "       osp_cli --compute-dispatch  (deterministic first-principles\n"
        "               batch over the multicore scheduler using synthetic\n"
        "               captured-output runners; CPU fallback explicit)\n"
        "       osp_cli --worker-serve <bind-ip> <port>  (compute coordinator;\n"
        "                 needs OSP_WORKER_TOKEN; 0.0.0.0 accepts remote peers)\n"
        "                 add --payload-transfer to ship jobs to remote workers,\n"
        "                 --announce for LAN discovery, --token-file F, --name N\n"
        "       osp_cli --runner [--server host:port] [--id NAME] [--token-file F] [--pair PIN]\n"
        "                 [--announce-to ip,...] [--no-announce] [--threads N] [--slots N]\n"
        "                 (compute runner: finds the coordinator by discovery when no\n"
        "                 --server is given; reports CPUs, CUDA GPUs and engines)\n"
        "       osp_cli --slurm-probe HOST\n"
        "       osp_cli --slurm-submit HOST ROOT KEY SCRIPT --account A --time MIN\n"
        "                 [--partition P] [--cpus N] [--input FILE]...\n"
        "       osp_cli --slurm-status HOST ROOT KEY\n"
        "       osp_cli --slurm-cancel HOST ROOT KEY\n"
        "       osp_cli --slurm-fetch HOST ROOT KEY FILE DEST_DIR\n"

        "       osp_cli --discover [seconds]  (list coordinators and runners on the LAN)\n"
        "       osp_cli --worker-submit <host> <port> <job> <engine> <method> <sp1,sp2,...> [--split]\n"
        "                 (--split divides up to 64 species across the runner pool by speed;\n"
        "                 engine pyscf takes methods like B3LYP/def2-SVP or MP2/cc-pVDZ)\n"
        "       osp_cli --worker-submit-xyz <host> <port> <job> <molecules.json> [--split]\n"
        "               [--engine xtbprops|pyscfprops] [--method M] [--solvent S] [--charge-spin \"q / mult\"]\n"
        "                 [--method gfn2|gfn1] [--solvent gas|alpb(water)]  (xtb optimisation +\n"
        "                 properties for 3D structures on the runner pool)\n"
        "       osp_cli --worker-result <host> <port> <job>  (xtbprops/pyscfprops results as JSON)\n"
        "       osp_cli --worker-cancel <host> <port> <job>  (cancel a job or the unfinished parts of a batch)\n"
        "       osp_cli --worker-pair <host> <port> list|approve CODE|reject CODE|pin|revoke ID\n"
        "                 [--token-file F]  (runner pairing: join requests, one-time PINs)\n"
        "       osp_cli --worker-clients <host> <port> [--token-file F]  (roster + discovered\n"
        "                 runners with CUDA status)\n"
        "       osp_cli --worker-join <host> <port> <client-id> [--run synthetic|xtb]\n"
        "                 [--xtb PATH] [--scratch DIR] [--threads N] [--beats N]\n"
        "                 (standby heartbeat, or execute claimed jobs)\n"
        "       osp_cli --xtb-probe  (locate xtb, list species with geometries)\n"
        "       osp_cli --xtb-run <species,...> [gfn1|gfn2]  (local xtb single points)\n"
        "       osp_cli --xtb-opt <SMILES|starter-id> [gfn1|gfn2]  (xtb geometry optimisation)\n"
        "       osp_cli --rxn-info | --rxn-search \"+ester -carboxylic_acid yield>=70\"\n"
        "               | --rxn-target <SMILES>  (ORD reaction database, OSP_REACTION_DB)\n"
        "               | --rxn-route <SMILES> [--depth N] [--routes N] [--no-templates]\n"
        "       osp_cli --research <pyscf|tblite> <file.xyz|SMILES> [key=value ...]\n"
        "               [--params preset.json] [--charge N] [--mult N] [--keep-scratch]\n"
        "       osp_cli --research-params <pyscf|tblite>  (every editable parameter)\n"
        "       osp_cli --rxn-assess \"<reactant>.<reactant>[>>product]\" [--json]\n"
        "                 (which reactions the molecules can undergo, ranked by computed\n"
        "                 chance of >= 80 % yield; OSP_RXNMODEL_PYTHON = Python with RDKit)\n"
        "                 (multi-step routes from ORD precedents + retro-templates)\n"
        "       osp_cli --xtb-conformers <SMILES|starter-id> [gfn1|gfn2] [--max N]\n"
        "                 (conformer search: lowest-energy shape and other minima)\n"
        "       osp_cli --worker-submit <host> <port> <job-id> <engine> <method> <species,...>\n"
        "       osp_cli --worker-status <host> <port> <job-id>\n"
        "       osp_cli --geometry <SMILES|starters>  (optimised bond lengths/angles)\n"
        "       osp_cli --check <SMILES|starters>  (bond-count/structure check; exit 1 on errors)\n"
        "       osp_cli --worker-net-demo  (hermetic localhost TCP worker demo:\n"
        "               ephemeral 127.0.0.1 coordinator + typed client +\n"
        "               allowlisted worker agent over synthetic payloads;\n"
        "               opt-in, no public bind, nothing persists)\n"
        "       osp_cli --inference-demo     (one synthetic evidence-assist\n"
        "               exchange through a test double: status, claims,\n"
        "               validation, strict schema check; offline)\n"
        "       osp_cli --inference-eval     (offline model-eval-v1 suite over\n"
        "               test doubles: refusals, abstention, citations;\n"
        "               prints per-case results + digest; offline)\n"
        "       osp_cli --inference-export <path>  (stage validated exchanges\n"
        "               as tuning JSONL for a FUTURE fine-tune; training\n"
        "               stays disabled; keep the file outside Git; offline)\n"
        "       osp_cli --inference-readiness  (static readiness checklist +\n"
        "               operator smoke command; never probes; offline)\n"
        "       osp_cli --version            (project version + compiled\n"
        "               RDKit/CUDA state + license; offline, no probing)\n"
        "       osp_cli --release-check      (static release assessment:\n"
        "               version, build config, license inventory, install\n"
        "               layout, acceptance checklist; offline)\n"
        "       osp_cli --decode <format> <structure>     (workbench decode via the\n"
        "               active codec: RDKit when compiled, else the fixture\n"
        "               educational allowlist; same path as the Qt workbench)\n"
        "       osp_cli --roundtrip <format> <structure>  (decode + encode +\n"
        "               re-decode with stereo/mixture stability; same path as Qt)\n"
        "       osp_cli --decode-file <format> <path>     (as --decode, reading the\n"
        "               structure from a local file: use for MOL/SDF blocks)\n"
        "       osp_cli --roundtrip-file <format> <path>  (as --roundtrip from file)\n"
        "formats: smiles | mol | sdf\n"
        "objectives: reagent-cost | energy | step-count | safer-reagents\n"
        "holdout dims: paper | patent-family | scaffold (default scaffold)\n"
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

// Bounded route search + comparison over the approved reviewed low-risk
// route graph (OSP-APP-04). Prints every distinct route with all four
// objectives (safer eligibility, reagent expense, heat/energy, fewest
// steps), batch heat duties, inventory price provenance, evidence and
// uncertainty. Unsupported targets and missing review evidence abstain
// explicitly (no ranking presented). Same compare_routes() entry point as
// the desktop workbench and the CTest checks.
int run_search_routes(const osp::Dataset& ds, const std::string& target,
                      const std::string& objective, bool prefer_safer,
                      double batch_mol_override,
                      const std::string& export_csv,
                      const std::string& export_step_csv) {
    const auto obj = osp::parse_objective(objective);
    if (!obj) {
        std::cerr << "unknown objective: " << objective << "\n";
        return 2;
    }
    const osp::Dataset approved_ds = osp::make_approved_dataset();
    const osp::TemplateCorpus approved_corpus = osp::make_approved_corpus();
    const osp::Inventory approved_inv = osp::make_approved_inventory();
    for (const auto& issue : osp::validate_approved_graph(
             approved_ds, approved_corpus, approved_inv))
        std::cerr << "[validate:approved] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    for (const auto& issue : osp::validate_energetics_board(
             osp::make_approved_energetics_board()))
        std::cerr << "[validate:energetics] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    for (const auto& issue : osp::validate_yield_board(
             osp::make_approved_yield_board()))
        std::cerr << "[validate:yields] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    for (const auto& issue : osp::validate_separation_energy_board(
             osp::make_approved_separation_energy_board()))
        std::cerr << "[validate:sep-energy] " << issue.molecule_id << ": "
                  << issue.message << "\n";

    osp::SearchOptions opt;
    opt.primary = *obj;
    opt.prefer_safer_reagents = prefer_safer;
    osp::RouteComparison cmp;
    if (batch_mol_override > 0.0) {
        osp::Scenario sc = osp::make_approved_scenario();
        sc.batch_mol = batch_mol_override;
        cmp = osp::compare_routes(
            approved_ds, approved_corpus, approved_inv, sc,
            osp::make_approved_board(), osp::make_approved_retrieval_index(),
            target, osp::SearchBounds{}, opt);
    } else {
        cmp = osp::compare_routes(target, osp::SearchBounds{}, opt);
    }
    const osp::SearchReport& rep = cmp.search;

    std::cout << "=== bounded route search (approved fixtures, synthetic) ===\n";
    std::cout << "target:     " << target << "\n";
    std::cout << "objective:  " << objective << "\n";
    std::cout << "safer-reagents guard: " << (prefer_safer ? "ON" : "OFF") << "\n";
    std::cout << "provenance: " << cmp.provenance << "\n";
    std::cout << "scenario:   " << cmp.scenario.name << " - "
              << cmp.scenario.provenance << "\n";
    std::cout << "support:    "
              << osp::support_detail(approved_ds, approved_corpus,
                                     approved_inv, target)
              << "\n";
    std::cout << "expansions: " << rep.expansions_used
              << "  templates considered: " << rep.templates_considered
              << "  bounds hit: " << (rep.bounds_hit ? "yes" : "no") << "\n";
    if (!rep.stop_reasons.empty()) {
        std::cout << "stop reasons:";
        for (auto s : rep.stop_reasons) std::cout << " " << osp::to_string(s);
        std::cout << "\n";
    }
    if (cmp.abstention.abstained) {
        std::cout << osp::format_abstention(cmp.abstention) << "\n";
        const auto supported = osp::list_supported_targets(
            approved_ds, approved_corpus, approved_inv);
        std::cout << "supported targets:";
        for (const auto& id : supported) std::cout << " " << id;
        std::cout << "\n";
        return 0;
    }
    if (cmp.compared.empty()) {
        std::cout << "no routes ("
                  << (rep.empty_reason == osp::NoRouteReason::FilteredOut
                          ? "safer-reagents guard removed " +
                                std::to_string(rep.filtered_out_count) +
                                " route(s)"
                          : "no candidate routes for this target")
                  << ")\n";
        return 0;
    }
    int rank = 0;
    for (const auto& cr : cmp.compared) {
        const auto& r = cr.route;
        std::cout << "\n#" << ++rank << " " << r.id << "  steps="
                  << r.facts.step_count
                  << "  cost=" << osp::format_money(r.facts.total_cost_usd)
                  << "  energy="
                  << osp::format_energy_per_mol(r.facts.total_energy_kj)
                  << "  thermal="
                  << osp::format_energy_kj(cr.thermal.total_energy_kj)
                  << "  safer=" << (cr.safer_eligible ? "eligible"
                                                      : "INELIGIBLE")
                  << "  complete=" << (r.complete ? "yes" : "no") << "\n";
        std::cout << "     safer: " << cr.safer_detail << "\n";
        std::cout << "     heat: " << osp::format_thermal(cr.thermal) << "\n";
        std::cout << "     accounting: " << osp::format_accounting(cr.accounting)
                  << "\n";
        std::cout << "     material: "
                  << osp::format_material(cr.accounting.material) << "\n";
        std::cout << "     scaled-cost: "
                  << osp::format_scaled_cost(cr.accounting.costs) << "\n";
        std::cout << "     utility: "
                  << osp::format_utility(cr.accounting.utility) << "\n";
        for (const auto& e : cr.accounting.energetics)
            std::cout << "       energetics: " << osp::format_energetics(e)
                      << "\n";
        for (const auto& s : r.steps)
            std::cout << "     step d" << s.depth << " " << s.template_name
                      << " [" << s.template_id << "] scope=" << s.scope
                      << " review=" << s.review_ref << "\n";
        std::cout << "     evidence: "
                  << (cr.evidence_complete ? "complete" : "INCOMPLETE") << " - "
                  << cr.evidence_note << "\n";
        for (const auto& line : cr.inventory_lines)
            std::cout << "     stock: "
                      << osp::format_inventory_line(line) << "\n";
        for (const auto& u : r.unresolved)
            std::cout << "     UNRESOLVED " << u.molecule_id << " ("
                      << osp::to_string(u.reason) << ", depth " << u.depth
                      << ")\n";
        std::cout << "     confidence: "
                  << osp::to_string(cr.uncertainty.overall) << "\n";
        for (const auto& note : cr.uncertainty.notes)
            std::cout << "     uncertainty: " << note << "\n";
        std::cout << "     step-evidence: complete="
                  << (osp::step_evidence_complete(cr.step_evidence) ? "yes"
                                                                    : "no")
                  << " unknowns=" << cr.step_evidence.unknown_fields
                  << " unsupported=" << cr.step_evidence.unsupported_count
                  << " false-positives="
                  << cr.step_evidence.false_positive_count << "\n";
        for (const auto& p : cr.step_evidence.steps) {
            std::cout << "       " << osp::format_group_check(p.groups)
                      << "\n";
            std::cout << "       " << osp::format_conditions(p.conditions)
                      << "\n";
            std::cout << "       " << osp::format_byproducts(p.byproducts)
                      << "\n";
            std::cout << "       " << osp::format_separation(p.separation)
                      << "\n";
        }
        for (const auto& note : cr.step_evidence.notes)
            std::cout << "     step-note: " << note << "\n";
    }
    std::cout << "\n--- evidence records ---\n";
    for (const auto& e : cmp.evidence) {
        std::cout << "[" << e.id << "] " << osp::to_string(e.kind)
                  << " conf=" << osp::to_string(e.confidence)
                  << " subject=" << e.subject_type << ":" << e.subject_id
                  << " display=" << osp::to_string(e.display) << "\n";
        std::cout << "    cite: " << e.citation << "\n";
        if (e.display == osp::PermissionDecision::Permitted)
            std::cout << "    note: " << e.note << "\n";
        else
            std::cout << "    note: (display denied by source permission)\n";
    }
    if (!cmp.assessment_evidence.empty()) {
        std::cout << "\n--- assessment records (board) ---\n";
        for (const auto& e : cmp.assessment_evidence) {
            std::cout << "[" << e.id << "] " << osp::to_string(e.kind)
                      << " conf=" << osp::to_string(e.confidence)
                      << " subject=" << e.subject_type << ":" << e.subject_id
                      << "\n";
            std::cout << "    cite: " << e.citation << "\n";
            std::cout << "    note: " << e.note << "\n";
        }
    }
    if (!cmp.step_evidence_records.empty()) {
        std::cout << "\n--- per-step evidence records (groups/conditions/"
                     "byproducts/separations) ---\n";
        for (const auto& e : cmp.step_evidence_records) {
            std::cout << "[" << e.id << "] " << osp::to_string(e.kind)
                      << " conf=" << osp::to_string(e.confidence)
                      << " subject=" << e.subject_type << ":" << e.subject_id
                      << " display=" << osp::to_string(e.display) << "\n";
            std::cout << "    cite: " << e.citation << "\n";
            if (e.display == osp::PermissionDecision::Permitted)
                std::cout << "    note: " << e.note << "\n";
            else
                std::cout << "    note: (display denied by source permission)\n";
        }
    }
    if (!cmp.compared.empty()) {
        std::cout << "\n--- accounting assumptions (shared) ---\n";
        std::cout << osp::format_assumptions(cmp.compared.front().accounting.assumptions)
                  << "\n";
    }
    if (rep.ties_present)
        std::cout << "\nnote: ties present; ordering between tied routes is stable by id.\n";
    if (rep.filtered_out_count > 0)
        std::cout << "filtered out by safer-reagents guard: "
                  << rep.filtered_out_count << " route(s).\n";
    if (!export_csv.empty() || !export_step_csv.empty()) {
        std::vector<osp::RouteAccounting> rows;
        for (const auto& cr : cmp.compared) rows.push_back(cr.accounting);
        if (!export_csv.empty()) {
            const std::string text = osp::export_accounting_csv(
                rows, cmp.provenance, cmp.scenario);
            std::ofstream f(export_csv, std::ios::binary);
            if (!f) {
                std::cerr << "error: cannot open " << export_csv
                          << " for writing\n";
                return 2;
            }
            f << text;
            std::cout << "wrote accounting CSV: " << export_csv << " ("
                      << rows.size() << " route(s))\n";
        }
        if (!export_step_csv.empty()) {
            const std::string text = osp::export_step_accounting_csv(
                rows, cmp.provenance, cmp.scenario);
            std::ofstream f(export_step_csv, std::ios::binary);
            if (!f) {
                std::cerr << "error: cannot open " << export_step_csv
                          << " for writing\n";
                return 2;
            }
            f << text;
            std::cout << "wrote step-accounting CSV: " << export_step_csv << "\n";
        }
    }
    (void)ds;
    return 0;
}

int run_list_supported_targets() {
    const osp::Dataset ds = osp::make_approved_dataset();
    const osp::TemplateCorpus corpus = osp::make_approved_corpus();
    const osp::Inventory inv = osp::make_approved_inventory();
    for (const auto& issue : osp::validate_approved_graph(ds, corpus, inv))
        std::cerr << "[validate:approved] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    std::cout << "=== approved route-search targets (synthetic) ===\n";
    std::cout << "provenance: " << osp::approved_route_provenance() << "\n";
    for (const auto& m : ds.molecules)
        std::cout << (osp::is_target_supported(ds, corpus, inv, m.id)
                          ? "[supported]   "
                          : "[unsupported] ")
                  << m.id << " (" << m.name << ")\n"
                  << "    " << osp::support_detail(ds, corpus, inv, m.id)
                  << "\n";
    return 0;
}

int run_step_evidence(const std::string& target) {
    const osp::Dataset ds = osp::make_approved_dataset();
    for (const auto& issue :
         osp::validate_group_registry(osp::make_approved_group_registry(), ds))
        std::cerr << "[validate:groups] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    for (const auto& issue : osp::validate_conditions_board(
             osp::make_approved_conditions_board()))
        std::cerr << "[validate:conditions] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    for (const auto& issue : osp::validate_byproduct_board(
             osp::make_approved_byproduct_board()))
        std::cerr << "[validate:byproducts] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    for (const auto& issue : osp::validate_separation_board(
             osp::make_approved_separation_board()))
        std::cerr << "[validate:separation] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    osp::SearchOptions opt;
    const osp::RouteComparison cmp =
        osp::compare_routes(target, osp::SearchBounds{}, opt);
    std::cout << "=== per-step evidence and separations (synthetic) ===\n";
    std::cout << "target:     " << target << "\n";
    std::cout << "provenance: " << cmp.provenance << "\n";
    std::cout << "groups:     " << osp::demo_group_registry_provenance()
              << "\n";
    std::cout << "conditions: " << osp::demo_conditions_provenance() << "\n";
    std::cout << "byproducts: " << osp::demo_byproduct_provenance() << "\n";
    std::cout << "separation: " << osp::demo_separation_provenance() << "\n";
    if (cmp.abstention.abstained) {
        std::cout << osp::format_abstention(cmp.abstention) << "\n";
        return 0;
    }
    if (cmp.compared.empty()) {
        std::cout << "no routes for this target.\n";
        return 0;
    }
    int rank = 0;
    for (const auto& cr : cmp.compared) {
        std::cout << "\n#" << ++rank << " " << cr.route.id << "\n";
        std::cout << osp::format_route_step_evidence(cr.step_evidence)
                  << "\n";
    }
    return 0;
}

// Local retrieval demo: prints hits with per-source permission decisions.
int run_retrieve(const std::string& query) {
    const osp::RetrievalIndex idx = osp::make_demo_retrieval_index();
    const osp::RetrievalResult res = osp::retrieve(idx, query);
    std::cout << "=== local retrieval index (synthetic demo records) ===\n";
    std::cout << "query: " << query << "\n";
    std::cout << "provenance: " << res.provenance << "\n";
    std::cout << "indexed docs: " << res.indexed_docs
              << "  skipped (permission/unknown): " << res.skipped_unpermitted << "\n";
    if (res.hits.empty()) {
        std::cout << "no permitted hits for this query.\n";
        return 0;
    }
    int rank = 0;
    for (const auto& h : res.hits) {
        std::cout << "\n#" << ++rank << " " << h.doc_id << "  source=" << h.source
                  << "  score=" << h.score << "\n";
        std::cout << "    title: "
                  << (h.display == osp::PermissionDecision::Permitted
                          ? h.title : std::string("(display denied by permission)"))
                  << "\n";
        std::cout << "    citation: " << h.citation << "\n";
        std::cout << "    quote: "
                  << (h.quote_permission == osp::PermissionDecision::Permitted
                          ? h.quote : std::string("(quoting denied by source permission)"))
                  << "\n";
        std::cout << "    perms: local-retrieval="
                  << osp::to_string(h.local_retrieval)
                  << " training=" << osp::to_string(h.training)
                  << " redistribution=" << osp::to_string(h.redistribution)
                  << "\n";
    }
    return 0;
}

// Licensed retrieval demo (OSP-APP-03): approved ORD/Lowe/permitted-lit
// records with versioned provenance, review/attribution enforcement and
// per-operation training/redistribution flags. Synthetic only, offline.
int run_retrieve_licensed(const std::string& query) {
    const osp::RetrievalIndex idx = osp::make_licensed_demo_index();
    for (const auto& issue : osp::validate_licensed_index(idx))
        std::cerr << "[validate:licensed] " << issue.doc_id << ": "
                  << issue.field << ": " << issue.message << "\n";
    const osp::RetrievalResult res = osp::retrieve(idx, query);
    std::cout << "=== licensed retrieval (synthetic ORD/Lowe/lit records) ===\n";
    std::cout << "query: " << query << "\n";
    std::cout << "provenance: " << res.provenance << "\n";
    std::cout << "indexed docs: " << res.indexed_docs
              << "  skipped (permission/unknown): " << res.skipped_unpermitted
              << "\n";
    if (res.hits.empty()) {
        std::cout << "no permitted hits for this query.\n";
        return 0;
    }
    int rank = 0;
    for (const auto& h : res.hits) {
        std::cout << "\n#" << ++rank << " " << h.doc_id << "  source=" << h.source
                  << "  score=" << h.score << "\n";
        std::cout << "    title: "
                  << (h.display == osp::PermissionDecision::Permitted
                          ? h.title
                          : std::string("(display denied: permission/review)"))
                  << "\n";
        std::cout << "    attribution: " << osp::format_licensed_attribution(h)
                  << "\n";
        std::cout << "    quote: "
                  << (h.quote_permission == osp::PermissionDecision::Permitted
                          ? h.quote
                          : std::string("(quoting denied: permission/review)"))
                  << "\n";
        std::cout << "    perms: display=" << osp::to_string(h.display)
                  << " quote=" << osp::to_string(h.quote_permission)
                  << " local-retrieval=" << osp::to_string(h.local_retrieval)
                  << " training=" << osp::to_string(h.training)
                  << " redistribution=" << osp::to_string(h.redistribution)
                  << "\n";
    }
    return 0;
}

int run_list_licensed_sources() {
    const osp::RetrievalIndex idx = osp::make_licensed_demo_index();
    std::cout << "=== licensed retrieval sources (synthetic, offline) ===\n";
    std::cout << "index: " << idx.name << "\n";
    std::cout << "provenance: " << idx.provenance << "\n";
    for (const auto& [key, perm] : idx.permissions) {
        std::cout << "\n- " << key << " version="
                  << (perm.source_version.empty() ? "(unversioned)"
                                                  : perm.source_version)
                  << "\n";
        std::cout << "    license: "
                  << (perm.license.empty() ? "(none)" : perm.license) << "\n";
        std::cout << "    terms: " << perm.terms_ref << "\n";
        std::cout << "    provenance: "
                  << (perm.provenance.empty() ? "(none)" : perm.provenance)
                  << "\n";
        std::cout << "    requires: review="
                  << (perm.requires_review ? "yes" : "no")
                  << " attribution=" << (perm.requires_attribution ? "yes" : "no")
                  << "\n";
        std::cout << "    allow: index=" << (perm.allow_index ? "yes" : "no")
                  << " display=" << (perm.allow_display ? "yes" : "no")
                  << " quote=" << (perm.allow_quote ? "yes" : "no")
                  << " local-retrieval="
                  << (perm.allow_local_retrieval ? "yes" : "no")
                  << " training=" << (perm.allow_training ? "yes" : "no")
                  << " redistribution="
                  << (perm.allow_redistribution ? "yes" : "no") << "\n";
    }
    std::cout << "\nnote: unknown-lit-v1 has no registry entry (unknown denied).\n";
    return 0;
}

// Offline CAS lookup demo (OSP-APP-02): cache-first resolution over the
// synthetic fixtures plus the persistent local cache when present. Prints
// every candidate with cached/source choice, provenance, confidence and
// mixture/salt/stereo; ambiguity is reported explicitly, never resolved
// silently. Transports stay offline (no HttpGet injected).
void print_cas_candidate(int rank, const osp::LookupHit& hit) {
    const auto& rec = hit.record;
    std::cout << "#" << rank << " " << rec.preferred_name << "  "
              << rec.cas.dotted() << "  match="
              << osp::to_string(hit.kind)
              << "  confidence=" << osp::to_string(rec.confidence)
              << "  source=" << osp::to_string(rec.source) << "\n";
    std::cout << "     substance: " << osp::substance_summary(rec) << "\n";
    if (rec.is_mixture && !rec.component_cas.empty()) {
        std::cout << "     components:";
        for (const auto& c : rec.component_cas) std::cout << " " << c;
        std::cout << " (not flattened)\n";
    }
    if (!rec.substance_note.empty() &&
        rec.substance_note != osp::substance_summary(rec))
        std::cout << "     note: " << rec.substance_note << "\n";
    std::cout << "     ref: " << rec.source_ref << "\n";
    std::cout << "     provenance: " << rec.provenance << "\n";
    if (!rec.synonyms.empty()) {
        std::cout << "     synonyms:";
        for (const auto& s : rec.synonyms) std::cout << " '" << s << "'";
        std::cout << " (synthetic labels)\n";
    }
    if (!rec.smiles_hint.empty())
        std::cout << "     smiles hint: " << rec.smiles_hint
                  << " (human label only; core does not parse)\n";
}

osp::CasCache load_cli_cache(const std::string& path, bool quiet) {
    std::vector<osp::CasCacheIssue> issues;
    osp::CasCache cache = osp::CasCache::load_file(path, issues);
    if (!quiet) {
        for (const auto& i : issues)
            std::cerr << "[cache:" << path << ":" << i.line << "] "
                      << i.field << ": " << i.message << "\n";
    }
    return cache;
}

int run_cas_lookup(std::string_view query) {
    const osp::LookupTable table = osp::make_synthetic_cas_lookup_table();
    const std::string cache_path = osp::cas_cache_default_path();
    std::vector<osp::CasCacheIssue> cache_issues;
    const osp::CasCache cache =
        osp::CasCache::load_file(cache_path, cache_issues);
    // Missing cache file is the normal offline case: stay quiet unless the
    // file exists but is corrupt.
    for (const auto& i : cache_issues) {
        if (i.field != "file")
            std::cerr << "[cache:" << cache_path << ":" << i.line << "] "
                      << i.field << ": " << i.message << "\n";
    }
    const osp::CasResolver resolver(table, cache);
    const osp::CasResolution res = resolver.resolve(query);

    std::cout << "=== CAS lookup (offline, fixtures + local cache) ===\n";
    std::cout << "query:      " << res.query << "\n";
    std::cout << "cache path: " << cache_path << " (" << cache.size()
              << " records)\n";
    std::cout << "resolver:   " << res.provenance << "\n";
    std::cout << "chosen:     " << osp::to_string(res.chosen_source)
              << (res.from_cache ? " (cached)" : " (not cached)") << "\n";
    std::cout << "fixture provenance: " << osp::synthetic_cas_provenance()
              << "\n";

    if (res.merged.query_was_cas) {
        std::cout << "query parsed as a valid CAS Registry Number: "
                  << res.merged.normalized_query << "\n";
    } else if (res.merged.query_looked_cas) {
        std::cout << "query looked CAS-like (" << res.merged.normalized_query
                  << ") but was rejected: "
                  << osp::to_string(res.merged.cas_reject) << "\n";
    }

    if (res.merged.candidates.empty()) {
        std::cout << "no candidates found (miss in fixtures + cache)\n";
        return 0;
    }
    if (res.merged.ambiguous)
        std::cout << "note: several equally-good candidates - review them, "
                     "the first one is not silently assumed correct. Use "
                     "--cas-resolve '<query>' --select N to pick explicitly.\n";
    if (res.truncated)
        std::cout << "note: candidate list truncated to policy limit.\n";

    int rank = 0;
    for (const auto& hit : res.merged.candidates)
        print_cas_candidate(++rank, hit);
    return 0;
}

int run_cas_resolve(const std::string& query, const std::string& select_text,
                    const std::string& cache_path) {
    std::size_t sel = 0;
    try {
        std::size_t pos = 0;
        const unsigned long v = std::stoul(select_text, &pos);
        if (pos != select_text.size()) throw std::invalid_argument("trailing");
        sel = static_cast<std::size_t>(v);
    } catch (...) {
        std::cerr << "invalid --select value: '" << select_text
                  << "' (expected a 0-based candidate index)\n";
        return 2;
    }
    const osp::LookupTable table = osp::make_synthetic_cas_lookup_table();
    osp::CasCache cache;
    if (!cache_path.empty()) {
        cache = load_cli_cache(cache_path, false);
    } else {
        const std::string def = osp::cas_cache_default_path();
        std::vector<osp::CasCacheIssue> issues;
        cache = osp::CasCache::load_file(def, issues);
    }
    const osp::CasResolver resolver(table, cache);
    const osp::CasResolution res = resolver.resolve(query);
    std::cout << "resolver: " << res.provenance << "\n";
    if (res.merged.candidates.empty()) {
        std::cout << "no candidates for query '" << query << "'\n";
        return 0;
    }
    std::string prov;
    const std::optional<osp::LookupRecord> rec =
        resolver.select(res, sel, prov);
    if (!rec) {
        std::cerr << prov << "\n";
        std::cout << "candidates:\n";
        int rank = 0;
        for (const auto& hit : res.merged.candidates)
            print_cas_candidate(++rank, hit);
        return 2;
    }
    std::cout << "selected: " << prov << "\n";
    std::cout << "substance: " << osp::substance_summary(*rec) << "\n";
    std::cout << "record provenance: " << rec->provenance << "\n";
    return 0;
}

int run_cas_cache_init(const std::string& path) {
    const osp::LookupTable table = osp::make_synthetic_cas_lookup_table();
    osp::CasCache cache;
    for (const auto& rec : table.records()) cache.upsert(rec);
    std::string err;
    if (!cache.save_file(path, err)) {
        std::cerr << "cannot write cache: " << err << "\n";
        return 2;
    }
    const osp::CasCacheStats st = cache.stats();
    std::cout << "wrote " << st.records << " records to " << path << "\n";
    std::cout << "provenance: " << cache.provenance() << "\n";
    std::cout << "mixtures=" << st.mixtures << " salts=" << st.salts
              << " unknown_stereo=" << st.unknown_stereo << "\n";
    std::cout << "keep this file outside Git (see .gitignore).\n";
    return 0;
}

int run_cas_cache_stats(const std::string& path) {
    std::vector<osp::CasCacheIssue> issues;
    const osp::CasCache cache = osp::CasCache::load_file(path, issues);
    const osp::CasCacheStats st = cache.stats();
    std::cout << "cache: " << path << "\n";
    std::cout << "provenance: " << cache.provenance() << "\n";
    std::cout << "records=" << st.records << " mixtures=" << st.mixtures
              << " salts=" << st.salts
              << " unknown_stereo=" << st.unknown_stereo << "\n";
    if (issues.empty()) {
        std::cout << "issues: none\n";
    } else {
        std::cout << "issues: " << issues.size() << "\n";
        for (const auto& i : issues)
            std::cout << "  [line " << i.line << "] " << i.field << ": "
                      << i.message << "\n";
    }
    return 0;
}

std::string fmt_kj(const osp::TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << *v.value << " kJ/mol";
    return os.str();
}

std::string fmt_plain(const osp::TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << *v.value;
    return os.str();
}

// OSP-CALIB-05: recipe ladder comparison over synthetic molecular fixtures.
// Prints the fixed rungs, the actual local engine snapshot, the deterministic
// grouped split and the four-strategy holdout comparison. Offline, CPU-only,
// no engine execution, no fitting.
int run_recipe_ladder(const std::string& dim_name) {
    osp::HoldoutDimension dim = osp::HoldoutDimension::Scaffold;
    if (dim_name == "paper")
        dim = osp::HoldoutDimension::Paper;
    else if (dim_name == "patent-family")
        dim = osp::HoldoutDimension::PatentFamily;
    else if (dim_name == "scaffold")
        dim = osp::HoldoutDimension::Scaffold;
    else if (!dim_name.empty()) {
        std::cerr << "unknown holdout dim: " << dim_name
                  << " (paper | patent-family | scaffold)\n";
        return 2;
    }
    const osp::RecipeLadder ladder = osp::make_recipe_ladder_v1();
    const osp::LadderBenchmarkSet set = osp::make_ladder_benchmark_set_v1();
    for (const auto& i : osp::validate_ladder(ladder))
        std::cerr << "[validate:ladder] " << i.field << ": " << i.message
                  << "\n";
    for (const auto& i : osp::validate_ladder_benchmark_set(set))
        std::cerr << "[validate:ladder-set] " << i.record_id << ": "
                  << i.message << "\n";
    const std::vector<osp::EngineStatus> engines =
        osp::probe_local_engines();
    osp::SplitPolicy policy;
    policy.dimension = dim;
    policy.holdout_fraction = 0.25;
    const osp::EvalSplit split = osp::make_ladder_holdout_split(set, policy);
    for (const auto& l : osp::check_ladder_split_leakage(set, split))
        std::cerr << "[leakage] " << l.detail << "\n";
    const osp::SelectorSettings selector = osp::make_selector_settings_v1();
    const osp::TolerancePolicy tol = osp::make_fixed_tolerance_policy();
    const auto all = osp::compare_strategies(ladder, set, split, engines,
                                             selector, tol);

    std::cout << "=== recipe ladder (synthetic fixtures, offline) ===\n";
    std::cout << "ladder:     " << ladder.name << "\n";
    std::cout << "provenance: " << ladder.provenance << "\n";
    for (const auto& r : ladder.rungs)
        std::cout << "  rung " << r.rung_id << " [" << osp::to_string(r.kind)
                  << "] engine=" << osp::to_string(r.engine)
                  << " unc=" << r.uncertainty_kj
                  << " kJ/mol cost=" << r.cost_weight << "\n";
    std::cout << "benchmark:  " << set.name << " (" << set.cases.size()
              << " cases)\n";
    std::cout << "engines:    " << osp::ladder_engine_summary(engines) << "\n";
    std::cout << "            " << osp::engine_probe_provenance() << "\n";
    std::cout << "split:      " << split.name << " train=" << split.train_ids.size()
              << " heldout=" << split.heldout_ids.size() << " groups=";
    for (const auto& g : split.heldout_groups) std::cout << " " << g;
    std::cout << "\n";
    std::cout << "selector:   " << selector.name << " " << selector.version
              << " (max_unc=" << selector.max_uncertainty_kj << " kJ/mol)\n";
    std::cout << "tolerance:  " << tol.name << " (" << tol.tolerance_kj
              << " kJ/mol)\n\n";
    for (const auto& m : all) {
        std::cout << "[" << m.strategy << "] scored=" << m.n_scored << "/"
                  << m.n_total << " agree=" << m.n_agreement
                  << " marginal=" << m.n_marginal
                  << " disagree=" << m.n_disagreement
                  << " abstain=" << m.n_abstained << "\n";
        std::cout << "    MAE=" << fmt_kj(m.mae_kj)
                  << " max=" << fmt_kj(m.max_abs_error_kj)
                  << " mean_cost=" << fmt_plain(m.mean_cost)
                  << " mean_unc=" << fmt_kj(m.mean_uncertainty_kj) << "\n";
        std::cout << "    outcome-labelled heldout: " << m.n_outcome_labelled
                  << " (labels:";
        for (const auto& l : m.outcome_labels) std::cout << " [" << l << "]";
        std::cout << "; never scored as energy)\n";
    }
    std::cout << "\nAll numbers are SYNTHETIC illustrative fixtures.\n";
    return 0;
}

// OSP-APP-01: workbench decode / round-trip verbs. These drive the same
// Workbench methods as the Qt GUI (add_from_structure, encode_entry,
// round_trip_entry), so the GUI editing paths are reproducible from the CLI
// and from CTest without a display. Codec selection matches the GUI: RDKit
// when compiled, else the dependency-free fixture educational allowlist.
osp::CodecSet active_cli_codecs() {
    if (auto rdkit = osp::make_rdkit_codec_set()) return *rdkit;
    return osp::make_fixture_codec_set();
}

void print_molecule_summary(const osp::Molecule& m) {
    std::cout << "  id:       " << m.id << "\n";
    std::cout << "  name:     " << m.name << "\n";
    std::cout << "  stereo:   " << osp::to_string(m.stereo) << "\n";
    std::cout << "  atoms:    " << m.atoms.size() << "  bonds: "
              << m.bonds.size() << "  centres: " << m.stereocentre_count()
              << "\n";
    std::cout << "  mixture:  known=" << (m.mixture_known ? "yes" : "no")
              << " is_mixture=" << (m.is_mixture ? "yes" : "no")
              << " fragments=" << m.fragment_count << "\n";
    if (!m.fragment_smiles.empty()) {
        std::cout << "  frag_smiles:";
        for (const auto& f : m.fragment_smiles) std::cout << " [" << f << "]";
        std::cout << "\n";
    }
    if (!m.canonical_smiles.empty())
        std::cout << "  canonical: " << m.canonical_smiles << "\n";
    if (!m.codec_provenance.empty())
        std::cout << "  codec:     " << m.codec_provenance << "\n";
}

int run_decode(const std::string& format_name, const std::string& structure) {
    const auto format = osp::parse_structure_format(format_name);
    if (!format) {
        std::cerr << "unknown format: " << format_name
                  << " (smiles | mol | sdf)\n";
        return 2;
    }
    osp::Workbench wb(active_cli_codecs());
    std::cout << "rdkit:  " << osp::rdkit_adapter_provenance() << "\n";
    std::cout << "active: " << wb.codec_provenance() << "\n";
    const osp::DecodeStatus st =
        wb.add_from_structure(structure, *format, "cli:decode");
    std::cout << "decode: " << osp::to_string(st) << "\n";
    if (st != osp::DecodeStatus::Ok || wb.entries().empty()) return 0;
    print_molecule_summary(wb.entries().front().molecule);
    for (const auto& issue : wb.validate())
        std::cout << "  [validate] " << issue.molecule_id << ": "
                  << issue.message << "\n";
    return 0;
}

int run_roundtrip(const std::string& format_name,
                  const std::string& structure) {
    const auto format = osp::parse_structure_format(format_name);
    if (!format) {
        std::cerr << "unknown format: " << format_name
                  << " (smiles | mol | sdf)\n";
        return 2;
    }
    osp::Workbench wb(active_cli_codecs());
    std::cout << "rdkit:  " << osp::rdkit_adapter_provenance() << "\n";
    std::cout << "active: " << wb.codec_provenance() << "\n";
    const osp::DecodeStatus st =
        wb.add_from_structure(structure, *format, "cli:roundtrip");
    std::cout << "decode: " << osp::to_string(st) << "\n";
    if (st != osp::DecodeStatus::Ok || wb.entries().empty()) return 0;
    const osp::RoundTripReport rep = wb.round_trip_entry(0, *format);
    std::cout << (rep.stable() ? "STABLE: " : "UNSTABLE: ") << rep.detail
              << "\n";
    if (!rep.encoded_text.empty()) {
        std::cout << "--- encoded (" << format_name << ") ---\n"
                  << rep.encoded_text;
        if (rep.encoded_text.back() != '\n') std::cout << "\n";
        std::cout << "--- end ---\n";
    }
    return 0;
}

std::optional<std::string> read_local_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

// OSP-COMPUTE-01: portable host snapshot (engines via local PATH lookup,
// CUDA via the native probe when compiled, workers via default policy).
// Offline, no execution, deterministic field order.
osp::ComputeCapabilities cli_capabilities() {
    const std::vector<osp::EngineStatus> local =
        osp::probe_local_engines();
    osp::EngineProbe probe =
        [local](osp::EngineKind kind) -> std::optional<std::string> {
        for (const auto& st : local) {
            if (st.kind != kind) continue;
            if (st.availability == osp::EngineAvailability::Available)
                return st.version;
            return std::nullopt;
        }
        return std::nullopt;
    };
    // tblite is library-only: preserve its NotProbed gap instead of
    // reporting NotInstalled through the snapshot probe.
    osp::EngineProbe wrapped =
        [probe](osp::EngineKind kind) -> std::optional<std::string> {
        if (kind == osp::EngineKind::Tblite) return std::nullopt;
        return probe(kind);
    };
    auto caps = osp::discover_compute_capabilities(wrapped,
                                                   osp::native_cuda_probe(),
                                                   0);
    for (auto& st : caps.engines) {
        if (st.kind == osp::EngineKind::Tblite &&
            st.availability == osp::EngineAvailability::NotInstalled) {
            st.availability = osp::EngineAvailability::NotProbed;
            st.probe_detail =
                "tblite is library-only: no native build linked, state "
                "not probed (explicit gap)";
        }
    }
    return caps;
}

void print_compute_capabilities() {
    const auto caps = cli_capabilities();
    std::cout << "=== compute capabilities (offline snapshot) ===\n";
    std::cout << osp::format_capabilities(caps) << "\n";
    std::cout << "dispatch: " << osp::compute_dispatch_provenance() << "\n";
    std::cout << "cuda build: " << osp::cuda_support_detail() << "\n";
    std::cout << "cuda native: " << osp::native_cuda_probe_provenance()
              << "\n";
    std::cout << "engines: " << osp::engine_probe_provenance() << "\n";
}

// Synthetic captured-output runner for the offline dispatch demo (same
// illustrative fixtures as the CTest checks, never real engine results).
osp::ExternalRunner cli_synthetic_runner() {
    return [](const osp::RunnerInvocation& inv) -> osp::ExternalResult {
        osp::ExternalResult r;
        if (inv.engine == osp::EngineKind::Xtb) {
            r = osp::parse_xtb_output(osp::captured_xtb_h2o_output(),
                                      inv.request_id);
        } else if (inv.engine == osp::EngineKind::Cp2k) {
            r = osp::parse_cp2k_output(osp::captured_cp2k_h2o_output(),
                                       inv.request_id);
        } else if (inv.engine == osp::EngineKind::Psi4) {
            r = osp::parse_psi4_output(osp::captured_psi4_h2o_output(),
                                       inv.request_id);
        } else {
            r.request_id = inv.request_id;
            r.engine = inv.engine;
            r.status = osp::RunnerStatus::InvalidOutput;
            r.detail = "synthetic CLI runner has no fixture for this engine";
            return r;
        }
        r.wall_seconds = 0.01;
        return r;
    };
}

void print_compute_dispatch() {
    const auto caps = cli_capabilities();
    std::cout << "=== first-principles dispatch (synthetic, offline) ===\n";
    std::cout << "workers: " << caps.worker_count << "\n";
    const auto tasks =
        osp::benchmark_external_tasks("build/osp-scratch");
    const auto out = osp::dispatch_external_batch(
        tasks, cli_synthetic_runner(), caps.cuda, caps.worker_count,
        std::chrono::milliseconds(0));
    for (const auto& o : out)
        std::cout << "  " << osp::format_external_outcome(o) << "\n";
    std::vector<osp::CalcRequest> calc;
    calc.push_back(osp::benchmark_tblite_request(""));
    osp::EngineRun canned = [](const osp::CalcRequest& q) {
        osp::CalcResult r;
        r.request_id = q.request_id;
        r.engine = q.engine;
        r.status = osp::CalcStatus::Completed;
        r.engine_version = "synthetic-cli-1.0";
        osp::CalcEnergy e;
        e.species_id = "bench-h2o";
        e.energy_kj_per_mol =
            osp::TriValue<double>{-13478.0, "synthetic:cli-demo"};
        e.convergence = "scf-converged";
        r.energies.push_back(e);
        return r;
    };
    const auto coutcomes = osp::dispatch_calc_batch(
        calc, canned, caps.cuda, caps.worker_count,
        std::chrono::milliseconds(0));
    for (const auto& o : coutcomes)
        std::cout << "  " << osp::format_calc_outcome(o) << "\n";
    std::cout << "note: CUDA mode at this milestone is advisory "
                 "(decision-only); execution uses the injected CPU runner. "
                 "See docs/CUDA.md for native verification.\n";
}

// OSP-COMPUTE-02: hermetic localhost TCP worker demo. Starts an ephemeral
// 127.0.0.1 coordinator, submits one allowlisted synthetic job over TCP,
// runs it with the worker agent through a canned reviewed adapter, and
// prints the receipt. Opt-in (flag only), localhost-only, nothing binds
// publicly and nothing persists after the process exits.
// ---------- coordinator / join (OSP-UI-01) ----------

// OSP_WORKER_TOKEN, else the file named by OSP_WORKER_TOKEN_FILE / --token-file
// (OSP-COMPUTE-05: keeps the token out of command lines and the repo).
std::string g_token_file;
std::string g_credentials_file;
std::string worker_token_from_env() { return osp::read_worker_token(g_token_file); }

void print_roster(const std::vector<osp::ConnectedClient>& roster) {
    std::size_t remote = 0;
    for (const auto& c : roster)
        if (c.role != "monitor") ++remote;
    std::cout << "connected clients: " << remote << " (+"
              << (roster.size() - remote) << " monitor(s))\n";
    for (const auto& c : roster)
        std::cout << "  " << c.client_id << "  peer=" << c.peer
                  << "  role=" << c.role << "  seen=" << c.seconds_since_seen
                  << "s ago  leases=" << c.active_leases
                  << "  results=" << c.results_submitted
                  << (c.capabilities.empty()
                          ? std::string()
                          : "  " + osp::describe_cuda(osp::parse_capabilities(c.capabilities)))
                  << "\n";
}

std::atomic<bool> g_stop{false};
extern "C" void osp_on_signal(int) { g_stop = true; }

// Run a compute coordinator until interrupted. Remote peers are accepted
// only when bind_address is non-loopback (explicit opt-in); a token of at
// least 12 characters is then required.
int run_worker_serve(const std::string& bind, const std::string& port_text,
                     bool payload_transfer, bool announce, std::string name) {
    int port = 0;
    try {
        port = std::stoi(port_text);
    } catch (const std::exception&) {
        std::cerr << "port must be a number\n";
        return 2;
    }
    const std::string token = worker_token_from_env();
    osp::PayloadVault vault;
    osp::WorkerService::Config cfg;
    cfg.auth_token = token;
    cfg.service_name = "osp-coordinator";
    cfg.payload_transfer = payload_transfer;
    // OSP-COMPUTE-07: divided chunks can run for minutes; a lease expires
    // (and the chunk is requeued) only when a runner disappears.
    cfg.lease_duration = std::chrono::minutes(15);
    // OSP-COMPUTE-06: paired runners' token hashes live next to the token file.
    cfg.credentials_path = g_credentials_file.empty() && !g_token_file.empty()
                               ? g_token_file + ".runners"
                               : g_credentials_file;
    osp::WorkerService service(cfg, vault);
    osp::WorkerTcpServer::Config sc;
    sc.bind_address = bind;
    sc.port = port;
    osp::WorkerTcpServer server(service, sc);
    const bool remote = server.remote_enabled();
    if (token.empty() || (remote && token.size() < 12)) {
        std::cerr << "set OSP_WORKER_TOKEN (at least 12 characters for a "
                     "non-loopback bind) before starting the coordinator\n";
        return 2;
    }
    if (!server.start()) {
        std::cerr << "coordinator failed to start: " << server.last_error()
                  << "\n";
        return 1;
    }
    std::cout << "coordinator listening on " << server.address() << ":"
              << server.port()
              << (remote ? " (remote peers accepted - token required, no "
                           "TLS: trusted network or tunnel only)"
                         : " (localhost only)")
              << "\npayload transfer: "
              << (payload_transfer ? "on (claims ship allowlisted requests)"
                                   : "off (payloads stay here)")
              << "\nrunner pairing: "
              << (cfg.credentials_path.empty() ? std::string("on (paired runners kept in memory only)")
                                               : "on (paired runners: " + cfg.credentials_path + ")")
              << "\nPress Ctrl+C to stop.\n"
              << std::flush;
    // OSP-COMPUTE-05: beacon for runners + listener for their announcements.
    if (name.empty()) name = "osp-coordinator";
    const int bound_port = server.port();
    osp::DiscoveryBeacon beacon({}, [&] {
        osp::DiscoveryAnnouncement a;
        a.kind = "server";
        a.id = name;
        a.port = bound_port;
        a.version = "osp-coordinator-1";
        return a;
    });
    osp::DiscoveryListener listener({}, [&](const osp::DiscoveryAnnouncement& a,
                                            const std::string& from) {
        if (a.kind == "runner") service.note_discovered(a.id, from, a.caps, a.joined);
    });
    if (announce) {
        if (!remote)
            std::cout << "discovery: off (a loopback coordinator cannot be reached from the "
                         "network)\n";
        else if (!beacon.start())
            std::cout << "discovery beacon failed: " << beacon.last_error() << "\n";
        else
            std::cout << "discovery: announcing '" << name << "' on UDP " << osp::kDiscoveryPort
                      << "\n";
        if (remote && !listener.start())
            std::cout << "discovery listener failed: " << listener.last_error() << "\n";
        std::cout << std::flush;
    }
    std::signal(SIGINT, osp_on_signal);
    std::signal(SIGTERM, osp_on_signal);
    std::string last;
    while (!g_stop) {
        for (int t = 0; t < 50 && !g_stop; ++t)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::ostringstream os;
        const auto roster = service.connected_clients();
        for (const auto& c : roster)
            os << c.client_id << c.peer << c.role << c.active_leases << ';';
        const auto found = service.discovered_runners();
        for (const auto& d : found) os << "d:" << d.runner_id << d.address << d.joined << ';';
        const auto pending = service.pending_pairings();
        for (const auto& p : pending) os << "p:" << p.code << ';';
        if (os.str() != last) {
            last = os.str();
            print_roster(roster);
            for (const auto& d : found)
                std::cout << "  discovered " << d.runner_id << " at " << d.address << "  "
                          << osp::describe_cuda(osp::parse_capabilities(d.capabilities))
                          << (d.joined.empty() ? "  (not joined)" : "  joined " + d.joined) << "\n";
            for (const auto& p : pending)
                std::cout << "  join request from " << p.runner_id << " at " << p.address << "  code "
                          << p.code << "  (accept in the Servers tab, or: osp_cli --worker-pair <host> "
                          << bound_port << " approve " << p.code << ")\n";
            std::cout << std::flush;
        }
    }
    beacon.stop();
    listener.stop();
    server.stop();
    return 0;
}

// Listen for discovery announcements and print them.
int run_discover(int seconds) {
    std::mutex mu;
    std::map<std::string, std::string> seen;
    osp::DiscoveryListener listener({}, [&](const osp::DiscoveryAnnouncement& a, const std::string& from) {
        std::ostringstream os;
        os << a.kind << " " << a.id << " at " << from;
        if (a.kind == "server") os << ":" << a.port;
        else os << "  " << osp::describe_cuda(osp::parse_capabilities(a.caps)) << "  engines="
                << osp::parse_capabilities(a.caps)["engines"]
                << (a.joined.empty() ? "  (idle)" : "  joined " + a.joined);
        std::lock_guard<std::mutex> l(mu);
        const std::string key = a.kind + "|" + a.id + "|" + from;
        if (seen[key] != os.str()) {
            seen[key] = os.str();
            std::cout << os.str() << "\n" << std::flush;
        }
    });
    if (!listener.start()) {
        std::cerr << listener.last_error() << "\n";
        return 1;
    }
    std::cout << "listening for OSP announcements on UDP " << listener.port() << " for " << seconds
              << " s...\n" << std::flush;
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    listener.stop();
    std::cout << seen.size() << " announcement source(s)\n";
    return 0;
}

osp::XtbRunnerOptions xtb_options(const std::string& xtb_path, const std::string& scratch,
                                  int threads);

// OSP-COMPUTE-05: long-running runner (see engines/osp/runner.hpp).
int run_runner_cli(int argc, char** argv, int& i, const char* exe0) {
    osp::RunnerConfig cfg;
    std::string threads = "0", cycles = "0", announce_to, server, dport, pin, slots = "0";
    bool no_announce = false;
    while (i + 1 < argc) {
        const std::string_view o = argv[i + 1];
        std::string* slot = o == "--server"           ? &server
                            : o == "--id"             ? &cfg.id
                            : o == "--token-file"     ? &g_token_file
                            : o == "--announce-to"    ? &announce_to
                            : o == "--threads"        ? &threads
                            : o == "--cycles"         ? &cycles
                            : o == "--discovery-port" ? &dport
                            : o == "--pair"           ? &pin
                            : o == "--slots"          ? &slots
                                                      : nullptr;
        if (o == "--no-announce") {
            no_announce = true;
            ++i;
            continue;
        }
        if (!slot || i + 2 >= argc) break;
        *slot = argv[i + 2];
        i += 2;
    }
    if (!server.empty()) {
        const auto colon = server.rfind(':');
        if (colon == std::string::npos) {
            std::cerr << "--server must be host:port\n";
            return 2;
        }
        cfg.server_host = server.substr(0, colon);
        cfg.server_port = std::atoi(server.c_str() + colon + 1);
    }
    for (std::size_t at = 0; at < announce_to.size();) {
        const auto end = std::min(announce_to.find(',', at), announce_to.size());
        if (end > at) cfg.announce_to.push_back(announce_to.substr(at, end - at));
        at = end + 1;
    }
    if (!dport.empty()) cfg.discovery_port = cfg.announce_port = std::atoi(dport.c_str());
    cfg.announce = !no_announce;
    cfg.max_cycles = std::atoi(cycles.c_str());
    cfg.token = worker_token_from_env();
    // OSP-COMPUTE-06: pairing - PIN from --pair or OSP_PAIR_CODE; the issued
    // token is saved to --token-file / OSP_WORKER_TOKEN_FILE / the default.
#ifdef _MSC_VER
#pragma warning(suppress : 4996)
#endif
    const char* env_pin = std::getenv("OSP_PAIR_CODE");
    cfg.pair_pin = !pin.empty() ? pin : (env_pin ? std::string(env_pin) : std::string());
    if (!g_token_file.empty()) {
        cfg.token_file = g_token_file;
    } else {
#ifdef _MSC_VER
#pragma warning(suppress : 4996)
#endif
        const char* env_file = std::getenv("OSP_WORKER_TOKEN_FILE");
        cfg.token_file = env_file ? std::string(env_file) : osp::default_runner_token_path();
    }
    if (cfg.token.empty()) cfg.token = osp::read_worker_token(cfg.token_file);
    int nthreads = std::atoi(threads.c_str());
    if (nthreads <= 0) nthreads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    // OSP-COMPUTE-07: parallel slots share the threads.
    cfg.slots = std::atoi(slots.c_str());
    const int eff_slots = cfg.slots > 0 ? cfg.slots : std::clamp(nthreads / 4, 1, 8);
    cfg.slots = eff_slots;   // the runner must use the same split
    nthreads = std::max(1, nthreads / eff_slots);
    cfg.xtb = xtb_options("", "", nthreads);
    cfg.tblite.program = osp::locate_tblite({}, cfg.xtb.xtb_path).value_or("");
    cfg.tblite.scratch_root = cfg.xtb.scratch_root;
    cfg.tblite.threads = nthreads;
    cfg.probe.xtb_path = cfg.xtb.xtb_path;
    cfg.probe.tblite_path = cfg.tblite.program;
    cfg.probe.pyscf_python = osp::locate_pyscf_python().value_or("");
    std::error_code ec;
    const auto exe = std::filesystem::weakly_canonical(exe0, ec).parent_path();
    cfg.probe.pyscf_runner =
        osp::locate_pyscf_runner({(exe / ".." / "share" / "osp" / "engines" / "osp_pyscf_runner.py").string(),
                                  OSP_PYSCF_RUNNER_SOURCE})
            .value_or("");
    cfg.probe.scratch_root = cfg.xtb.scratch_root;
    // OSP-COMPUTE-08: PySCF worker jobs use the same interpreter and script.
    cfg.pyscf.program = cfg.probe.pyscf_python;
    cfg.pyscf.runner_script = cfg.probe.pyscf_runner;
    cfg.pyscf.scratch_root = cfg.xtb.scratch_root;
    cfg.pyscf.threads = nthreads;
    std::signal(SIGINT, osp_on_signal);
    std::signal(SIGTERM, osp_on_signal);
    return osp::run_runner(cfg, g_stop, std::cout);
}

osp::WorkerClient remote_client(osp::WorkerTcpTransport& transport,
                                const std::string& id) {
    return osp::WorkerClient(
        [&transport](const osp::WorkerMessage& m) { return transport.send(m); },
        worker_token_from_env(), id);
}

osp::WorkerTcpTransport::Config remote_cfg(const std::string& host, int port) {
    osp::WorkerTcpTransport::Config tc;
    tc.host = host;
    tc.port = port;
    tc.allow_remote = true;
    tc.io_timeout = std::chrono::seconds(3);
    return tc;
}

std::string reply_detail(const osp::WorkerMessage& r) {
    auto it = r.fields.find("Detail");
    if (it == r.fields.end()) it = r.fields.find("detail");
    return it != r.fields.end() ? it->second : std::string("(no detail)");
}

// Submit one job with its request inline (coordinator must have payload
// transfer on). Species ids are comma-separated.
int run_worker_submit(const std::string& host, int port, const std::string& job_id,
                      const std::string& engine, const std::string& method,
                      const std::string& species, bool split = false) {
    osp::CalcRequest req;
    if (engine == "xtb") req.engine = osp::EngineKind::Xtb;
    else if (engine == "tblite") req.engine = osp::EngineKind::Tblite;
    else if (engine == "cp2k") req.engine = osp::EngineKind::Cp2k;
    else if (engine == "psi4") req.engine = osp::EngineKind::Psi4;
    else if (engine == "pyscf") req.engine = osp::EngineKind::Pyscf;
    else {
        std::cerr << "engine must be xtb, tblite, cp2k, psi4 or pyscf\n";
        return 2;
    }
    req.method = method;
    req.charge_spin = "0 / singlet";
    req.solvent_model = "gas";
    req.request_id = job_id + "-req";
    std::string cur;
    for (char ch : species + ",") {
        if (ch == ',') {
            if (!cur.empty()) req.species_ids.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    // The coordinator takes at most 64 species in a divided job, 8 in a
    // single job; say so here rather than relaying a decode error.
    const std::size_t cap = split ? 64u : 8u;
    if (req.species_ids.size() > cap) {
        std::cerr << "at most " << cap << " species per " << (split ? "divided" : "single")
                  << " job (got " << req.species_ids.size() << ")\n";
        return 2;
    }
    osp::WorkerTcpTransport transport(remote_cfg(host, port));
    auto client = remote_client(transport, "cli-submitter");
    const auto r = split ? client.submit_divided(job_id, req, 0) : client.submit_inline(job_id, req, 0);
    if (r.type == osp::MessageType::Ack) {
        std::cout << "submitted " << job_id;
        if (split)
            std::cout << " divided into " << r.fields.at("parts") << " part(s): " << r.fields.at("plan");
        std::cout << "\n";
        return 0;
    }
    std::cout << "submit rejected: " << reply_detail(r) << "\n";
    return 1;
}

// OSP-COMPUTE-06: pairing administration with the coordinator token.
int run_worker_pair(const std::string& host, int port, const std::string& action, const std::string& arg) {
    osp::WorkerTcpTransport transport(remote_cfg(host, port));
    osp::WorkerMessage q;
    q.token = worker_token_from_env();
    q.client_id = "cli-admin";
    if (action == "list") {
        q.type = osp::MessageType::Clients;
        const auto r = transport.send(q);
        if (r.type != osp::MessageType::Ack) {
            std::cout << "rejected: " << reply_detail(r) << "\n";
            return 1;
        }
        const auto pending = osp::decode_pending_reply(r);
        std::cout << "join requests: " << pending.size() << "\n";
        for (const auto& p : pending)
            std::cout << "  " << p.code << "  " << p.runner_id << " at " << p.address << "  "
                      << osp::describe_cuda(osp::parse_capabilities(p.capabilities)) << "  waiting "
                      << p.seconds_waiting << " s\n";
        const auto paired = osp::decode_paired_reply(r);
        std::cout << "paired runners: " << paired.size() << "\n";
        for (const auto& p : paired) std::cout << "  " << p.runner_id << "\n";
        return 0;
    }
    q.type = osp::MessageType::PairAdmin;
    q.fields["action"] = action;
    if (action == "approve" || action == "reject") q.fields["code"] = arg;
    else if (action == "revoke") q.fields["runner_id"] = arg;
    else if (action != "pin") {
        std::cerr << "action must be list, approve <code>, reject <code>, pin or revoke <runner>\n";
        return 2;
    }
    const auto r = transport.send(q);
    if (r.type != osp::MessageType::Ack) {
        std::cout << "rejected: " << reply_detail(r) << "\n";
        return 1;
    }
    if (action == "pin") {
        std::cout << "pairing PIN " << r.fields.at("pin") << " (valid " << r.fields.at("expires_s")
                  << " s, one runner): osp_cli --runner --pair " << r.fields.at("pin") << "\n";
    } else {
        for (const auto& [k, v] : r.fields)
            if (k != "_peer") std::cout << k << ": " << v << "\n";
    }
    return 0;
}

// OSP-COMPUTE-05: connected clients and discovered runners (with CUDA).
int run_worker_clients(const std::string& host, int port) {
    osp::WorkerTcpTransport transport(remote_cfg(host, port));
    osp::WorkerMessage q;
    q.type = osp::MessageType::Clients;
    q.token = worker_token_from_env();
    q.client_id = "cli-monitor";
    const auto r = transport.send(q);
    const auto roster = osp::decode_clients_reply(r);
    if (!roster) {
        std::cout << "roster rejected: " << reply_detail(r) << "\n";
        return 1;
    }
    print_roster(*roster);
    const auto pool = osp::decode_pool_reply(r);
    std::cout << "runner pool: " << pool.size() << "\n";
    for (const auto& m : pool) {
        char line[256];
        std::snprintf(line, sizeof line,
                      "  %-14s share %5.1f%%  weight %9.1f (%s)  slots %d  %s  done %lld  queued %d  running %d\n",
                      m.runner_id.c_str(), m.share_pct, m.weight, m.weight_source.c_str(), m.slots,
                      m.seconds_per_item > 0 ? ("~" + std::to_string(m.seconds_per_item).substr(0, 5) + " s/item").c_str()
                                             : "not measured",
                      m.items_done, m.queued, m.running);
        std::cout << line;
    }
    for (const auto& b : osp::decode_batches_reply(r))
        std::cout << "  batch " << b.batch_id << ": " << b.done << "/" << b.parts << " parts done, " << b.items
                  << " items, plan " << b.plan << "\n";
    const auto found = osp::decode_discovered_reply(r);
    std::cout << "discovered on the network: " << found.size() << "\n";
    for (const auto& d : found) {
        const auto caps = osp::parse_capabilities(d.capabilities);
        std::cout << "  " << d.runner_id << " at " << d.address << "  "
                  << osp::describe_cuda(caps) << "  cpus=" << (caps.count("cpus") ? caps.at("cpus") : "?")
                  << "  engines=" << (caps.count("engines") ? caps.at("engines") : "")
                  << (d.joined.empty() ? "  (not joined)" : "  joined " + d.joined) << "\n";
    }
    return 0;
}

int run_worker_status(const std::string& host, int port, const std::string& job_id) {
    osp::WorkerTcpTransport transport(remote_cfg(host, port));
    auto client = remote_client(transport, "cli-submitter");
    const auto r = client.status(job_id);
    if (r.type != osp::MessageType::Ack) {
        std::cout << "status rejected: " << reply_detail(r) << "\n";
        return 1;
    }
    for (const auto& [k, v] : r.fields)
        if (k != "Detail" && k != "_peer") std::cout << k << ": " << v << "\n";
    return 0;
}

// Cancel one job, or every unfinished part of a divided batch. Finished parts
// keep their results; a runner still computing a cancelled part has its
// result rejected.
int run_worker_cancel(const std::string& host, int port, const std::string& job_id) {
    auto tc = remote_cfg(host, port);
    tc.io_timeout = std::chrono::seconds(30);
    osp::WorkerTcpTransport transport(tc);
    auto client = remote_client(transport, "cli-submitter");
    const auto top = client.status(job_id);
    if (top.type != osp::MessageType::Ack) {
        std::cout << "cancel rejected: " << reply_detail(top) << "\n";
        return 1;
    }
    std::vector<std::string> parts;
    const auto it = top.fields.find("batch_part_ids");
    if (it != top.fields.end() && !it->second.empty()) {
        std::istringstream is(it->second);
        for (std::string id; std::getline(is, id, ',');)
            if (!id.empty()) parts.push_back(id);
    } else {
        parts.push_back(job_id);
    }
    int cancelled = 0, kept = 0;
    for (const auto& pid : parts) {
        if (client.cancel(pid).type == osp::MessageType::Ack) ++cancelled;
        else ++kept;
    }
    std::cout << job_id << ": cancelled " << cancelled << " part(s), " << kept
              << " already finished or refused\n";
    return 0;
}

// OSP-COMPUTE-09: submit 3D structures for xtb properties. The file is JSON:
// {"molecules": [{"id": "m-<hex>", "xyz": "<XYZ block>"}, ...]} (1..64).
// OSP-COMPUTE-10: --engine pyscfprops runs PySCF on them instead (method
// "<functional|HF>/<basis>[/d3bj][+grad]", solvent "gas" or "pcm(<name>)").
int run_worker_submit_xyz(const std::string& host, int port, const std::string& job_id,
                          const std::string& file, bool split, const std::string& method,
                          const std::string& solvent, const std::string& engine,
                          const std::string& charge_spin) {
    std::ifstream f(file, std::ios::binary);
    std::ostringstream os;
    os << f.rdbuf();
    const auto doc = osp::parse_json(os.str());
    const osp::JsonValue* mols = doc ? doc->get("molecules") : nullptr;
    if (!mols || !mols->is(osp::JsonValue::Kind::Array) || mols->items.empty()) {
        std::cerr << "expected {\"molecules\": [{\"id\": ..., \"xyz\": ...}]} in " << file << "\n";
        return 2;
    }
    if (engine != "xtbprops" && engine != "pyscfprops") {
        std::cerr << "--engine must be xtbprops or pyscfprops\n";
        return 2;
    }
    osp::CalcRequest req;
    req.engine = engine == "pyscfprops" ? osp::EngineKind::PyscfProps : osp::EngineKind::XtbProps;
    req.method = method;
    req.charge_spin = charge_spin;
    req.solvent_model = solvent;
    req.request_id = job_id + "-req";
    for (const auto& m : mols->items) {
        req.species_ids.push_back(m.str("id"));
        req.structures.push_back(m.str("xyz"));
    }
    const std::size_t cap = split ? 64u : 8u;
    if (req.species_ids.size() > cap) {
        std::cerr << "at most " << cap << " structures per " << (split ? "divided" : "single") << " job\n";
        return 2;
    }
    if (const auto issues = osp::validate_worker_calc([&] {
            osp::CalcRequest one = req;
            one.species_ids.resize(1);
            one.structures.resize(1);
            return one;
        }()); !issues.empty()) {
        std::cerr << issues.front().field << ": " << issues.front().message << "\n";
        return 2;
    }
    auto tc = remote_cfg(host, port);
    tc.io_timeout = std::chrono::seconds(30);
    osp::WorkerTcpTransport transport(tc);
    auto client = remote_client(transport, "cli-submitter");
    const auto r = split ? client.submit_divided(job_id, req, 0) : client.submit_inline(job_id, req, 0);
    if (r.type != osp::MessageType::Ack) {
        std::cout << "submit rejected: " << reply_detail(r) << "\n";
        return 1;
    }
    std::cout << "submitted " << job_id;
    if (split) std::cout << " divided into " << r.fields.at("parts") << " part(s): " << r.fields.at("plan");
    std::cout << "\n";
    return 0;
}

// OSP-COMPUTE-09: results of an xtbprops job or divided batch as one JSON
// document: state, counts, per-structure energy and properties, failures.
int run_worker_result(const std::string& host, int port, const std::string& job_id) {
    auto tc = remote_cfg(host, port);
    tc.io_timeout = std::chrono::seconds(30);
    osp::WorkerTcpTransport transport(tc);
    auto client = remote_client(transport, "cli-submitter");
    const auto top = client.status(job_id);
    if (top.type != osp::MessageType::Ack) {
        std::cout << "{\"error\":" << osp::json_quote(reply_detail(top)) << "}\n";
        return 1;
    }
    auto field = [](const osp::WorkerMessage& m, const char* k) {
        const auto it = m.fields.find(k);
        return it == m.fields.end() ? std::string() : it->second;
    };
    std::vector<std::string> parts;
    const std::string ids = field(top, "batch_part_ids");
    if (!ids.empty()) {
        for (std::size_t a = 0; a <= ids.size();) {
            const auto b = std::min(ids.find(',', a), ids.size());
            if (b > a) parts.push_back(ids.substr(a, b - a));
            a = b + 1;
        }
    } else {
        parts.push_back(job_id);
    }
    std::string results, failures;
    int done = 0;
    for (const auto& pid : parts) {
        const auto st = pid == job_id ? top : client.status(pid);
        const std::string state = field(st, "state");
        if (state != "done") continue;
        ++done;
        const auto res = osp::decode_calc_result(field(st, "result_codec"));
        if (!res || res->status != osp::CalcStatus::Completed) {
            failures += std::string(failures.empty() ? "" : ",") + "{\"part\":" + osp::json_quote(pid) +
                        ",\"runner\":" + osp::json_quote(field(st, "worker")) + ",\"detail\":" +
                        osp::json_quote(res ? res->detail : field(st, "result_detail")) + "}";
            continue;
        }
        for (const auto& en : res->energies) {
            std::ostringstream e;
            e.precision(12);
            e << (en.energy_kj_per_mol.known() ? *en.energy_kj_per_mol.value : 0.0);
            results += std::string(results.empty() ? "" : ",") + "{\"id\":" + osp::json_quote(en.species_id) +
                       ",\"part\":" + osp::json_quote(pid) + ",\"energy_kj\":" + e.str() +
                       ",\"properties\":" + (en.properties.empty() ? std::string("null") : en.properties) + "}";
        }
    }
    const bool all = done == static_cast<int>(parts.size());
    std::cout << "{\"job\":" << osp::json_quote(job_id) << ",\"state\":\"" << (all ? "done" : "running")
              << "\",\"parts\":" << parts.size() << ",\"done\":" << done << ",\"plan\":"
              << osp::json_quote(field(top, "batch_plan")) << ",\"ran\":" << osp::json_quote(field(top, "batch_ran"))
              << ",\"results\":[" << results << "],\"failures\":[" << failures << "]}\n";
    return 0;
}

// Join a coordinator as a standby worker: hello heartbeats every 5 s so
// the coordinator lists this host. Job execution stays with agents that
// hold the payloads locally (the payload vault is process-local).
// OSP-ENGINE-01: xtb runner options from the command line / environment.
osp::XtbRunnerOptions xtb_options(const std::string& xtb_path, const std::string& scratch,
                                  int threads) {
    osp::XtbRunnerOptions opt;
    opt.xtb_path = osp::locate_xtb(xtb_path).value_or("");
    opt.scratch_root = scratch.empty() ? osp::default_xtb_scratch_root() : scratch;
    opt.threads = threads > 0 ? threads : 1;
    return opt;
}

int run_worker_join(const std::string& host, const std::string& port_text,
                    const std::string& client_id, int beats,
                    const std::string& runner, const osp::XtbRunnerOptions& xtb) {
    int port = 0;
    try {
        port = std::stoi(port_text);
    } catch (const std::exception&) {
        std::cerr << "port must be a number\n";
        return 2;
    }
    osp::WorkerTcpTransport::Config tc;
    tc.host = host;
    tc.port = port;
    tc.allow_remote = true;
    tc.io_timeout = std::chrono::seconds(3);
    osp::WorkerTcpTransport transport(tc);
    if (runner == "synthetic" || runner == "xtb") {
        // Execute claimed jobs (payloads arrive with the claim when the
        // coordinator has payload transfer on) with the chosen runner.
        if (runner == "xtb") {
            if (xtb.xtb_path.empty()) {
                std::cerr << "xtb not found: pass --xtb <path>, set OSP_XTB or add xtb "
                             "to PATH\n";
                return 2;
            }
            std::cout << osp::probe_xtb(xtb) << "\nscratch: " << xtb.scratch_root
                      << "\n";
        }
        osp::PayloadVault local_vault;
        osp::WorkerAgent agent(
            [&transport](const osp::WorkerMessage& m) { return transport.send(m); },
            worker_token_from_env(), client_id, local_vault,
            runner == "xtb" ? osp::make_xtb_engine_run(xtb)
                            : osp::make_synthetic_engine_run());
        std::cout << "worker " << client_id << " polling " << host << ":"
                  << port << " (runner: " << runner << ")\n" << std::flush;
        for (int n = 0; beats <= 0 || n < beats; ++n) {
            const auto out = agent.poll_once();
            if (out.had_work || out.detail.rfind("claim rejected", 0) == 0)
                std::cout << out.detail << "\n" << std::flush;
            if (beats > 0 && n + 1 >= beats) break;
            if (!out.had_work)
                std::this_thread::sleep_for(std::chrono::seconds(2));
        }
        return 0;
    }
    if (!runner.empty()) {
        std::cerr << "unknown runner '" << runner
                  << "' (supported: synthetic, xtb)\n";
        return 2;
    }
    osp::WorkerMessage hello;
    hello.type = osp::MessageType::Hello;
    hello.token = worker_token_from_env();
    hello.client_id = client_id;
    hello.fields["role"] = "worker";
    for (int n = 0; beats <= 0 || n < beats; ++n) {
        const osp::WorkerMessage r = transport.send(hello);
        if (r.type == osp::MessageType::Ack) {
            std::cout << "heartbeat ok -> " << host << ":" << port << " as "
                      << client_id << "\n" << std::flush;
        } else {
            auto it = r.fields.find("Detail");
            if (it == r.fields.end()) it = r.fields.find("detail");
            std::cout << "heartbeat rejected: "
                      << (it != r.fields.end() ? it->second : "(no detail)")
                      << "\n" << std::flush;
        }
        if (beats > 0 && n + 1 >= beats) break;
        std::this_thread::sleep_for(std::chrono::seconds(5));
    }
    return 0;
}

void print_worker_net_demo() {
    std::cout << "=== localhost worker demo (synthetic, hermetic) ===\n";
    osp::PayloadVault vault;
    osp::WorkerService::Config cfg;
    cfg.auth_token = "demo-token";
    cfg.lease_duration = std::chrono::seconds(30);
    osp::WorkerService service(cfg, vault);
    osp::WorkerTcpServer server(service);
    if (!server.start()) {
        std::cout << "server failed to bind 127.0.0.1:0: "
                  << server.last_error() << "\n";
        return;
    }
    std::cout << "coordinator: " << server.address() << ":"
              << server.port() << " (ephemeral, localhost-only)\n";
    osp::WorkerTcpTransport::Config tc;
    tc.host = "127.0.0.1";
    tc.port = server.port();
    osp::WorkerTcpTransport planner_tc(tc);
    osp::WorkerTcpTransport worker_tc(tc);
    osp::WorkerClient planner(
        [&planner_tc](const osp::WorkerMessage& m) {
            return planner_tc.send(m);
        },
        "demo-token", "cli-planner");
    std::cout << "hello: " << (planner.hello() ? "ok" : "rejected") << "\n";

    osp::CalcRequest req;
    req.engine = osp::EngineKind::Xtb;
    req.method = "gfn2";
    req.charge_spin = "0 / singlet";
    req.solvent_model = "gas";
    req.species_ids = {"bench-h2o"};
    req.request_id = "demo-net-h2o-req";
    const auto policy = osp::validate_worker_calc(req);
    std::cout << "allowlist: "
              << (policy.empty() ? "allowlisted"
                                 : "DENIED: " + policy.front().message)
              << "\n";
    const std::string ref = vault.put("demo-net-h2o", req);
    auto sub = planner.submit("demo-net-h2o", ref, 0);
    std::cout << "submit: "
              << (sub.type == osp::MessageType::Ack ? "acked" : "rejected")
              << "\n";

    osp::EngineRun canned = [](const osp::CalcRequest& q) {
        osp::CalcResult r;
        r.request_id = q.request_id;
        r.engine = q.engine;
        r.status = osp::CalcStatus::Completed;
        r.engine_version = "synthetic-cli-1.0";
        osp::CalcEnergy e;
        e.species_id = "bench-h2o";
        e.energy_kj_per_mol =
            osp::TriValue<double>{-13478.0, "synthetic:cli-demo"};
        e.convergence = "scf-converged";
        r.energies.push_back(e);
        return r;
    };
    osp::WorkerAgent agent(
        [&worker_tc](const osp::WorkerMessage& m) {
            return worker_tc.send(m);
        },
        "demo-token", "cli-worker", vault, canned);
    const auto outcome = agent.poll_once();
    std::cout << "agent: had_work=" << (outcome.had_work ? "yes" : "no")
              << " executed=" << (outcome.executed ? "yes" : "no")
              << " accepted=" << (outcome.result_accepted ? "yes" : "no")
              << "\n";
    std::cout << "agent detail: " << outcome.detail << "\n";
    auto st = planner.status("demo-net-h2o");
    std::cout << "status: " << st.fields["state"];
    if (st.fields.count("result_status"))
        std::cout << " result=" << st.fields["result_status"];
    std::cout << "\n";
    std::cout << "net: " << osp::worker_net_provenance() << "\n";
    std::cout << "policy: " << osp::worker_policy_provenance() << "\n";
    std::cout << "bounds: " << osp::worker_bounds_provenance() << "\n";
    server.stop();
}

// OSP-MODEL-01: one synthetic evidence-assist exchange through a test
// double. Prints status, parsed claims, application-side validation, the
// strict schema verdict and the redacted endpoint label. The live endpoint
// is never called (no transport is constructed here).
void print_inference_demo() {
    osp::InferenceEndpointConfig config;
    for (const auto& issue : osp::load_private_endpoint_config(config))
        std::cerr << "[endpoint:" << issue.field << "] " << issue.message
                  << "\n";
    osp::InferenceRequest request;
    request.query =
        "Which reviewed reagents support the amide coupling route step?";
    request.source_ids = {"permitted-lit-v1"};
    const std::string canned =
        "CLAIM: Amide coupling uses carbodiimide activation in the reviewed "
        "route step. | SOURCE: permitted-lit-v1\n"
        "CLAIM: Reagent costs in the fixture set are synthetic illustrative "
        "values. | SOURCE: permitted-lit-v1\n";
    osp::InferenceResult result = osp::run_evidence_assist(
        request, osp::make_test_double(canned), config);
    osp::validate_claims(result, {"permitted-lit-v1"});
    const auto strict =
        osp::validate_structured_answer(canned, request.source_ids);

    std::cout << "=== inference demo (synthetic, test double only) ===\n";
    std::cout << "status:   " << osp::to_string(result.status) << "\n";
    std::cout << "endpoint: " << osp::redacted_endpoint_label(config)
              << "\n";
    std::cout << "provenance: " << result.provenance << "\n";
    std::cout << "note: " << result.note << "\n";
    int n = 0;
    for (const auto& claim : result.claims) {
        std::cout << "  claim " << ++n << ": "
                  << (claim.validated ? "validated" : "UNVALIDATED") << " ["
                  << (claim.source_id.empty() ? "(uncited)"
                                              : claim.source_id)
                  << "] " << claim.text << "\n";
        std::cout << "    check: " << claim.validation_note << "\n";
    }
    std::cout << "strict schema: "
              << (strict.empty() ? "conformant"
                                 : "NON-CONFORMANT") << " ("
              << strict.size() << " issue(s))\n";
    for (const auto& issue : strict)
        std::cout << "    [line " << issue.line << "] " << issue.field
                  << ": " << issue.message << "\n";
    std::cout << "all validated: "
              << (result.all_claims_validated() ? "yes" : "no") << "\n";
    std::cout << "live endpoint: never called (test double only)\n";
}

// OSP-MODEL-01: offline model-eval-v1 suite over per-case test doubles.
// Prints per-case results, aggregate counts, citation precision and the
// canonical digest. Fully offline; the harness builds its own doubles.
void print_inference_eval() {
    const osp::ModelEvalSuite suite = osp::make_model_eval_suite();
    for (const auto& issue : osp::validate_model_eval_suite(suite))
        std::cerr << "[validate:model-eval] " << issue.case_id << ": "
                  << issue.field << ": " << issue.message << "\n";
    const osp::InferenceEndpointConfig config;  // pinned profile; the eval
                                                // never dials the endpoint
    const osp::ModelEvalReport report = osp::run_model_eval(suite, config);
    std::cout << "=== offline inference eval (synthetic, doubles only) ===\n";
    std::cout << osp::format_model_eval(report);
    std::cout << "digest: " << osp::model_eval_digest(report) << "\n";
}

// OSP-MODEL-01: stage validated exchanges as tuning JSONL for a FUTURE
// operator-run fine-tune. Training stays disabled; the file must be kept
// outside Git (see .gitignore). Fully offline.
int run_inference_export(const std::string& path) {
    const osp::InferenceEndpointConfig config;
    const osp::RetrievalIndex index = osp::make_licensed_demo_index();

    osp::InferenceRequest ok_request;
    ok_request.query =
        "Which reviewed reagents support the amide coupling route step?";
    ok_request.source_ids = {"permitted-lit-v1"};
    osp::InferenceResult ok_result = osp::run_evidence_assist(
        ok_request,
        osp::make_test_double(
            "CLAIM: Amide coupling uses carbodiimide activation in the "
            "reviewed route step. | SOURCE: permitted-lit-v1\n"),
        config);
    osp::validate_claims(ok_result, {"permitted-lit-v1"});

    osp::InferenceRequest denied_request;
    denied_request.query =
        "Which reviewed reagents support the amide coupling route step?";
    denied_request.source_ids = {"ord-snapshot-v1"};
    osp::InferenceResult denied_result = osp::run_evidence_assist(
        denied_request,
        osp::make_test_double(
            "CLAIM: Amide coupling uses carbodiimide activation in the "
            "reviewed route step. | SOURCE: ord-snapshot-v1\n"),
        config);
    osp::validate_claims(denied_result, {"ord-snapshot-v1"});

    const std::vector<osp::TuningExchange> exchanges = {
        {"tune-eval-amide-cited", ok_request, ok_result},
        {"tune-demo-ord-denied", denied_request, denied_result},
    };
    const osp::TuningExportReport report =
        osp::export_tuning_jsonl(exchanges, index, config);

    std::ofstream f(path, std::ios::binary);
    if (!f) {
        std::cerr << "error: cannot open " << path << " for writing\n";
        return 2;
    }
    f << report.jsonl;
    std::cout << "=== tuning export staging (no training performed) ===\n";
    std::cout << "wrote: " << path << " (" << report.n_exported
              << " exported, " << report.n_skipped << " skipped)\n";
    std::cout << "provenance: " << report.provenance << "\n";
    for (const auto& reason : report.skip_reasons)
        std::cout << "  skip: " << reason << "\n";
    std::cout << "keep this file outside Git (see .gitignore).\n";
    return 0;
}

// OSP-MODEL-01: static readiness checklist + operator smoke command.
// Never probes the endpoint, the filesystem or a GPU.
void print_inference_readiness() {
    osp::InferenceEndpointConfig config;
    for (const auto& issue : osp::load_private_endpoint_config(config))
        std::cerr << "[endpoint:" << issue.field << "] " << issue.message
                  << "\n";
    std::cout << "=== model readiness (static checklist, no probing) ===\n";
    std::cout << osp::format_readiness(osp::assess_model_readiness(config));
}

// OSP-RELEASE-01: version + compiled build state + license. Static and
// offline: reports what this binary was built with, never probes.
void print_release_version() {
    const osp::ReleaseBuildConfig cfg = osp::make_release_build_config();
    std::cout << "OrganicSynthesisPlanner " << osp::osp_version_string()
              << "\n";
    std::cout << osp::format_release_build_config(cfg) << "\n";
    std::cout << "license: Apache-2.0 (LICENSE + NOTICE; SPDX headers)\n";
    std::cout << "rdkit:  " << osp::rdkit_adapter_provenance() << "\n";
    std::cout << "cuda:   " << osp::cuda_support_detail() << " / "
              << osp::native_cuda_probe_provenance() << "\n";
}

// OSP-RELEASE-01: static release assessment (inventory, install layout,
// acceptance checklist). No filesystem, network, GPU or model access;
// supervisor build/test/package runs are evidenced separately.
void print_release_check() {
    const osp::ReleaseBuildConfig cfg = osp::make_release_build_config();
    std::cout << "=== release check (static, offline) ===\n";
    std::cout << "version: " << osp::osp_version_string() << "\n";
    std::cout << "build: " << osp::format_release_build_config(cfg)
              << "\n\n";
    std::cout << "--- license inventory ---\n";
    std::cout << osp::format_release_inventory(
        osp::make_release_inventory());
    std::cout << "\n--- install layout (core-only) ---\n";
    std::cout << osp::format_install_layout(
        osp::make_install_layout(false));
    std::cout << "\n--- acceptance checklist ---\n";
    std::cout << osp::format_release_checklist(
        osp::make_release_checklist());
    std::cout << "\n"
              << osp::format_static_assessment(
                     osp::assess_release_static(false));
}

}  // namespace

int main(int argc, char** argv) {
    const osp::Dataset ds = osp::make_synthetic_dataset();
    std::string target = "mol-target";
    std::string objective = "reagent-cost";
    bool prefer_safer = false;
    double batch_mol_override = 0.0;
    std::string export_csv;
    std::string export_step_csv;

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
        if (a == "--cas-resolve") {
            std::string query, sel, cache_path;
            if (!next(query)) return 2;
            // --select N is required (never auto-picks when ambiguous).
            if (i + 1 >= argc ||
                std::string_view(argv[i + 1]) != "--select") {
                std::cerr << "missing --select N for --cas-resolve (explicit "
                             "candidate index required)\n";
                return 2;
            }
            ++i;  // consume --select
            if (!next(sel)) return 2;
            if (i + 1 < argc &&
                std::string_view(argv[i + 1]) == "--cache") {
                ++i;
                if (!next(cache_path)) return 2;
            }
            return run_cas_resolve(query, sel, cache_path);
        }
        if (a == "--cas-cache-path") {
            std::cout << osp::cas_cache_default_path() << "\n";
            return 0;
        }
        if (a == "--cas-cache-init") {
            std::string path;
            if (!next(path)) return 2;
            return run_cas_cache_init(path);
        }
        if (a == "--cas-cache-stats") {
            std::string path;
            if (!next(path)) return 2;
            return run_cas_cache_stats(path);
        }
        if (a == "--target") { if (!next(target)) return 2; continue; }
        if (a == "--objective") { if (!next(objective)) return 2; continue; }
        if (a == "--prefer-safer-reagents") { prefer_safer = true; continue; }
        if (a == "--batch-mol") {
            std::string text;
            if (!next(text)) return 2;
            try {
                batch_mol_override = std::stod(text);
            } catch (const std::exception&) {
                std::cerr << "invalid --batch-mol value: " << text << "\n";
                return 2;
            }
            if (!(batch_mol_override > 0.0)) {
                std::cerr << "--batch-mol must be > 0 (got " << text << ")\n";
                return 2;
            }
            continue;
        }
        if (a == "--export-csv") {
            if (!next(export_csv)) return 2;
            continue;
        }
        if (a == "--export-step-csv") {
            if (!next(export_step_csv)) return 2;
            continue;
        }
        if (a == "--list-targets") {
            for (const auto& m : ds.molecules)
                std::cout << m.id << " (" << m.name << ")\n";
            return 0;
        }
        if (a == "--list-supported-targets") {
            return run_list_supported_targets();
        }
        if (a == "--search-routes") {
            return run_search_routes(ds, target, objective, prefer_safer,
                                     batch_mol_override, export_csv,
                                     export_step_csv);
        }
        if (a == "--step-evidence") {
            return run_step_evidence(target);
        }
        if (a == "--retrieve") {
            std::string query;
            if (!next(query)) return 2;
            return run_retrieve(query);
        }
        if (a == "--retrieve-licensed") {
            std::string query;
            if (!next(query)) return 2;
            return run_retrieve_licensed(query);
        }
        if (a == "--list-licensed-sources") {
            return run_list_licensed_sources();
        }
        if (a.starts_with("--slurm-")) return run_slurm_cli(argc - i, argv + i);
        if (a == "--compute-capabilities") {
            print_compute_capabilities();
            return 0;
        }
        if (a == "--compute-dispatch") {
            print_compute_dispatch();
            return 0;
        }
        if (a == "--geometry" || a == "--check") {
            // OSP-UI-02: optimise a SMILES structure (or the workbench
            // starters with "starters") and print lengths/angles.
            std::string what;
            if (!next(what)) return 2;
            std::vector<osp::Molecule> mols;
            if (what == "starters") {
                for (const auto& e : osp::make_synthetic_workbench_entries())
                    mols.push_back(e.molecule);
            } else {
                osp::CodecSet codecs = osp::make_rdkit_codec_set().value_or(
                    osp::make_fixture_codec_set());
                osp::Workbench wb(codecs);
                const auto st = wb.add_from_structure(what, osp::StructureFormat::Smiles,
                                                      "cli:geometry");
                if (st != osp::DecodeStatus::Ok) {
                    std::cerr << "could not decode SMILES: " << osp::to_string(st) << "\n";
                    return 1;
                }
                mols.push_back(wb.entries().front().molecule);
            }
            int errors = 0;
            for (const auto& m : mols) {
                const auto check = osp::check_structure(m);
                errors += check.errors;
                std::cout << "== " << m.id << " (" << m.name << ")\n"
                          << osp::format_structure_check(check);
                if (a == "--geometry")
                    std::cout << osp::format_geometry(osp::optimize_geometry(m));
            }
            std::cout << "provenance: "
                      << (a == "--geometry" ? osp::geometry_provenance()
                                            : osp::structure_check_provenance())
                      << "\n";
            return errors > 0 ? 1 : 0;
        }
        if (a == "--worker-serve") {
            std::string bind, port;
            if (!next(bind) || !next(port)) return 2;
            bool transfer = false, announce = false;
            std::string name;
            while (i + 1 < argc) {
                const std::string_view o = argv[i + 1];
                if (o == "--payload-transfer") {
                    transfer = true;
                    ++i;
                } else if (o == "--announce") {
                    announce = true;
                    ++i;
                } else if ((o == "--token-file" || o == "--name" || o == "--credentials-file") &&
                           i + 2 < argc) {
                    (o == "--name" ? name : o == "--token-file" ? g_token_file : g_credentials_file) =
                        argv[i + 2];
                    i += 2;
                } else {
                    break;
                }
            }
            return run_worker_serve(bind, port, transfer, announce, name);
        }
        if (a == "--runner") return run_runner_cli(argc, argv, i, argv[0]);
        if (a == "--discover") {
            std::string secs = "15";
            if (i + 1 < argc && argv[i + 1][0] != '-') secs = argv[++i];
            return run_discover(std::max(1, std::atoi(secs.c_str())));
        }
        if (a == "--worker-join") {
            std::string host, port, id, beats = "0", runner, xtb_path, scratch, threads = "1";
            if (!next(host) || !next(port) || !next(id)) return 2;
            while (i + 1 < argc) {
                const std::string_view opt = argv[i + 1];
                std::string* slot = opt == "--beats"     ? &beats
                                      : opt == "--run"     ? &runner
                                      : opt == "--xtb"     ? &xtb_path
                                      : opt == "--scratch" ? &scratch
                                      : opt == "--threads" ? &threads
                                                           : nullptr;
                if (!slot) break;
                ++i;
                if (!next(*slot)) return 2;
            }
            int n = 0;
            try {
                n = std::stoi(beats);
            } catch (const std::exception&) {
                return 2;
            }
            int nthreads = 1;
            try {
                nthreads = std::stoi(threads);
            } catch (const std::exception&) {
                return 2;
            }
            return run_worker_join(host, port, id, n, runner,
                                   xtb_options(xtb_path, scratch, nthreads));
        }
        if (a == "--xtb-probe") {
            const auto opt = xtb_options("", "", 1);
            std::cout << osp::probe_xtb(opt) << "\n";
            std::cout << "species with reference geometries:";
            for (const auto& s : osp::species_with_geometry()) std::cout << " " << s;
            std::cout << "\nprovenance: " << osp::xtb_runner_provenance() << "\n";
            return opt.xtb_path.empty() ? 1 : 0;
        }
        if (a == "--xtb-opt") {
            // OSP-ENGINE-02: optimise a SMILES structure or a workbench
            // starter id with xtb and print the measured geometry.
            std::string what, method = "gfn2";
            if (!next(what)) return 2;
            if (i + 1 < argc && argv[i + 1][0] != '-') method = argv[++i];
            osp::Molecule mol;
            bool found = false;
            for (const auto& e : osp::make_synthetic_workbench_entries())
                if (e.molecule.id == what) {
                    mol = e.molecule;
                    found = true;
                }
            if (!found) {
                osp::Workbench wb(osp::make_rdkit_codec_set().value_or(osp::make_fixture_codec_set()));
                if (wb.add_from_structure(what, osp::StructureFormat::Smiles, "cli:xtb-opt") !=
                    osp::DecodeStatus::Ok) {
                    std::cerr << "not a starter id or decodable SMILES: " << what << "\n";
                    return 2;
                }
                mol = wb.entries().front().molecule;
            }
            const auto res = osp::optimize_with_xtb(mol, xtb_options("", "", 2), method);
            std::cout << res.detail << "\n";
            if (!res.ok) return 1;
            std::cout << osp::format_geometry(res.geometry) << res.xyz;
            return 0;
        }
        if (a == "--rxn-info" || a == "--rxn-search" || a == "--rxn-target" ||
            a == "--rxn-route") {
            // OSP-RXN-01: ORD reaction database (OSP_REACTION_DB or next to
            // the executable under share/osp/).
            std::vector<std::string> candidates;
            {
                std::error_code ec;
                const auto exe = std::filesystem::weakly_canonical(argv[0], ec).parent_path();
                candidates = {(exe / ".." / "share" / "osp" / "ord_reactions.sqlite").string(),
                              (exe / "ord_reactions.sqlite").string()};
            }
            const std::string path = osp::find_reaction_db(candidates);
            if (path.empty()) {
                std::cerr << "no reaction database found (set OSP_REACTION_DB)\n";
                return 2;
            }
            std::string err;
            auto db = osp::ReactionDb::open(path, err);
            if (!db) {
                std::cerr << err << "\n";
                return 1;
            }
            auto print_rows = [&](const std::vector<osp::ReactionRecord>& rows) {
                for (const auto& r : rows) {
                    std::cout << "  [" << (r.yield ? std::to_string(static_cast<int>(*r.yield)) + "%"
                                                   : std::string("  - "))
                              << "] " << r.reactants << " >> " << r.product;
                    if (!r.agents.empty()) std::cout << "  {" << r.agents.substr(0, 60) << "}";
                    std::cout << "  (" << r.n_records << " rec, " << r.source << ")\n";
                }
            };
            std::cout << "database: " << path << "\n" << db->reaction_count() << " reactions, "
                      << db->transformation_count() << " transformations, index loaded in "
                      << static_cast<int>(db->load_milliseconds()) << " ms; "
                      << db->meta().at("license") << ", " << db->meta().at("source") << "\n";
            if (a == "--rxn-info") return 0;
            std::string spec;
            if (!next(spec)) return 2;
            if (a == "--rxn-search") {
                const auto q = osp::parse_reaction_query(*db, spec, err);
                if (!q) {
                    std::cerr << err << "\n";
                    return 2;
                }
                const auto res = db->search(*q);
                std::cout << res.matched << " matching reactions in " << res.milliseconds
                          << " ms; best " << res.hits.size() << ":\n";
                print_rows(res.hits);
                return 0;
            }
            if (a == "--rxn-route") {
                // OSP-RXN-02: multi-step routes from ORD precedents.
                osp::PrecedentRouteOptions opt;
                while (i + 1 < argc) {
                    const std::string_view o = argv[i + 1];
                    if (o == "--depth" && i + 2 < argc) {
                        opt.max_depth = std::clamp(std::atoi(argv[i + 2]), 1, 8);
                        i += 2;
                    } else if (o == "--routes" && i + 2 < argc) {
                        opt.max_routes = static_cast<std::size_t>(std::clamp(std::atoi(argv[i + 2]), 1, 50));
                        i += 2;
                    } else if (o == "--no-templates") {
                        opt.use_templates = false;
                        ++i;
                    } else {
                        break;
                    }
                }
                const auto res = osp::search_precedent_routes(*db, spec, opt);
                if (!res.target_parsed) {
                    std::cerr << "could not read the target: " << res.note << "\n";
                    return 2;
                }
                std::cout << "target " << res.target << "\n" << res.routes.size() << " route(s); "
                          << res.expansions << " expansions, " << res.molecules_expanded
                          << " molecules, " << static_cast<int>(res.milliseconds) << " ms; templates "
                          << (res.templates_available ? "on" : "off") << "\n";
                if (!res.note.empty()) std::cout << "note: " << res.note << "\n";
                for (std::size_t k = 0; k < res.routes.size(); ++k)
                    std::cout << osp::format_precedent_route(res.routes[k], k + 1);
                return res.routes.empty() ? 1 : 0;
            }
            const auto tgt = osp::perceive_target(*db, spec);
            if (!tgt) {
                std::cerr << "could not read the target (needs an RDKit build and valid SMILES)\n";
                return 2;
            }
            std::cout << "target " << tgt->canonical_smiles << "\ngroups: "
                      << db->describe_mask(tgt->mask) << "\n";
            const auto exact = db->by_product(tgt->canonical_smiles, 10);
            std::cout << exact.size() << " reaction(s) in ORD make exactly this product\n";
            print_rows(exact);
            const auto ranked = db->transformations_forming(tgt->mask, 10);
            std::cout << "transformations that form this target's groups:\n";
            for (const auto& t : ranked) {
                std::cout << "* " << db->describe_change(t.fg_gain, t.fg_loss) << "  ("
                          << t.n_reactions << " reactions";
                if (t.median_yield) std::cout << ", median yield " << *t.median_yield << "%";
                std::cout << ")\n";
                print_rows(db->examples_for(t, tgt->mask, 2).hits);
            }
            return 0;
        }
        if (a == "--rxn-assess") {
            // OSP-RXN-02: rank the reactions of the given molecules by their
            // computed chance of a high yield (tools/rxnmodel/assess.py).
            std::string rxn;
            if (!next(rxn)) return 2;
            bool as_json = false;
            if (i + 1 < argc && std::string_view(argv[i + 1]) == "--json") {
                as_json = true;
                ++i;
            }
            const auto py = osp::locate_rxnmodel_python();
            std::error_code ec;
            const auto exe_dir = std::filesystem::weakly_canonical(argv[0], ec).parent_path();
            const auto script = osp::locate_rxnmodel_script(
                {(exe_dir / ".." / "share" / "osp" / "rxnmodel" / "assess.py").string(), OSP_RXNMODEL_SOURCE});
            if (!py || !script) {
                std::cerr << (py ? "assess.py not found (set OSP_RXNMODEL_SCRIPT)"
                                 : "no Python found (set OSP_RXNMODEL_PYTHON to a Python with RDKit "
                                   "and scikit-learn)")
                          << "\n";
                return 2;
            }
            const std::string xtb = xtb_options("", "", 1).xtb_path;
            if (xtb.empty()) {
                std::cerr << "xtb not found (set OSP_XTB)\n";
                return 2;
            }
            const auto scratch = std::filesystem::temp_directory_path(ec) / "osp-rxn-assess";
            std::filesystem::create_directories(scratch, ec);
            osp::ProcessSpec spec;
            spec.executable = *py;
            spec.argv = {*py, *script, rxn, "--xtb", xtb};
            if (as_json) spec.argv.push_back("--json");
            spec.working_dir = scratch.string();
            spec.stdout_path = (scratch / "assess.out").string();
            spec.stderr_path = (scratch / "assess.err").string();
            spec.timeout_ms = 1800000;
            spec.env = {{"PYTHONNOUSERSITE", "1"}};
            const auto outcome = osp::run_process(spec);
            auto dump = [](const std::string& path, std::ostream& os) {
                std::ifstream f(path);
                os << f.rdbuf();
            };
            dump(spec.stdout_path, std::cout);
            if (!outcome.started || outcome.exit_code != 0) {
                dump(spec.stderr_path, std::cerr);
                if (!outcome.started) std::cerr << outcome.error << "\n";
                return 1;
            }
            return 0;
        }
        if (a == "--research-params" || a == "--research") {
            // OSP-ENGINE-06: research engines with editable parameters.
            std::string engine;
            if (!next(engine)) return 2;
            const osp::ResearchEngineInfo* info = osp::research_engine_info(engine);
            if (!info) {
                std::cerr << "unknown engine '" << engine << "' (pyscf or tblite)\n";
                return 2;
            }
            if (a == "--research-params") {
                std::cout << info->name << " (" << info->license << "): " << info->summary << "\n";
                std::string group;
                for (const auto& p : info->params) {
                    if (p.group != group) std::cout << "[" << (group = p.group) << "]\n";
                    std::cout << "  " << p.key << " = "
                              << (p.default_value.empty() ? std::string("(program default)")
                                                          : p.default_value);
                    if (!p.choices.empty()) {
                        std::cout << "  {";
                        for (std::size_t k = 0; k < p.choices.size(); ++k)
                            std::cout << (k ? "|" : "") << p.choices[k];
                        std::cout << "}";
                    } else if (p.type == osp::ParamType::Integer || p.type == osp::ParamType::Real) {
                        std::cout << "  [" << p.min << " .. " << p.max << "]";
                    }
                    std::cout << "\n      " << p.help << "\n";
                }
                return 0;
            }
            std::string what;
            if (!next(what)) return 2;
            std::vector<std::string> assignments;
            std::string preset;
            std::optional<int> charge, mult;
            bool keep = false;
            while (i + 1 < argc) {
                const std::string o = argv[i + 1];
                if (o == "--params" && i + 2 < argc) {
                    preset = argv[i + 2];
                    i += 2;
                } else if (o == "--charge" && i + 2 < argc) {
                    charge = std::atoi(argv[i + 2]);
                    i += 2;
                } else if (o == "--mult" && i + 2 < argc) {
                    mult = std::atoi(argv[i + 2]);
                    i += 2;
                } else if (o == "--keep-scratch") {
                    keep = true;
                    ++i;
                } else if (o.find('=') != std::string::npos && o.rfind("--", 0) != 0) {
                    assignments.push_back(o);
                    ++i;
                } else {
                    break;
                }
            }
            std::string err;
            osp::ParamSet params;
            if (!preset.empty()) {
                std::ifstream f(preset);
                std::stringstream ss;
                ss << f.rdbuf();
                auto p = osp::params_from_json(ss.str(), err);
                if (!p) {
                    std::cerr << preset << ": " << err << "\n";
                    return 2;
                }
                params = *p;
            }
            auto kv = osp::parse_param_assignments(assignments, err);
            if (!kv) {
                std::cerr << err << "\n";
                return 2;
            }
            for (const auto& [k, v] : *kv) params[k] = v;
            if (const auto issues = osp::validate_params(*info, params); !issues.empty()) {
                for (const auto& s : issues) std::cerr << "parameter " << s << "\n";
                return 2;
            }
            osp::ResearchInput in;
            std::error_code ec;
            if (what.size() > 4 && what.substr(what.size() - 4) == ".xyz" &&
                std::filesystem::is_regular_file(what, ec)) {
                std::ifstream f(what);
                std::stringstream ss;
                ss << f.rdbuf();
                in.xyz = ss.str();
                in.label = std::filesystem::path(what).stem().string();
            } else {
                osp::Workbench wb(osp::make_rdkit_codec_set().value_or(osp::make_fixture_codec_set()));
                if (wb.add_from_structure(what, osp::StructureFormat::Smiles, "cli:research") !=
                    osp::DecodeStatus::Ok) {
                    std::cerr << "not an .xyz file or decodable SMILES: " << what << "\n";
                    return 2;
                }
                auto made = osp::research_input_from_molecule(wb.entries().front().molecule, "", err);
                if (!made) {
                    std::cerr << err << "\n";
                    return 2;
                }
                in = *made;
            }
            if (charge) in.charge = *charge;
            if (mult) in.multiplicity = *mult;
            osp::ResearchRunOptions ro;
            ro.keep_scratch = keep;
            ro.threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency() / 2));
            std::error_code ec2;
            const auto exe = std::filesystem::weakly_canonical(argv[0], ec2).parent_path();
            osp::ResearchResult res;
            if (engine == "tblite") {
                ro.program = osp::locate_tblite({}, osp::locate_xtb().value_or("")).value_or("");
                res = osp::run_tblite(in, params, ro);
            } else {
                ro.program = osp::locate_pyscf_python().value_or("");
                ro.runner_script =
                    osp::locate_pyscf_runner(
                        {(exe / ".." / "share" / "osp" / "engines" / "osp_pyscf_runner.py").string(),
                         OSP_PYSCF_RUNNER_SOURCE})
                        .value_or("");
                res = osp::run_pyscf(in, params, ro);
            }
            std::cout << osp::format_research_result(res);
            return res.ok ? 0 : 1;
        }
        if (a == "--xtb-conformers") {
            // OSP-ENGINE-03: rotor-based conformer search with xtb.
            std::string what, method = "gfn2";
            int max_starts = 36;
            if (!next(what)) return 2;
            while (i + 1 < argc) {
                const std::string_view o = argv[i + 1];
                if (o == "gfn1" || o == "gfn2") {
                    method = std::string(o);
                    ++i;
                } else if (o == "--max" && i + 2 < argc) {
                    max_starts = std::atoi(argv[i + 2]);
                    i += 2;
                } else {
                    break;
                }
            }
            osp::Molecule mol;
            bool found = false;
            for (const auto& e : osp::make_synthetic_workbench_entries())
                if (e.molecule.id == what) {
                    mol = e.molecule;
                    found = true;
                }
            if (!found) {
                osp::Workbench wb(osp::make_rdkit_codec_set().value_or(osp::make_fixture_codec_set()));
                if (wb.add_from_structure(what, osp::StructureFormat::Smiles, "cli:conformers") !=
                    osp::DecodeStatus::Ok) {
                    std::cerr << "not a starter id or decodable SMILES: " << what << "\n";
                    return 2;
                }
                mol = wb.entries().front().molecule;
            }
            unsigned hw = std::thread::hardware_concurrency();
            const auto res = osp::search_conformers_xtb(
                mol, xtb_options("", "", static_cast<int>(std::max(1u, hw / 2))), method,
                max_starts);
            std::cout << res.detail << "\n";
            for (const auto& note : res.notes) std::cout << "  note: " << note << "\n";
            if (!res.ok) return 1;
            std::cout << " rank   energy (Eh)      rel kJ/mol   population   same-minimum starts\n";
            for (std::size_t k = 0; k < res.conformers.size(); ++k) {
                const auto& c = res.conformers[k];
                std::printf(" %4zu   %14.6f   %10.2f   %9.1f%%   %d\n", k + 1, c.result.energy_eh,
                            c.relative_kj, c.population * 100.0, 1 + c.duplicates);
            }
            std::cout << osp::format_geometry(res.conformers.front().result.geometry)
                      << res.conformers.front().result.xyz;
            return 0;
        }
        if (a == "--xtb-run") {
            // Local single job through the same EngineRun the worker uses.
            std::string species, method = "gfn2";
            if (!next(species)) return 2;
            if (i + 1 < argc && argv[i + 1][0] != '-') method = argv[++i];
            const auto opt = xtb_options("", "", 1);
            osp::CalcRequest req;
            req.engine = osp::EngineKind::Xtb;
            req.method = method;
            req.charge_spin = "0 / singlet";
            req.solvent_model = "gas";
            req.request_id = "cli-xtb-run";
            for (std::size_t s = 0, e; s <= species.size(); s = e + 1) {
                e = species.find(',', s);
                if (e == std::string::npos) e = species.size();
                if (e > s) req.species_ids.push_back(species.substr(s, e - s));
            }
            const auto res = osp::make_xtb_engine_run(opt)(req);
            std::cout << "status: " << osp::to_string(res.status) << "\n"
                      << "detail: " << res.detail << "\n"
                      << "wall: " << res.wall_seconds << " s\n";
            for (const auto& en : res.energies)
                std::cout << en.species_id << ": " << *en.energy_kj_per_mol.value
                          << " kJ/mol  [" << en.energy_kj_per_mol.source << "]\n";
            return res.status == osp::CalcStatus::Completed ? 0 : 1;
        }
        if (a == "--worker-pair") {
            std::string host, port, action, arg;
            if (!next(host) || !next(port) || !next(action)) return 2;
            if ((action == "approve" || action == "reject" || action == "revoke") && !next(arg)) return 2;
            while (i + 2 < argc && std::string_view(argv[i + 1]) == "--token-file") {
                g_token_file = argv[i + 2];
                i += 2;
            }
            return run_worker_pair(host, std::atoi(port.c_str()), action, arg);
        }
        if (a == "--worker-clients") {
            std::string host, port;
            if (!next(host) || !next(port)) return 2;
            while (i + 2 < argc && std::string_view(argv[i + 1]) == "--token-file") {
                g_token_file = argv[i + 2];
                i += 2;
            }
            return run_worker_clients(host, std::atoi(port.c_str()));
        }
        if (a == "--worker-submit-xyz" || a == "--worker-result" || a == "--worker-cancel") {
            // OSP-COMPUTE-09: xtb properties for submitted structures.
            std::string host, port, job;
            if (!next(host) || !next(port) || !next(job)) return 2;
            int p = 0;
            try {
                p = std::stoi(port);
            } catch (const std::exception&) {
                return 2;
            }
            if (a == "--worker-result") return run_worker_result(host, p, job);
            if (a == "--worker-cancel") return run_worker_cancel(host, p, job);
            std::string file;
            if (!next(file)) return 2;
            bool split = false;
            std::string method, solvent = "gas", engine = "xtbprops", charge_spin = "0 / singlet";
            while (i + 1 < argc) {
                const std::string_view o = argv[i + 1];
                if (o == "--split") {
                    split = true;
                    ++i;
                } else if ((o == "--method" || o == "--solvent" || o == "--engine" || o == "--charge-spin") &&
                           i + 2 < argc) {
                    (o == "--method" ? method : o == "--solvent" ? solvent : o == "--engine" ? engine
                                                                                       : charge_spin) = argv[i + 2];
                    i += 2;
                } else {
                    break;
                }
            }
            if (method.empty()) method = engine == "pyscfprops" ? "wB97X/def2-SVP/d3bj" : "gfn2";
            return run_worker_submit_xyz(host, p, job, file, split, method, solvent, engine, charge_spin);
        }
        if (a == "--worker-submit" || a == "--worker-status") {
            std::string host, port, job;
            if (!next(host) || !next(port) || !next(job)) return 2;
            int p = 0;
            try {
                p = std::stoi(port);
            } catch (const std::exception&) {
                return 2;
            }
            if (a == "--worker-status") return run_worker_status(host, p, job);
            std::string engine, method, species;
            if (!next(engine) || !next(method) || !next(species)) return 2;
            bool split = false;
            if (i + 1 < argc && std::string_view(argv[i + 1]) == "--split") {
                split = true;
                ++i;
            }
            return run_worker_submit(host, p, job, engine, method, species, split);
        }
        if (a == "--worker-net-demo") {
            print_worker_net_demo();
            return 0;
        }
        if (a == "--inference-demo") {
            print_inference_demo();
            return 0;
        }
        if (a == "--inference-eval") {
            print_inference_eval();
            return 0;
        }
        if (a == "--inference-export") {
            std::string path;
            if (!next(path)) return 2;
            return run_inference_export(path);
        }
        if (a == "--inference-readiness") {
            print_inference_readiness();
            return 0;
        }
        if (a == "--version" || a == "-V") {
            print_release_version();
            return 0;
        }
        if (a == "--release-check") {
            print_release_check();
            return 0;
        }
        if (a == "--compute-demo") {
            // OSP-BUILD-05: multicore scheduler + CUDA capability receipt
            // + opt-in loopback worker, all over injected hooks and
            // synthetic demo payloads. No engine I/O, no sockets opened.
            // OSP-COMPUTE-01: appends the portable capability snapshot and
            // the deterministic first-principles dispatch demo (same
            // helpers as --compute-capabilities / --compute-dispatch).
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
            std::cout << "  cuda native: "
                      << osp::native_cuda_probe_provenance() << "\n";
            {
                auto native = osp::probe_cuda(osp::native_cuda_probe());
                std::cout << "  cuda native probe: "
                          << osp::to_string(native.availability) << " - "
                          << native.detail << "\n";
            }
            osp::PayloadVault vault;
            osp::WorkerService::Config cfg;
            cfg.auth_token = "demo-token";
            osp::WorkerService svc(cfg, vault);
            osp::LoopbackTransport transport(svc);
            osp::WorkerClient client(transport, "demo-token", "cli-demo");
            std::cout << "  worker hello: "
                      << (client.hello() ? "ok" : "rejected") << "\n";
            std::cout << "  " << osp::worker_protocol_provenance() << "\n";
            print_compute_capabilities();
            print_compute_dispatch();
            return 0;
        }
        if (a == "--list-workbench") {
            osp::Workbench wb(osp::make_fixture_codec_set());
            for (const auto& e : osp::make_synthetic_workbench_entries())
                wb.add_curated(e.molecule, std::string(e.source));
            for (std::size_t entry = 0; entry < wb.size(); ++entry) {
                const auto& e = wb.entries()[entry];
                std::cout << e.molecule.id << " stereo="
                          << osp::to_string(e.molecule.stereo)
                          << " source=" << e.source
                          << " cas=[" << wb.cas_summary(entry) << "]\n";
            }
            std::cout << "provenance: "
                      << osp::synthetic_workbench_provenance() << "\n";
            std::cout << "cas cache path: " << osp::cas_cache_default_path()
                      << " (offline; use --cas-lookup / --cas-resolve)\n";
            return 0;
        }
        if (a == "--decode") {
            std::string format, structure;
            if (!next(format)) return 2;
            if (!next(structure)) return 2;
            return run_decode(format, structure);
        }
        if (a == "--roundtrip") {
            std::string format, structure;
            if (!next(format)) return 2;
            if (!next(structure)) return 2;
            return run_roundtrip(format, structure);
        }
        if (a == "--decode-file") {
            std::string format, path;
            if (!next(format)) return 2;
            if (!next(path)) return 2;
            const auto text = read_local_file(path);
            if (!text) {
                std::cerr << "cannot read file: " << path << "\n";
                return 2;
            }
            return run_decode(format, *text);
        }
        if (a == "--roundtrip-file") {
            std::string format, path;
            if (!next(format)) return 2;
            if (!next(path)) return 2;
            const auto text = read_local_file(path);
            if (!text) {
                std::cerr << "cannot read file: " << path << "\n";
                return 2;
            }
            return run_roundtrip(format, *text);
        }
        if (a == "--recipe-ladder") {
            std::string dim = "scaffold";
            if (i + 1 < argc && std::string_view(argv[i + 1]) == "--holdout") {
                ++i;
                if (!next(dim)) return 2;
            }
            return run_recipe_ladder(dim);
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
