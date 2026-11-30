// Organic Synthesis Planner - OSP-COMPUTE-06 runner pairing: SHA-256,
// verification codes, accept/reject flow, one-time PINs (attempt limit,
// expiry), per-runner tokens bound to their id and unable to administer,
// revocation, persistence of hashed credentials, and a runner that pairs
// with a PIN over TCP and saves its token.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "core/osp/sha256.hpp"
#include "core/osp/worker.hpp"
#include "core/osp/worker_net.hpp"
#include "engines/osp/runner.hpp"

using namespace osp;
namespace fs = std::filesystem;

namespace {

constexpr const char* kMaster = "pairing-master-token-123";

WorkerMessage pair_msg(const std::string& id, const std::string& nonce, const std::string& pin = {}) {
    WorkerMessage m;
    m.type = MessageType::Pair;
    m.client_id = id;
    m.fields["nonce"] = nonce;
    m.fields[std::string(kWorkerCapsField)] = "cuda=1;cpus=8";
    if (!pin.empty()) m.fields["pin"] = pin;
    return m;
}

WorkerMessage admin(const std::string& action, const std::string& key = {}, const std::string& value = {},
                    const std::string& token = kMaster) {
    WorkerMessage m;
    m.type = MessageType::PairAdmin;
    m.token = token;
    m.client_id = "gui";
    m.fields["action"] = action;
    if (!key.empty()) m.fields[key] = value;
    return m;
}

WorkerMessage hello(const std::string& id, const std::string& token) {
    WorkerMessage m;
    m.type = MessageType::Hello;
    m.token = token;
    m.client_id = id;
    return m;
}

std::string field(const WorkerMessage& m, const char* k) {
    const auto it = m.fields.find(k);
    return it == m.fields.end() ? std::string() : it->second;
}

}  // namespace

