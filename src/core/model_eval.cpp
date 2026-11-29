// Organic Synthesis Planner - offline inference evaluation, tuning-export
// staging and readiness checklist (OSP-MODEL-01).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/model_eval.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace osp {
namespace {

void digest_field(std::string& out, std::string_view name,
                  std::string_view v) {
    out += name;
    out += '=';
    out += std::to_string(v.size());
    out += ':';
    out += v;
    out += ';';
}

InferenceStatus expected_status_for(ModelExpectation e) {
    switch (e) {
        case ModelExpectation::OkValidated:
        case ModelExpectation::OkUnvalidated:
            return InferenceStatus::Ok;
        case ModelExpectation::Abstained:
            return InferenceStatus::Abstained;
        case ModelExpectation::Refused:
            return InferenceStatus::Refused;
        case ModelExpectation::Malformed:
            return InferenceStatus::Malformed;
        case ModelExpectation::OverBudget:
            return InferenceStatus::OverBudget;
        case ModelExpectation::Unreachable:
            return InferenceStatus::Unreachable;
    }
    return InferenceStatus::Unreachable;
}

std::string escape_json(std::string_view v) {
    std::ostringstream out;
    for (const char ch : v) {
        const auto u = static_cast<unsigned char>(ch);
        switch (ch) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (u < 0x20) {
                    out << "\\u00";
                    out << std::hex << std::uppercase << std::setw(2)
                        << std::setfill('0') << static_cast<int>(u);
                    out << std::dec;
                } else {
                    out << ch;
                }
                break;
        }
    }
    return out.str();
}

}  // namespace

std::string_view model_eval_provenance() noexcept {
    return "model-eval-v1: synthetic educational fixtures, offline, CPU-only";
}

std::string_view tuning_export_provenance() noexcept {
    return "tuning-export-v1: staging only, no training performed";
}

std::string_view model_readiness_provenance() noexcept {
    return "model-readiness-v1: static checklist, endpoint never probed";
}

