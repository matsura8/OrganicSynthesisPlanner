// Organic Synthesis Planner - OSP-COMPUTE-05 local-network discovery and
// runner capabilities: announcement codec, capability strings, CUDA text,
// loopback beacon -> listener, coordinator roster with capabilities and
// discovered runners, and a runner that finds and joins a coordinator by
// its beacon. Hermetic: 127.0.0.1 only, ephemeral ports.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <atomic>
#include <chrono>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "core/osp/discovery.hpp"
#include "core/osp/worker.hpp"
#include "core/osp/worker_net.hpp"
#include "engines/osp/runner.hpp"

using namespace osp;

TEST_CASE(discovery_announcement_codec) {
    DiscoveryAnnouncement a;
    a.kind = "runner";
    a.id = "gpu-node";
    a.caps = "cuda=1;cpus=32";
    a.joined = "192.0.2.10:7411";
    a.version = "osp-runner-1";
    const auto back = decode_announcement(encode_announcement(a));
    CHECK(back.has_value());
    CHECK_EQ(back->id, std::string("gpu-node"));
    CHECK_EQ(back->caps, a.caps);
    CHECK_EQ(back->joined, a.joined);
    CHECK(!decode_announcement("hello").has_value());
    CHECK(!decode_announcement(std::string(kDiscoveryMagic) + "{\"kind\":\"spy\",\"id\":\"x\"}").has_value());
    // A server beacon needs a port; an over-long id is refused.
    CHECK(!decode_announcement(std::string(kDiscoveryMagic) + "{\"kind\":\"server\",\"id\":\"s\",\"port\":0}").has_value());
    DiscoveryAnnouncement big = a;
    big.id = std::string(100, 'x');
    CHECK(!decode_announcement(encode_announcement(big)).has_value());
    CHECK(!decode_announcement(std::string(kDiscoveryMagic) + std::string(2000, ' ')).has_value());
    // No secret fields exist on the wire.
    CHECK(encode_announcement(a).find("token") == std::string::npos);
}

TEST_CASE(discovery_capabilities_and_cuda_text) {
    const CapabilityMap caps = {{"cuda", "1"},
                                {"gpus", "NVIDIA RTX A4000|sm_86|16376|15975"},
                                {"engines", "xtb,tblite,pyscf,gpu4pyscf"},
                                {"bad;key", "v=1;x"}};
    const std::string text = encode_capabilities(caps);
    const CapabilityMap back = parse_capabilities(text);
    CHECK_EQ(back.at("engines"), std::string("xtb,tblite,pyscf,gpu4pyscf"));
    CHECK_EQ(back.at("badkey"), std::string("v1x"));  // separators stripped
    const std::string cuda = describe_cuda(back);
    CHECK(cuda.find("NVIDIA RTX A4000") != std::string::npos);
    CHECK(cuda.find("sm_86") != std::string::npos);
    CHECK(cuda.find("16 GB") != std::string::npos);
    CHECK(cuda.find("free") != std::string::npos);
    CHECK_EQ(describe_cuda({{"cuda", "0"}}), std::string("no CUDA"));
    CHECK_EQ(describe_cuda({}), std::string("unknown"));
    CHECK(!broadcast_addresses().empty());
    CHECK_EQ(broadcast_addresses().back(), std::string("255.255.255.255"));
}

