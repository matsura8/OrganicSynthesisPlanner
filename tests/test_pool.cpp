// Organic Synthesis Planner - OSP-COMPUTE-07 runner pool: largest-remainder
// division, weights from benchmarks and measured speed, divided batches
// assigned per runner and engine, claim order with work stealing, batch
// status, and the CPU benchmark.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <numeric>
#include <string>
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
