// Organic Synthesis Planner - OSP-BUILD-05 checks: opt-in worker protocol
// (codec, auth, vault privacy, leases, cancellation, verified results).
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <chrono>
#include <limits>
#include <string>
#include <thread>

#include "core/osp/worker.hpp"

using namespace osp;

namespace {

struct Harness {
    PayloadVault vault;
    WorkerService::Config cfg;
    WorkerService service;
    LoopbackTransport transport;
    WorkerClient client;
    WorkerClient worker_side;

    Harness()
        : service(make_cfg(), vault), transport(service),
          client(transport, "s3cret-token", "planner"),
          worker_side(transport, "s3cret-token", "worker-1") {}

    static WorkerService::Config make_cfg() {
        WorkerService::Config c;
        c.auth_token = "s3cret-token";
        c.lease_duration = std::chrono::milliseconds(25);
        c.workers = 2;
        return c;
    }

    CalcRequest demo_request(std::string id) {
        CalcRequest r;
        r.request_id = std::move(id);
        r.engine = EngineKind::Xtb;
        r.method = "gfn2";
        r.charge_spin = "0 / singlet";
        r.solvent_model = "gas";
        r.species_ids = {"demo-mol-a"};
        return r;
    }

    CalcResult good_result(const CalcRequest& r) {
        CalcResult res;
        res.request_id = r.request_id;
        res.engine = r.engine;
        res.status = CalcStatus::Completed;
        res.engine_version = "canned-1.0";
        CalcEnergy e;
        e.species_id = r.species_ids[0];
        e.energy_kj_per_mol = TriValue<double>{-42.0, "test:canned"};
        e.convergence = "scf-converged";
        res.energies.push_back(e);
        return res;
    }
};

}  // namespace

TEST_CASE(worker_codec_round_trips_and_rejects_garbage) {
    WorkerMessage m;
    m.type = MessageType::Submit;
    m.token = "tok|en&=";  // separator-hostile bytes must survive base64url
    m.client_id = "worker 1";
    m.fields["job_id"] = "job|1";
    m.fields["payload_ref"] = "pay=1&x";
    m.result = CalcResult{};
    m.result->request_id = "req|1";
    m.result->engine = EngineKind::Xtb;
    m.result->status = CalcStatus::Completed;
    CalcEnergy e;
    e.species_id = "mol|a";
    e.energy_kj_per_mol = TriValue<double>{-12.25, "src|a&b"};
    e.convergence = "scf-converged";
    m.result->energies.push_back(e);

    const std::string wire = encode_message(m);
    CHECK(wire.find('\n') == std::string::npos);  // single line
    auto back = decode_message(wire);
    CHECK(back.has_value());
    if (!back) return;
    CHECK(back->type == MessageType::Submit);
    CHECK_EQ(back->token, std::string("tok|en&="));
    CHECK_EQ(back->client_id, std::string("worker 1"));
    CHECK_EQ(back->fields["job_id"], std::string("job|1"));
    CHECK_EQ(back->fields["payload_ref"], std::string("pay=1&x"));
    CHECK(back->result.has_value());
    if (!back->result) return;
    CHECK_EQ(back->result->request_id, std::string("req|1"));
    CHECK(back->result->engine == EngineKind::Xtb);
    CHECK(back->result->status == CalcStatus::Completed);
    CHECK_EQ(back->result->energies.size(), 1u);
    CHECK_EQ(back->result->energies[0].species_id, std::string("mol|a"));
    CHECK(back->result->energies[0].energy_kj_per_mol.known());
    CHECK_EQ(*back->result->energies[0].energy_kj_per_mol.value, -12.25);
    CHECK_EQ(back->result->energies[0].energy_kj_per_mol.source,
             std::string("src|a&b"));

    CHECK(!decode_message("nonsense").has_value());
    CHECK(!decode_message("hello|!!bad base64!!|a|").has_value());
    // Malformed field section (pair without '=') is rejected.
    CHECK(!decode_message("hello|dG9r|Mg|fXw|Zm9v").has_value());
}

