// Organic Synthesis Planner - evidence and uncertainty schemas (OSP-BUILD-03).
// SPDX-License-Identifier: Apache-2.0
//
// Typed records for attaching review/literature evidence to search results
// and for stating uncertainty WITHOUT collapsing unknowns into numbers.
// Evidence kind separates experimental / computed / predicted / reviewed-
// template / synthetic-fixture provenance classes (kept distinct per the
// roadmap). Confidence is a closed enum, never a fake probability.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/retrieval.hpp"
#include "core/osp/search.hpp"

namespace osp {

// Provenance class of one evidence record. Kept distinct: an experimental
// observation is not a computed value is not a prediction.
enum class EvidenceKind : std::uint8_t {
    Experimental,        // measured observation (here: synthetic demo record)
    Computed,            // produced by a calculation engine
    Predicted,           // model output
    ReviewedTemplate,    // human review of a curated template
    SyntheticFixture,    // explicit demo/fixture data (this milestone's default)
    PatentDerived,       // value derivable from a patent record (ORD class)
    NumericalReference,  // high-level numerical reference (GMTKN55-style)
};

[[nodiscard]] constexpr std::string_view to_string(EvidenceKind k) noexcept {
    switch (k) {
        case EvidenceKind::Experimental:     return "experimental";
        case EvidenceKind::Computed:         return "computed";
        case EvidenceKind::Predicted:        return "predicted";
        case EvidenceKind::ReviewedTemplate: return "reviewed-template";
        case EvidenceKind::SyntheticFixture: return "synthetic-fixture";
        case EvidenceKind::PatentDerived:    return "patent-derived";
        case EvidenceKind::NumericalReference: return "numerical-reference";
    }
    return "invalid";
}

// Closed confidence vocabulary - no numeric pseudo-precision.
enum class Confidence : std::uint8_t {
    High, Medium, Low, Unknown,
};

[[nodiscard]] constexpr std::string_view to_string(Confidence c) noexcept {
    switch (c) {
        case Confidence::High:    return "high";
        case Confidence::Medium:  return "medium";
        case Confidence::Low:     return "low";
        case Confidence::Unknown: return "confidence-unknown";
    }
    return "invalid";
}

// One evidence record attached to a route, step or template.
struct EvidenceRecord {
    std::string id;             // e.g. "ev-0"
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    Confidence confidence{Confidence::Unknown};
    std::string subject_type;   // "route" | "step" | "template" | "inventory"
    std::string subject_id;
    std::string source;         // permission key (see retrieval.hpp)
    std::string citation;       // human-readable synthetic citation
    std::string note;           // what the record actually supports
    PermissionDecision display{PermissionDecision::UnknownSource};
};

// Uncertainty summary for one searched route: which facts are unknown and
// why. Never infers; only reports.
struct UncertaintyReport {
    std::string route_id;
    int unknown_cost_fields{0};
    int unknown_energy_fields{0};
    int unknown_hazard_reagents{0};
    int unresolved_leaves{0};
    std::vector<SearchStop> stop_reasons;  // search-bounded gaps
    bool bounds_hit{false};
    Confidence overall{Confidence::Unknown};
    std::vector<std::string> notes;  // human-readable gap statements
};

// Derive evidence records for a search report: one reviewed-template record
// per fired step (from the corpus review refs) plus retrieval hits matched
// per target molecule, with display permission resolved against the index.
[[nodiscard]] std::vector<EvidenceRecord> build_evidence(
    const SearchReport& report, const TemplateCorpus& corpus,
    const RetrievalIndex& index);

// Derive the uncertainty report for one route in the report.
[[nodiscard]] UncertaintyReport build_uncertainty(
    const SearchReport& report, const SearchRoute& route);

// Overall confidence rule (documented, deterministic):
//  High    - complete route, no unknown fields, no bounds hit;
//  Medium  - complete route with some unknown fields;
//  Low     - incomplete route (unresolved leaves) or bounds hit;
//  Unknown - no route.
[[nodiscard]] Confidence route_confidence(const SearchRoute& route,
                                          bool bounds_hit) noexcept;

}  // namespace osp
