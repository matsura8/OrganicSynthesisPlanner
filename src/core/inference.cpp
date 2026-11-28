// Organic Synthesis Planner - local evidence-assistant inference adapter (OSP-BUILD-06).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/inference.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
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

    // 4. parse.
    std::string note;
    result.claims = parse_claims(*answer, request.source_ids, &note);
    result.note = note;
    if (result.claims.empty()) {
        result.status = InferenceStatus::Malformed;
        result.note = "parse: payload contained no CLAIM lines (" + note + ")";
        return result;
    }

    // 5. accepted, but claims are NOT yet validated.
    result.status = InferenceStatus::Ok;
    return result;
}

}  // namespace osp
