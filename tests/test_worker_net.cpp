// Organic Synthesis Planner - OSP-COMPUTE-02 hermetic localhost acceptance
// checks: opt-in TCP coordinator/worker, typed jobs, verified results,
// authenticated bounded transport, resource limits, cancellation,
// lease/retry and privacy defaults. The worker only runs allowlisted
// calculations through the reviewed adapter seam.
//
// Hermetic by construction: every test binds 127.0.0.1 with an ephemeral
// port, connects only to 127.0.0.1, uses short timeouts and synthetic
// low-risk educational payloads (bench-h2o, demo-mol-*). No external
// network, no engines spawned, no credentials committed.
//
// NOTE: the worker protocol spells the detail field "Detail" (capital D)
// and the reason field "reason" (lowercase); every assertion below uses
// that exact contract.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "core/osp/worker.hpp"
#include "core/osp/worker_net.hpp"

using namespace osp;

namespace {

constexpr const char* kToken = "net-test-token";

CalcRequest allowlisted_request(std::string id) {
    CalcRequest r;
    r.request_id = std::move(id);
    r.engine = EngineKind::Xtb;
    r.method = "gfn2";
    r.charge_spin = "0 / singlet";
    r.solvent_model = "gas";
    r.species_ids = {"bench-h2o"};
    return r;
}

CalcResult good_result(const CalcRequest& r) {
    CalcResult res;
    res.request_id = r.request_id;
    res.engine = r.engine;
    res.status = CalcStatus::Completed;
    res.engine_version = "canned-net-1.0";
    CalcEnergy e;
    e.species_id = r.species_ids[0];
    e.energy_kj_per_mol = TriValue<double>{-42.0, "test:canned-net"};
    e.convergence = "scf-converged";
    res.energies.push_back(e);
    return res;
}

EngineRun canned_run() {
    return [](const CalcRequest& q) -> CalcResult {
        CalcResult r;
        r.request_id = q.request_id;
        r.engine = q.engine;
        r.status = CalcStatus::Completed;
        r.engine_version = "canned-net-1.0";
        CalcEnergy e;
        e.species_id = q.species_ids.empty() ? "bench-h2o" : q.species_ids[0];
        e.energy_kj_per_mol = TriValue<double>{-42.0, "test:canned-net"};
        e.convergence = "scf-converged";
        r.energies.push_back(e);
        return r;
    };
}

// Read the capital-D "Detail" field, failing loudly when absent. Centralises
// the protocol's exact field spelling in one place.
std::string require_detail(const WorkerMessage& m) {
    auto it = m.fields.find("Detail");
    CHECK(it != m.fields.end());
    return it->second;
}

// One hermetic coordinator + TCP transports + typed clients. Binds
// 127.0.0.1:0 on construction, stops on destruction. Fails the test
// explicitly if the loopback bind fails (never silently skipped).
struct NetHarness {
    PayloadVault vault;
    WorkerService service;
    WorkerTcpServer server;
    std::unique_ptr<WorkerTcpTransport> transport;
    std::unique_ptr<WorkerTcpTransport> worker_transport;
    std::unique_ptr<WorkerClient> client;
    std::unique_ptr<WorkerClient> worker_side;

    explicit NetHarness(std::chrono::milliseconds lease =
                            std::chrono::milliseconds(25))
        : service(make_cfg(lease), vault), server(service) {
        CHECK(server.start());
        CHECK(server.running());
        CHECK(server.port() > 0);
        WorkerTcpTransport::Config tc;
        tc.host = "127.0.0.1";
        tc.port = server.port();
        transport = std::make_unique<WorkerTcpTransport>(tc);
        worker_transport = std::make_unique<WorkerTcpTransport>(tc);
        client = std::make_unique<WorkerClient>(
            [this](const WorkerMessage& m) { return transport->send(m); },
            kToken, "planner");
        worker_side = std::make_unique<WorkerClient>(
            [this](const WorkerMessage& m) {
                return worker_transport->send(m);
            },
            kToken, "worker-1");
    }

    ~NetHarness() { server.stop(); }

    static WorkerService::Config make_cfg(std::chrono::milliseconds lease) {
        WorkerService::Config c;
        c.auth_token = kToken;
        c.lease_duration = lease;
        c.workers = 2;
        return c;
    }

    WorkerAgent make_agent() {
        return WorkerAgent(
            [this](const WorkerMessage& m) {
                return worker_transport->send(m);
            },
            kToken, "worker-1", vault, canned_run());
    }
};

}  // namespace

