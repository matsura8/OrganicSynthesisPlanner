// Organic Synthesis Planner - local-network autodiscovery (OSP-COMPUTE-05).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/discovery.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <sstream>

#include "core/osp/json_lite.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace osp {

namespace {

#ifdef _WIN32
using Sock = SOCKET;
constexpr Sock kBad = INVALID_SOCKET;
void close_sock(Sock s) { ::closesocket(s); }
struct WsaInit {
    WsaInit() {
        WSADATA d{};
        (void)WSAStartup(MAKEWORD(2, 2), &d);
    }
};
void ensure_net() { static WsaInit init; }
#else
using Sock = int;
constexpr Sock kBad = -1;
void close_sock(Sock s) { ::close(s); }
void ensure_net() {}
#endif

Sock as_sock(std::intptr_t h) { return static_cast<Sock>(h); }

void set_recv_timeout(Sock s, int ms) {
#ifdef _WIN32
    DWORD t = static_cast<DWORD>(ms);
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&t), sizeof t);
#else
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#endif
}

std::string clean(std::string_view s, std::size_t max_len) {
    std::string out;
    for (char c : s) {
        if (out.size() >= max_len) break;
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == ';' || c == '=') continue;
        out.push_back(c);
    }
    return out;
}

}  // namespace

// ---------- codec ----------

std::string encode_announcement(const DiscoveryAnnouncement& a) {
    std::string out(kDiscoveryMagic);
    out += "{\"kind\":" + json_quote(a.kind) + ",\"id\":" + json_quote(a.id) +
           ",\"port\":" + std::to_string(a.port) + ",\"caps\":" + json_quote(a.caps) +
           ",\"joined\":" + json_quote(a.joined) + ",\"version\":" + json_quote(a.version) + "}";
    return out;
}

std::optional<DiscoveryAnnouncement> decode_announcement(std::string_view d) {
    if (d.size() > kMaxAnnouncementBytes || d.substr(0, kDiscoveryMagic.size()) != kDiscoveryMagic)
        return std::nullopt;
    const auto j = parse_json(d.substr(kDiscoveryMagic.size()));
    if (!j || !j->is(JsonValue::Kind::Object)) return std::nullopt;
    DiscoveryAnnouncement a;
    a.kind = j->str("kind");
    a.id = j->str("id");
    a.caps = j->str("caps");
    a.joined = j->str("joined");
    a.version = j->str("version");
    if (const JsonValue* p = j->get("port"); p && p->is(JsonValue::Kind::Number))
        a.port = static_cast<int>(p->number);
    if (a.kind != "server" && a.kind != "runner") return std::nullopt;
    if (a.id.empty() || a.id.size() > 64 || a.caps.size() > 768 || a.joined.size() > 128 ||
        a.version.size() > 64 || a.port < 0 || a.port > 65535)
        return std::nullopt;
    if (a.kind == "server" && a.port == 0) return std::nullopt;
    for (const std::string* s : {&a.id, &a.caps, &a.joined, &a.version})
        for (char c : *s)
            if (static_cast<unsigned char>(c) < 0x20) return std::nullopt;
    return a;
}

std::string encode_capabilities(const CapabilityMap& caps) {
    std::string out;
    for (const auto& [k, v] : caps) {
        const std::string key = clean(k, 32), value = clean(v, 256);
        if (key.empty()) continue;
        if (!out.empty()) out += ';';
        out += key + "=" + value;
    }
    return out;
}

CapabilityMap parse_capabilities(std::string_view text) {
    CapabilityMap out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = std::min(text.find(';', at), text.size());
        const std::string_view item = text.substr(at, end - at);
        const std::size_t eq = item.find('=');
        if (eq != std::string_view::npos && eq > 0)
            out[std::string(item.substr(0, eq))] = std::string(item.substr(eq + 1));
        at = end + 1;
    }
    return out;
}