TEST_CASE(discovery_beacon_reaches_listener_on_loopback) {
    std::mutex mu;
    std::vector<std::pair<DiscoveryAnnouncement, std::string>> got;
    DiscoveryListener::Config lc;
    lc.bind_address = "127.0.0.1";
    lc.port = 0;
    DiscoveryListener listener(lc, [&](const DiscoveryAnnouncement& a, const std::string& from) {
        std::lock_guard<std::mutex> l(mu);
        got.emplace_back(a, from);
    });
    CHECK(listener.start());
    CHECK(listener.port() > 0);
    DiscoveryBeacon::Config bc;
    bc.port = listener.port();
    bc.broadcast = false;
    bc.extra_targets = {"127.0.0.1"};
    bc.interval = std::chrono::milliseconds(200);
    DiscoveryBeacon beacon(bc, [] {
        DiscoveryAnnouncement a;
        a.kind = "server";
        a.id = "test-coordinator";
        a.port = 7411;
        return a;
    });
    CHECK(beacon.start());
    for (int i = 0; i < 30; ++i) {
        {
            std::lock_guard<std::mutex> l(mu);
            if (!got.empty()) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    beacon.stop();
    listener.stop();
    std::lock_guard<std::mutex> l(mu);
    CHECK(!got.empty());
    CHECK_EQ(got.front().first.id, std::string("test-coordinator"));
    CHECK_EQ(got.front().first.port, 7411);
    CHECK_EQ(got.front().second, std::string("127.0.0.1"));
}

TEST_CASE(discovery_roster_carries_capabilities_and_discovered_runners) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = "roster-token-123";
    WorkerService service(cfg, vault);
    LoopbackTransport t(service);
    WorkerMessage hello;
    hello.type = MessageType::Hello;
    hello.token = cfg.auth_token;
    hello.client_id = "gpu-runner";
    hello.fields["role"] = "worker";
    hello.fields[std::string(kWorkerCapsField)] = "cuda=1;gpus=RTX|sm_86|16000;engines=xtb";
    CHECK(t.send(hello).type == MessageType::Ack);
    service.note_discovered("idle-runner", "192.0.2.23", "cuda=0;cpus=8", "");
    service.note_discovered("gpu-runner", "192.0.2.94", "cuda=1", "192.0.2.10:7411");
    WorkerMessage q;
    q.type = MessageType::Clients;
    q.token = cfg.auth_token;
    q.client_id = "gui";
    const WorkerMessage r = t.send(q);
    const auto roster = decode_clients_reply(r);
    CHECK(roster.has_value());
    bool seen = false;
    for (const auto& c : *roster)
        if (c.client_id == "gpu-runner") {
            seen = true;
            CHECK_EQ(parse_capabilities(c.capabilities).at("cuda"), std::string("1"));
        }
    CHECK(seen);
    const auto found = decode_discovered_reply(r);
    CHECK_EQ(found.size(), 2u);
    bool idle = false;
    for (const auto& d : found)
        if (d.runner_id == "idle-runner") {
            idle = true;
            CHECK_EQ(d.address, std::string("192.0.2.23"));
            CHECK(d.joined.empty());
        }
    CHECK(idle);
    // Older 7-field roster entries still decode.
    WorkerMessage old = r;
    old.fields["count"] = "1";
    old.fields["client.0"] = "w\tlocal\tworker\t0\t1\t0\t0";
    const auto legacy = decode_clients_reply(old);
    CHECK(legacy.has_value());
    CHECK(legacy->front().capabilities.empty());
}

TEST_CASE(runner_discovers_and_joins_coordinator) {
    PayloadVault vault;
    WorkerService::Config cfg;
    cfg.auth_token = "runner-join-token";
    WorkerService service(cfg, vault);
    WorkerTcpServer::Config sc;
    sc.bind_address = "127.0.0.1";
    WorkerTcpServer server(service, sc);
    CHECK(server.start());
    // Runner listens for beacons on an ephemeral port we learn first.
    DiscoveryListener probe({"127.0.0.1", 0}, nullptr);
    CHECK(probe.start());
    const int beacon_port = probe.port();
    probe.stop();
    DiscoveryBeacon::Config bc;
    bc.port = beacon_port;
    bc.broadcast = false;
    bc.extra_targets = {"127.0.0.1"};
    bc.interval = std::chrono::milliseconds(200);
    const int coord_port = server.port();
    DiscoveryBeacon beacon(bc, [coord_port] {
        DiscoveryAnnouncement a;
        a.kind = "server";
        a.id = "test";
        a.port = coord_port;
        return a;
    });
    CHECK(beacon.start());
    RunnerConfig rc;
    rc.id = "test-runner";
    rc.token = cfg.auth_token;
    rc.discovery_port = beacon_port;
    rc.announce = false;
    rc.idle_sleep_ms = 100;
    rc.max_cycles = 60;
    std::atomic<bool> stop{false};
    std::ostringstream log;
    std::thread t([&] { (void)run_runner(rc, stop, log); });
    bool joined = false;
    for (int i = 0; i < 80 && !joined; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        for (const auto& c : service.connected_clients())
            if (c.client_id == "test-runner" && c.role == "worker" && !c.capabilities.empty()) joined = true;
    }
    stop = true;
    t.join();
    beacon.stop();
    server.stop();
    CHECK(joined);
    CHECK(log.str().find("found coordinator at 127.0.0.1") != std::string::npos);
    CHECK(log.str().find("joined 127.0.0.1") != std::string::npos);
    // Without a token the runner refuses to start.
    RunnerConfig none = rc;
    none.token.clear();
    std::ostringstream log2;
    CHECK_EQ(run_runner(none, stop, log2), 2);
}
