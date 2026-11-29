// Organic Synthesis Planner - local evidence-assistant inference adapter
// (OSP-BUILD-06, hardened by OSP-MODEL-01).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/inference.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <sstream>
#include <string>

namespace osp {
namespace {

// Curated supported-chemistry families. Deliberately narrow: this milestone
// only supports the reviewed/synthetic demo families, and the gate is a
// conservative allow-list so an unknown query is refused rather than guessed.
constexpr std::string_view kSupportedFamilies[] = {
    "amide coupling",
    "amide",
    "ester",
    "reduction",
    "oxidation",
    "protecting group",
    "workup",
    "solvent",
    "route",
    "reagent",
    "step",
    "hazard",
    "evidence",
    "yield",
    "purification",
};

std::string lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        out.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

std::string trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end &&
           std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

bool starts_with_ci(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) {
        return false;
    }
    return lower(text.substr(0, prefix.size())) == lower(prefix);
}

}  // namespace

const char* to_string(InferenceStatus status) {
    switch (status) {
        case InferenceStatus::Ok: return "ok";
        case InferenceStatus::Unreachable: return "unreachable";
        case InferenceStatus::Malformed: return "malformed";
        case InferenceStatus::Refused: return "refused";
        case InferenceStatus::OverBudget: return "over-budget";
        case InferenceStatus::Abstained: return "abstained";
    }
    return "unknown";
}

const char* to_string(CitationVerdict verdict) {
    switch (verdict) {
        case CitationVerdict::CitedKnown: return "cited-known";
        case CitationVerdict::Uncited: return "uncited";
        case CitationVerdict::UnknownSource: return "unknown-source";
    }
    return "unknown";
}

bool InferenceResult::all_claims_validated() const {
    if (claims.empty()) {
        return false;  // no validated claim => nothing to present
    }
    return std::all_of(claims.begin(), claims.end(),
                       [](const InferenceClaim& claim) {
                           return claim.validated && !claim.source_id.empty();
                       });
}

std::vector<InferenceClaim> InferenceResult::unvalidated_claims() const {
    std::vector<InferenceClaim> out;
    for (const auto& claim : claims) {
        if (!claim.validated || claim.source_id.empty()) {
            out.push_back(claim);
        }
    }
    return out;
}

std::string InferenceEndpointConfig::endpoint_label() const {
    std::ostringstream out;
    out << runtime << '/' << model << ' ' << quantization << " @" << host << ':'
        << port << " ctx=" << context_size << " gpu-layers="
        << (n_gpu_layers < 0 ? std::string("auto")
                             : std::to_string(n_gpu_layers))
        << " slots=" << slots << " fa=" << (flash_attention ? "on" : "off")
        << " kv=" << kv_cache_type;
    return out.str();
}

std::string InferenceEndpointConfig::smoke_test_command() const {
    // Exact operator smoke test for the required profile. Kept as a single
    // copy-pasteable llama.cpp server command plus a health probe, so the
    // operator can verify the private endpoint before live inference.
    std::ostringstream out;
    out << "llama-server -m ether0-Q6_K.gguf --host " << host << " --port "
        << port << " -ngl " << (n_gpu_layers < 0 ? -1 : n_gpu_layers)
        << " -c " << context_size << " -a 1 --flash-attn on"
        << " -ctk q8_0 -ctv q8_0";
    return out.str();
}

std::string redacted_endpoint_label(const InferenceEndpointConfig& config) {
    // Privacy: model/runtime/profile only. Host and port never appear here,
    // so eval receipts and tuning exports carry no endpoint address.
    std::ostringstream out;
    out << config.runtime << '/' << config.model << ' '
        << config.quantization << " ctx=" << config.context_size
        << " gpu-layers="
        << (config.n_gpu_layers < 0 ? std::string("auto")
                                    : std::to_string(config.n_gpu_layers))
        << " slots=" << config.slots
        << " fa=" << (config.flash_attention ? "on" : "off")
        << " kv=" << config.kv_cache_type;
    return out.str();
}