TEST_CASE(worker_unknown_message_type_is_rejected_not_guessed) {
    Harness h;
    WorkerMessage bogus;
    bogus.type = MessageType::Ack;  // a reply type sent TO the service
    bogus.token = "s3cret-token";   // authorised, so it reaches handle()
    bogus.client_id = "planner";
    CHECK(h.client.hello());
    auto bad = h.transport.send(bogus);
    CHECK(bad.type == MessageType::Rejected);
    CHECK_EQ(bad.fields["reason"], std::string("unknown-message-type"));
}

TEST_CASE(worker_auth_token_required_and_never_echoed) {
    Harness h;
    WorkerClient wrong(h.transport, "wrong-token", "planner");
    WorkerMessage r = wrong.transact_for_test(wrong.base_for_test(MessageType::Hello));
    CHECK(!wrong.hello());
    CHECK(r.type == MessageType::Rejected);
    CHECK_EQ(r.fields["reason"], std::string("unauthorised"));
    CHECK(r.token.empty());  // replies never carry the token back
    // A rejected message touched nothing: unknown job stays unknown.
    WorkerMessage s;
    s.type = MessageType::Status;
    s.token = "wrong-token";
    s.fields["job_id"] = "nope";
    auto sr = h.transport.send(s);
    CHECK_EQ(sr.fields["reason"], std::string("unauthorised"));
}

TEST_CASE(worker_payloads_stay_private_behind_vault_refs) {
    Harness h;
    CHECK(h.client.hello());
    auto req = h.demo_request("job-priv");
    const std::string ref = h.vault.put("job-priv", req);
    auto sub = h.client.submit("job-priv", ref, 0);
    CHECK(sub.type == MessageType::Ack);
    // The wire for a submit carries only the ref, never the species ids
    // (base64url encoding means even the ref cannot leak the payload).
    const std::string wire = encode_message(sub);
    CHECK(wire.find("demo-mol-a") == std::string::npos);
    CHECK(wire.find("gfn2") == std::string::npos);
    // Claim resolves the payload service-side.
    auto cl = h.worker_side.claim();
    CHECK(cl.type == MessageType::Ack);
    CHECK_EQ(cl.fields["job_id"], std::string("job-priv"));
    CHECK_EQ(cl.fields["payload_ref"], ref);
    CHECK(!cl.fields["lease_id"].empty());
    // Missing payload ref is explicit, never guessed: submit a second job
    // whose ref is absent from the vault, then claim it directly.
    auto sub2 = h.client.submit("job-nopay", "pay-missing", 0);
    CHECK(sub2.type == MessageType::Ack);
    WorkerMessage claim_specific;
    claim_specific.type = MessageType::Claim;
    claim_specific.token = "s3cret-token";
    claim_specific.client_id = "worker-1";
    claim_specific.fields["job_id"] = "job-nopay";
    auto cl2 = h.transport.send(claim_specific);
    CHECK(cl2.type == MessageType::Rejected);
    CHECK_EQ(cl2.fields["reason"], std::string("payload-missing"));
}

TEST_CASE(worker_lease_renewal_expiry_and_retry_semantics) {
    Harness h;
    CHECK(h.client.hello());
    auto req = h.demo_request("job-lease");
    const std::string ref = h.vault.put("job-lease", req);
    CHECK(h.client.submit("job-lease", ref, 0).type == MessageType::Ack);

    auto cl = h.worker_side.claim();
    CHECK(cl.type == MessageType::Ack);
    const std::string lease = cl.fields["lease_id"];
    // Renew extends the lease.
    auto rn = h.worker_side.renew("job-lease", lease);
    CHECK(rn.type == MessageType::Ack);
    // Wrong lease id cannot renew or result.
    auto rn2 = h.worker_side.renew("job-lease", "lsn-fake");
    CHECK(rn2.type == MessageType::Rejected);
    CHECK_EQ(rn2.fields["reason"], std::string("lease-mismatch"));

    // Let the (25 ms) lease expire without renewal: job requeues for retry.
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    auto st = h.client.status("job-lease");
    CHECK(st.type == MessageType::Ack);
    CHECK_EQ(st.fields["state"], std::string("queued"));
    CHECK(st.fields["detail"].find("lease expired") != std::string::npos);
    // The stale lease can no longer submit a result.
    auto stale = h.worker_side.submit_result("job-lease", lease,
                                             h.good_result(req));
    CHECK(stale.type == MessageType::Rejected);
    CHECK_EQ(stale.fields["reason"], std::string("lease-expired"));
    // Re-claim (retry) with a fresh lease, then result succeeds.
    auto cl2 = h.worker_side.claim();
    CHECK(cl2.type == MessageType::Ack);
    CHECK_EQ(cl2.fields["claim_count"], std::string("2"));
    auto res = h.worker_side.submit_result("job-lease",
                                           cl2.fields["lease_id"],
                                           h.good_result(req));
    CHECK(res.type == MessageType::Ack);
    auto st2 = h.client.status("job-lease");
    CHECK_EQ(st2.fields["state"], std::string("done"));
    CHECK_EQ(st2.fields["result_status"], std::string("completed"));
}

