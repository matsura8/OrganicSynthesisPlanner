// Organic Synthesis Planner - local-network autodiscovery for the compute
// coordinator and its runners (OSP-COMPUTE-05).
// SPDX-License-Identifier: Apache-2.0
//
// Small UDP datagrams on one port (default 47811):
//
//  * A coordinator started with --announce sends a *server* beacon every few
//    seconds: its name and TCP port. Runners started without an explicit
//    server address join the first coordinator they hear.
//  * Runners send a *runner* announcement: id, capabilities (CPU count,
//    CUDA/GPU, engines, container) and the coordinator they work for. The
//    coordinator listens, and its Servers tab lists every runner on the
//    network - including ones that have not joined yet - with CUDA marked.
//
// Announcements never carry the join token or any other secret: they only
// say "this exists". Joining still needs the shared token, so a spoofed
// beacon can at most make a runner try a server that will reject it.
// Datagrams are size-capped, strictly parsed and field lengths bounded.
//
// Targets: the directed broadcast address of every up, non-loopback IPv4
// interface plus 255.255.255.255, and any extra unicast targets (useful
// across subnets or from a container on a NAT network).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace osp {

inline constexpr int kDiscoveryPort = 47811;
inline constexpr std::size_t kMaxAnnouncementBytes = 1400;
inline constexpr std::string_view kDiscoveryMagic = "OSP-DISCOVERY/1 ";

struct DiscoveryAnnouncement {
    std::string kind;     // "server" | "runner"
    std::string id;       // coordinator name / runner id
    int port{0};          // server: coordinator TCP port
    std::string caps;     // runner: capability string (encode_capabilities)
    std::string joined;   // runner: "host:port" it is working for ("" = idle)
    std::string version;  // program version label
};

// "OSP-DISCOVERY/1 {json}". Decode returns nullopt for anything malformed,
// oversized, of an unknown kind or with over-long fields.
[[nodiscard]] std::string encode_announcement(const DiscoveryAnnouncement& a);
[[nodiscard]] std::optional<DiscoveryAnnouncement> decode_announcement(std::string_view datagram);

// Capability strings: "key=value;key=value". Keys and values are cleaned of
// ';', '=', tabs and newlines. Known keys: host, os, cpus, cuda (0/1),
// gpus ("name|sm_xx|MiB[|free MiB]" entries joined by ','), engines (comma list),
// container (0/1), version.
using CapabilityMap = std::map<std::string, std::string>;
[[nodiscard]] std::string encode_capabilities(const CapabilityMap& caps);
[[nodiscard]] CapabilityMap parse_capabilities(std::string_view text);
// "CUDA: NVIDIA RTX A4000 (sm_86, 16 GB)" / "no CUDA" / "unknown".
[[nodiscard]] std::string describe_cuda(const CapabilityMap& caps);

// Directed broadcast addresses of the up, non-loopback IPv4 interfaces,
// followed by 255.255.255.255.
[[nodiscard]] std::vector<std::string> broadcast_addresses();

// Periodic sender. `make` is called for every datagram so it can report
// current state (e.g. the joined coordinator).
class DiscoveryBeacon {
  public:
    struct Config {
        int port{kDiscoveryPort};
        std::chrono::milliseconds interval{std::chrono::seconds(5)};
        bool broadcast{true};                  // interface broadcast targets
        std::vector<std::string> extra_targets;  // unicast IPv4 targets
    };
    DiscoveryBeacon(Config cfg, std::function<DiscoveryAnnouncement()> make);
    ~DiscoveryBeacon();
    DiscoveryBeacon(const DiscoveryBeacon&) = delete;
    DiscoveryBeacon& operator=(const DiscoveryBeacon&) = delete;

    bool start();
    void stop();
    // Send one round now (also used by start()). True if any target got it.
    bool send_now();
    [[nodiscard]] std::string last_error() const;

  private:
    void loop();
    Config cfg_;
    std::function<DiscoveryAnnouncement()> make_;
    std::intptr_t handle_{-1};
    std::thread thread_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::string last_error_;
};

// Receives announcements on the discovery port (address reuse enabled so a
// GUI and a coordinator service can both listen on one computer). The
// callback runs on the listener thread with the sender's IPv4 address.
class DiscoveryListener {
  public:
    struct Config {
        std::string bind_address{"0.0.0.0"};
        int port{kDiscoveryPort};   // 0 = ephemeral (tests)
    };
    using Callback = std::function<void(const DiscoveryAnnouncement&, const std::string& from)>;
    DiscoveryListener(Config cfg, Callback cb);
    ~DiscoveryListener();
    DiscoveryListener(const DiscoveryListener&) = delete;
    DiscoveryListener& operator=(const DiscoveryListener&) = delete;

    bool start();
    void stop();
    [[nodiscard]] int port() const { return port_; }
    [[nodiscard]] std::string last_error() const;

  private:
    void loop();
    Config cfg_;
    Callback cb_;
    std::intptr_t handle_{-1};
    std::thread thread_;
    std::atomic<bool> stop_{false};
    int port_{0};
    mutable std::mutex mutex_;
    std::string last_error_;
};

[[nodiscard]] std::string_view discovery_provenance() noexcept;

}  // namespace osp
