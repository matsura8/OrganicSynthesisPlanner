// Organic Synthesis Planner - OSP-COMPUTE-07 runner pool: largest-remainder
// division, weights from benchmarks and measured speed, divided batches
// assigned per runner and engine, claim order with work stealing, batch
// status, and the CPU benchmark.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <cmath>
#include <cstdio>
#include <numeric>
#include <string>
#include <atomic>
#include <mutex>
#include <thread>

#include "core/osp/worker.hpp"
#include "engines/osp/runner.hpp"

using namespace osp;

namespace {

constexpr const char* kTok = "pool-test-token-123";

void join(LoopbackTransport& t, const std::string& id, const std::string& caps) {
    WorkerMessage h;
    h.type = MessageType::Hello;
    h.token = kTok;
    h.client_id = id;
    h.fields["role"] = "worker";
    h.fields[std::string(kWorkerCapsField)] = caps;
    CHECK(t.send(h).type == MessageType::Ack);
}

WorkerMessage claim(LoopbackTransport& t, const std::string& id) {
    WorkerMessage c;
    c.type = MessageType::Claim;
    c.token = kTok;
    c.client_id = id;
    return t.send(c);
}

WorkerMessage result(LoopbackTransport& t, const std::string& id, const WorkerMessage& claimed) {
    CHECK(claimed.fields.count("payload") == 1);
    CHECK(claimed.fields.count("lease_id") == 1);
    const auto req = decode_calc_request(claimed.fields.at("payload"));
    CalcResult res;
    res.request_id = req->request_id;
    res.engine = req->engine;
    res.status = CalcStatus::Completed;
    res.engine_version = "test";
    for (const auto& sp : req->species_ids) {
        CalcEnergy e;
        e.species_id = sp;
        e.energy_kj_per_mol.value = -1000.0;
        e.energy_kj_per_mol.source = "engine:test";
        e.convergence = "scf-converged";
        res.energies.push_back(e);
    }
    WorkerMessage m;
    m.type = MessageType::Result;
    m.token = kTok;
    m.client_id = id;
    m.fields["job_id"] = claimed.fields.at("job_id");
    m.fields["lease_id"] = claimed.fields.at("lease_id");
    m.result = res;
    return t.send(m);
}

CalcRequest batch_request(int n) {
    CalcRequest r;
    r.engine = EngineKind::Xtb;
    r.method = "gfn2";
    r.charge_spin = "0 / singlet";
    r.solvent_model = "gas";
    r.request_id = "b-req";
    const char* sp[] = {"bench-h2o", "bench-nh3", "bench-ch4", "bench-co2"};
    for (int i = 0; i < n; ++i) r.species_ids.push_back(sp[i % 4]);
    return r;
}

}  // namespace

TEST_CASE(pool_proportional_split_largest_remainder) {
    auto s = proportional_split(10, {3.0, 1.0, 1.0});
    CHECK_EQ(std::accumulate(s.begin(), s.end(), 0), 10);
    CHECK_EQ(s[0], 6);
    CHECK_EQ(s[1] + s[2], 4);
    s = proportional_split(7, {1.0, 1.0});
    CHECK((s[0] == 4 && s[1] == 3) || (s[0] == 3 && s[1] == 4));
    s = proportional_split(5, {0.0, 0.0});
    CHECK_EQ(std::accumulate(s.begin(), s.end(), 0), 5);
    s = proportional_split(3, {100.0, 1.0, 1.0});
    CHECK_EQ(s[0], 3);
    CHECK(proportional_split(0, {1.0}).front() == 0);
}