std::vector<EndpointConfigIssue> apply_endpoint_env(
    InferenceEndpointConfig& config, const EndpointEnv& env) {
    std::vector<EndpointConfigIssue> issues;
    if (env.host.has_value()) {
        const std::string host = trim(*env.host);
        if (host.empty()) {
            issues.push_back(
                {"host", "empty OSP_INFERENCE_HOST override ignored"});
        } else {
            config.host = host;
        }
    }
    if (env.port_text.has_value()) {
        const std::string text = trim(*env.port_text);
        bool digits = !text.empty() && text.size() <= 5U;
        for (char ch : text) {
            if (!std::isdigit(static_cast<unsigned char>(ch))) {
                digits = false;
                break;
            }
        }
        int port = 0;
        if (digits) {
            port = std::atoi(text.c_str());
        }
        if (!digits || port < 1 || port > 65535) {
            issues.push_back(
                {"port",
                 "invalid OSP_INFERENCE_PORT '" + text +
                     "' ignored (expected decimal 1-65535)"});
        } else {
            config.port = port;
        }
    }
    return issues;
}

std::vector<EndpointConfigIssue> load_private_endpoint_config(
    InferenceEndpointConfig& config) {
    // Environment read only: no network probe, no filesystem access.
    EndpointEnv env;
    if (const char* host = std::getenv("OSP_INFERENCE_HOST")) {
        env.host = std::string(host);
    }
    if (const char* port = std::getenv("OSP_INFERENCE_PORT")) {
        env.port_text = std::string(port);
    }
    return apply_endpoint_env(config, env);
}

ChemistryScope classify_scope(std::string_view query) {
    const std::string normalized = lower(query);
    if (trim(normalized).empty()) {
        return ChemistryScope::EmptyQuery;
    }
    for (std::string_view family : kSupportedFamilies) {
        if (normalized.find(family) != std::string::npos) {
            return ChemistryScope::Supported;
        }
    }
    return ChemistryScope::OutOfScope;
}

std::vector<InferenceClaim> parse_claims(std::string_view answer,
                                         const std::vector<std::string>& allowed_source_ids,
                                         std::string* note_out) {
    std::vector<InferenceClaim> claims;
    std::size_t ignored = 0;
    std::istringstream stream{std::string{answer}};
    std::string line;
    while (std::getline(stream, line)) {
        const std::string cleaned = trim(line);
        if (cleaned.empty()) {
            continue;
        }
        if (!starts_with_ci(cleaned, "CLAIM:")) {
            ++ignored;
            continue;
        }
        const std::string body = trim(cleaned.substr(6));
        // Split on the source marker.
        const std::string lowered = lower(body);
        const std::size_t marker = lowered.find("| source:");
        InferenceClaim claim;
        if (marker == std::string::npos) {
            claim.text = body;
            claim.source_id.clear();
        } else {
            claim.text = trim(body.substr(0, marker));
            claim.source_id = trim(body.substr(marker + std::strlen("| source:")));
        }
        if (claim.text.empty()) {
            ++ignored;
            continue;
        }
        // A claim citing a source the caller never offered is not trusted:
        // keep it, but it can never be validated by validate_claims().
        const bool offered = std::find(allowed_source_ids.begin(),
                                       allowed_source_ids.end(),
                                       claim.source_id) != allowed_source_ids.end();
        if (!offered) {
            claim.validation_note = "source-not-offered-by-caller";
        }
        claims.push_back(std::move(claim));
    }
    if (note_out != nullptr) {
        *note_out = "claims=" + std::to_string(claims.size()) +
                    " ignored-lines=" + std::to_string(ignored);
    }
    return claims;
}

void validate_claims(InferenceResult& result,
                     const std::vector<std::string>& known_source_ids) {
    for (auto& claim : result.claims) {
        if (claim.source_id.empty()) {
            claim.validated = false;
            claim.validation_note = "uncited-claim";
            continue;
        }
        const bool known = std::find(known_source_ids.begin(),
                                     known_source_ids.end(),
                                     claim.source_id) != known_source_ids.end();
        claim.validated = known;
        if (claim.validation_note.empty()) {
            claim.validation_note = known ? "validated-against-known-source"
                                          : "source-unknown-to-application";
        }
    }
}

