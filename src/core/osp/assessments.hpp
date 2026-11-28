// Organic Synthesis Planner - per-step evidence assessments (OSP-BUILD-04).
// SPDX-License-Identifier: Apache-2.0
//
// Typed, curated assessments attached to reviewed demo steps: chemoselectivity
// and competing-site flags, solvent suitability, possible impurities, and
// LC / distillation purification feasibility. Every record is an explicitly
// synthetic fixture over the benign demo chemistry; nothing here is a
// prediction. Unknown stays a first-class value: an assessment with no
// curated record reports Unknown, never a silent default.
//
// Supported-chemistry scope is enforced throughout: assessments exist only
// for steps whose template scope is inside the configured scope families,
// and an out-of-scope step yields an explicit out-of-scope result.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/evidence.hpp"
#include "core/osp/search.hpp"

namespace osp {

// ---------- chemoselectivity / competing sites ----------

// How strongly the curated review supports the intended site over the
// competing sites of a step. Closed vocabulary, no fake probabilities.
enum class ChemoVerdict : std::uint8_t {
    SiteSelective,     // review supports one site, others inert under demo conditions
    MixedSites,        // more than one site can react (flagged)
    UnknownChemo,      // no curated chemoselectivity record
};

[[nodiscard]] constexpr std::string_view to_string(ChemoVerdict v) noexcept {
    switch (v) {
        case ChemoVerdict::SiteSelective: return "site-selective";
        case ChemoVerdict::MixedSites:    return "mixed-sites";
        case ChemoVerdict::UnknownChemo:  return "chemo-unknown";
    }
    return "invalid";
}

// One competing reactive site flagged on a reactant of the step.
struct CompetingSite {
    std::string molecule_id;      // reactant carrying the site
    std::string site_label;       // human-readable curated label
    std::string note;             // why the site competes (synthetic demo note)
};

// Chemoselectivity assessment for one searched step.
struct ChemoAssessment {
    std::string step_key;         // "<template-id>@<depth>"
    ChemoVerdict verdict{ChemoVerdict::UnknownChemo};
    std::vector<CompetingSite> competing_sites;
    Confidence confidence{Confidence::Unknown};
    std::string source;           // permission key of the curated record
    std::string citation;
};

// ---------- solvent suitability ----------

// Suitability of the step's solvent choice under the demo assessment board.
enum class SolventVerdict : std::uint8_t {
    Suitable,          // curated acceptable for the step
    Marginal,          // curated usable with an explicit caveat
    Unsuitable,        // curated rejected for the step
    UnknownSolvent,    // no curated solvent record
};

[[nodiscard]] constexpr std::string_view to_string(SolventVerdict v) noexcept {
    switch (v) {
        case SolventVerdict::Suitable:   return "solvent-suitable";
        case SolventVerdict::Marginal:   return "solvent-marginal";
        case SolventVerdict::Unsuitable: return "solvent-unsuitable";
        case SolventVerdict::UnknownSolvent: return "solvent-unknown";
    }
    return "invalid";
}

struct SolventAssessment {
    std::string step_key;
    SolventVerdict verdict{SolventVerdict::UnknownSolvent};
    std::string caveat;           // empty unless Marginal/Unsuitable
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
};

// ---------- possible impurities ----------

// One curated possible-impurity pathway for a step (side product,
// unreacted starting material carry-over, or degradation product).
struct ImpurityPathway {
    std::string impurity_label;   // curated name/label of the possible impurity
    std::string origin;           // e.g. "side-reaction", "SM carry-over"
    std::string note;             // synthetic demo rationale
};

struct ImpurityAssessment {
    std::string step_key;
    std::vector<ImpurityPathway> pathways;  // empty == none curated
    bool record_present{false};   // false => no curated record at all (unknown)
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
};

// ---------- purification feasibility (LC / distillation) ----------

// Feasibility of one purification technique for the step's product mixture.
enum class FeasibilityVerdict : std::uint8_t {
    Feasible,          // curated workable for the demo mixture
    Limited,           // workable only with caveats (flagged)
    Infeasible,        // curated not workable
    UnknownFeasibility,// no curated record
};

[[nodiscard]] constexpr std::string_view to_string(FeasibilityVerdict v) noexcept {
    switch (v) {
        case FeasibilityVerdict::Feasible:   return "feasible";
        case FeasibilityVerdict::Limited:    return "limited";
        case FeasibilityVerdict::Infeasible: return "infeasible";
        case FeasibilityVerdict::UnknownFeasibility: return "feasibility-unknown";
    }
    return "invalid";
}

struct PurificationAssessment {
    std::string step_key;
    FeasibilityVerdict lc{FeasibilityVerdict::UnknownFeasibility};
    FeasibilityVerdict distillation{FeasibilityVerdict::UnknownFeasibility};
    std::string lc_caveat;
    std::string distillation_caveat;
    Confidence confidence{Confidence::Unknown};
    std::string source;
    std::string citation;
};

// ---------- the curated assessment board ----------

// One curated row of the demo assessment board: assessments for one
// template id (applied at every depth the template fires).
struct StepAssessmentRow {
    std::string template_id;
    // Chemoselectivity.
    ChemoVerdict chemo{ChemoVerdict::UnknownChemo};
    std::vector<CompetingSite> competing_sites;
    // Solvent.
    SolventVerdict solvent{SolventVerdict::UnknownSolvent};
    std::string solvent_caveat;
    // Impurities (record_present distinguishes "curated: none expected"
    // from "no record").
    bool impurity_record{false};
    std::vector<ImpurityPathway> impurity_pathways;
    // Purification.
    FeasibilityVerdict lc{FeasibilityVerdict::UnknownFeasibility};
    FeasibilityVerdict distillation{FeasibilityVerdict::UnknownFeasibility};
    std::string lc_caveat;
    std::string distillation_caveat;
    // Provenance of the row.
    Confidence confidence{Confidence::Unknown};
    std::string source;      // permission key
    std::string citation;
};

// The demo assessment board: rows keyed by template id, plus the scope
// families the board covers.
struct AssessmentBoard {
    std::string name;                    // e.g. "demo-assess-board-v1"
    std::string provenance;              // always states: synthetic demo data
    std::vector<std::string> covered_scopes;  // scope families the board assesses
    std::vector<StepAssessmentRow> rows;

