// Organic Synthesis Planner - localhost TCP worker transport and agent.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/worker_net.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace osp {

namespace {

#ifdef _WIN32
void ensure_winsock() {
    static std::once_flag flag;
    std::call_once(flag, [] {
        WSADATA data{};
        (void)WSAStartup(MAKEWORD(2, 2), &data);
    });
}

using NativeHandle = SOCKET;
constexpr NativeHandle kInvalidHandle = INVALID_SOCKET;

void close_native(NativeHandle h) {
    if (h != kInvalidHandle) ::closesocket(h);
}

bool set_io_timeout(NativeHandle h, std::chrono::milliseconds timeout) {
    const unsigned long ms =
        static_cast<unsigned long>(timeout.count() < 0 ? 0 : timeout.count());
    const DWORD dw = static_cast<DWORD>(ms);
    if (::setsockopt(h, SOL_SOCKET, SO_RCVTIMEO,
                     reinterpret_cast<const char*>(&dw),
                     static_cast<int>(sizeof(dw))) != 0)
        return false;
    if (::setsockopt(h, SOL_SOCKET, SO_SNDTIMEO,
                     reinterpret_cast<const char*>(&dw),
                     static_cast<int>(sizeof(dw))) != 0)
        return false;
    return true;
}

int last_net_error() { return ::WSAGetLastError(); }

#else
void ensure_winsock() {}

using NativeHandle = int;
constexpr NativeHandle kInvalidHandle = -1;

void close_native(NativeHandle h) {
    if (h >= 0) ::close(h);
}

bool set_io_timeout(NativeHandle h, std::chrono::milliseconds timeout) {
    struct timeval tv {};
    const long long ms = timeout.count() < 0 ? 0 : timeout.count();
    tv.tv_sec = static_cast<time_t>(ms / 1000);
    tv.tv_usec = static_cast<suseconds_t>((ms % 1000) * 1000);
    if (::setsockopt(h, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
        return false;
    if (::setsockopt(h, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0)
        return false;
    return true;
}

int last_net_error() { return errno; }

#endif

bool localhost_only_host(std::string_view host) noexcept {
    return host == "127.0.0.1" || host == "localhost";
}

// Resolve an IPv4 address for `host` (dotted quad or DNS name). Loopback
// names map to 127.0.0.1 without a lookup.
bool resolve_ipv4(const std::string& host, struct in_addr& out) {
    if (localhost_only_host(host)) {
        out.s_addr = htonl(INADDR_LOOPBACK);
        return true;
    }
    if (::inet_pton(AF_INET, host.c_str(), &out) == 1) return true;
    struct addrinfo hints {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res)
        return false;
    out = reinterpret_cast<struct sockaddr_in*>(res->ai_addr)->sin_addr;
    ::freeaddrinfo(res);
    return true;
}

std::string ipv4_text(const struct in_addr& a) {
    char buf[INET_ADDRSTRLEN] = {0};
    if (!::inet_ntop(AF_INET, &a, buf, sizeof(buf))) return "unknown";
    return buf;
}

void tune_socket(NativeHandle h) {
#ifdef __APPLE__
    // macOS has no MSG_NOSIGNAL: suppress SIGPIPE per socket so a peer
    // that closes early (e.g. after an oversize line) surfaces as EPIPE,
    // never a signal death.
    const int one = 1;
    (void)::setsockopt(h, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
    (void)h;
#endif
}

bool send_all_native(NativeHandle h, const char* data, std::size_t len) {
    std::size_t sent = 0;
    while (sent < len) {
#ifdef _WIN32
        const int chunk =
            ::send(h, data + sent, static_cast<int>(len - sent), 0);
        if (chunk == SOCKET_ERROR || chunk <= 0) return false;
#else
#ifdef MSG_NOSIGNAL
        const auto chunk =
            ::send(h, data + sent, len - sent, MSG_NOSIGNAL);
#else
        const auto chunk =
            ::send(h, data + sent, len - sent, 0);
#endif
        if (chunk <= 0) return false;
#endif
        sent += static_cast<std::size_t>(chunk);
    }
    return true;
}

struct LineOutcome {
    bool ok{false};
    bool oversize{false};
    std::string line;
};

// Read until '\n' (stripped, with optional preceding '\r' stripped).
// max_bytes is the largest accepted line length excluding '\n'; longer
// lines report oversize without consuming the rest (the caller closes).
LineOutcome recv_line_native(NativeHandle h, std::size_t max_bytes) {
    LineOutcome out;
    std::string buf;
    buf.reserve(1024);
    char tmp[1024];
    const std::size_t limit = max_bytes + 1u;
    for (;;) {
#ifdef _WIN32
        const int n = ::recv(h, tmp, static_cast<int>(sizeof(tmp)), 0);
        if (n == SOCKET_ERROR || n <= 0) return out;
#else
        const auto n = ::recv(h, tmp, sizeof(tmp), 0);
        if (n <= 0) return out;
#endif
        buf.append(tmp, static_cast<std::size_t>(n));
        const auto nl = buf.find('\n');
        if (nl != std::string::npos) {
            std::string line = buf.substr(0, nl);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.size() > max_bytes) {
                out.oversize = true;
                return out;
            }
            out.ok = true;
            out.line = std::move(line);
            return out;
        }
        if (buf.size() > limit) {
            out.oversize = true;
            return out;
        }
    }
}

// Protocol field spellings (see osp/worker.hpp): the reason field is
// "reason" (lowercase) and the detail field is "Detail" (capital D,
// the OSP-COMPUTE-02 acceptance contract). Writers also emit the
// lowercase "detail" alias for OSP-BUILD-05 loopback readers; readers
// accept either spelling.
constexpr std::string_view kReasonField = "reason";
constexpr std::string_view kDetailField = "Detail";
constexpr std::string_view kDetailFieldLegacy = "detail";

std::string lookup_field(const WorkerMessage& m, std::string_view key,
                         std::string_view fallback) {
    const auto it = m.fields.find(std::string(key));
    if (it == m.fields.end()) return std::string(fallback);
    return it->second;
}

std::string lookup_detail(const WorkerMessage& m) {
    const auto it = m.fields.find(std::string(kDetailField));
    if (it != m.fields.end()) return it->second;
    return lookup_field(m, kDetailFieldLegacy, "");
}

WorkerMessage transport_rejection(std::string_view client_id,
                                  std::string detail) {
    WorkerMessage bad;
    bad.type = MessageType::Rejected;
    bad.client_id = std::string(client_id);
    bad.fields[std::string(kReasonField)] =
        std::string(to_string(RejectReason::MalformedMessage));
    bad.fields[std::string(kDetailField)] = "transport: " + detail;
    bad.fields[std::string(kDetailFieldLegacy)] = bad.fields[std::string(kDetailField)];
    return bad;
}

std::string oversize_reply_line() {
    WorkerMessage bad;
    bad.type = MessageType::Rejected;
    bad.fields[std::string(kReasonField)] =
        std::string(to_string(RejectReason::ResourceExhausted));
    bad.fields[std::string(kDetailField)] =
        "request line exceeds the 64 KiB bound - rejected, never truncated";
    bad.fields[std::string(kDetailFieldLegacy)] =
        bad.fields[std::string(kDetailField)];
    return encode_message(bad);
}

}  // namespace

// ---------- client transport ----------

WorkerMessage WorkerTcpTransport::send(const WorkerMessage& msg) const {
    if (!localhost_only_host(cfg_.host) && !cfg_.allow_remote) {
        return transport_rejection(
            msg.client_id, "refusing non-localhost host '" + cfg_.host +
                               "' - localhost-only transport, no connection "
                               "attempted (remote mode not enabled)");
    }
    if (cfg_.port <= 0 || cfg_.port > 65535) {
        return transport_rejection(msg.client_id,
                                   "invalid port - no connection attempted");
    }
    const std::string wire = encode_message(msg);
    const std::size_t cap = cfg_.max_line_bytes == 0
                                ? kWorkerMaxMessageBytes
                                : cfg_.max_line_bytes;
    if (wire.size() > cap) {
        WorkerMessage bad;
        bad.type = MessageType::Rejected;
        bad.client_id = msg.client_id;
        bad.fields[std::string(kReasonField)] =
            std::string(to_string(RejectReason::ResourceExhausted));
        bad.fields[std::string(kDetailField)] =
            "client line exceeds the bound - not sent, never truncated";
        bad.fields[std::string(kDetailFieldLegacy)] =
            bad.fields[std::string(kDetailField)];
        return bad;
    }
    ensure_winsock();
    struct in_addr target {};
    if (!resolve_ipv4(cfg_.host, target)) {
        return transport_rejection(msg.client_id,
                                   "could not resolve host '" + cfg_.host +
                                       "' - no connection attempted");
    }
    NativeHandle sock = kInvalidHandle;
#ifdef _WIN32
    sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
    sock = ::socket(AF_INET, SOCK_STREAM, 0);
#endif
    if (sock == kInvalidHandle) {
        return transport_rejection(msg.client_id,
                                   "socket() failed, error=" +
                                       std::to_string(last_net_error()));
    }
    tune_socket(sock);
    struct Closer {
        NativeHandle h;
        ~Closer() { close_native(h); }
    } closer{sock};
    if (!set_io_timeout(sock, cfg_.io_timeout)) {
        return transport_rejection(msg.client_id, "setsockopt() failed");
    }
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(cfg_.port));
    addr.sin_addr = target;
    if (::connect(sock, reinterpret_cast<struct sockaddr*>(&addr),
                  static_cast<int>(sizeof(addr))) != 0) {
        return transport_rejection(
            msg.client_id, "connect() to " + ipv4_text(target) + ":" +
                               std::to_string(cfg_.port) + " failed, error=" +
                               std::to_string(last_net_error()));
    }
    const std::string framed = wire + "\n";
    if (!send_all_native(sock, framed.data(), framed.size())) {
        return transport_rejection(msg.client_id, "send() failed");
    }
    const LineOutcome reply = recv_line_native(sock, cap);
    if (reply.oversize) {
        return transport_rejection(msg.client_id,
                                   "reply line exceeds the bound");
    }
    if (!reply.ok) {
        return transport_rejection(msg.client_id,
                                   "recv() failed or timed out");
    }
    auto decoded = decode_message(reply.line, kWorkerMaxReplyFields);
    if (!decoded) {
        return transport_rejection(msg.client_id,
                                   "reply line did not decode");
    }
    return *decoded;
}

std::string WorkerTcpTransport::send_line(std::string_view encoded) const {
    if (!localhost_only_host(cfg_.host) && !cfg_.allow_remote) return "";
    if (cfg_.port <= 0 || cfg_.port > 65535) return "";
    const std::size_t cap = cfg_.max_line_bytes == 0
                                ? kWorkerMaxMessageBytes
                                : cfg_.max_line_bytes;
    if (encoded.size() > cap) {
        // Still deliver oversize lines so the server's bound can be
        // exercised hermetically; the server replies resource-exhausted.
        // Fall through to connect and send.
    }
    ensure_winsock();
    NativeHandle sock = kInvalidHandle;
#ifdef _WIN32
    sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
    sock = ::socket(AF_INET, SOCK_STREAM, 0);
#endif
    if (sock == kInvalidHandle) return "";
    tune_socket(sock);
    struct Closer {
        NativeHandle h;
        ~Closer() { close_native(h); }
    } closer{sock};
    if (!set_io_timeout(sock, cfg_.io_timeout)) return "";
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(cfg_.port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(sock, reinterpret_cast<struct sockaddr*>(&addr),
                  static_cast<int>(sizeof(addr))) != 0)
        return "";
    const std::string framed = std::string(encoded) + "\n";
    if (!send_all_native(sock, framed.data(), framed.size())) return "";
    const LineOutcome reply = recv_line_native(sock, cap);
    if (!reply.ok) return "";
    return reply.line;
}

// ---------- server ----------

WorkerTcpServer::WorkerTcpServer(WorkerService& service)
    : WorkerTcpServer(service, Config{}) {}

WorkerTcpServer::WorkerTcpServer(WorkerService& service, Config cfg)
    : service_(service), cfg_(std::move(cfg)) {}

WorkerTcpServer::~WorkerTcpServer() { stop(); }

bool WorkerTcpServer::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_.load()) return true;
    last_error_.clear();
    stop_requested_.store(false);
    ensure_winsock();
    NativeHandle listen_sock = kInvalidHandle;
#ifdef _WIN32
    listen_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
    listen_sock = ::socket(AF_INET, SOCK_STREAM, 0);
#endif
    if (listen_sock == kInvalidHandle) {
        last_error_ = "socket() failed, error=" +
                      std::to_string(last_net_error());
        return false;
    }
    const int one = 1;
#ifdef _WIN32
    ::setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR,
                 reinterpret_cast<const char*>(&one), sizeof(one));