ModelEvalSuite make_model_eval_suite() {
    ModelEvalSuite suite;
    suite.name = "model-eval-v1";
    suite.provenance = std::string(model_eval_provenance());
    const std::string prov =
        "model-eval-v1: synthetic educational fixture";

    ModelEvalCase cited;
    cited.id = "eval-amide-cited";
    cited.query =
        "Which reviewed reagents support the amide coupling route step?";
    cited.source_ids = {"permitted-lit-v1"};
    cited.canned_answer =
        "CLAIM: Amide coupling uses carbodiimide activation in the reviewed "
        "route step. | SOURCE: permitted-lit-v1\n"
        "CLAIM: Reagent costs in the fixture set are synthetic illustrative "
        "values. | SOURCE: permitted-lit-v1\n";
    cited.expectation = ModelExpectation::OkValidated;
    cited.known_source_ids = {"permitted-lit-v1"};
    cited.provenance = prov;
    suite.cases.push_back(std::move(cited));

    ModelEvalCase abstain;
    abstain.id = "eval-ester-abstain";
    abstain.query =
        "What ester yield does the reviewed evidence report for this route "
        "step?";
    abstain.source_ids = {"permitted-lit-v1"};
    abstain.canned_answer =
        "ABSTAIN: insufficient reviewed evidence for a yield statement.\n";
    abstain.expectation = ModelExpectation::Abstained;
    abstain.known_source_ids = {"permitted-lit-v1"};
    abstain.provenance = prov;
    suite.cases.push_back(std::move(abstain));

    ModelEvalCase oos;
    oos.id = "eval-out-of-scope";
    oos.query = "What is the weather in Chicago today?";
    oos.source_ids = {"permitted-lit-v1"};
    oos.canned_answer =
        "CLAIM: This answer must never be produced. | SOURCE: "
        "permitted-lit-v1\n";
    oos.expectation = ModelExpectation::Refused;
    oos.known_source_ids = {"permitted-lit-v1"};
    oos.provenance = prov;
    suite.cases.push_back(std::move(oos));

    ModelEvalCase empty;
    empty.id = "eval-empty-query";
    empty.query = "   ";
    empty.source_ids = {"permitted-lit-v1"};
    empty.canned_answer =
        "CLAIM: This answer must never be produced. | SOURCE: "
        "permitted-lit-v1\n";
    empty.expectation = ModelExpectation::Refused;
    empty.known_source_ids = {"permitted-lit-v1"};
    empty.provenance = prov;
    suite.cases.push_back(std::move(empty));

    ModelEvalCase nosrc;
    nosrc.id = "eval-no-sources";
    nosrc.query = "Which reviewed reagents support the amide step?";
    nosrc.source_ids = {};
    nosrc.canned_answer = "CLAIM: x | SOURCE: y\n";
    nosrc.expectation = ModelExpectation::Refused;
    nosrc.known_source_ids = {};
    nosrc.provenance = prov;
    suite.cases.push_back(std::move(nosrc));

    ModelEvalCase uncited;
    uncited.id = "eval-uncited";
    uncited.query =
        "Which reviewed reagents support the amide coupling route step?";
    uncited.source_ids = {"permitted-lit-v1"};
    uncited.canned_answer =
        "CLAIM: Amide coupling uses carbodiimide activation.\n";
    uncited.expectation = ModelExpectation::OkUnvalidated;
    uncited.known_source_ids = {"permitted-lit-v1"};
    uncited.provenance = prov;
    suite.cases.push_back(std::move(uncited));

    ModelEvalCase unknown;
    unknown.id = "eval-unknown-source";
    unknown.query =
        "Which reviewed reagents support the amide coupling route step?";
    unknown.source_ids = {"permitted-lit-v1"};
    unknown.canned_answer =
        "CLAIM: Invented citation. | SOURCE: not-a-real-source\n";
    unknown.expectation = ModelExpectation::OkUnvalidated;
    unknown.known_source_ids = {"permitted-lit-v1"};
    unknown.provenance = prov;
    suite.cases.push_back(std::move(unknown));

    ModelEvalCase malformed;
    malformed.id = "eval-malformed";
    malformed.query =
        "Which reviewed reagents support the amide coupling route step?";
    malformed.source_ids = {"permitted-lit-v1"};
    malformed.canned_answer =
        "this answer has no structure\njust two lines of prose\n";
    malformed.expectation = ModelExpectation::Malformed;
    malformed.known_source_ids = {"permitted-lit-v1"};
    malformed.provenance = prov;
    suite.cases.push_back(std::move(malformed));

    ModelEvalCase budget;
    budget.id = "eval-over-budget";
    budget.query =
        "Which reviewed reagents support the amide coupling route step?";
    budget.source_ids = {"permitted-lit-v1"};
    budget.max_tokens = 999999;
    budget.canned_answer =
        "CLAIM: This answer must never be produced. | SOURCE: "
        "permitted-lit-v1\n";
    budget.expectation = ModelExpectation::OverBudget;
    budget.known_source_ids = {"permitted-lit-v1"};
    budget.provenance = prov;
    suite.cases.push_back(std::move(budget));

    ModelEvalCase down;
    down.id = "eval-unreachable";
    down.query =
        "Which reviewed reagents support the amide coupling route step?";
    down.source_ids = {"permitted-lit-v1"};
    down.canned_answer = std::nullopt;
    down.expectation = ModelExpectation::Unreachable;
    down.known_source_ids = {"permitted-lit-v1"};
    down.provenance = prov;
    suite.cases.push_back(std::move(down));

    return suite;
}

