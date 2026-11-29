// Organic Synthesis Planner - opt-in remote compute worker implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/worker.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <sstream>
#include <utility>

namespace osp {

// Wire codes for engine kinds and calc statuses (shared with the codec).
[[nodiscard]] std::string engine_kind_code(EngineKind e);
[[nodiscard]] std::optional<EngineKind> engine_kind_from_code(std::string_view s);
[[nodiscard]] std::string calc_status_code(CalcStatus s);
[[nodiscard]] std::optional<CalcStatus> calc_status_from_code(std::string_view s);

namespace {

// ---------- base64url (no padding) ----------

constexpr char kB64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string b64_encode(std::string_view in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    std::size_t i = 0;
    while (i + 3 <= in.size()) {
        const std::uint32_t v = (static_cast<unsigned char>(in[i]) << 16) |
                                (static_cast<unsigned char>(in[i + 1]) << 8) |
                                static_cast<unsigned char>(in[i + 2]);
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(kB64[(v >> 6) & 63]);
        out.push_back(kB64[v & 63]);
        i += 3;
    }
    const std::size_t rem = in.size() - i;
    if (rem == 1) {
        const std::uint32_t v = static_cast<unsigned char>(in[i]) << 16;
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
    } else if (rem == 2) {
        const std::uint32_t v = (static_cast<unsigned char>(in[i]) << 16) |
                                (static_cast<unsigned char>(in[i + 1]) << 8);
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(kB64[(v >> 6) & 63]);
    }
    return out;
}

int b64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

std::optional<std::string> b64_decode(std::string_view in) {
    if (in.size() % 4 == 1) return std::nullopt;
    std::string out;
    out.reserve(in.size() / 4 * 3);
    std::uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        const int v = b64_value(c);
        if (v < 0) return std::nullopt;
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xFF));
        }
    }
    // A well-formed unpadded base64 stream leaves 0, 2 or 4 bits consumed
    // as trailing zero padding of the last partial group; 4+ leftover bits
    // would mean non-zero garbage bits -> malformed.
    if (bits > 4) return std::nullopt;
    return out;
}

// Constant-time token comparison (length-hiding is not required for a
// shared secret of fixed length; the bytes are compared without early exit).
bool constant_time_equal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i]) ^
                static_cast<unsigned char>(b[i]);
    return diff == 0;
}

std::string tri_to_str(const TriValue<double>& t) {
    if (!t.known()) return std::string("u|") + b64_encode(t.source);
    std::ostringstream os;
    os.precision(17);
    os << *t.value;
    return std::string("k|") + os.str() + "|" + b64_encode(t.source);
}

std::optional<TriValue<double>> tri_from_str(std::string_view s) {
    TriValue<double> t;
    const auto bar = s.find('|');
    if (bar == std::string_view::npos || (s[0] != 'k' && s[0] != 'u'))
        return std::nullopt;
    const std::string_view rest = s.substr(bar + 1);
    if (s[0] == 'u') {
        auto src = b64_decode(rest);
        if (!src) return std::nullopt;
        t.source = std::move(*src);
        return t;  // value stays nullopt == unknown
    }
    const auto bar2 = rest.find('|');
    if (bar2 == std::string_view::npos) return std::nullopt;
    double v = 0.0;
    try {
        v = std::stod(std::string(rest.substr(0, bar2)));
    } catch (const std::exception&) {
        return std::nullopt;
    }
    auto src = b64_decode(rest.substr(bar2 + 1));
    if (!src) return std::nullopt;
    t.value = v;
    t.source = std::move(*src);
    return t;
}

std::string calc_to_str(const CalcResult& r) {
    std::ostringstream os;
    os.precision(17);
    os << b64_encode(r.request_id) << ';' << engine_kind_code(r.engine) << ';'
       << calc_status_code(r.status) << ';' << b64_encode(r.engine_version)
       << ';' << b64_encode(r.detail) << ';' << r.wall_seconds << ";energies:";
    for (std::size_t i = 0; i < r.energies.size(); ++i) {
        if (i) os << ',';
        os << b64_encode(r.energies[i].species_id) << ':'
           << tri_to_str(r.energies[i].energy_kj_per_mol) << ':'
           << b64_encode(r.energies[i].convergence);
    }
    return os.str();
}