#else
    ::setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    // Port 0 = ephemeral port, assigned by the OS.
    addr.sin_port = htons(static_cast<unsigned short>(
        cfg_.port > 0 && cfg_.port <= 65535 ? cfg_.port : 0));
    if (::inet_pton(AF_INET, cfg_.bind_address.c_str(), &addr.sin_addr) != 1) {
        last_error_ = "bind address '" + cfg_.bind_address +
                      "' is not an IPv4 address";
        close_native(listen_sock);
        return false;
    }
    if (::bind(listen_sock, reinterpret_cast<struct sockaddr*>(&addr),
               static_cast<int>(sizeof(addr))) != 0) {
        last_error_ = "bind() to " + cfg_.bind_address + ":" +
                      std::to_string(cfg_.port) + " failed, error=" +
                      std::to_string(last_net_error());
        close_native(listen_sock);
        return false;
    }
    // Many runner slots connect per message; a short backlog drops their
    // connections under load (connect() then times out on the runner).
    if (::listen(listen_sock, 128) != 0) {
        last_error_ = "listen() failed, error=" +
                      std::to_string(last_net_error());
        close_native(listen_sock);
        return false;
    }
    struct sockaddr_in bound {};
#ifdef _WIN32
    int bound_len = static_cast<int>(sizeof(bound));