TEST_CASE(pairing_sha256_and_codes) {
    CHECK_EQ(sha256_hex("abc"),
             std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK_EQ(sha256_hex(""), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    const std::string c = pairing_code("abcdefghijklmnop");
    CHECK_EQ(c.size(), 7u);
    CHECK_EQ(c[3], '-');
    CHECK_EQ(c, pairing_code("abcdefghijklmnop"));
    CHECK(c != pairing_code("abcdefghijklmnoq"));
    const std::string t = random_token(40);
    CHECK_EQ(t.size(), 40u);
    CHECK(t != random_token(40));
}

TEST_CASE(pairing_accept_reject_and_runner_tokens) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kMaster;
    WorkerService service(cfg, vault);
    LoopbackTransport t(service);
    // Malformed: short nonce.
    CHECK(t.send(pair_msg("r1", "short")).type == MessageType::Rejected);
    // Ask to join: pending with the shared verification code.
    const std::string nonce = random_token(24);
    WorkerMessage r = t.send(pair_msg("r1", nonce));
    CHECK(r.type == MessageType::Ack);
    CHECK_EQ(field(r, "state"), std::string("pending"));
    CHECK_EQ(field(r, "code"), pairing_code(nonce));
    CHECK_EQ(service.pending_pairings().size(), 1u);
    // The roster carries it.
    WorkerMessage q;
    q.type = MessageType::Clients;
    q.token = kMaster;
    q.client_id = "gui";
    CHECK_EQ(decode_pending_reply(t.send(q)).front().runner_id, std::string("r1"));
    // Approving needs the master token.
    CHECK(t.send(admin("approve", "code", pairing_code(nonce), "wrong")).type == MessageType::Rejected);
    CHECK(t.send(admin("approve", "code", "AAA-AAA")).type == MessageType::Rejected);
    CHECK(t.send(admin("approve", "code", pairing_code(nonce))).type == MessageType::Ack);
    // Another runner cannot collect it with the same nonce.
    CHECK(t.send(pair_msg("intruder", nonce)).type == MessageType::Rejected);
    r = t.send(pair_msg("r1", nonce));
    CHECK_EQ(field(r, "state"), std::string("approved"));
    const std::string token = field(r, "runner_token");
    CHECK_EQ(token.size(), 40u);
    CHECK(token != kMaster);
    // Delivered once.
    CHECK_EQ(field(t.send(pair_msg("r1", nonce)), "state"), std::string("pending"));
    // The runner token works for r1 only and cannot administer pairing.
    CHECK(t.send(hello("r1", token)).type == MessageType::Ack);
    CHECK(t.send(hello("someone-else", token)).type == MessageType::Rejected);
    CHECK(t.send(admin("pin", "", "", token)).type == MessageType::Rejected);
    CHECK_EQ(service.paired_runners().size(), 1u);
    // Reject flow.
    const std::string n2 = random_token(24);
    CHECK(t.send(pair_msg("r2", n2)).type == MessageType::Ack);
    CHECK(t.send(admin("reject", "code", pairing_code(n2))).type == MessageType::Ack);
    r = t.send(pair_msg("r2", n2));
    CHECK(r.type == MessageType::Rejected);
    CHECK(field(r, "detail").find("rejected by the coordinator") != std::string::npos);
    // Revoke.
    CHECK(t.send(admin("revoke", "runner_id", "r1")).type == MessageType::Ack);
    CHECK(t.send(hello("r1", token)).type == MessageType::Rejected);
    CHECK(t.send(admin("revoke", "runner_id", "r1")).type == MessageType::Rejected);
}

TEST_CASE(pairing_one_time_pin_limits_and_persistence) {
    const fs::path creds = fs::temp_directory_path() / "osp-pair-creds.runners";
    std::error_code ec;
    fs::remove(creds, ec);
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kMaster;
    cfg.credentials_path = creds.string();
    cfg.pin_max_attempts = 3;
    std::string token;
    {
        WorkerService service(cfg, vault);
        LoopbackTransport t(service);
        // No PIN yet.
        CHECK(t.send(pair_msg("p1", random_token(24), "123456")).type == MessageType::Rejected);
        WorkerMessage r = t.send(admin("pin"));
        CHECK(r.type == MessageType::Ack);
        const std::string pin = field(r, "pin");
        CHECK_EQ(pin.size(), 6u);
        // Wrong PINs burn attempts; the third invalidates the PIN.
        const std::string wrong = pin == "000000" ? "111111" : "000000";
        CHECK(t.send(pair_msg("p1", random_token(24), wrong)).type == MessageType::Rejected);
        CHECK(t.send(pair_msg("p1", random_token(24), wrong)).type == MessageType::Rejected);
        CHECK(t.send(pair_msg("p1", random_token(24), wrong)).type == MessageType::Rejected);
        CHECK(t.send(pair_msg("p1", random_token(24), pin)).type == MessageType::Rejected);
        // A fresh PIN pairs at once, and only once.
        const std::string pin2 = field(t.send(admin("pin")), "pin");
        r = t.send(pair_msg("p1", random_token(24), pin2));
        CHECK_EQ(field(r, "state"), std::string("approved"));
        token = field(r, "runner_token");
        CHECK(t.send(pair_msg("p2", random_token(24), pin2)).type == MessageType::Rejected);
        CHECK(t.send(hello("p1", token)).type == MessageType::Ack);
    }
    // Hashed on disk, reloaded by a new coordinator.
    std::ifstream f(creds);
    std::stringstream ss;
    ss << f.rdbuf();
    CHECK(ss.str().find(token) == std::string::npos);
    CHECK(ss.str().find(sha256_hex(token)) != std::string::npos);
    {
        WorkerService service(cfg, vault);
        LoopbackTransport t(service);
        CHECK_EQ(service.paired_runners().size(), 1u);
        CHECK(t.send(hello("p1", token)).type == MessageType::Ack);
    }
    // Expired PIN.
    cfg.pin_ttl = std::chrono::seconds(0);
    cfg.credentials_path.clear();
    WorkerService quick(cfg, vault);
    LoopbackTransport t(quick);
    const std::string pin = field(t.send(admin("pin")), "pin");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(t.send(pair_msg("late", random_token(24), pin)).type == MessageType::Rejected);
    fs::remove(creds, ec);
}

TEST_CASE(pairing_runner_with_pin_over_tcp_saves_token) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = kMaster;
    WorkerService service(cfg, vault);
    WorkerTcpServer::Config sc;
    sc.bind_address = "127.0.0.1";
    WorkerTcpServer server(service, sc);
    CHECK(server.start());
    LoopbackTransport admin_t(service);
    const std::string pin = field(admin_t.send(admin("pin")), "pin");
    const fs::path token_file = fs::temp_directory_path() / "osp-pair-runner.token";
    std::error_code ec;
    fs::remove(token_file, ec);
    RunnerConfig rc;
    rc.id = "pin-runner";
    rc.server_host = "127.0.0.1";
    rc.server_port = server.port();
    rc.announce = false;
    rc.pair_pin = pin;
    rc.token_file = token_file.string();
    rc.idle_sleep_ms = 100;
    rc.max_cycles = 40;
    std::atomic<bool> stop{false};
    std::ostringstream log;
    std::thread th([&] { (void)run_runner(rc, stop, log); });
    bool joined = false;
    for (int i = 0; i < 60 && !joined; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        for (const auto& c : service.connected_clients())
            if (c.client_id == "pin-runner" && c.role == "worker") joined = true;
    }
    stop = true;
    th.join();
    server.stop();
    CHECK(joined);
    CHECK(log.str().find("paired with 127.0.0.1") != std::string::npos);
    CHECK(fs::exists(token_file));
    CHECK_EQ(read_worker_token(token_file.string()).size(), 40u);
    fs::remove(token_file, ec);
}