std::string describe_cuda(const CapabilityMap& caps) {
    const auto it = caps.find("cuda");
    if (it == caps.end()) return "unknown";
    if (it->second != "1") return "no CUDA";
    std::string out = "CUDA";
    const auto g = caps.find("gpus");
    if (g != caps.end() && !g->second.empty()) {
        out += ": ";
        std::istringstream is(g->second);
        std::string gpu;
        bool first = true;
        while (std::getline(is, gpu, ',')) {
            std::vector<std::string> f;
            std::istringstream gs(gpu);
            std::string part;
            while (std::getline(gs, part, '|')) f.push_back(part);
            if (!first) out += ", ";
            first = false;
            out += f.empty() ? gpu : f[0];
            if (f.size() >= 3) {
                std::string mem = f[2];
                try {
                    mem = std::to_string((std::stoll(f[2]) + 512) / 1024) + " GB";
                } catch (const std::exception&) {
                }
                std::string free;
                if (f.size() >= 4) {
                    try {
                        char buf[32];
                        std::snprintf(buf, sizeof buf, ", %.1f GB free", std::stoll(f[3]) / 1024.0);
                        free = buf;
                    } catch (const std::exception&) {
                    }
                }
                out += " (" + f[1] + ", " + mem + free + ")";
            } else if (f.size() == 2) {
                out += " (" + f[1] + ")";
            }
        }
    }
    return out;
}

// ---------- interfaces ----------

std::vector<std::string> broadcast_addresses() {
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& s) {
        if (seen.insert(s).second) out.push_back(s);
    };
#ifdef _WIN32
    ensure_net();
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buf(size);
    ULONG rc = 0;
    for (int tries = 0; tries < 3; ++tries) {
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                               GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
        if (rc != ERROR_BUFFER_OVERFLOW) break;
        buf.resize(size);
    }
    if (rc == NO_ERROR) {
        for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
                const auto* sin = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr);
                const unsigned prefix = u->OnLinkPrefixLength;
                if (prefix == 0 || prefix >= 32) continue;
                const std::uint32_t ip = ntohl(sin->sin_addr.s_addr);
                const std::uint32_t mask = prefix == 0 ? 0 : 0xFFFFFFFFu << (32 - prefix);
                in_addr b{};
                b.s_addr = htonl(ip | ~mask);
                char text[INET_ADDRSTRLEN]{};
                if (inet_ntop(AF_INET, &b, text, sizeof text)) add(text);
            }
        }
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (ifaddrs* i = list; i; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
            if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK) ||
                !(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr)
                continue;
            char text[INET_ADDRSTRLEN]{};
            const auto* b = reinterpret_cast<const sockaddr_in*>(i->ifa_broadaddr);
            if (inet_ntop(AF_INET, &b->sin_addr, text, sizeof text)) add(text);
        }
        freeifaddrs(list);
    }
#endif
    add("255.255.255.255");
    return out;
}

// ---------- beacon ----------

DiscoveryBeacon::DiscoveryBeacon(Config cfg, std::function<DiscoveryAnnouncement()> make)
    : cfg_(std::move(cfg)), make_(std::move(make)) {}

DiscoveryBeacon::~DiscoveryBeacon() { stop(); }

bool DiscoveryBeacon::start() {
    ensure_net();
    if (handle_ != -1) return true;
    Sock s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kBad) {
        std::lock_guard<std::mutex> l(mutex_);
        last_error_ = "cannot create a UDP socket";
        return false;
    }
    int yes = 1;
    ::setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof yes);
    handle_ = static_cast<std::intptr_t>(s);
    stop_ = false;
    send_now();
    thread_ = std::thread([this] { loop(); });
    return true;
}

void DiscoveryBeacon::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (handle_ != -1) {
        close_sock(as_sock(handle_));
        handle_ = -1;
    }
}