#else
    socklen_t bound_len = sizeof(bound);
#endif
    if (::getsockname(listen_sock,
                      reinterpret_cast<struct sockaddr*>(&bound),
                      &bound_len) != 0) {
        last_error_ = "getsockname() failed, error=" +
                      std::to_string(last_net_error());
        close_native(listen_sock);
        return false;
    }
    listen_handle_ = static_cast<std::intptr_t>(listen_sock);
    port_ = static_cast<int>(ntohs(bound.sin_port));
    if (port_ <= 0) {
        last_error_ = "ephemeral port lookup failed";
        close_native(listen_sock);
        listen_handle_ = -1;
        port_ = 0;
        return false;
    }
    running_.store(true);
    try {
        accept_thread_ = std::thread([this] { accept_loop(); });
    } catch (const std::exception& ex) {
        last_error_ = std::string("accept thread failed: ") + ex.what();
        close_native(listen_sock);
        listen_handle_ = -1;
        port_ = 0;
        running_.store(false);
        return false;
    }
    return true;
}

void WorkerTcpServer::stop() {
    running_.exchange(false);
    stop_requested_.store(true);
    if (accept_thread_.joinable()) {
        try {
            accept_thread_.join();
        } catch (...) {
            // join() must not throw past stop()/destruction.
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (listen_handle_ != -1) {
        close_native(static_cast<NativeHandle>(listen_handle_));
        listen_handle_ = -1;
    }
    port_ = 0;
}

bool WorkerTcpServer::running() const { return running_.load(); }

bool WorkerTcpServer::remote_enabled() const {
    struct in_addr a {};
    if (::inet_pton(AF_INET, cfg_.bind_address.c_str(), &a) != 1) return false;
    return a.s_addr != htonl(INADDR_LOOPBACK);
}

int WorkerTcpServer::port() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return port_;
}

std::string WorkerTcpServer::last_error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

void WorkerTcpServer::accept_loop() {
    NativeHandle listen_sock = kInvalidHandle;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (listen_handle_ == -1) return;
        listen_sock = static_cast<NativeHandle>(listen_handle_);
    }
    const std::size_t cap = cfg_.max_line_bytes == 0
                                ? kWorkerMaxMessageBytes
                                : cfg_.max_line_bytes;
    LoopbackTransport local(service_);
    const bool remote = remote_enabled();
    const long poll_ms = cfg_.accept_poll.count() < 1
                             ? 1
                             : static_cast<long>(cfg_.accept_poll.count());
    while (!stop_requested_.load()) {
        fd_set readable{};
        FD_ZERO(&readable);
#ifdef _WIN32
        FD_SET(listen_sock, &readable);
        struct timeval tv {};
        tv.tv_sec = poll_ms / 1000;
        tv.tv_usec = (poll_ms % 1000) * 1000;
        const int ready =
            ::select(0, &readable, nullptr, nullptr, &tv);
#else
        FD_SET(listen_sock, &readable);
        struct timeval tv {};
        tv.tv_sec = poll_ms / 1000;
        tv.tv_usec = (poll_ms % 1000) * 1000;
        const int ready = ::select(
            static_cast<int>(listen_sock) + 1, &readable, nullptr, nullptr,
            &tv);
#endif
        if (stop_requested_.load()) break;
        if (ready <= 0) continue;
#ifdef _WIN32
        if (!FD_ISSET(listen_sock, &readable)) continue;
        NativeHandle conn = ::accept(listen_sock, nullptr, nullptr);
        if (conn == kInvalidHandle) continue;
#else
        if (!FD_ISSET(listen_sock, &readable)) continue;
        NativeHandle conn = ::accept(listen_sock, nullptr, nullptr);
        if (conn == kInvalidHandle) continue;
#endif
        tune_socket(conn);
        // One short-lived connection: peer must be loopback unless remote
        // mode is enabled, one request line, one reply line, close.
        // Sequential handling keeps the hermetic tests deterministic.
        struct ConnCloser {
            NativeHandle h;
            ~ConnCloser() { close_native(h); }
        } conn_closer{conn};
        struct sockaddr_in peer {};
#ifdef _WIN32
        int peer_len = static_cast<int>(sizeof(peer));
#else
        socklen_t peer_len = sizeof(peer);
#endif
        if (::getpeername(conn, reinterpret_cast<struct sockaddr*>(&peer),
                          &peer_len) != 0 ||
            (!remote && peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK))) {
            continue;  // non-loopback or unknown peer: close, no reply
        }
        const std::string peer_text = ipv4_text(peer.sin_addr);
        (void)set_io_timeout(conn, cfg_.io_timeout);
        const LineOutcome req = recv_line_native(conn, cap);
        std::string reply;
        if (req.oversize) {
            reply = oversize_reply_line();
        } else if (!req.ok) {
            continue;  // timeout/close before a full line: no reply
        } else if (auto decoded = decode_message(req.line)) {
            // The observed peer address is authoritative: overwrite any
            // client-supplied value before the service records it.
            decoded->fields[std::string(kWorkerPeerField)] = peer_text;
            reply = encode_message(local.send(*decoded));
        } else {
            reply = local.send_line(req.line);
        }
        const std::string framed = reply + "\n";
        (void)send_all_native(conn, framed.data(), framed.size());
    }
}