TEST_CASE(pool_divides_batch_by_speed_and_engine) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kTok;
    cfg.payload_transfer = true;
    cfg.steal_after = std::chrono::milliseconds(100);
    WorkerService service(cfg, vault);
    LoopbackTransport t(service);
    join(t, "fast", "bench=3000;slots=2;engines=xtb,tblite");
    join(t, "slow", "bench=1000;slots=1;engines=xtb");
    join(t, "gpu-only", "bench=9000;slots=4;engines=pyscf,gpu4pyscf");
    const auto pool = service.pool("xtb");
    CHECK_EQ(pool.size(), 2u);  // gpu-only has no xtb
    CHECK_EQ(pool.front().runner_id, std::string("fast"));
    CHECK(pool.front().share_pct > 70.0 && pool.front().share_pct < 80.0);
    CHECK_EQ(pool.front().weight_source, std::string("benchmark"));
    WorkerClient client([&t](const WorkerMessage& m) { return t.send(m); }, kTok, "gui");
    const auto r = client.submit_divided("batch1", batch_request(16), 0);
    CHECK(r.type == MessageType::Ack);
    CHECK_EQ(r.fields.at("plan"), std::string("fast:12, slow:4"));
    // Two chunks per slot: fast 4 chunks of 3, slow 2 chunks of 2.
    CHECK_EQ(r.fields.at("parts"), std::string("6"));
    // A runner claims its own chunks first.
    const auto c1 = claim(t, "slow");
    const auto c1b = claim(t, "slow");
    CHECK(c1.fields.at("job_id").find("batch1.slow.") == 0);
    CHECK(c1b.fields.at("job_id").find("batch1.slow.") == 0);
    CHECK_EQ(decode_calc_request(c1.fields.at("payload"))->species_ids.size(), 2u);
    // Within the grace period an idle runner leaves the others' parts alone.
    const auto none = claim(t, "slow");
    CHECK(none.fields.count("job_id") == 1 && none.fields.at("job_id").empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    // After it, an idle runner takes over another runner's queued chunk.
    const auto c2 = claim(t, "slow");
    CHECK(c2.type == MessageType::Ack);
    CHECK(c2.fields.at("job_id").find("batch1.fast.") == 0);
    CHECK(result(t, "slow", c1).type == MessageType::Ack);
    CHECK(result(t, "slow", c1b).type == MessageType::Ack);
    CHECK(result(t, "slow", c2).type == MessageType::Ack);
    // Batch status aggregates the parts.
    WorkerMessage st;
    st.type = MessageType::Status;
    st.token = kTok;
    st.client_id = "gui";
    st.fields["job_id"] = "batch1";
    auto s = t.send(st);
    CHECK(s.type == MessageType::Ack);
    CHECK(s.fields.count("batch_done") == 1);
    CHECK_EQ(s.fields.at("batch_done"), std::string("3"));
    CHECK_EQ(s.fields.at("state"), std::string("running"));
    while (true) {
        const auto c = claim(t, "fast");
        if (c.type != MessageType::Ack || c.fields.count("job_id") == 0 || c.fields.at("job_id").empty()) break;
        CHECK(result(t, "fast", c).type == MessageType::Ack);
    }
    s = t.send(st);
    CHECK_EQ(s.fields.at("state"), std::string("done"));
    CHECK_EQ(s.fields.at("batch_done"), std::string("6"));
    // Measured speeds now drive the weights.
    for (const auto& m : service.pool("xtb")) CHECK_EQ(m.weight_source, std::string("measured"));
    // The roster carries pool and batches.
    WorkerMessage q;
    q.type = MessageType::Clients;
    q.token = kTok;
    q.client_id = "gui";
    const auto roster = t.send(q);
    CHECK(roster.type == MessageType::Ack);  // a large reply still decodes
    CHECK_EQ(decode_pool_reply(roster).size(), 3u);
    CHECK_EQ(decode_batches_reply(roster).front().done, 6);
    // No runner with the engine -> refused; over-long batch -> refused.
    CalcRequest tb = batch_request(4);
    tb.engine = EngineKind::Psi4;
    tb.method = "B3LYP/def2-SVP";
    CHECK(client.submit_divided("batch2", tb, 0).type == MessageType::Rejected);
    CHECK(client.submit_divided("batch3", batch_request(65), 0).type == MessageType::Rejected);
    // Up to 64 species split into chunks of at most 8.
    const auto big = client.submit_divided("batch4", batch_request(40), 0);
    CHECK(big.type == MessageType::Ack);
}

TEST_CASE(pool_cpu_benchmark_scales_with_threads) {
    const double one = cpu_benchmark_score(1);
    CHECK(one > 0.0);
    if (std::thread::hardware_concurrency() >= 4) CHECK(cpu_benchmark_score(4) > 1.5 * one);
}

// ---------- OSP-COMPUTE-08: PySCF pool jobs ----------