TEST_CASE(worker_net_localhost_round_trip_submit_claim_result_status) {
    NetHarness h;
    CHECK(h.client->hello());
    auto req = allowlisted_request("net-roundtrip");
    const std::string ref = h.vault.put("net-roundtrip", req);
    // Privacy: the submit wire carries the ref only, never the payload.
    WorkerMessage probe;
    probe.type = MessageType::Submit;
    probe.token = kToken;
    probe.client_id = "planner";
    probe.fields["job_id"] = "net-roundtrip";
    probe.fields["payload_ref"] = ref;
    probe.fields["deadline_ms"] = "0";
    const std::string wire = encode_message(probe);
    CHECK(wire.find("bench-h2o") == std::string::npos);
    CHECK(wire.find("gfn2") == std::string::npos);

    CHECK(h.client->submit("net-roundtrip", ref, 0).type == MessageType::Ack);
    auto cl = h.worker_side->claim();
    CHECK(cl.type == MessageType::Ack);
    CHECK_EQ(cl.fields["job_id"], std::string("net-roundtrip"));
    CHECK_EQ(cl.fields["payload_ref"], ref);
    CHECK(!cl.fields["lease_id"].empty());
    auto res = h.worker_side->submit_result("net-roundtrip",
                                            cl.fields["lease_id"],
                                            good_result(req));
    CHECK(res.type == MessageType::Ack);
    auto st = h.client->status("net-roundtrip");
    CHECK(st.type == MessageType::Ack);
    CHECK_EQ(st.fields["state"], std::string("done"));
    CHECK_EQ(st.fields["result_status"], std::string("completed"));
}

TEST_CASE(worker_net_auth_rejected_and_never_echoed) {
    NetHarness h;
    WorkerTcpTransport::Config tc;
    tc.host = "127.0.0.1";
    tc.port = h.server.port();
    WorkerTcpTransport raw(tc);
    WorkerClient wrong(
        [&raw](const WorkerMessage& m) { return raw.send(m); },
        "wrong-token", "planner");
    CHECK(!wrong.hello());
    WorkerMessage r = wrong.transact_for_test(
        wrong.base_for_test(MessageType::Hello));
    CHECK(r.type == MessageType::Rejected);
    CHECK_EQ(r.fields["reason"], std::string("unauthorised"));
    CHECK(r.token.empty());
    auto sub = wrong.submit("net-nope", "pay-nope", 0);
    CHECK(sub.type == MessageType::Rejected);
    CHECK_EQ(sub.fields["reason"], std::string("unauthorised"));
}

TEST_CASE(worker_net_bounds_reject_oversize_line) {
    NetHarness h;
    CHECK(h.client->hello());
    // A line over the message bound (1 MiB since OSP-COMPUTE-09): rejected,
    // never truncated.
    const std::string big(kWorkerMaxMessageBytes + 6u * 1024u, 'A');
    const std::string reply = h.transport->send_line(big);
    CHECK(!reply.empty());
    auto decoded = decode_message(reply);
    CHECK(decoded.has_value());
    if (!decoded) return;
    CHECK(decoded->type == MessageType::Rejected);
    CHECK_EQ(decoded->fields["reason"], std::string("resource-exhausted"));
    // The server stays healthy after the oversize attempt.
    CHECK(h.client->hello());
    auto req = allowlisted_request("net-after-bounds");
    const std::string ref = h.vault.put("net-after-bounds", req);
    CHECK(h.client->submit("net-after-bounds", ref, 0).type ==
          MessageType::Ack);
}

TEST_CASE(worker_net_allowlist_denies_non_allowlisted_calc) {
    NetHarness h;
    CHECK(h.client->hello());
    // RDKit is a structure codec, not a compute engine: denied.
    CalcRequest bad;
    bad.request_id = "net-denied";
    bad.engine = EngineKind::Rdkit;
    bad.method = "gfn2";
    bad.charge_spin = "0 / singlet";
    bad.solvent_model = "gas";
    bad.species_ids = {"bench-h2o"};
    CHECK(!validate_worker_calc(bad).empty());
    const std::string ref = h.vault.put("net-denied", bad);
    CHECK(h.client->submit("net-denied", ref, 0).type == MessageType::Ack);
    // Targeted claim names the denial explicitly.
    WorkerMessage tc;
    tc.type = MessageType::Claim;
    tc.token = kToken;
    tc.client_id = "worker-1";
    tc.fields["job_id"] = "net-denied";
    auto denied = h.worker_transport->send(tc);
    CHECK(denied.type == MessageType::Rejected);
    CHECK_EQ(denied.fields["reason"], std::string("policy-denied"));
    // Status keeps the denial visible; the job is never leased.
    auto st = h.client->status("net-denied");
    CHECK(st.type == MessageType::Ack);
    CHECK_EQ(st.fields["state"], std::string("queued"));
    CHECK(require_detail(st).find("policy-denied") != std::string::npos);
    // The worker agent refuses to execute it through any adapter.
    WorkerAgent agent = h.make_agent();
    auto out = agent.poll_once();
    CHECK(out.had_work);
    CHECK(!out.executed);
    CHECK(!out.result_accepted);
}