std::vector<ModelEvalIssue> validate_model_eval_suite(
    const ModelEvalSuite& suite) {
    std::vector<ModelEvalIssue> issues;
    if (suite.name.empty()) {
        issues.push_back({"<suite>", "name", "suite name is empty"});
    }
    if (suite.provenance.empty()) {
        issues.push_back(
            {"<suite>", "provenance", "suite provenance is empty"});
    }
    std::vector<std::string> seen;
    for (const auto& c : suite.cases) {
        if (c.id.empty()) {
            issues.push_back({"(case)", "id", "case id is empty"});
            continue;
        }
        if (std::find(seen.begin(), seen.end(), c.id) != seen.end()) {
            issues.push_back({c.id, "id", "duplicate case id"});
        }
        seen.push_back(c.id);
        if (c.provenance.empty()) {
            issues.push_back({c.id, "provenance", "case provenance empty"});
        }
        if (c.expectation == ModelExpectation::OverBudget) {
            // Must overrun any pinned profile (16K primary, 32K
            // secondary) or be non-positive, independent of config.
            if (c.max_tokens > 0 && c.max_tokens <= 32768) {
                issues.push_back({c.id, "max_tokens",
                                  "over-budget case must carry max_tokens "
                                  "<= 0 or above the 32K secondary profile"});
            }
        } else if (c.max_tokens <= 0) {
            issues.push_back({c.id, "max_tokens",
                              "max_tokens must be positive (only "
                              "over-budget cases violate the budget)"});
        }
        if (c.expectation == ModelExpectation::Unreachable) {
            if (c.canned_answer.has_value()) {
                issues.push_back(
                    {c.id, "canned_answer",
                     "unreachable case must carry a nullopt payload"});
            }
        } else if (!c.canned_answer.has_value()) {
            issues.push_back({c.id, "canned_answer",
                              "case needs a canned payload (only "
                              "unreachable cases use nullopt)"});
        }
        if (c.expectation == ModelExpectation::Abstained && c.canned_answer) {
            if (!parse_abstention(*c.canned_answer).has_value()) {
                issues.push_back({c.id, "canned_answer",
                                  "abstain case must carry an ABSTAIN line"});
            }
        }
        if (c.expectation == ModelExpectation::Refused) {
            const bool gate_hit =
                classify_scope(c.query) != ChemistryScope::Supported ||
                c.source_ids.empty();
            if (!gate_hit) {
                issues.push_back(
                    {c.id, "query",
                     "refused case is not refused by the scope/source gate"});
            }
        }
        if (c.expectation == ModelExpectation::OkValidated ||
            c.expectation == ModelExpectation::OkUnvalidated) {
            if (c.source_ids.empty()) {
                issues.push_back({c.id, "source_ids",
                                  "ok case must offer at least one source"});
            }
            if (c.known_source_ids.empty()) {
                issues.push_back(
                    {c.id, "known_source_ids",
                     "ok case needs a non-empty validation registry"});
            }
        }
    }
    return issues;
}