TEST_CASE(pool_pyscf_method_vocabulary) {
    auto m = parse_pyscf_worker_method("B3LYP/def2-SVP");
    CHECK(m.has_value());
    CHECK_EQ(m->method, std::string("DFT"));
    CHECK_EQ(m->xc, std::string("b3lyp"));
    CHECK_EQ(m->basis, std::string("def2-svp"));
    m = parse_pyscf_worker_method("pbe0/def2-tzvp/d3bj");
    CHECK(m.has_value() && m->dispersion == "d3bj");
    m = parse_pyscf_worker_method("MP2/cc-pVDZ");
    CHECK(m.has_value() && m->method == "MP2" && m->xc.empty());
    CHECK(parse_pyscf_worker_method("CCSD/6-31G*").has_value());
    CHECK(!parse_pyscf_worker_method("MP2/cc-pVDZ/d3bj"));    // dispersion needs a functional
    CHECK(!parse_pyscf_worker_method("CCSD(T)/cc-pVTZ"));     // not allowlisted
    CHECK(!parse_pyscf_worker_method("B3LYP"));               // basis required
    CHECK(!parse_pyscf_worker_method("B3LYP/my-basis"));
    CHECK(!parse_pyscf_worker_method("0.25*HF + 0.75*PBE, PBE/def2-SVP"));
    CHECK(!parse_pyscf_worker_method("B3LYP/def2-SVP/d4/x"));
    CHECK(worker_method_allowlisted(EngineKind::Pyscf, "HF/sto-3g"));
    CHECK(!worker_method_allowlisted(EngineKind::Pyscf, "gfn2"));
    CHECK(!worker_method_allowlisted(EngineKind::Tblite, "B3LYP/def2-SVP"));
    CalcRequest wire = batch_request(1);
    wire.engine = EngineKind::Pyscf;
    wire.method = "HF/sto-3g";
    const auto back = decode_calc_request(encode_calc_request(wire));
    CHECK(back.has_value() && back->engine == EngineKind::Pyscf && back->method == "HF/sto-3g");
}

TEST_CASE(pool_runner_can_run_engine) {
    // Current runners say what they execute in "jobs".
    CHECK(runner_can_run_engine("jobs=tblite,pyscf;engines=tblite,pyscf,gpu4pyscf", "pyscf"));
    CHECK(!runner_can_run_engine("jobs=tblite;engines=tblite,pyscf", "pyscf"));
    CHECK(!runner_can_run_engine("jobs=pyscf;engines=xtb,pyscf", "xtb"));
    // Older runners (no "jobs") only ever executed xtb and tblite.
    CHECK(!runner_can_run_engine("engines=pyscf,gpu4pyscf", "pyscf"));
    CHECK(runner_can_run_engine("engines=xtb,tblite", "tblite"));
    CHECK(!runner_can_run_engine("engines=pyscf", "tblite"));
    CHECK(runner_can_run_engine("bench=1000", "xtb"));
    CHECK(!runner_can_run_engine("bench=1000", "pyscf"));
}

TEST_CASE(pool_pyscf_batch_goes_only_to_pyscf_runners) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kTok;
    cfg.payload_transfer = true;
    cfg.steal_after = std::chrono::milliseconds(50);
    WorkerService service(cfg, vault);
    LoopbackTransport t(service);
    join(t, "gpu-a", "bench=2000;slots=2;engines=pyscf,gpu4pyscf;jobs=pyscf");
    join(t, "cpu-b", "bench=1000;slots=1;engines=xtb,tblite,pyscf;jobs=xtb,tblite,pyscf");
    join(t, "old-c", "bench=9000;slots=4;engines=xtb,pyscf");   // pre-08 runner
    join(t, "tb-d", "bench=5000;slots=2;engines=tblite;jobs=tblite");
    const auto pool = service.pool("pyscf");
    CHECK_EQ(pool.size(), 2u);
    CHECK_EQ(pool.front().runner_id, std::string("gpu-a"));
    CalcRequest req = batch_request(6);
    req.engine = EngineKind::Pyscf;
    req.method = "B3LYP/def2-SVP";
    WorkerClient client([&t](const WorkerMessage& m) { return t.send(m); }, kTok, "gui");
    const auto r = client.submit_divided("pys1", req, 0);
    CHECK(r.type == MessageType::Ack);
    CHECK_EQ(r.fields.at("plan"), std::string("gpu-a:4, cpu-b:2"));
    // Runners that cannot execute PySCF never take a part, not even by
    // stealing after the grace period.
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    for (const char* id : {"old-c", "tb-d"}) {
        const auto none = claim(t, id);
        CHECK(none.fields.count("job_id") == 1 && none.fields.at("job_id").empty());
    }
    // A capable runner does steal after the grace period.
    const auto own = claim(t, "cpu-b");
    CHECK(own.fields.at("job_id").find("pys1.cpu-b.") == 0);
    CHECK(result(t, "cpu-b", own).type == MessageType::Ack);
    // Speed is measured per engine: the PySCF result does not make cpu-b
    // look measured for tblite.
    const auto tb = service.pool("tblite");
    for (const auto& m : tb)
        if (m.runner_id == "cpu-b") CHECK_EQ(m.weight_source, std::string("benchmark"));
    const auto py = service.pool("pyscf");
    bool measured = false;
    for (const auto& m : py)
        if (m.runner_id == "cpu-b") measured = m.weight_source == "measured";
    CHECK(measured);
    // A tblite batch skips the PySCF-only runner.
    const auto rt = client.submit_divided("tb1", [] {
        CalcRequest q = batch_request(4);
        q.engine = EngineKind::Tblite;
        return q;
    }(), 0);
    CHECK(rt.type == MessageType::Ack);
    CHECK(rt.fields.at("plan").find("gpu-a") == std::string::npos);
}