TEST_CASE(worker_net_untargeted_claim_skips_denied_jobs) {
    NetHarness h;
    CHECK(h.client->hello());
    // Denied job sorts first in map order; the untargeted claim must skip
    // it and lease the allowlisted job instead of head-of-line blocking.
    CalcRequest bad = allowlisted_request("net-skip-req");
    bad.engine = EngineKind::Rdkit;
    bad.request_id = "net-skip-req";
    const std::string bad_ref = h.vault.put("net-skip-denied", bad);
    auto good = allowlisted_request("net-skip-ok-req");
    const std::string good_ref = h.vault.put("net-skip-ok", good);
    CHECK(h.client->submit("aaa-denied", bad_ref, 0).type ==
          MessageType::Ack);
    CHECK(h.client->submit("zzz-ok", good_ref, 0).type == MessageType::Ack);
    auto cl = h.worker_side->claim();
    CHECK(cl.type == MessageType::Ack);
    CHECK_EQ(cl.fields["job_id"], std::string("zzz-ok"));
    auto st = h.client->status("aaa-denied");
    CHECK_EQ(st.fields["state"], std::string("queued"));
    CHECK(require_detail(st).find("policy-denied") != std::string::npos);
}

TEST_CASE(worker_net_worker_agent_executes_allowlisted_via_reviewed_adapter) {
    NetHarness h;
    CHECK(h.client->hello());
    auto req = allowlisted_request("net-agent-1");
    const std::string ref = h.vault.put("net-agent-1", req);
    CHECK(h.client->submit("net-agent-1", ref, 0).type == MessageType::Ack);
    WorkerAgent agent = h.make_agent();
    auto out = agent.poll_once();
    CHECK(out.had_work);
    CHECK(out.executed);
    CHECK(out.result_accepted);
    CHECK_EQ(out.job_id, std::string("net-agent-1"));
    auto st = h.client->status("net-agent-1");
    CHECK_EQ(st.fields["state"], std::string("done"));
    CHECK_EQ(st.fields["result_status"], std::string("completed"));
    // No work left: the next poll reports empty without executing.
    auto idle = agent.poll_once();
    CHECK(!idle.had_work);
    CHECK(!idle.executed);
}

TEST_CASE(worker_net_run_until_empty_drains_a_batch) {
    NetHarness h;
    CHECK(h.client->hello());
    for (int i = 0; i < 3; ++i) {
        const std::string id = "net-batch-" + std::to_string(i);
        auto req = allowlisted_request(id + "-req");
        const std::string ref = h.vault.put(id, req);
        CHECK(h.client->submit(id, ref, 0).type == MessageType::Ack);
    }
    WorkerAgent agent = h.make_agent();
    auto outcomes = agent.run_until_empty(10);
    int done = 0;
    for (const auto& o : outcomes) {
        if (o.result_accepted) ++done;
    }
    CHECK_EQ(done, 3);
    for (int i = 0; i < 3; ++i) {
        auto st = h.client->status("net-batch-" + std::to_string(i));
        CHECK_EQ(st.fields["state"], std::string("done"));
    }
}

TEST_CASE(worker_net_lease_expiry_and_retry_over_tcp) {
    NetHarness h(std::chrono::milliseconds(25));
    CHECK(h.client->hello());
    auto req = allowlisted_request("net-lease-req");
    const std::string ref = h.vault.put("net-lease", req);
    CHECK(h.client->submit("net-lease", ref, 0).type == MessageType::Ack);
    auto cl = h.worker_side->claim();
    CHECK(cl.type == MessageType::Ack);
    const std::string lease = cl.fields["lease_id"];
    CHECK(!lease.empty());
    auto rn = h.worker_side->renew("net-lease", lease);
    CHECK(rn.type == MessageType::Ack);
    auto rn2 = h.worker_side->renew("net-lease", "lsn-fake");
    CHECK(rn2.type == MessageType::Rejected);
    CHECK_EQ(rn2.fields["reason"], std::string("lease-mismatch"));

    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    auto st = h.client->status("net-lease");
    CHECK(st.type == MessageType::Ack);
    CHECK_EQ(st.fields["state"], std::string("queued"));
    CHECK(require_detail(st).find("lease expired") != std::string::npos);
    auto stale =
        h.worker_side->submit_result("net-lease", lease, good_result(req));
    CHECK(stale.type == MessageType::Rejected);
    CHECK_EQ(stale.fields["reason"], std::string("lease-expired"));
    auto cl2 = h.worker_side->claim();
    CHECK(cl2.type == MessageType::Ack);
    CHECK_EQ(cl2.fields["claim_count"], std::string("2"));
    auto res = h.worker_side->submit_result("net-lease",
                                            cl2.fields["lease_id"],
                                            good_result(req));
    CHECK(res.type == MessageType::Ack);
}