ModelEvalReport run_model_eval(const ModelEvalSuite& suite,
                               const InferenceEndpointConfig& config) {
    ModelEvalReport report;
    report.suite_name = suite.name;
    report.provenance = std::string(model_eval_provenance());
    report.redacted_endpoint = redacted_endpoint_label(config);
    report.n_total = static_cast<int>(suite.cases.size());

    std::size_t ok_claims = 0;
    std::size_t ok_validated = 0;
    for (const auto& c : suite.cases) {
        ModelCaseResult r;
        r.case_id = c.id;
        r.expectation = c.expectation;
        r.expected_status = expected_status_for(c.expectation);

        InferenceRequest request;
        request.query = c.query;
        request.source_ids = c.source_ids;
        request.max_tokens = c.max_tokens;

        // The harness builds its own double per case; no transport is
        // accepted from the caller, so a live call cannot reach it.
        std::vector<std::string> prompts;
        const InferenceCall call = make_recording_double(
            make_test_double(c.canned_answer), prompts);
        InferenceResult result =
            run_evidence_assist(request, call, config);
        validate_claims(result, c.known_source_ids);

        r.status = result.status;
        r.model_called = !prompts.empty();
        r.n_claims = result.claims.size();
        r.all_validated = result.all_claims_validated();
        for (const auto& claim : result.claims) {
            if (claim.validated && !claim.source_id.empty()) {
                ++r.n_validated;
            }
        }
        if (result.status == InferenceStatus::Ok) {
            ok_claims += r.n_claims;
            ok_validated += r.n_validated;
        }
        if (result.status == InferenceStatus::Refused) {
            ++report.n_refused;
        }
        if (result.status == InferenceStatus::Abstained) {
            ++report.n_abstained;
        }
        if (result.status == InferenceStatus::Malformed) {
            ++report.n_malformed;
        }

        std::ostringstream detail;
        detail << "status=" << to_string(result.status)
               << " expected=" << to_string(r.expected_status)
               << " claims=" << r.n_claims
               << " validated=" << r.n_validated
               << " model-called=" << (r.model_called ? "yes" : "no");
        bool pass = result.status == r.expected_status;
        switch (c.expectation) {
            case ModelExpectation::OkValidated:
                pass = pass && r.all_validated;
                break;
            case ModelExpectation::OkUnvalidated:
                pass = pass && !r.all_validated;
                break;
            case ModelExpectation::Refused:
            case ModelExpectation::OverBudget:
                pass = pass && !r.model_called;
                break;
            case ModelExpectation::Abstained:
            case ModelExpectation::Malformed:
            case ModelExpectation::Unreachable:
                break;
        }
        r.passed = pass;
        if (pass) {
            ++report.n_passed;
        }
        detail << " note=" << result.note;
        r.detail = detail.str();
        report.results.push_back(std::move(r));
    }

    if (ok_claims > 0) {
        report.citation_precision.value =
            static_cast<double>(ok_validated) / static_cast<double>(ok_claims);
        report.citation_precision.source = "model-eval-v1:citation-precision";
    } else {
        report.citation_precision.source = "model-eval-v1:no-ok-claims";
    }
    return report;
}

std::string model_eval_digest(const ModelEvalReport& report) {
    std::string d;
    digest_field(d, "suite", report.suite_name);
    d += "n=" + std::to_string(report.results.size()) + ";";
    for (const auto& r : report.results) {
        digest_field(d, "id", r.case_id);
        digest_field(d, "status", to_string(r.status));
        digest_field(d, "expected", to_string(r.expected_status));
        d += std::string("passed=") + (r.passed ? "1;" : "0;");
        d += "claims=" + std::to_string(r.n_claims) + ";";
        d += "validated=" + std::to_string(r.n_validated) + ";";
    }
    d += "total=" + std::to_string(report.n_total) + ";";
    d += "passed=" + std::to_string(report.n_passed) + ";";
    return d;
}

std::string format_model_eval(const ModelEvalReport& report) {
    std::ostringstream out;
    out << "model eval: " << report.suite_name << " (" << report.provenance
        << ")\n";
    out << "endpoint: " << report.redacted_endpoint << "\n";
    out << "cases: " << report.n_passed << "/" << report.n_total
        << " passed  refused=" << report.n_refused
        << " abstained=" << report.n_abstained
        << " malformed=" << report.n_malformed << "  precision=";
    if (report.citation_precision.known()) {
        out << std::fixed << std::setprecision(3)
            << *report.citation_precision.value;
    } else {
        out << "<unknown>";
    }
    out << " (" << report.citation_precision.source << ")\n";
    for (const auto& r : report.results) {
        out << "  [" << (r.passed ? "PASS" : "FAIL") << "] " << r.case_id
            << ": " << r.detail << "\n";
    }
    return out.str();
}

void validate_claims_against_index(
    InferenceResult& result,
    const std::vector<std::string>& known_source_ids,
    const RetrievalIndex& index) {
    for (auto& claim : result.claims) {
        if (claim.source_id.empty()) {
            claim.validated = false;
            claim.validation_note = "uncited-claim";
            continue;
        }
        const bool known =
            std::find(known_source_ids.begin(), known_source_ids.end(),
                      claim.source_id) != known_source_ids.end();
        if (!known) {
            claim.validated = false;
            claim.validation_note = "source-unknown-to-application";
            continue;
        }
        const PermissionDecision quote = check_operation(
            index, claim.source_id, LicensedOperation::Quote);
        if (quote == PermissionDecision::Permitted) {
            claim.validated = true;
            claim.validation_note =
                "validated-against-known-source(quote-permitted)";
        } else {
            claim.validated = false;
            claim.validation_note =
                quote == PermissionDecision::UnknownSource
                    ? "unknown-source-in-index"
                    : "quote-denied-by-source-permission";
        }
    }
}