TEST_CASE(pool_pyscf_job_parameters) {
    CalcRequest req;
    req.engine = EngineKind::Pyscf;
    req.method = "PBE0/def2-TZVP/d3bj";
    req.charge_spin = "0 / singlet";
    req.solvent_model = "CPCM(water)";
    req.species_ids = {"bench-h2o"};
    std::string why;
    auto p = pyscf_params_for_job(req, true, 6, why);
    CHECK(p.has_value());
    CHECK_EQ(p->at("method"), std::string("DFT"));
    CHECK_EQ(p->at("xc"), std::string("pbe0"));
    CHECK_EQ(p->at("basis"), std::string("def2-tzvp"));
    CHECK_EQ(p->at("dispersion"), std::string("d3bj"));
    CHECK_EQ(p->at("solvent_model"), std::string("C-PCM"));
    CHECK_EQ(p->at("device"), std::string("auto"));
    CHECK_EQ(p->at("threads"), std::string("6"));
    // device=auto (the script picks the GPU only for larger jobs) and its
    // threshold are part of the PySCF schema.
    CHECK(complete_params(pyscf_engine_info(), {}).at("gpu_min_basis") == "150");
    CHECK(validate_params(pyscf_engine_info(), *p).empty());
    req.method = "CCSD/cc-pVDZ";
    req.solvent_model = "gas";
    p = pyscf_params_for_job(req, false, 2, why);
    CHECK(p.has_value() && p->at("method") == "CCSD" && p->count("xc") == 0 && p->at("device") == "cpu");
    req.solvent_model = "ALPB(water)";
    CHECK(!pyscf_params_for_job(req, false, 2, why));
    CHECK(why.find("not supported") != std::string::npos);
    req.solvent_model = "gas";
    req.method = "gfn2";
    CHECK(!pyscf_params_for_job(req, false, 2, why));
}

// ---------- OSP-COMPUTE-09: xtbprops structures on the pool ----------

namespace {
std::string water_xyz() {
    return "3\nwater\nO 0.000 0.000 0.117\nH 0.000 0.757 -0.469\nH 0.000 -0.757 -0.469\n";
}
CalcRequest props_request(int n) {
    CalcRequest r;
    r.engine = EngineKind::XtbProps;
    r.method = "gfn2";
    r.charge_spin = "0 / singlet";
    r.solvent_model = "gas";
    r.request_id = "p-req";
    for (int i = 0; i < n; ++i) {
        char id[32];
        std::snprintf(id, sizeof id, "m-%08x", 0xabc000 + i);
        r.species_ids.push_back(id);
        r.structures.push_back(water_xyz());
    }
    return r;
}
}  // namespace