TEST_CASE(worker_net_cancellation_over_tcp) {
    NetHarness h;
    CHECK(h.client->hello());
    auto req = allowlisted_request("net-cancel-req");
    const std::string ref = h.vault.put("net-cancel", req);
    CHECK(h.client->submit("net-cancel", ref, 0).type == MessageType::Ack);
    CHECK(h.client->cancel("net-cancel").type == MessageType::Ack);
    auto st = h.client->status("net-cancel");
    CHECK_EQ(st.fields["state"], std::string("cancelled"));
    auto late =
        h.worker_side->submit_result("net-cancel", "lsn-x", good_result(req));
    CHECK(late.type == MessageType::Rejected);
    auto cl = h.worker_side->claim();
    CHECK(cl.type == MessageType::Ack);
    CHECK_EQ(cl.fields["job_id"], std::string(""));
    auto st2 = h.client->status("no-such-job");
    CHECK(st2.type == MessageType::Rejected);
    CHECK_EQ(st2.fields["reason"], std::string("unknown-job"));
}

TEST_CASE(worker_net_per_job_deadline_over_tcp) {
    NetHarness h;
    CHECK(h.client->hello());
    auto req = allowlisted_request("net-deadline-req");
    const std::string ref = h.vault.put("net-deadline", req);
    CHECK(h.client->submit("net-deadline", ref, 20).type ==
          MessageType::Ack);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    auto st = h.client->status("net-deadline");
    CHECK(st.type == MessageType::Ack);
    CHECK_EQ(st.fields["state"], std::string("expired"));
    CHECK(require_detail(st).find("deadline") != std::string::npos);
}

TEST_CASE(worker_net_resource_limits_max_jobs_and_deadline) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kToken;
    cfg.lease_duration = std::chrono::milliseconds(25);
    cfg.workers = 1;
    cfg.max_jobs = 2;
    WorkerService service(cfg, vault);
    WorkerTcpServer server(service);
    CHECK(server.start());
    WorkerTcpTransport::Config tc;
    tc.host = "127.0.0.1";
    tc.port = server.port();
    WorkerTcpTransport transport(tc);
    WorkerClient client(
        [&transport](const WorkerMessage& m) { return transport.send(m); },
        kToken, "planner");
    CHECK(client.hello());
    for (int i = 0; i < 2; ++i) {
        const std::string id = "net-cap-" + std::to_string(i);
        auto req = allowlisted_request(id + "-req");
        const std::string ref = vault.put(id, req);
        CHECK(client.submit(id, ref, 0).type == MessageType::Ack);
    }
    auto req3 = allowlisted_request("net-cap-2-req");
    const std::string ref3 = vault.put("net-cap-2", req3);
    auto over = client.submit("net-cap-2", ref3, 0);
    CHECK(over.type == MessageType::Rejected);
    CHECK_EQ(over.fields["reason"], std::string("resource-exhausted"));
    // A 25 h deadline exceeds the 24 h resource limit.
    auto dl = client.submit("net-cap-dl", ref3, 90000000LL);
    CHECK(dl.type == MessageType::Rejected);
    // Separator-hostile job ids are malformed, never stored.
    auto badid = client.submit("job|1", ref3, 0);
    CHECK(badid.type == MessageType::Rejected);
    CHECK_EQ(badid.fields["reason"], std::string("malformed-message"));
    server.stop();
}

TEST_CASE(worker_net_localhost_only_rejects_remote_host) {
    NetHarness h;
    for (const std::string host : {"8.8.8.8", "0.0.0.0", "example.com"}) {
        WorkerTcpTransport::Config tc;
        tc.host = host;
        tc.port = h.server.port();
        WorkerTcpTransport remote(tc);
        WorkerClient client(
            [&remote](const WorkerMessage& m) { return remote.send(m); },
            kToken, "planner");
        WorkerMessage r = client.transact_for_test(
            client.base_for_test(MessageType::Hello));
        CHECK(r.type == MessageType::Rejected);
        CHECK(require_detail(r).find("localhost-only") != std::string::npos);
    }
    // The coordinator is unaffected by the refused hosts.
    CHECK(h.client->hello());
}