std::optional<CalcResult> calc_from_str(std::string_view s) {
    // Split on ';' - exactly six scalar fields then the energies section.
    std::array<std::string_view, 7> parts{};
    std::size_t idx = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == ';') {
            if (idx >= parts.size()) return std::nullopt;
            parts[idx++] = s.substr(start, i - start);
            start = i + 1;
        }
    }
    if (idx != parts.size()) return std::nullopt;
    CalcResult r;
    auto rid = b64_decode(parts[0]);
    auto ver = b64_decode(parts[3]);
    auto det = b64_decode(parts[4]);
    if (!rid || !ver || !det) return std::nullopt;
    r.request_id = std::move(*rid);
    auto ekind = engine_kind_from_code(parts[1]);
    if (!ekind) return std::nullopt;
    r.engine = *ekind;
    auto status = calc_status_from_code(parts[2]);
    if (!status) return std::nullopt;
    r.status = *status;
    r.engine_version = std::move(*ver);
    r.detail = std::move(*det);
    try {
        r.wall_seconds = std::stod(std::string(parts[5]));
    } catch (const std::exception&) {
        return std::nullopt;
    }
    constexpr std::string_view kPrefix = "energies:";
    if (parts[6].substr(0, kPrefix.size()) != kPrefix) return std::nullopt;
    std::string_view energies = parts[6].substr(kPrefix.size());
    if (!energies.empty()) {
        std::size_t epos = 0;
        while (epos <= energies.size()) {
            const auto comma = energies.find(',', epos);
            const std::string_view item = energies.substr(
                epos, comma == std::string_view::npos
                           ? std::string_view::npos : comma - epos);
            // item = species:trivalue:convergence (trivalue has one '|')
            const auto c1 = item.find(':');
            const auto c2 = item.rfind(':');
            if (c1 == std::string_view::npos || c2 == c1) return std::nullopt;
            auto sp = b64_decode(item.substr(0, c1));
            auto conv = b64_decode(item.substr(c2 + 1));
            auto tri = tri_from_str(item.substr(c1 + 1, c2 - c1 - 1));
            if (!sp || !conv || !tri) return std::nullopt;
            CalcEnergy e;
            e.species_id = std::move(*sp);
            e.energy_kj_per_mol = std::move(*tri);
            e.convergence = std::move(*conv);
            r.energies.push_back(std::move(e));
            if (comma == std::string_view::npos) break;
            epos = comma + 1;
        }
    }
    return r;
}

}  // namespace

// ---------- engine/calc status wire codes ----------

std::string engine_kind_code(EngineKind e) { return std::string(to_string(e)); }
std::optional<EngineKind> engine_kind_from_code(std::string_view s) {
    if (s == "rdkit") return EngineKind::Rdkit;
    if (s == "tblite") return EngineKind::Tblite;
    if (s == "xtb") return EngineKind::Xtb;
    if (s == "cp2k") return EngineKind::Cp2k;
    if (s == "psi4") return EngineKind::Psi4;
    return std::nullopt;
}
std::string calc_status_code(CalcStatus s) { return std::string(to_string(s)); }
std::optional<CalcStatus> calc_status_from_code(std::string_view s) {
    if (s == "completed") return CalcStatus::Completed;
    if (s == "engine-unavailable") return CalcStatus::EngineUnavailable;
    if (s == "failed") return CalcStatus::Failed;
    if (s == "timeout") return CalcStatus::Timeout;
    if (s == "invalid-output") return CalcStatus::InvalidOutput;
    return std::nullopt;
}

// ---------- codec ----------

std::string encode_message(const WorkerMessage& msg) {
    std::string out = std::string(to_string(msg.type));
    out += '|'; out += b64_encode(msg.token);
    out += '|'; out += b64_encode(msg.client_id);
    out += '|'; out += b64_encode(msg.result ? calc_to_str(*msg.result) : "");
    out += '|';
    bool first = true;
    for (const auto& [k, v] : msg.fields) {
        if (!first) out += '&';  // separator BETWEEN pairs only: a trailing
                                 // '&' would decode as an empty pair
        first = false;
        out += b64_encode(k); out += '='; out += b64_encode(v);
    }
    return out;
}