// ---------- worker agent ----------

WorkerAgent::WorkerAgent(
    std::function<WorkerMessage(const WorkerMessage&)> send_fn,
    std::string token, std::string worker_id, PayloadVault& local_vault,
    EngineRun run)
    : send_fn_(std::move(send_fn)),
      token_(std::move(token)),
      worker_id_(std::move(worker_id)),
      vault_(&local_vault),
      run_(std::move(run)) {}

WorkerMessage WorkerAgent::base(MessageType type) const {
    WorkerMessage m;
    m.type = type;
    m.token = token_;
    m.client_id = worker_id_;
    return m;
}

WorkerAgent::Outcome WorkerAgent::poll_once() {
    Outcome out;
    if (!send_fn_ || !vault_) {
        out.detail = "agent misconfigured - no transport or vault";
        return out;
    }
    WorkerMessage claim = base(MessageType::Claim);
    WorkerMessage reply = send_fn_(claim);
    if (reply.type == MessageType::Rejected) {
        const std::string reason =
            lookup_field(reply, kReasonField, "(no reason)");
        const std::string detail = lookup_detail(reply);
        // Coordinator-level denials name jobs that exist but must not
        // run: report had_work so run_until_empty does not spin, but
        // never execute.
        if (reason == "policy-denied" || reason == "payload-missing") {
            out.had_work = true;
            out.detail = "claim denied by coordinator (" + reason + "): " +
                         detail + " - not executed";
            return out;
        }
        out.detail =
            "claim rejected (" + reason + "): " + detail + " - no work taken";
        return out;
    }
    if (reply.type != MessageType::Ack) {
        out.detail = "unexpected claim reply - no work taken";
        return out;
    }
    const std::string job_id = lookup_field(reply, "job_id", "");
    if (job_id.empty()) {
        out.detail = "no available job";
        return out;
    }
    out.had_work = true;
    out.job_id = job_id;
    const std::string payload_ref = lookup_field(reply, "payload_ref", "");
    const std::string lease_id = lookup_field(reply, "lease_id", "");
    if (payload_ref.empty() || lease_id.empty()) {
        out.detail = "malformed claim ack for job " + job_id +
                     " - not executed, lease left to expire";
        return out;
    }
    auto req = vault_->get(payload_ref);
    bool transferred = false;
    if (!req) {
        // OSP-UI-02: a coordinator with payload transfer enabled ships the
        // request with the claim; it is re-checked against the allowlist
        // below before anything runs.
        const std::string shipped = lookup_field(reply, "payload", "");
        if (!shipped.empty()) {
            req = decode_calc_request(shipped);
            if (!req) {
                out.detail = "transferred payload for job " + job_id +
                             " did not decode - not executed, lease left "
                             "to expire";
                return out;
            }
            transferred = true;
        }
    }
    if (!req) {
        out.detail = "payload '" + payload_ref + "' missing from the "
                     "worker-local vault for job " + job_id +
                     " (no transferred payload) - not executed, lease left "
                     "to expire";
        return out;
    }
    const auto policy = validate_worker_calc(*req);
    if (!policy.empty()) {
        out.detail = "job " + job_id + " denied by the worker-local "
                     "allowlist (" + policy.front().field + ": " +
                     policy.front().message + ") - not executed, lease left "
                     "to expire";
        return out;
    }
    if (!run_) {
        out.detail = "job " + job_id +
                     " allowlisted but no EngineRun hook injected (offline "
                     "build) - not executed, lease left to expire";
        return out;
    }
    // Keep the lease alive while the engine runs: a part can take longer than
    // one lease, and an expired lease requeues it and discards the result. If
    // this process dies the renewals stop and the lease still expires.
    struct LeaseKeeper {
        std::mutex mu;
        std::condition_variable cv;
        bool stop = false;
        std::thread th;
        ~LeaseKeeper() {
            {
                std::lock_guard<std::mutex> l(mu);
                stop = true;
            }
            cv.notify_all();
            if (th.joinable()) th.join();
        }
    } keeper;
    const long long lease_ms = std::atoll(lookup_field(reply, "lease_ms", "0").c_str());
    if (lease_ms > 0) {
        const auto every = std::chrono::milliseconds(std::clamp<long long>(lease_ms / 3, 200, 60000));
        keeper.th = std::thread([this, &keeper, every, job_id, lease_id] {
            std::unique_lock<std::mutex> l(keeper.mu);
            while (!keeper.cv.wait_for(l, every, [&] { return keeper.stop; })) {
                l.unlock();
                WorkerMessage m = base(MessageType::Renew);
                m.fields["job_id"] = job_id;
                m.fields["lease_id"] = lease_id;
                const WorkerMessage r = send_fn_(m);
                l.lock();
                // Cancelled or lost lease: nothing left to renew. A transport
                // failure (coordinator busy) is tried again next time.
                if (r.type == MessageType::Rejected &&
                    lookup_detail(r).rfind("transport:", 0) != 0)
                    return;
            }
        });
    }
    CalcResult raw;
    try {
        raw = run_calculation(*req, run_);
    } catch (const std::exception& ex) {
        out.detail = std::string("reviewed adapter threw for job ") + job_id +
                     ": " + ex.what() + " - result not submitted, lease left "
                     "to expire";
        return out;
    } catch (...) {
        out.detail = "reviewed adapter threw for job " + job_id +
                     " - result not submitted, lease left to expire";
        return out;
    }
    WorkerMessage res = base(MessageType::Result);
    res.fields["job_id"] = job_id;
    res.fields["lease_id"] = lease_id;
    res.result = raw;
    WorkerMessage ack = send_fn_(res);
    // A transport failure (coordinator busy, connect timed out) must not
    // lose a finished result: retry with backoff. A result the coordinator
    // did receive is rejected harmlessly on retry (lease already released).
    for (int attempt = 0; attempt < 6 && ack.type == MessageType::Rejected &&
                          lookup_detail(ack).rfind("transport:", 0) == 0 &&
                          lookup_detail(ack).find("refusing") == std::string::npos;
         ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500) * (1 << attempt));
        ack = send_fn_(res);
    }
    out.executed = true;
    if (ack.type == MessageType::Ack) {
        out.result_accepted = true;
        out.detail = "job " + job_id +
                     " executed via the reviewed adapter seam and accepted" +
                     (transferred ? " (payload transferred from coordinator)"
                                  : "");
    } else {
        const std::string reason =
            lookup_field(ack, kReasonField, "(no reason)");
        const std::string detail = lookup_detail(ack);
        out.detail = "job " + job_id +
                     " executed via the reviewed adapter seam but the "
                     "coordinator rejected the result (" +
                     reason + "): " + detail;
    }
    return out;
}