TEST_CASE(worker_net_server_binds_loopback_only_and_reports_port) {
    NetHarness h;
    CHECK_EQ(h.server.address(), std::string("127.0.0.1"));
    CHECK(h.server.port() > 0);
    CHECK(h.server.port() <= 65535);
    CHECK(h.server.running());
    CHECK(h.server.last_error().empty());
    CHECK(std::string(worker_net_provenance()).find("localhost-only") !=
          std::string::npos);
    CHECK(std::string(worker_agent_provenance()).find("allowlist") !=
          std::string::npos);
    CHECK(std::string(worker_policy_provenance()).find("tblite") !=
          std::string::npos);
    CHECK(std::string(worker_bounds_provenance()).find("64 KiB") !=
          std::string::npos);
}

TEST_CASE(worker_net_allowlist_unit_checks) {
    // Happy paths per engine.
    CHECK(validate_worker_calc(allowlisted_request("ok-1")).empty());
    CalcRequest tbl = allowlisted_request("ok-tbl");
    tbl.engine = EngineKind::Tblite;
    CHECK(validate_worker_calc(tbl).empty());
    CalcRequest cp2k = allowlisted_request("ok-cp2k");
    cp2k.engine = EngineKind::Cp2k;
    cp2k.method = "B3LYP/def2-SVP/none";
    CHECK(validate_worker_calc(cp2k).empty());
    CalcRequest psi4 = allowlisted_request("ok-psi4");
    psi4.engine = EngineKind::Psi4;
    psi4.method = "scf/sto-3g/gas";
    psi4.solvent_model = "gas";
    CHECK(validate_worker_calc(psi4).empty());

    // Denied: engine, method, solvent, charge/spin, species, request id.
    CalcRequest rdkit = allowlisted_request("bad-engine");
    rdkit.engine = EngineKind::Rdkit;
    CHECK(!validate_worker_calc(rdkit).empty());
    CalcRequest method = allowlisted_request("bad-method");
    method.method = "ccsd(t)-f12";
    CHECK(!validate_worker_calc(method).empty());
    CalcRequest solvent = allowlisted_request("bad-solvent");
    solvent.solvent_model = "benzene";
    CHECK(!validate_worker_calc(solvent).empty());
    CalcRequest cs = allowlisted_request("bad-cs");
    cs.charge_spin = "yield-derived estimate";
    CHECK(!validate_worker_calc(cs).empty());
    CalcRequest sp = allowlisted_request("bad-sp");
    sp.species_ids = {"mol-target"};
    CHECK(!validate_worker_calc(sp).empty());
    CalcRequest empty_sp = allowlisted_request("bad-empty-sp");
    empty_sp.species_ids.clear();
    CHECK(!validate_worker_calc(empty_sp).empty());
    CalcRequest rid = allowlisted_request("bad|id");
    CHECK(!validate_worker_calc(rid).empty());

    // Boundary vocabulary checks.
    CHECK(worker_method_allowlisted(EngineKind::Cp2k, "PBE"));
    CHECK(worker_method_allowlisted(EngineKind::Cp2k,
                                    "PBE/DZVP-MOLOPT-SR-GTH/grimme-d4"));
    CHECK(!worker_method_allowlisted(EngineKind::Cp2k, "HF/def2-SVP"));
    CHECK(worker_method_allowlisted(EngineKind::Psi4, "mp2/cc-pvdz"));
    CHECK(!worker_method_allowlisted(EngineKind::Psi4, "ccsd(t)/sto-3g"));
    CHECK(!worker_method_allowlisted(EngineKind::Rdkit, "gfn2"));
    CHECK(worker_charge_spin_allowlisted("1 / doublet"));
    CHECK(worker_charge_spin_allowlisted("-1 / singlet"));
    CHECK(!worker_charge_spin_allowlisted("6 / singlet"));
    CHECK(!worker_charge_spin_allowlisted("0 / sextet"));
    CHECK(worker_species_allowlisted("demo-mol-a"));
    CHECK(worker_species_allowlisted("bench-h2o"));
    CHECK(worker_species_allowlisted("bench-ch4"));
    CHECK(!worker_species_allowlisted("mol-sm-a"));
    CHECK(!worker_species_allowlisted("bench-H2O"));
    CHECK(worker_request_id_wellformed("bench-xtb-h2o-gfn2-v1"));
    CHECK(!worker_request_id_wellformed(""));
    CHECK(!worker_request_id_wellformed("has space"));
    CHECK(worker_engine_allowlisted(EngineKind::Psi4));
    CHECK(!worker_engine_allowlisted(EngineKind::Rdkit));
    CHECK(worker_engine_allowlisted(EngineKind::Pyscf));
    CHECK(worker_engine_allowlisted(EngineKind::XtbProps));
    CHECK_EQ(worker_allowlisted_engines().size(), 7u);
}