TEST_CASE(pool_xtbprops_xyz_validation) {
    CHECK(validate_worker_xyz(water_xyz()).empty());
    CHECK(!validate_worker_xyz("").empty());
    CHECK(!validate_worker_xyz("2\nx\nO 0 0 0\n").empty());                 // count mismatch
    CHECK(!validate_worker_xyz("1\nx\nU 0 0 0\n").empty());                 // element
    CHECK(!validate_worker_xyz("1\nx\nC 0 0 nan\n").empty());               // not finite
    CHECK(!validate_worker_xyz("1\nx\nC 0 0 5000\n").empty());              // too far
    CHECK(!validate_worker_xyz("1\nx\nC 0 0 0 extra\n").empty());           // extra field
    CHECK(!validate_worker_xyz("1\n$(rm -rf)\nC 0 0 1e400\n").empty());
    CHECK(!validate_worker_xyz("1\nx\x01\nC 0 0 0\n").empty());             // control char
    CHECK(!validate_worker_xyz("999\nx\nC 0 0 0\n").empty());
    CHECK(worker_structure_label_ok("m-0123abcd"));
    CHECK(!worker_structure_label_ok("m-0123ABCD"));
    CHECK(!worker_structure_label_ok("bench-h2o"));
    CHECK(!worker_structure_label_ok("m-12"));
    // Policy: structures only with xtbprops, one per label.
    CalcRequest ok = props_request(2);
    CHECK(validate_worker_calc(ok).empty());
    CalcRequest bad = ok;
    bad.structures.pop_back();
    CHECK(!validate_worker_calc(bad).empty());
    CalcRequest wrong_engine = ok;
    wrong_engine.engine = EngineKind::Xtb;
    CHECK(!validate_worker_calc(wrong_engine).empty());
    CalcRequest smuggle = batch_request(1);
    smuggle.structures = {water_xyz()};
    CHECK(!validate_worker_calc(smuggle).empty());
    // The wire form round-trips with and without structures.
    const auto back = decode_calc_request(encode_calc_request(ok));
    CHECK(back.has_value() && back->structures.size() == 2 && back->structures[1] == water_xyz());
    const auto plain = decode_calc_request(encode_calc_request(batch_request(2)));
    CHECK(plain.has_value() && plain->structures.empty());
}

TEST_CASE(pool_xtbprops_batch_results_and_retention) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kTok;
    cfg.payload_transfer = true;
    cfg.max_jobs = 12;
    cfg.min_retention = std::chrono::milliseconds(0);
    WorkerService service(cfg, vault);
    LoopbackTransport t(service);
    join(t, "props-a", "bench=2000;slots=1;engines=xtb;jobs=xtb,xtbprops");
    join(t, "old-b", "bench=9000;slots=4;engines=xtb");    // no "jobs": never gets xtbprops
    WorkerClient client([&t](const WorkerMessage& m) { return t.send(m); }, kTok, "gui");
    const auto r = client.submit_divided("pb1", props_request(4), 0);
    CHECK(r.type == MessageType::Ack);
    CHECK_EQ(r.fields.at("plan"), std::string("props-a:4"));
    CHECK(claim(t, "old-b").fields.at("job_id").empty());
    // Run every part on props-a with properties attached.
    for (;;) {
        const auto c = claim(t, "props-a");
        if (c.fields.at("job_id").empty()) break;
        const auto req = decode_calc_request(c.fields.at("payload"));
        CHECK(req && req->structures.size() == req->species_ids.size());
        CalcResult res;
        res.request_id = req->request_id;
        res.engine = req->engine;
        res.status = CalcStatus::Completed;
        for (const auto& sp : req->species_ids) {
            CalcEnergy e;
            e.species_id = sp;
            e.energy_kj_per_mol.value = -13300.0;
            e.energy_kj_per_mol.source = "engine:test";
            e.convergence = "scf-converged";
            e.properties = "{\"energy_eh\":-5.07,\"charges\":[-0.56,0.28,0.28]}";
            res.energies.push_back(e);
        }
        WorkerMessage m;
        m.type = MessageType::Result;
        m.token = kTok;
        m.client_id = "props-a";
        m.fields["job_id"] = c.fields.at("job_id");
        m.fields["lease_id"] = c.fields.at("lease_id");
        m.result = res;
        CHECK(t.send(m).type == MessageType::Ack);
    }
    WorkerMessage st;
    st.type = MessageType::Status;
    st.token = kTok;
    st.client_id = "gui";
    st.fields["job_id"] = "pb1";
    const auto s = t.send(st);
    CHECK_EQ(s.fields.at("state"), std::string("done"));
    const std::string first_part = s.fields.at("batch_part_ids").substr(0, s.fields.at("batch_part_ids").find(','));
    st.fields["job_id"] = first_part;
    const auto ps = t.send(st);
    const auto res = decode_calc_result(ps.fields.at("result_codec"));
    CHECK(res.has_value() && !res->energies.empty() &&
          res->energies.front().properties.find("charges") != std::string::npos);
    CHECK_EQ(ps.fields.at("worker"), std::string("props-a"));
    // Retention: finished batches make room once the tracked-job cap is near.
    for (int k = 0; k < 4; ++k) {
        CalcRequest q = batch_request(1);
        CHECK(client.submit_inline("filler-" + std::to_string(k), q, 0).type == MessageType::Ack);
    }
    const auto again = client.submit_divided("pb2", props_request(4), 0);
    CHECK(again.type == MessageType::Ack);
    st.fields["job_id"] = "pb1";
    CHECK(t.send(st).type == MessageType::Rejected);   // forgotten to make room
}