std::optional<WorkerMessage> decode_message(std::string_view line) {
    // Split into exactly 5 '|'-separated sections.
    std::array<std::string_view, 5> sec{};
    std::size_t idx = 0, start = 0;
    for (std::size_t i = 0; i <= line.size(); ++i) {
        if (i == line.size() || line[i] == '|') {
            if (idx >= sec.size()) return std::nullopt;
            sec[idx++] = line.substr(start, i - start);
            start = i + 1;
        }
    }
    if (idx != sec.size()) return std::nullopt;

    WorkerMessage msg;
    // A wire type the service never receives is still a *known* protocol
    // type: decode it and let handle() reject it with an explicit reason
    // (unknown-message-type), instead of dropping it as malformed.
    if (sec[0] == "hello")    msg.type = MessageType::Hello;
    else if (sec[0] == "submit")  msg.type = MessageType::Submit;
    else if (sec[0] == "claim")   msg.type = MessageType::Claim;
    else if (sec[0] == "renew")   msg.type = MessageType::Renew;
    else if (sec[0] == "cancel")  msg.type = MessageType::Cancel;
    else if (sec[0] == "status")  msg.type = MessageType::Status;
    else if (sec[0] == "result")  msg.type = MessageType::Result;
    else if (sec[0] == "ack")     msg.type = MessageType::Ack;
    else if (sec[0] == "rejected") msg.type = MessageType::Rejected;
    else return std::nullopt;  // not a protocol type at all -> malformed

    auto token = b64_decode(sec[1]);
    auto client = b64_decode(sec[2]);
    auto result_s = b64_decode(sec[3]);
    if (!token || !client || !result_s) return std::nullopt;
    msg.token = std::move(*token);
    msg.client_id = std::move(*client);
    if (!result_s->empty()) {
        auto r = calc_from_str(*result_s);
        if (!r) return std::nullopt;
        msg.result = std::move(*r);
    }
    std::string_view fields = sec[4];
    if (!fields.empty()) {
        std::size_t pos = 0;
        while (pos <= fields.size()) {
            const auto amp = fields.find('&', pos);
            const std::string_view pair = fields.substr(
                pos, amp == std::string_view::npos
                         ? std::string_view::npos : amp - pos);
            const auto eq = pair.find('=');
            if (eq == std::string_view::npos)
                return std::nullopt;  // empty pair (e.g. trailing '&')
            auto k = b64_decode(pair.substr(0, eq));
            auto v = b64_decode(pair.substr(eq + 1));
            if (!k || !v) return std::nullopt;
            msg.fields[std::move(*k)] = std::move(*v);
            if (amp == std::string_view::npos) break;
            pos = amp + 1;
        }
    }
    return msg;
}

// ---------- payload vault ----------

std::string PayloadVault::put(const std::string& job_key, CalcRequest request) {
    const std::string ref = "pay-" + job_key;
    std::lock_guard<std::mutex> lock(mutex_);
    by_ref_[ref] = std::move(request);
    return ref;
}

std::optional<CalcRequest> PayloadVault::get(std::string_view payload_ref) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = by_ref_.find(std::string(payload_ref));
    if (it == by_ref_.end()) return std::nullopt;
    return it->second;
}

std::size_t PayloadVault::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return by_ref_.size();
}

// ---------- service ----------

WorkerService::WorkerService(Config cfg, PayloadVault& vault)
    : cfg_(std::move(cfg)), vault_(vault),
      scheduler_(cfg_.workers == 0 ? 1u : cfg_.workers) {}

void WorkerService::set_job_body_factory(JobBodyFactory factory) {
    std::lock_guard<std::mutex> lock(mutex_);
    body_factory_ = std::move(factory);
}

bool WorkerService::authorised(const WorkerMessage& msg) const {
    return constant_time_equal(msg.token, cfg_.auth_token);
}

WorkerMessage WorkerService::ack(std::string_view client_id) const {
    WorkerMessage r;
    r.type = MessageType::Ack;
    r.client_id = std::string(client_id);
    return r;
}

WorkerMessage WorkerService::reject(std::string_view client_id,
                                    RejectReason reason,
                                    std::string detail) const {
    WorkerMessage r;
    r.type = MessageType::Rejected;
    r.client_id = std::string(client_id);
    r.fields["reason"] = std::string(to_string(reason));
    r.fields["detail"] = std::move(detail);
    return r;
}

WorkerService::TrackedJob* WorkerService::find_locked(std::string_view job_id) {
    auto it = jobs_.find(std::string(job_id));
    return it == jobs_.end() ? nullptr : &it->second;
}