TEST_CASE(worker_net_detail_field_dual_spelling_compat) {
    // OSP-COMPUTE-02 repair: the coordinator emits both "Detail"
    // (capital D, this suite's contract) and "detail" (lowercase, the
    // OSP-BUILD-05 loopback contract) with the same value, so both
    // suites pass against the shared WorkerService.
    NetHarness h;
    CHECK(h.client->hello());
    auto req = allowlisted_request("net-compat-req");
    const std::string ref = h.vault.put("net-compat", req);
    CHECK(h.client->submit("net-compat", ref, 0).type == MessageType::Ack);
    auto st = h.client->status("net-compat");
    CHECK(st.type == MessageType::Ack);
    auto it_cap = st.fields.find("Detail");
    auto it_low = st.fields.find("detail");
    CHECK(it_cap != st.fields.end());
    CHECK(it_low != st.fields.end());
    if (it_cap != st.fields.end() && it_low != st.fields.end())
        CHECK_EQ(it_cap->second, it_low->second);
    auto unknown = h.client->status("no-such-job-compat");
    CHECK(unknown.type == MessageType::Rejected);
    auto r_cap = unknown.fields.find("Detail");
    auto r_low = unknown.fields.find("detail");
    CHECK(r_cap != unknown.fields.end());
    CHECK(r_low != unknown.fields.end());
    if (r_cap != unknown.fields.end() && r_low != unknown.fields.end())
        CHECK_EQ(r_cap->second, r_low->second);
}

// ---------- OSP-UI-01: connected-client roster ----------

TEST_CASE(worker_net_clients_roster_lists_identities_roles_and_peers) {
    NetHarness h;
    // A standby worker heartbeat, a planner submission and a GUI monitor.
    WorkerMessage beat = h.worker_side->base_for_test(MessageType::Hello);
    beat.fields["role"] = "worker";
    CHECK(h.worker_side->transact_for_test(beat).type == MessageType::Ack);
    const std::string ref = h.vault.put("roster-job", allowlisted_request("roster-job"));
    CHECK(h.client->submit("roster-job", ref, 0).type == MessageType::Ack);

    WorkerClient monitor(
        [&h](const WorkerMessage& m) { return h.transport->send(m); }, kToken,
        "gui-monitor");
    const WorkerMessage reply =
        monitor.transact_for_test(monitor.base_for_test(MessageType::Clients));
    CHECK(reply.type == MessageType::Ack);
    const auto roster = decode_clients_reply(reply);
    CHECK(roster.has_value());
    CHECK_EQ(roster->size(), 3u);
    bool saw_worker = false, saw_client = false, saw_monitor = false;
    for (const auto& c : *roster) {
        CHECK_EQ(c.peer, std::string("127.0.0.1"));
        if (c.client_id == "worker-1") saw_worker = c.role == "worker";
        if (c.client_id == "planner") saw_client = c.role == "client";
        if (c.client_id == "gui-monitor") saw_monitor = c.role == "monitor";
    }
    CHECK(saw_worker);
    CHECK(saw_client);
    CHECK(saw_monitor);
    // Workers sort first; the in-process view matches the wire view.
    CHECK_EQ(roster->front().role, std::string("worker"));
    CHECK_EQ(h.service.connected_clients().size(), 3u);
}

TEST_CASE(worker_net_clients_peer_field_cannot_be_spoofed) {
    NetHarness h;
    WorkerMessage hello = h.client->base_for_test(MessageType::Hello);
    hello.fields[std::string(kWorkerPeerField)] = "10.9.9.9";
    CHECK(h.client->transact_for_test(hello).type == MessageType::Ack);
    const auto roster = h.service.connected_clients();
    CHECK_EQ(roster.size(), 1u);
    CHECK_EQ(roster.front().peer, std::string("127.0.0.1"));
}