TEST_CASE(pool_xtbprops_output_parser) {
    const std::string out =
        "  molecular dipole:\n"
        "                 x           y           z       tot (Debye)\n"
        "   full:        0.000      -0.000      -0.893       2.270\n"
        "         4        2.0000           -0.4475051             -12.1772 (HOMO)\n"
        "         5                          0.0908286               2.4716 (LUMO)\n"
        "Fukui functions:\n"
        "     #        f(+)     f(-)     f(0)\n"
        "     1O       0.234    0.598    0.416\n"
        "     2H       0.383    0.201    0.292\n"
        "     3H       0.383    0.201    0.292\n"
        "          | TOTAL ENERGY               -5.070369821863 Eh   |\n";
    double e = 0.0;
    std::string why;
    const auto j = parse_xtbprops_output(out, "-0.565\n0.282\n0.282\n", 3, e, why);
    CHECK(j.has_value());
    CHECK(std::fabs(e + 5.070369821863) < 1e-9);
    CHECK(j->find("\"homo_ev\":-12.1772") != std::string::npos);
    CHECK(j->find("\"dipole_d\":2.27") != std::string::npos);
    CHECK(j->find("\"f_minus\":[0.598,0.201,0.201]") != std::string::npos);
    CHECK(!parse_xtbprops_output(out, "-0.565\n", 3, e, why));   // charges missing
    CHECK(!parse_xtbprops_output("no energy here", "1 2 3", 3, e, why));
}

TEST_CASE(pool_failed_parts_retry_elsewhere_and_quarantine) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kTok;
    cfg.payload_transfer = true;
    cfg.steal_after = std::chrono::milliseconds(0);
    cfg.quarantine_failures = 2;
    WorkerService service(cfg, vault);
    LoopbackTransport t(service);
    join(t, "flaky", "bench=9000;slots=1;engines=xtb;jobs=xtb,xtbprops");
    join(t, "solid", "bench=1000;slots=1;engines=xtb;jobs=xtb,xtbprops");
    WorkerClient client([&t](const WorkerMessage& m) { return t.send(m); }, kTok, "gui");
    CHECK(client.submit_divided("rt1", batch_request(2), 0).type == MessageType::Ack);
    auto fail = [&](const std::string& id, const WorkerMessage& c) {
        const auto req = decode_calc_request(c.fields.at("payload"));
        CalcResult res;
        res.request_id = req->request_id;
        res.engine = req->engine;
        res.status = CalcStatus::Failed;
        res.detail = "xtb optimisation failed";
        WorkerMessage m;
        m.type = MessageType::Result;
        m.token = kTok;
        m.client_id = id;
        m.fields["job_id"] = c.fields.at("job_id");
        m.fields["lease_id"] = c.fields.at("lease_id");
        m.result = res;
        return t.send(m);
    };
    // flaky fails a part: it is requeued, not finished, and flaky never gets it again.
    const auto c1 = claim(t, "flaky");
    const std::string part = c1.fields.at("job_id");
    CHECK(!part.empty());
    CHECK(fail("flaky", c1).type == MessageType::Ack);
    WorkerMessage st;
    st.type = MessageType::Status;
    st.token = kTok;
    st.client_id = "gui";
    st.fields["job_id"] = part;
    CHECK_EQ(t.send(st).fields.at("state"), std::string("queued"));
    for (;;) {   // flaky may still take other parts, never the failed one
        const auto c = claim(t, "flaky");
        if (c.fields.at("job_id").empty()) break;
        CHECK(c.fields.at("job_id") != part);
        CHECK(fail("flaky", c).type == MessageType::Ack);
    }
    // After two failures flaky is quarantined for this engine: out of the pool.
    for (const auto& m : service.pool("xtb")) CHECK(m.runner_id != "flaky");
    // solid picks the failed part up and finishes it.
    bool got = false;
    for (;;) {
        const auto c = claim(t, "solid");
        if (c.fields.at("job_id").empty()) break;
        got = got || c.fields.at("job_id") == part;
        CHECK(result(t, "solid", c).type == MessageType::Ack);
    }
    CHECK(got);
    st.fields["job_id"] = "rt1";
    const auto s = t.send(st);
    CHECK_EQ(s.fields.at("state"), std::string("done"));
    CHECK_EQ(s.fields.at("batch_failed"), std::string("0"));
}