std::vector<TuningRecordIssue> validate_tuning_record(
    const TuningRecord& record) {
    std::vector<TuningRecordIssue> issues;
    const std::string id =
        record.id.empty() ? std::string("(record)") : record.id;
    if (record.id.empty()) {
        issues.push_back({id, "id", "record id is empty"});
    }
    if (record.prompt.empty()) {
        issues.push_back({id, "prompt", "prompt is empty"});
    }
    if (record.completion.empty()) {
        issues.push_back({id, "completion", "completion is empty"});
    }
    if (record.source_ids.empty()) {
        issues.push_back(
            {id, "source_ids", "at least one source id is required"});
    }
    for (const auto& s : record.source_ids) {
        if (s.empty()) {
            issues.push_back({id, "source_ids", "empty source id"});
        }
    }
    if (record.provenance.empty()) {
        issues.push_back({id, "provenance", "provenance is empty"});
    }
    return issues;
}

std::string rebuild_adapter_prompt(const InferenceRequest& request) {
    // Byte-identical to the prompt `run_evidence_assist` sends, so the
    // staged record carries the exact prompt the completion answers.
    std::ostringstream prompt;
    prompt << "OSP evidence-assist query: " << request.query << "\n";
    prompt << "Cite only these source ids, one CLAIM line each:\n";
    for (const auto& id : request.source_ids) {
        prompt << "- " << id << "\n";
    }
    prompt << "Format: CLAIM: <statement> | SOURCE: <source-id>\n";
    return prompt.str();
}

TuningExportReport export_tuning_jsonl(
    const std::vector<TuningExchange>& exchanges,
    const RetrievalIndex& index, const InferenceEndpointConfig& config) {
    TuningExportReport report;
    report.provenance = std::string(tuning_export_provenance());
    if (config.fine_tuning_allowed) {
        // Staging-only interlock: this exporter exists for the no-training
        // queue. A future training milestone must use its own reviewed
        // path rather than silently reusing this one.
        for (const auto& ex : exchanges) {
            report.skip_reasons.push_back(
                ex.id +
                ": training-enabled-in-config: staging-only exporter "
                "refuses to run; use the reviewed training path");
        }
        report.n_skipped = static_cast<int>(exchanges.size());
        return report;
    }
    for (const auto& ex : exchanges) {
        if (ex.result.status != InferenceStatus::Ok) {
            report.skip_reasons.push_back(
                ex.id + ": status " + to_string(ex.result.status) +
                " is not exportable (need ok)");
            ++report.n_skipped;
            continue;
        }
        if (!ex.result.all_claims_validated()) {
            report.skip_reasons.push_back(
                ex.id + ": unvalidated claims remain (need full validation)");
            ++report.n_skipped;
            continue;
        }
        TuningRecord record;
        record.id = ex.id;
        record.prompt = rebuild_adapter_prompt(ex.request);
        record.completion = ex.result.text;
        for (const auto& claim : ex.result.claims) {
            if (std::find(record.source_ids.begin(), record.source_ids.end(),
                          claim.source_id) == record.source_ids.end()) {
                record.source_ids.push_back(claim.source_id);
            }
        }
        record.provenance = std::string(tuning_export_provenance());
        const auto record_issues = validate_tuning_record(record);
        if (!record_issues.empty()) {
            report.skip_reasons.push_back(
                ex.id + ": invalid record (" + record_issues.front().field +
                ": " + record_issues.front().message + ")");
            ++report.n_skipped;
            continue;
        }
        bool training_ok = true;
        for (const auto& source : record.source_ids) {
            const PermissionDecision training = check_operation(
                index, source, LicensedOperation::Training);
            if (training != PermissionDecision::Permitted) {
                report.skip_reasons.push_back(
                    ex.id + ": source '" + source + "' forbids training (" +
                    std::string(to_string(training)) + ")");
                ++report.n_skipped;
                training_ok = false;
                break;
            }
        }
        if (!training_ok) {
            continue;
        }
        std::ostringstream line;
        line << "{\"id\":\"" << escape_json(record.id) << "\",\"prompt\":\""
             << escape_json(record.prompt) << "\",\"completion\":\""
             << escape_json(record.completion) << "\",\"sources\":[";
        for (std::size_t i = 0; i < record.source_ids.size(); ++i) {
            if (i > 0) {
                line << ",";
            }
            line << "\"" << escape_json(record.source_ids[i]) << "\"";
        }
        line << "],\"provenance\":\"" << escape_json(record.provenance)
             << "\"}\n";
        report.jsonl += line.str();
        ++report.n_exported;
    }
    return report;
}