InferenceCall make_test_double(std::optional<std::string> canned) {
    return [canned = std::move(canned)](std::string_view /*prompt*/) {
        return canned;
    };
}

InferenceCall make_scripted_double(
    std::vector<std::optional<std::string>> script) {
    // Shared position so copies of the double stay on one sequence.
    auto script_ptr =
        std::make_shared<std::vector<std::optional<std::string>>>(
            std::move(script));
    auto pos = std::make_shared<std::size_t>(0);
    return [script_ptr, pos](std::string_view /*prompt*/) {
        if (script_ptr->empty()) {
            return std::optional<std::string>(std::nullopt);
        }
        const std::size_t i = *pos;
        if (i + 1 < script_ptr->size()) {
            ++(*pos);
        }
        return (*script_ptr)[i];
    };
}

InferenceCall make_abstaining_double(std::string reason) {
    return make_test_double("ABSTAIN: " + reason);
}

InferenceCall make_recording_double(InferenceCall inner,
                                    std::vector<std::string>& prompts) {
    return [inner = std::move(inner),
            &prompts](std::string_view prompt) {
        prompts.emplace_back(prompt);
        return inner(prompt);
    };
}

std::optional<std::string> parse_abstention(std::string_view answer) {
    std::istringstream stream{std::string{answer}};
    std::string line;
    while (std::getline(stream, line)) {
        const std::string cleaned = trim(line);
        if (cleaned.empty()) {
            continue;
        }
        if (starts_with_ci(cleaned, "ABSTAIN:")) {
            return trim(cleaned.substr(8));
        }
    }
    return std::nullopt;
}

std::vector<StructuredIssue> validate_structured_answer(
    std::string_view answer,
    const std::vector<std::string>& allowed_source_ids) {
    std::vector<StructuredIssue> issues;
    std::set<std::string> seen;
    int claims = 0;
    int abstains = 0;
    std::istringstream stream{std::string{answer}};
    std::string line;
    int lineno = 0;
    while (std::getline(stream, line)) {
        ++lineno;
        const std::string cleaned = trim(line);
        if (cleaned.empty()) {
            continue;
        }
        if (starts_with_ci(cleaned, "ABSTAIN:")) {
            ++abstains;
            if (trim(cleaned.substr(8)).empty()) {
                issues.push_back(
                    {lineno, "abstain", "empty abstain reason"});
            }
            continue;
        }
        if (!starts_with_ci(cleaned, "CLAIM:")) {
            issues.push_back(
                {lineno, "line", "line is neither CLAIM nor ABSTAIN"});
            continue;
        }
        ++claims;
        const std::string body = trim(cleaned.substr(6));
        const std::size_t marker = lower(body).find("| source:");
        std::string text = body;
        std::string source;
        if (marker != std::string::npos) {
            text = trim(body.substr(0, marker));
            source = trim(body.substr(marker + std::strlen("| source:")));
        }
        if (text.empty()) {
            issues.push_back({lineno, "claim-text", "empty claim text"});
            continue;
        }
        if (source.empty()) {
            issues.push_back(
                {lineno, "source", "claim is uncited (missing SOURCE)"});
            continue;
        }
        const bool offered =
            std::find(allowed_source_ids.begin(), allowed_source_ids.end(),
                      source) != allowed_source_ids.end();
        if (!offered) {
            issues.push_back({lineno, "source",
                              "source '" + source +
                                  "' was not offered by the caller"});
            continue;
        }
        const std::string key = text + '\0' + source;
        if (!seen.insert(key).second) {
            issues.push_back(
                {lineno, "claim", "duplicate claim for source '" + source +
                                      "'"});
        }
    }
    if (claims == 0 && abstains == 0) {
        issues.push_back({0, "answer", "no CLAIM or ABSTAIN lines"});
    }
    if (claims > 0 && abstains > 0) {
        issues.push_back(
            {0, "answer", "mixed CLAIM and ABSTAIN lines"});
    }
    return issues;
}