TEST_CASE(pool_every_runner_keeps_a_share_and_restart_resets_speed) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kTok;
    cfg.payload_transfer = true;
    WorkerService service(cfg, vault);
    LoopbackTransport t(service);
    join(t, "big", "bench=100000;slots=1;engines=xtb");
    join(t, "tiny", "bench=100;slots=1;engines=xtb");
    WorkerClient client([&t](const WorkerMessage& m) { return t.send(m); }, kTok, "gui");
    // tiny's proportional share of 8 rounds to 0; it still gets one item.
    const auto r = client.submit_divided("floor1", batch_request(8), 0);
    CHECK(r.type == MessageType::Ack);
    CHECK_EQ(r.fields.at("plan"), std::string("big:7, tiny:1"));
    // tiny's item is measured (slowly) ...
    const auto c = claim(t, "tiny");
    CHECK(c.fields.at("job_id").find("floor1.tiny.") == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(result(t, "tiny", c).type == MessageType::Ack);
    auto source = [&](const std::string& id) {
        for (const auto& m : service.pool("xtb"))
            if (m.runner_id == id) return m.weight_source;
        return std::string();
    };
    CHECK_EQ(source("tiny"), std::string("measured"));
    // ... the same heartbeat keeps the measurement ...
    join(t, "tiny", "bench=100;slots=1;engines=xtb");
    CHECK_EQ(source("tiny"), std::string("measured"));
    // ... and a restart with other capabilities starts it afresh.
    join(t, "tiny", "bench=120;slots=2;engines=xtb");
    CHECK_EQ(source("tiny"), std::string("benchmark"));
}

// ---------- OSP-COMPUTE-10: pyscfprops structures on the pool ----------

namespace {
CalcRequest dft_request(const std::string& method, const std::string& solvent) {
    CalcRequest r = props_request(2);
    r.engine = EngineKind::PyscfProps;
    r.method = method;
    r.solvent_model = solvent;
    r.charge_spin = "-1 / singlet";
    return r;
}
}  // namespace