void WorkerService::expire_leases_locked(std::chrono::steady_clock::time_point now) {
    for (auto& [id, job] : jobs_) {
        // Per-job deadline: enforced at every service touch, independent of
        // the cooperative scheduler path. Explicit, never silent.
        if ((job.state == TrackedState::WaitingPayload ||
             job.state == TrackedState::Queued ||
             job.state == TrackedState::Leased) &&
            job.has_deadline && now >= job.deadline) {
            job.state = TrackedState::Expired;
            job.lease.reset();
            job.detail = "per-job deadline passed - job not executed "
                         "further, result stays unknown";
            continue;
        }
        if (job.state == TrackedState::Leased && job.lease &&
            !job.lease->live(now)) {
            // Lease lapsed: the job returns to the queue for retry. The
            // stale lease id can no longer submit a result.
            job.state = TrackedState::Queued;
            job.lease.reset();
            job.detail = "lease expired - job requeued for retry";
        }
    }
}

WorkerMessage WorkerService::handle(const WorkerMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    expire_leases_locked(std::chrono::steady_clock::now());

    if (!authorised(msg))
        return reject(msg.client_id, RejectReason::Unauthorised,
                      "token check failed - message not processed");

    switch (msg.type) {
        case MessageType::Hello: {
            WorkerMessage r = ack(msg.client_id);
            r.fields["service"] = cfg_.service_name;
            r.fields["lease_ms"] = std::to_string(cfg_.lease_duration.count());
            return r;
        }
        case MessageType::Submit: {
            const auto it_id = msg.fields.find("job_id");
            const auto it_ref = msg.fields.find("payload_ref");
            const auto it_dl = msg.fields.find("deadline_ms");
            if (it_id == msg.fields.end() || it_ref == msg.fields.end() ||
                it_dl == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "submit requires job_id, payload_ref, "
                              "deadline_ms");
            if (jobs_.count(it_id->second))
                return reject(msg.client_id, RejectReason::DuplicateJobId,
                              "job id already known: " + it_id->second);
            long long deadline_ms = 0;
            try {
                deadline_ms = std::stoll(it_dl->second);
            } catch (const std::exception&) {
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "deadline_ms is not an integer");
            }
            if (deadline_ms < 0)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "deadline_ms must be >= 0");
            TrackedJob job;
            job.job_id = it_id->second;
            job.payload_ref = it_ref->second;
            job.state = TrackedState::WaitingPayload;
            job.submitted = std::chrono::steady_clock::now();
            job.deadline = std::chrono::steady_clock::now() +
                           std::chrono::milliseconds(deadline_ms);
            job.has_deadline = deadline_ms > 0;
            job.detail = "deadline_ms=" + std::to_string(deadline_ms);
            jobs_.emplace(job.job_id, std::move(job));
            return ack(msg.client_id);
        }
        case MessageType::Claim: {
            // Optional targeted claim: fields["job_id"] names one job;
            // without it the oldest queued job (map order) is claimed.
            const auto want = msg.fields.find("job_id");
            const bool targeted =
                want != msg.fields.end() && !want->second.empty();
            for (auto& [id, job] : jobs_) {
                if (targeted && id != want->second) continue;
                if (job.state == TrackedState::WaitingPayload) {
                    job.request = vault_.get(job.payload_ref);
                    if (!job.request) {
                        // Payload not in the vault: explicit, never guessed.
                        // The job stays waiting so the client can repair the
                        // payload and retry the claim.
                        return reject(msg.client_id,
                                      RejectReason::PayloadMissing,
                                      "payload ref not found for job " + id);
                    }
                    job.state = TrackedState::Queued;
                }
                if (job.state != TrackedState::Queued) continue;
                JobLease lease;
                lease.job_id = job.job_id;
                lease.lease_id = "lsn-" + std::to_string(++lease_counter_);
                lease.worker_id = msg.client_id;
                lease.expires = std::chrono::steady_clock::now() +
                                cfg_.lease_duration;
                job.lease = lease;
                job.state = TrackedState::Leased;
                ++job.claim_count;
                WorkerMessage r = ack(msg.client_id);
                r.fields["job_id"] = job.job_id;
                r.fields["payload_ref"] = job.payload_ref;
                r.fields["lease_id"] = lease.lease_id;
                r.fields["lease_ms"] = std::to_string(cfg_.lease_duration.count());
                r.fields["claim_count"] = std::to_string(job.claim_count);
                return r;
            }
            if (targeted)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job to claim: " + want->second);
            WorkerMessage r = ack(msg.client_id);
            r.fields["job_id"] = "";  // nothing available
            return r;
        }
        case MessageType::Renew: {
            const auto it_id = msg.fields.find("job_id");
            const auto it_ls = msg.fields.find("lease_id");
            if (it_id == msg.fields.end() || it_ls == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "renew requires job_id and lease_id");
            TrackedJob* job = find_locked(it_id->second);
            if (!job)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job: " + it_id->second);
            if (!job->lease)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "job is not currently leased");
            if (job->lease->lease_id != it_ls->second)
                return reject(msg.client_id, RejectReason::LeaseMismatch,
                              "lease id does not match the current lease");
            job->lease->expires = std::chrono::steady_clock::now() +
                                  cfg_.lease_duration;
            WorkerMessage r = ack(msg.client_id);
            r.fields["lease_ms"] =
                std::to_string(cfg_.lease_duration.count());
            return r;
        }
        case MessageType::Cancel: {
            const auto it_id = msg.fields.find("job_id");
            if (it_id == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "cancel requires job_id");
            TrackedJob* job = find_locked(it_id->second);
            if (!job)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job: " + it_id->second);
            if (job->state == TrackedState::Done)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "job already finished - cancellation too late");
            if (job->state == TrackedState::Expired)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "job already hit its per-job deadline");
            job->state = TrackedState::Cancelled;
            job->lease.reset();
            job->detail = "cancelled by client";
            return ack(msg.client_id);
        }
        case MessageType::Status: {
            const auto it_id = msg.fields.find("job_id");
            if (it_id == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "status requires job_id");
            TrackedJob* job = find_locked(it_id->second);
            if (!job)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job: " + it_id->second);
            WorkerMessage r = ack(msg.client_id);
            switch (job->state) {
                case TrackedState::WaitingPayload: r.fields["state"] = "waiting-payload"; break;
                case TrackedState::Queued:         r.fields["state"] = "queued"; break;
                case TrackedState::Leased:         r.fields["state"] = "leased"; break;
                case TrackedState::Done:           r.fields["state"] = "done"; break;
                case TrackedState::Cancelled:      r.fields["state"] = "cancelled"; break;
                case TrackedState::Expired:        r.fields["state"] = "expired"; break;
            }
            r.fields["detail"] = job->detail;
            r.fields["claim_count"] = std::to_string(job->claim_count);
            if (job->result)
                r.fields["result_status"] = to_string(job->result->status);
            return r;
        }
        case MessageType::Result: {
            const auto it_id = msg.fields.find("job_id");
            const auto it_ls = msg.fields.find("lease_id");
            if (it_id == msg.fields.end() || it_ls == msg.fields.end())
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "result requires job_id and lease_id");
            if (!msg.result)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "result message carries no result payload");
            TrackedJob* job = find_locked(it_id->second);
            if (!job)
                return reject(msg.client_id, RejectReason::UnknownJob,
                              "no such job: " + it_id->second);
            if (job->state == TrackedState::Cancelled)
                return reject(msg.client_id, RejectReason::MalformedMessage,
                              "job was cancelled - result not accepted");
            if (job->state == TrackedState::Expired)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "job hit its per-job deadline - result not "
                              "accepted, value stays unknown");
            // A second result on a finished (Done) job must not overwrite
            // the first accepted result: require a live lease.
            if (!job->lease)
                return reject(msg.client_id, RejectReason::LeaseExpired,
                              "no live lease - requeue happened, submit "
                              "again after re-claim");
            if (job->lease->lease_id != it_ls->second)
                return reject(msg.client_id, RejectReason::LeaseMismatch,
                              "stale lease id cannot submit a result");
            // Result validation: the payload must echo the job's request
            // (id + engine) and pass the trust gate (no unknown or
            // non-converged energies in a Completed payload).
            const CalcResult& res = *msg.result;
            if (!job->request || res.request_id != job->request->request_id ||
                res.engine != job->request->engine) {
                return reject(msg.client_id,
                              RejectReason::ResultValidationFailed,
                              "result did not echo the job's request_id/"
                              "engine - not accepted");
            }
            if (res.status == CalcStatus::Completed) {
                for (const auto& en : res.energies) {
                    if (!en.energy_kj_per_mol.known() ||
                        en.convergence != "scf-converged") {
                        return reject(msg.client_id,
                                      RejectReason::ResultValidationFailed,
                                      "completed result carries unknown or "
                                      "non-converged energies - not accepted");
                    }
                }
            }
            job->result = res;
            job->state = TrackedState::Done;
            job->detail = "result accepted after lease + validation checks";
            job->lease.reset();
            return ack(msg.client_id);
        }
        case MessageType::Ack:
        case MessageType::Rejected:
            return reject(msg.client_id, RejectReason::UnknownMessageType,
                          "service does not accept reply-type messages");
    }
    return reject(msg.client_id, RejectReason::UnknownMessageType,
                  "unreachable message type");
}