std::vector<WorkerAgent::Outcome> WorkerAgent::run_until_empty(int max_polls) {
    std::vector<Outcome> out;
    if (max_polls <= 0) return out;
    for (int i = 0; i < max_polls; ++i) {
        Outcome one = poll_once();
        const bool had = one.had_work;
        out.push_back(std::move(one));
        if (!had) break;
    }
    return out;
}

EngineRun make_synthetic_engine_run() {
    return [](const CalcRequest& q) {
        CalcResult r;
        r.request_id = q.request_id;
        r.engine = q.engine;
        r.status = CalcStatus::Completed;
        r.engine_version = "osp-synthetic-runner-1";
        r.detail = "synthetic demo energies (deterministic hash) - not a "
                   "chemistry result";
        for (const auto& sp : q.species_ids) {
            // FNV-1a over method + species: stable across hosts/builds.
            std::uint64_t h = 1469598103934665603ull;
            for (char ch : q.method + "|" + sp) {
                h ^= static_cast<unsigned char>(ch);
                h *= 1099511628211ull;
            }
            CalcEnergy e;
            e.species_id = sp;
            e.energy_kj_per_mol = TriValue<double>{
                -1000.0 - static_cast<double>(h % 900000) / 10.0,
                "synthetic:osp-synthetic-runner-1"};
            e.convergence = "scf-converged";
            r.energies.push_back(e);
        }
        return r;
    };
}

std::string_view worker_net_provenance() noexcept {
    return "osp-worker-net-v1 (OSP-COMPUTE-02, OSP-UI-01): opt-in TCP, "
           "localhost-only by default (127.0.0.1, one request per "
           "connection); remote peers only with an explicit non-loopback "
           "bind or allow_remote client; same typed messages + token auth + "
           "64 KiB bounds + leases + verified results as loopback; server-"
           "observed peer roster; no TLS, no autostart";
}

std::string_view worker_agent_provenance() noexcept {
    return "osp-worker-agent-v1 (OSP-COMPUTE-02): claim -> worker-local "
           "vault resolve -> allowlist enforce -> run_calculation reviewed "
           "seam -> lease-scoped submit; non-allowlisted, locally-missing "
           "or hookless jobs never execute";
}

}  // namespace osp