TEST_CASE(worker_results_are_verified_before_acceptance) {
    Harness h;
    CHECK(h.client.hello());
    auto req = h.demo_request("job-ver");
    const std::string ref = h.vault.put("job-ver", req);
    CHECK(h.client.submit("job-ver", ref, 0).type == MessageType::Ack);
    auto cl = h.worker_side.claim();
    const std::string lease = cl.fields["lease_id"];

    // Result that does not echo the request -> rejected.
    CalcResult wrong = h.good_result(req);
    wrong.request_id = "other-job";
    auto r1 = h.worker_side.submit_result("job-ver", lease, wrong);
    CHECK(r1.type == MessageType::Rejected);
    CHECK_EQ(r1.fields["reason"], std::string("result-validation-failed"));

    // Completed result with a non-converged energy -> rejected (trust gate).
    CalcResult nonconv = h.good_result(req);
    nonconv.energies[0].convergence = "not-converged";
    auto r2 = h.worker_side.submit_result("job-ver", lease, nonconv);
    CHECK(r2.type == MessageType::Rejected);
    CHECK_EQ(r2.fields["reason"], std::string("result-validation-failed"));

    // Unknown energy in a completed result -> rejected.
    CalcResult unknown = h.good_result(req);
    unknown.energies[0].energy_kj_per_mol =
        TriValue<double>{std::nullopt, "test:gap"};
    auto r3 = h.worker_side.submit_result("job-ver", lease, unknown);
    CHECK(r3.type == MessageType::Rejected);
    CHECK_EQ(r3.fields["reason"], std::string("result-validation-failed"));

    // A good result is accepted; a second result cannot overwrite it.
    auto ok = h.worker_side.submit_result("job-ver", lease,
                                          h.good_result(req));
    CHECK(ok.type == MessageType::Ack);
    auto dup = h.worker_side.submit_result("job-ver", lease,
                                           h.good_result(req));
    CHECK(dup.type == MessageType::Rejected);
    CHECK_EQ(dup.fields["reason"], std::string("lease-expired"));
    auto st = h.client.status("job-ver");
    CHECK_EQ(st.fields["state"], std::string("done"));
}

TEST_CASE(worker_cancellation_flow) {
    Harness h;
    CHECK(h.client.hello());
    auto req = h.demo_request("job-cancel");
    const std::string ref = h.vault.put("job-cancel", req);
    CHECK(h.client.submit("job-cancel", ref, 0).type == MessageType::Ack);
    auto c = h.client.cancel("job-cancel");
    CHECK(c.type == MessageType::Ack);
    auto st = h.client.status("job-cancel");
    CHECK_EQ(st.fields["state"], std::string("cancelled"));
    // A late result on a cancelled job is refused.
    auto late = h.worker_side.submit_result("job-cancel", "lsn-x",
                                            h.good_result(req));
    CHECK(late.type == MessageType::Rejected);
    // Cancelled jobs are not claimed.
    auto cl = h.worker_side.claim();
    CHECK(cl.type == MessageType::Ack);
    CHECK_EQ(cl.fields["job_id"], std::string(""));
    // Unknown job ids are explicit.
    auto st2 = h.client.status("no-such-job");
    CHECK(st2.type == MessageType::Rejected);
    CHECK_EQ(st2.fields["reason"], std::string("unknown-job"));
    // Targeted claim of an unknown job is explicit too.
    WorkerMessage tc;
    tc.type = MessageType::Claim;
    tc.token = "s3cret-token";
    tc.client_id = "worker-1";
    tc.fields["job_id"] = "no-such-job";
    auto tcr = h.transport.send(tc);
    CHECK(tcr.type == MessageType::Rejected);
    CHECK_EQ(tcr.fields["reason"], std::string("unknown-job"));
}