    [[nodiscard]] const StepAssessmentRow* find_row(std::string_view template_id) const;
    [[nodiscard]] bool scope_covered(std::string_view scope) const noexcept;
};

// Per-step assessments for one searched route. `out_of_scope` is true when
// any fired step belongs to a scope family the board does not cover; those
// steps get Unknown verdicts with an explicit note rather than a guess.
struct RouteAssessments {
    std::string route_id;
    std::vector<ChemoAssessment> chemo;
    std::vector<SolventAssessment> solvents;
    std::vector<ImpurityAssessment> impurities;
    std::vector<PurificationAssessment> purifications;
    bool out_of_scope{false};
    std::vector<std::string> notes;      // human-readable gap statements
};

// Assess every step of one searched route against the board. Deterministic:
// steps are visited in route order; missing rows yield Unknown verdicts.
[[nodiscard]] RouteAssessments assess_route(const SearchRoute& route,
                                            const AssessmentBoard& board);

// Aggregate view: does every step have a complete assessment set? Used by
// the uncertainty layer; never infers.
[[nodiscard]] bool assessments_complete(const RouteAssessments& ra) noexcept;

// Convert assessments into evidence records (kind ReviewedTemplate; the
// board is a demo review artifact). Display follows source permissions.
[[nodiscard]] std::vector<EvidenceRecord> assessment_evidence(
    const RouteAssessments& ra, const AssessmentBoard& board,
    const RetrievalIndex& index);

// Demo board factory (synthetic fixtures over the demo corpus templates).
[[nodiscard]] AssessmentBoard make_demo_assessment_board();
[[nodiscard]] std::string_view demo_assessment_provenance() noexcept;

}  // namespace osp