void WorkerService::run_until_idle() { scheduler_.wait_idle(); }

std::optional<JobLease> WorkerService::lease_for(std::string_view job_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = jobs_.find(std::string(job_id));
    if (it == jobs_.end()) return std::nullopt;
    return it->second.lease;
}

// ---------- loopback transport ----------

WorkerMessage LoopbackTransport::send(const WorkerMessage& msg) {
    const std::string wire = encode_message(msg);
    const std::string reply_wire = send_line(wire);
    auto reply = decode_message(reply_wire);
    if (!reply) {
        WorkerMessage bad;
        bad.type = MessageType::Rejected;
        bad.fields["reason"] = "malformed-message";
        bad.fields["detail"] = "service reply failed to decode";
        return bad;
    }
    return *reply;
}

std::string LoopbackTransport::send_line(std::string_view encoded) {
    auto msg = decode_message(encoded);
    if (!msg) {
        // A line that decodes structurally but names no protocol type is
        // reported as unknown-message-type (the codec cannot tell the two
        // apart, and the explicit reason keeps the audit trail honest);
        // structurally broken lines stay malformed-message.
        const std::string head(encoded.substr(0, encoded.find('|')));
        static const std::array<std::string_view, 9> kKnown = {
            "hello", "submit", "claim", "renew", "cancel",
            "status", "result", "ack", "rejected"};
        const bool known_type =
            std::find(kKnown.begin(), kKnown.end(), head) != kKnown.end();
        WorkerMessage bad;
        bad.type = MessageType::Rejected;
        bad.fields["reason"] = std::string(to_string(
            known_type ? RejectReason::UnknownMessageType
                       : RejectReason::MalformedMessage));
        bad.fields["detail"] = known_type
                                   ? "wire names no protocol message type"
                                   : "request line did not decode";
        return encode_message(bad);
    }
    return encode_message(service_.handle(*msg));
}