TEST_CASE(worker_per_job_deadline_enforced_by_service) {
    Harness h;
    CHECK(h.client.hello());
    auto req = h.demo_request("job-deadline");
    const std::string ref = h.vault.put("job-deadline", req);
    CHECK(h.client.submit("job-deadline", ref, 20).type == MessageType::Ack);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    auto st = h.client.status("job-deadline");
    CHECK(st.type == MessageType::Ack);
    CHECK_EQ(st.fields["state"], std::string("expired"));
    CHECK(st.fields["detail"].find("deadline") != std::string::npos);
    // An expired job cannot be claimed or resulted.
    auto cl = h.worker_side.claim();
    CHECK_EQ(cl.fields["job_id"], std::string(""));
    auto res = h.worker_side.submit_result("job-deadline", "lsn-x",
                                           h.good_result(req));
    CHECK(res.type == MessageType::Rejected);
    CHECK_EQ(res.fields["reason"], std::string("lease-expired"));
}

TEST_CASE(worker_duplicate_job_ids_rejected) {
    Harness h;
    CHECK(h.client.hello());
    auto req = h.demo_request("job-dup");
    const std::string ref = h.vault.put("job-dup", req);
    CHECK(h.client.submit("job-dup", ref, 0).type == MessageType::Ack);
    auto dup = h.client.submit("job-dup", ref, 0);
    CHECK(dup.type == MessageType::Rejected);
    CHECK_EQ(dup.fields["reason"], std::string("duplicate-job-id"));
}

TEST_CASE(worker_protocol_provenance_is_stated) {
    CHECK(std::string(worker_protocol_provenance()).find("loopback") !=
          std::string::npos);
}

// Code review 2026-11-29: non-finite or partly-garbage numbers must not pass
// the "known energy" trust gate, and base64url must be canonical.
TEST_CASE(worker_codec_rejects_non_finite_and_junk_numbers) {
    auto wire_with_energy = [](double v) {
        WorkerMessage m;
        m.type = MessageType::Submit;
        m.token = "t";
        m.client_id = "w";
        m.result = CalcResult{};
        m.result->request_id = "r";
        m.result->engine = EngineKind::Xtb;
        m.result->status = CalcStatus::Completed;
        CalcEnergy e;
        e.species_id = "s";
        e.energy_kj_per_mol = TriValue<double>{v, "src"};
        e.convergence = "scf-converged";
        m.result->energies.push_back(e);
        return encode_message(m);
    };
    CHECK(decode_message(wire_with_energy(-1.5)).has_value());
    CHECK(!decode_message(wire_with_energy(std::numeric_limits<double>::quiet_NaN())).has_value());
    CHECK(!decode_message(wire_with_energy(std::numeric_limits<double>::infinity())).has_value());
    CHECK(!decode_message(wire_with_energy(-std::numeric_limits<double>::infinity())).has_value());

    WorkerMessage m;
    m.type = MessageType::Submit;
    m.token = "A";  // base64url "QQ"
    m.client_id = "w";
    const std::string wire = encode_message(m);
    CHECK(decode_message(wire).has_value());
    const auto at = wire.find("|QQ|");
    CHECK(at != std::string::npos);
    if (at == std::string::npos) return;
    std::string bad = wire;
    bad[at + 2] = 'R';  // "QR": same leading bits, non-zero padding bits
    CHECK(!decode_message(bad).has_value());
}