TEST_CASE(pool_pyscfprops_policy) {
    // Methods: HF or DFT with an allowlisted basis, optional d3bj, optional +grad.
    CHECK(validate_worker_calc(dft_request("wB97X-D3BJ/def2-SVPD", "pcm(dmf)")).empty());
    CHECK(validate_worker_calc(dft_request("wB97X-D3BJ/def2-SVP+grad", "gas")).empty());
    CHECK(validate_worker_calc(dft_request("HF/def2-SVP", "PCM(Acetonitrile)")).empty());
    CHECK(!validate_worker_calc(dft_request("MP2/cc-pVDZ", "gas")).empty());       // no post-HF
    CHECK(!validate_worker_calc(dft_request("wB97X-D3BJ/6-31+G*", "gas")).empty());     // basis
    CHECK(!validate_worker_calc(dft_request("wB97X-D3BJ/def2-SVP+grad+grad", "gas")).empty());
    const auto m = parse_pyscfprops_method("wB97X-D3BJ/def2-SVPD+grad");
    CHECK(m.has_value() && m->gradient && m->xc == "wb97x-d3bj" && m->basis == "def2-svpd" &&
          m->dispersion.empty());
    CHECK(!parse_pyscfprops_method("wB97X-D3BJ/def2-SVP")->gradient);
    // Plain wB97X is not offered: it is easily confused with wB97X-D3BJ.
    CHECK(!parse_pyscfprops_method("wB97X/def2-SVP/d3bj"));
    // Solvents: gas or pcm(<listed name>); the xtb-style vocabulary is refused.
    CHECK_EQ(pyscfprops_solvent("pcm(DMSO)").value_or(""), std::string("dmso"));
    CHECK_EQ(pyscfprops_solvent("gas").value_or(""), std::string("gas"));
    CHECK(!pyscfprops_solvent("pcm(octanol)"));
    CHECK(!pyscfprops_solvent("alpb(water)"));
    CHECK(!pyscfprops_solvent("pcm(water"));
    CHECK(!validate_worker_calc(dft_request("wB97X-D3BJ/def2-SVP", "alpb(water)")).empty());
    // pyscfprops is not allowed to use the xtb solvent words, and xtbprops not the PCM ones.
    CalcRequest x = props_request(1);
    x.solvent_model = "pcm(dmf)";
    CHECK(!validate_worker_calc(x).empty());
    // Elements: K, Na, Li and Pd only for pyscfprops.
    const std::string kpd = "2\nion pair\nK 0 0 0\nPd 0 0 2.5\n";
    CHECK(!validate_worker_xyz(kpd).empty());
    CHECK(validate_worker_xyz(kpd, true).empty());
    CalcRequest withk = dft_request("wB97X-D3BJ/def2-SVPD", "pcm(dmf)");
    withk.structures[0] = "2\nKOPh fragment\nK 0 0 0\nO 0 0 2.5\n";
    CHECK(validate_worker_calc(withk).empty());
    CalcRequest xk = props_request(1);
    xk.structures[0] = withk.structures[0];
    CHECK(!validate_worker_calc(xk).empty());
    // Atom limit: 80 for DFT structures.
    std::string big = "81\nbig\n";
    for (int i = 0; i < 81; ++i) big += "H 0 0 " + std::to_string(i) + ".0\n";
    CalcRequest b = dft_request("wB97X-D3BJ/def2-SVP", "gas");
    b.structures[0] = big;
    const auto issues = validate_worker_calc(b);
    CHECK(!issues.empty() && issues.front().message.find("80 atoms") != std::string::npos);
    // Labels as for xtbprops; structures required one per label.
    CalcRequest l = dft_request("wB97X-D3BJ/def2-SVP", "gas");
    l.species_ids[0] = "bench-h2o";
    CHECK(!validate_worker_calc(l).empty());
    l = dft_request("wB97X-D3BJ/def2-SVP", "gas");
    l.structures.pop_back();
    CHECK(!validate_worker_calc(l).empty());
    // Wire codes round-trip.
    CHECK_EQ(std::string(to_string(EngineKind::PyscfProps)), std::string("pyscfprops"));
    const auto dec = decode_calc_request(encode_calc_request(withk));
    CHECK(dec.has_value() && dec->engine == EngineKind::PyscfProps && dec->structures == withk.structures);
}

TEST_CASE(pool_pyscfprops_runner_refusals) {
    GpuPlaces gpu;
    std::atomic<int> failures{0};
    ResearchRunOptions opt;   // no Python, no runner script
    CalcRequest r = dft_request("MP2/cc-pVDZ", "gas");
    CalcResult out = run_pyscfprops(r, opt, false, gpu, failures);
    CHECK(out.status == CalcStatus::EngineUnavailable);
    CHECK(out.detail.find("not an allowlisted pyscfprops method") != std::string::npos);
    r = dft_request("wB97X-D3BJ/def2-SVP", "pcm(octanol)");
    out = run_pyscfprops(r, opt, false, gpu, failures);
    CHECK(out.status == CalcStatus::EngineUnavailable);
    r = dft_request("wB97X-D3BJ/def2-SVP", "gas");
    r.structures[1] = "1\nx\nU 0 0 0\n";
    out = run_pyscfprops(r, opt, false, gpu, failures);
    CHECK(out.status == CalcStatus::EngineUnavailable && out.detail.find("not allowed") != std::string::npos);
    // A valid request on a runner without the PySCF script fails cleanly.
    r = dft_request("wB97X-D3BJ/def2-SVP", "gas");
    out = run_pyscfprops(r, opt, false, gpu, failures);
    CHECK(out.status == CalcStatus::Failed && out.energies.empty());
    // The combined engine run refuses pyscfprops when PySCF is not installed.
    const EngineRun run = make_pyscf_engine_run(opt, false);
    CHECK(run(r).status == CalcStatus::EngineUnavailable);
}

TEST_CASE(pool_gpu_places_limit_concurrent_jobs) {
    GpuPlaces g(2);
    CHECK(g.try_lock());
    CHECK(g.try_lock());
    CHECK(!g.try_lock());
    g.unlock();
    CHECK(g.try_lock());
    CHECK(GpuPlaces::default_places() >= 1);
}