TEST_CASE(worker_net_clients_unauthorised_not_listed_and_lease_counted) {
    NetHarness h(std::chrono::milliseconds(5000));
    WorkerTcpTransport::Config tc;
    tc.host = "127.0.0.1";
    tc.port = h.server.port();
    WorkerTcpTransport t(tc);
    WorkerClient intruder([&t](const WorkerMessage& m) { return t.send(m); },
                          "wrong-token", "intruder");
    CHECK(!intruder.hello());
    const std::string ref = h.vault.put("lease-job", allowlisted_request("lease-job"));
    CHECK(h.client->submit("lease-job", ref, 0).type == MessageType::Ack);
    CHECK(h.worker_side->claim().type == MessageType::Ack);
    const auto roster = h.service.connected_clients();
    bool intruder_listed = false;
    std::uint64_t worker_leases = 0;
    for (const auto& c : roster) {
        if (c.client_id == "intruder") intruder_listed = true;
        if (c.client_id == "worker-1") worker_leases = c.active_leases;
    }
    CHECK(!intruder_listed);
    CHECK_EQ(worker_leases, 1u);
}

TEST_CASE(worker_net_remote_mode_is_opt_in) {
    NetHarness h;
    CHECK(!h.server.remote_enabled());  // default bind stays loopback
    // allow_remote keeps localhost working (same coordinator).
    WorkerTcpTransport::Config tc;
    tc.host = "localhost";
    tc.port = h.server.port();
    tc.allow_remote = true;
    WorkerTcpTransport t(tc);
    WorkerClient c([&t](const WorkerMessage& m) { return t.send(m); }, kToken,
                   "remote-capable");
    CHECK(c.hello());
    // An invalid bind address is refused without binding.
    PayloadVault v;
    WorkerService::Config sc;
    sc.auth_token = kToken;
    WorkerService s(sc, v);
    WorkerTcpServer::Config bad;
    bad.bind_address = "not-an-ip";
    WorkerTcpServer srv(s, bad);
    CHECK(!srv.start());
    CHECK(srv.last_error().find("not an IPv4") != std::string::npos);
}

TEST_CASE(worker_clients_reply_decoder_rejects_malformed_rosters) {
    WorkerMessage m;
    m.type = MessageType::Ack;
    CHECK(!decode_clients_reply(m).has_value());  // no count
    m.fields["count"] = "1";
    CHECK(!decode_clients_reply(m).has_value());  // missing entry
    m.fields["client.0"] = "only\ttwo";
    CHECK(!decode_clients_reply(m).has_value());  // wrong arity
    m.fields["client.0"] = "w1\t10.0.0.5\tworker\t3\t9\t1\t2";
    const auto r = decode_clients_reply(m);
    CHECK(r.has_value());
    CHECK_EQ(r->front().peer, std::string("10.0.0.5"));
    CHECK_EQ(r->front().results_submitted, 2u);
    m.type = MessageType::Rejected;
    CHECK(!decode_clients_reply(m).has_value());
}

// ---------- OSP-UI-02: payload transfer ----------

TEST_CASE(worker_payload_codec_round_trips_and_rejects_junk) {
    CalcRequest r = allowlisted_request("codec-1");
    r.species_ids = {"bench-h2o", "demo-mol-a"};
    const auto back = decode_calc_request(encode_calc_request(r));
    CHECK(back.has_value());
    CHECK_EQ(back->request_id, r.request_id);
    CHECK_EQ(back->method, r.method);
    CHECK(back->engine == r.engine);
    CHECK_EQ(back->species_ids.size(), 2u);
    CHECK(!decode_calc_request("").has_value());
    CHECK(!decode_calc_request("xtb;;;").has_value());
    CHECK(!decode_calc_request("nope;a;b;c;d;e").has_value());
    CHECK(!decode_calc_request(std::string(5000, 'a')).has_value());
}

TEST_CASE(worker_payload_transfer_off_by_default) {
    NetHarness h;  // default config: payload_transfer = false
    const auto r = h.client->submit_inline("inline-off", allowlisted_request("inline-off"), 0);
    CHECK(r.type == MessageType::Rejected);
    CHECK(require_detail(r).find("payload transfer is disabled") != std::string::npos);
    // A vault-backed job never ships its payload with the claim.
    const std::string ref = h.vault.put("vault-job", allowlisted_request("vault-job"));
    CHECK(h.client->submit("vault-job", ref, 0).type == MessageType::Ack);
    const auto claim = h.worker_side->claim();
    CHECK(claim.type == MessageType::Ack);
    CHECK(claim.fields.count("payload") == 0);
}