bool DiscoveryBeacon::send_now() {
    if (handle_ == -1) return false;
    const std::string payload = encode_announcement(make_());
    if (payload.size() > kMaxAnnouncementBytes) {
        std::lock_guard<std::mutex> l(mutex_);
        last_error_ = "announcement too large";
        return false;
    }
    std::vector<std::string> targets;
    if (cfg_.broadcast) targets = broadcast_addresses();
    for (const auto& t : cfg_.extra_targets) targets.push_back(t);
    bool any = false;
    std::string err;
    for (const auto& t : targets) {
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(static_cast<unsigned short>(cfg_.port));
        if (inet_pton(AF_INET, t.c_str(), &to.sin_addr) != 1) {
            err = "not an IPv4 address: " + t;
            continue;
        }
        const auto n = ::sendto(as_sock(handle_), payload.data(), static_cast<int>(payload.size()), 0,
                                reinterpret_cast<const sockaddr*>(&to), sizeof to);
        if (static_cast<long long>(n) == static_cast<long long>(payload.size())) any = true;
        else err = "send to " + t + " failed";
    }
    std::lock_guard<std::mutex> l(mutex_);
    last_error_ = any ? std::string() : (err.empty() ? std::string("no targets") : err);
    return any;
}

void DiscoveryBeacon::loop() {
    auto next = std::chrono::steady_clock::now() + cfg_.interval;
    while (!stop_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (std::chrono::steady_clock::now() >= next) {
            send_now();
            next = std::chrono::steady_clock::now() + cfg_.interval;
        }
    }
}

std::string DiscoveryBeacon::last_error() const {
    std::lock_guard<std::mutex> l(mutex_);
    return last_error_;
}

// ---------- listener ----------

DiscoveryListener::DiscoveryListener(Config cfg, Callback cb) : cfg_(std::move(cfg)), cb_(std::move(cb)) {}

DiscoveryListener::~DiscoveryListener() { stop(); }

bool DiscoveryListener::start() {
    ensure_net();
    if (handle_ != -1) return true;
    auto fail = [&](const std::string& why, Sock s) {
        if (s != kBad) close_sock(s);
        std::lock_guard<std::mutex> l(mutex_);
        last_error_ = why;
        return false;
    };
    Sock s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kBad) return fail("cannot create a UDP socket", s);
    int yes = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
#ifdef SO_REUSEPORT
    ::setsockopt(s, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&yes), sizeof yes);
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(cfg_.port));
    if (inet_pton(AF_INET, cfg_.bind_address.c_str(), &addr.sin_addr) != 1)
        return fail("not an IPv4 bind address: " + cfg_.bind_address, s);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) != 0)
        return fail("cannot listen on UDP port " + std::to_string(cfg_.port) +
                        " (in use or blocked)", s);
    sockaddr_in bound{};
#ifdef _WIN32
    int len = sizeof bound;
#else
    socklen_t len = sizeof bound;
#endif
    ::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &len);
    port_ = ntohs(bound.sin_port);
    set_recv_timeout(s, 200);
    handle_ = static_cast<std::intptr_t>(s);
    stop_ = false;
    thread_ = std::thread([this] { loop(); });
    return true;
}

void DiscoveryListener::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (handle_ != -1) {
        close_sock(as_sock(handle_));
        handle_ = -1;
    }
}

void DiscoveryListener::loop() {
    std::vector<char> buf(kMaxAnnouncementBytes + 1);
    while (!stop_) {
        sockaddr_in from{};
#ifdef _WIN32
        int len = sizeof from;
#else
        socklen_t len = sizeof from;
#endif
        const auto n = ::recvfrom(as_sock(handle_), buf.data(), static_cast<int>(buf.size()), 0,
                                  reinterpret_cast<sockaddr*>(&from), &len);
        if (n <= 0 || static_cast<std::size_t>(n) > kMaxAnnouncementBytes) continue;
        const auto ann = decode_announcement(std::string_view(buf.data(), static_cast<std::size_t>(n)));
        if (!ann) continue;
        char text[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &from.sin_addr, text, sizeof text);
        if (cb_) cb_(*ann, text);
    }
}

std::string DiscoveryListener::last_error() const {
    std::lock_guard<std::mutex> l(mutex_);
    return last_error_;
}

std::string_view discovery_provenance() noexcept {
    return "osp-discovery-v1 (OSP-COMPUTE-05): UDP announcements on the local network "
           "(server beacon, runner capabilities incl. CUDA); no secrets on the wire; joining "
           "still requires the coordinator token";
}

}  // namespace osp