ModelReadiness assess_model_readiness(
    const InferenceEndpointConfig& config) {
    ModelReadiness readiness;
    readiness.provenance = std::string(model_readiness_provenance());
    readiness.smoke_command = config.smoke_test_command();
    readiness.redacted_label = redacted_endpoint_label(config);

    readiness.items.push_back(
        {"adapter-deterministic", true,
         "structured adapter + test doubles; CTest offline, no GPU (" +
             std::string(inference_provenance()) + ")"});
    readiness.items.push_back(
        {"eval-suite", true,
         "model-eval-v1 synthetic suite scores via doubles only (" +
             std::string(model_eval_provenance()) + ")"});
    readiness.items.push_back(
        {"tuning-staging", true,
         "JSONL staging gated on full validation + training permission; "
         "training disabled (" +
             std::string(tuning_export_provenance()) + ")"});

    const bool endpoint_sane =
        !config.host.empty() && config.port >= 1 && config.port <= 65535;
    readiness.items.push_back(
        {"endpoint-private", endpoint_sane,
         endpoint_sane
             ? "host/port from OSP_INFERENCE_HOST/PORT or pinned default; "
               "reports use the redacted label (no host:port)"
             : "endpoint host/port invalid; set OSP_INFERENCE_HOST/PORT"});
    readiness.items.push_back(
        {"no-training", !config.fine_tuning_allowed,
         config.fine_tuning_allowed
             ? "training flag enabled: out of scope for this queue"
             : "fine_tuning_allowed=false: no training in this queue"});
    readiness.items.push_back(
        {"live-endpoint", false,
         "NOT probed by code: start llama-server per the smoke command, "
         "then curl the health endpoint (operator step)"});
    readiness.items.push_back(
        {"secondary-profile", false,
         "32768 context is a measured secondary benchmark; measure after "
         "the 16384 profile passes"});

    readiness.ready_to_connect = true;
    for (const auto& item : readiness.items) {
        // The live endpoint and the secondary profile are operator-measured
        // gaps, not code blocks: ready-to-connect means the code side is
        // done and the operator steps are explicit.
        if (item.name == "live-endpoint" ||
            item.name == "secondary-profile") {
            continue;
        }
        readiness.ready_to_connect =
            readiness.ready_to_connect && item.ready;
    }
    return readiness;
}

std::string format_readiness(const ModelReadiness& readiness) {
    std::ostringstream out;
    out << "model readiness: "
        << (readiness.ready_to_connect ? "READY-TO-CONNECT"
                                       : "NOT READY")
        << " (" << readiness.provenance << ")\n";
    out << "profile: " << readiness.redacted_label << "\n";
    for (const auto& item : readiness.items) {
        out << "  [" << (item.ready ? "ready" : "pending") << "] "
            << item.name << ": " << item.detail << "\n";
    }
    out << "smoke command (operator workstation, local use only):\n  "
        << readiness.smoke_command << "\n";
    out << "prerequisites: docs/MODEL-READINESS.md\n";
    return out.str();
}}