// ---------- client ----------

WorkerMessage WorkerClient::base(MessageType type) const {
    WorkerMessage m;
    m.type = type;
    m.token = token_;
    m.client_id = client_id_;
    return m;
}

WorkerMessage WorkerClient::transact(WorkerMessage msg) const {
    return transport_->send(msg);
}

bool WorkerClient::hello() {
    auto r = transact(base(MessageType::Hello));
    return r.type == MessageType::Ack;
}

WorkerMessage WorkerClient::submit(std::string job_id, std::string payload_ref,
                                   long long deadline_ms) {
    WorkerMessage m = base(MessageType::Submit);
    m.fields["job_id"] = std::move(job_id);
    m.fields["payload_ref"] = std::move(payload_ref);
    m.fields["deadline_ms"] = std::to_string(deadline_ms);
    return transact(std::move(m));
}

WorkerMessage WorkerClient::claim() { return transact(base(MessageType::Claim)); }

WorkerMessage WorkerClient::renew(std::string job_id, std::string lease_id) {
    WorkerMessage m = base(MessageType::Renew);
    m.fields["job_id"] = std::move(job_id);
    m.fields["lease_id"] = std::move(lease_id);
    return transact(std::move(m));
}

WorkerMessage WorkerClient::submit_result(std::string job_id,
                                          std::string lease_id,
                                          const CalcResult& result) {
    WorkerMessage m = base(MessageType::Result);
    m.fields["job_id"] = std::move(job_id);
    m.fields["lease_id"] = std::move(lease_id);
    m.result = result;
    return transact(std::move(m));
}

WorkerMessage WorkerClient::cancel(std::string job_id) {
    WorkerMessage m = base(MessageType::Cancel);
    m.fields["job_id"] = std::move(job_id);
    return transact(std::move(m));
}

WorkerMessage WorkerClient::status(std::string job_id) {
    WorkerMessage m = base(MessageType::Status);
    m.fields["job_id"] = std::move(job_id);
    return transact(std::move(m));
}

std::string_view worker_protocol_provenance() noexcept {
    return "osp-worker-protocol-v1: loopback transport (no sockets opened), "
           "token auth with constant-time compare, payload refs only on the "
           "wire (calculation payloads stay in the local vault), per-job "
           "deadline, bounded leases with renewal and requeue-on-expiry, "
           "lease-scoped verified results";
}

}  // namespace osp