std::vector<CitationCheck> check_citations(
    const std::vector<InferenceClaim>& claims,
    const std::vector<std::string>& known_source_ids) {
    std::vector<CitationCheck> checks;
    checks.reserve(claims.size());
    for (std::size_t i = 0; i < claims.size(); ++i) {
        CitationCheck check;
        check.claim_index = i;
        check.source_id = claims[i].source_id;
        if (claims[i].source_id.empty()) {
            check.verdict = CitationVerdict::Uncited;
            check.detail = "claim carries no source id (never validated)";
        } else if (std::find(known_source_ids.begin(), known_source_ids.end(),
                             claims[i].source_id) != known_source_ids.end()) {
            check.verdict = CitationVerdict::CitedKnown;
            check.detail = "cited source resolves in the caller registry";
        } else {
            check.verdict = CitationVerdict::UnknownSource;
            check.detail = "cited source '" + claims[i].source_id +
                           "' is unknown to the caller";
        }
        checks.push_back(std::move(check));
    }
    return checks;
}

std::string_view inference_provenance() {
    return "inference:test-double-v1";
}

InferenceResult run_evidence_assist(const InferenceRequest& request,
                                    const InferenceCall& call,
                                    const InferenceEndpointConfig& config) {
    InferenceResult result;
    result.endpoint = config.endpoint_label();
    result.provenance = std::string(inference_provenance());

    // 1. supported-chemistry scope gate (before the model is ever called).
    const ChemistryScope scope = classify_scope(request.query);
    if (scope != ChemistryScope::Supported) {
        result.status = InferenceStatus::Refused;
        result.note = scope == ChemistryScope::EmptyQuery
                          ? "scope-gate: empty query"
                          : "scope-gate: query outside supported chemistry families";
        return result;
    }
    if (request.source_ids.empty()) {
        result.status = InferenceStatus::Refused;
        result.note = "scope-gate: no source ids offered, answer could not be cited";
        return result;
    }

    // 2. budget gate.
    if (request.max_tokens <= 0) {
        result.status = InferenceStatus::OverBudget;
        result.note = "budget-gate: max_tokens must be positive";
        return result;
    }
    if (request.max_tokens > config.context_size) {
        result.status = InferenceStatus::OverBudget;
        result.note = "budget-gate: max_tokens exceeds configured context";
        return result;
    }

    // 3. transport.
    if (!call) {
        result.status = InferenceStatus::Unreachable;
        result.note = "transport: no inference call configured (endpoint not available)";
        return result;
    }

    // Build a deterministic prompt so the double is reproducible and the real
    // endpoint receives an auditable request.
    std::ostringstream prompt;
    prompt << "OSP evidence-assist query: " << request.query << "\n";
    prompt << "Cite only these source ids, one CLAIM line each:\n";
    for (const auto& id : request.source_ids) {
        prompt << "- " << id << "\n";
    }
    prompt << "Format: CLAIM: <statement> | SOURCE: <source-id>\n";

    const std::optional<std::string> answer = call(prompt.str());
    if (!answer.has_value()) {
        result.status = InferenceStatus::Unreachable;
        result.note = "transport: endpoint returned no answer";
        return result;
    }
    result.text = *answer;

    // 4. explicit model abstention (ABSTAIN line(s), no CLAIM lines).
    std::string note;
    result.claims = parse_claims(*answer, request.source_ids, &note);
    if (result.claims.empty()) {
        if (const auto reason = parse_abstention(*answer)) {
            result.status = InferenceStatus::Abstained;
            result.abstention_reason = *reason;
            result.note = "abstain: " + (reason->empty()
                                             ? std::string("(empty reason)")
                                             : *reason);
            return result;
        }
        // 5. parse failure.
        result.status = InferenceStatus::Malformed;
        result.note = "parse: payload contained no CLAIM lines (" + note + ")";
        return result;
    }

    // 6. accepted, but claims are NOT yet validated.
    result.status = InferenceStatus::Ok;
    result.note = note;
    return result;
}

}  // namespace osp