TEST_CASE(worker_payload_transfer_lets_remote_worker_run_job) {
    PayloadVault coordinator_vault;
    WorkerService::Config cfg;
    cfg.auth_token = kToken;
    cfg.payload_transfer = true;
    WorkerService service(cfg, coordinator_vault);
    WorkerTcpServer server(service);
    CHECK(server.start());
    WorkerTcpTransport::Config tc;
    tc.host = "127.0.0.1";
    tc.port = server.port();
    WorkerTcpTransport t(tc);
    auto send = [&t](const WorkerMessage& m) { return t.send(m); };
    WorkerClient submitter(send, kToken, "submitter");

    // Inline submit: allowlisted request stored by the coordinator.
    CHECK(submitter.submit_inline("remote-1", allowlisted_request("remote-1-req"), 0).type ==
          MessageType::Ack);
    // Non-allowlisted inline payloads are refused before storage.
    CalcRequest denied = allowlisted_request("denied-req");
    denied.species_ids = {"not-allowed-species"};
    CHECK(submitter.submit_inline("denied-1", denied, 0).type == MessageType::Rejected);

    // A worker with an EMPTY local vault runs the job from the shipped payload.
    PayloadVault worker_vault;
    WorkerAgent agent(send, kToken, "remote-host-1", worker_vault, make_synthetic_engine_run());
    const auto out = agent.poll_once();
    CHECK(out.had_work);
    CHECK(out.executed);
    CHECK(out.result_accepted);
    CHECK(out.detail.find("payload transferred") != std::string::npos);

    const auto st = submitter.status("remote-1");
    CHECK(st.type == MessageType::Ack);
    CHECK_EQ(st.fields.at("state"), std::string("done"));

    // The roster's job overview names the worker and the synthetic result.
    WorkerClient monitor(send, kToken, "monitor");
    const auto jobs = decode_jobs_reply(
        monitor.transact_for_test(monitor.base_for_test(MessageType::Clients)));
    CHECK_EQ(jobs.size(), 1u);
    CHECK_EQ(jobs.front().state, std::string("done"));
    CHECK_EQ(jobs.front().worker_id, std::string("remote-host-1"));
    CHECK(jobs.front().result_text.find("kJ/mol") != std::string::npos);
    server.stop();
}

TEST_CASE(worker_synthetic_runner_is_deterministic_and_labelled) {
    const EngineRun run = make_synthetic_engine_run();
    const CalcResult a = run(allowlisted_request("det-1"));
    const CalcResult b = run(allowlisted_request("det-1"));
    CHECK(a.status == CalcStatus::Completed);
    CHECK_EQ(a.energies.size(), 1u);
    CHECK(*a.energies[0].energy_kj_per_mol.value == *b.energies[0].energy_kj_per_mol.value);
    CHECK(a.energies[0].energy_kj_per_mol.source.find("synthetic") != std::string::npos);
}

TEST_CASE(worker_status_reports_result_energies_and_detail) {
    PayloadVault v;
    WorkerService::Config cfg;
    cfg.auth_token = kToken;
    cfg.payload_transfer = true;
    WorkerService service(cfg, v);
    LoopbackTransport t(service);
    WorkerClient client(t, kToken, "planner");
    CHECK(client.submit_inline("st-1", allowlisted_request("st-1-req"), 0).type ==
          MessageType::Ack);
    PayloadVault wv;
    WorkerAgent agent([&t](const WorkerMessage& m) { return t.send(m); }, kToken, "w",
                      wv, make_synthetic_engine_run());
    CHECK(agent.poll_once().result_accepted);
    const auto st = client.status("st-1");
    CHECK(st.fields.at("result_energies").find("bench-h2o=") != std::string::npos);
    CHECK(st.fields.at("result_engine").find("osp-synthetic-runner-1") != std::string::npos);
    CHECK(st.fields.count("result_detail") == 1);
}

TEST_CASE(worker_net_agent_renews_lease_during_long_job) {
    // The job runs for almost three leases; without renewal it is requeued
    // and its result rejected.
    NetHarness h(std::chrono::milliseconds(900));
    const std::string ref = h.vault.put("net-long", allowlisted_request("net-long-req"));
    CHECK(h.client->submit("net-long", ref, 0).type == MessageType::Ack);
    const EngineRun quick = canned_run();
    WorkerAgent agent([&h](const WorkerMessage& m) { return h.worker_transport->send(m); },
                      kToken, "worker-1", h.vault, [quick](const CalcRequest& q) {
                          std::this_thread::sleep_for(std::chrono::milliseconds(2500));
                          return quick(q);
                      });
    const auto out = agent.poll_once();
    CHECK(out.executed);
    CHECK(out.result_accepted);
    const auto st = h.client->status("net-long");
    CHECK_EQ(st.fields.at("state"), std::string("done"));
    CHECK_EQ(st.fields.at("claim_count"), std::string("1"));
}
