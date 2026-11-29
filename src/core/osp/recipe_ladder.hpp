// Organic Synthesis Planner - deterministic recipe ladder, interpretable
// selector and grouped holdout comparison (OSP-CALIB-05).
// SPDX-License-Identifier: Apache-2.0
//
// Compares three fixed rungs - semiempirical screening (xTB/gfn2), DFT
// (CP2K/B3LYP) and a matched wavefunction reference (Psi4/mp2) - plus an
// interpretable rule-based selector that reranks, escalates or abstains.
// Uses ONLY the verified contracts:
//
//  * CalculationRecipe + validate_recipe (calibration.hpp) for pinned recipes;
//  * EngineKind / probe_engines / probe_local_engines (engine_adapters.hpp)
//    for actual availability;
//  * GroupingKeys / SplitPolicy / EvalSplit / HoldoutDimension
//    (eval_extract.hpp) for paper / patent-family / scaffold holdouts;
//  * BenchmarkCase XYZ + validate_xyz (external_compute.hpp) for allowlisted
//    low-risk molecular inputs (H2, H2O, CH4);
//  * compare_value / TolerancePolicy (calibration_compare.hpp) for numeric
//    verdicts, so uncertainty handling and abstention stay identical.
//
// Determinism: selection, scoring, splits and digests are pure, offline and
// order-stable. Same inputs == identical outputs. No fitting, no training,
// no engine execution, no network: rung uncertainties and costs are fixed
// versioned labels, and every computed/reference number in the fixtures is
// synthetic illustrative data, never a real prediction.
//
// Separation rule (enforced by construction): experimental outcome labels
// (yield/conversion/selectivity/product) are counted in OutcomeSummary only
// and are NEVER read by the energy-error path. Barrier/energy metrics read
// reference_energy_kj + computed energies only. Changing an outcome label
// cannot change MAE, verdict counts or cost.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/calibration.hpp"
#include "core/osp/calibration_compare.hpp"
#include "core/osp/engine_adapters.hpp"
#include "core/osp/eval_extract.hpp"
#include "core/osp/external_compute.hpp"
#include "core/osp/route.hpp"

namespace osp {

// ---------- closed rung vocabulary ----------

enum class LadderRungKind : std::uint8_t {
    Semiempirical,  // cheap screening (xTB/gfn2)
    Dft,            // mid-cost DFT (CP2K/B3LYP)
    Wavefunction,   // matched reference (Psi4/mp2)
};

[[nodiscard]] constexpr std::string_view to_string(LadderRungKind k) noexcept {
    switch (k) {
        case LadderRungKind::Semiempirical: return "semiempirical";
        case LadderRungKind::Dft:           return "dft";
        case LadderRungKind::Wavefunction:  return "wavefunction";
    }
    return "invalid";
}

enum class LadderStrategy : std::uint8_t {
    FixedSemiempirical,  // always the semiempirical rung, no escalation
    FixedDft,            // always the DFT rung, no escalation
    FixedWavefunction,   // always the wavefunction rung, no escalation
    Selector,            // interpretable rule-based choice
};

[[nodiscard]] constexpr std::string_view to_string(LadderStrategy s) noexcept {
    switch (s) {
        case LadderStrategy::FixedSemiempirical: return "fixed-semiempirical";
        case LadderStrategy::FixedDft:           return "fixed-dft";
        case LadderStrategy::FixedWavefunction:  return "fixed-wavefunction";
        case LadderStrategy::Selector:           return "selector";
    }
    return "invalid";
}

// Closed ladder-abstention vocabulary. Distinct from AbstainReason (the
// numeric comparator): the ladder decides WHICH rung to trust, the
// comparator decides whether the numbers agree.
enum class LadderAbstainReason : std::uint8_t {
    InvalidInput,      // XYZ rejected, charge/spin out of typed range
    NoApplicableRung,  // no rung covers the molecule under the settings
    EngineUnavailable, // every applicable rung's engine is not Available
    UncertaintyTooHigh,  // every applicable rung exceeds the uncertainty cap
    NonConverged,       // selected rung has no trusted converged number
    ReferenceMissing,   // no known energy reference to score against
    OutcomeOnly,        // case carries only an outcome label, no energy ref
};

[[nodiscard]] constexpr std::string_view to_string(
    LadderAbstainReason r) noexcept {
    switch (r) {
        case LadderAbstainReason::InvalidInput:       return "invalid-input";
        case LadderAbstainReason::NoApplicableRung:   return "no-applicable-rung";
        case LadderAbstainReason::EngineUnavailable:  return "engine-unavailable";
        case LadderAbstainReason::UncertaintyTooHigh: return "uncertainty-too-high";
        case LadderAbstainReason::NonConverged:       return "non-converged";
        case LadderAbstainReason::ReferenceMissing:   return "reference-missing";
        case LadderAbstainReason::OutcomeOnly:        return "outcome-only";
    }
    return "invalid";
}

// ---------- applicability domain ----------

// Closed applicability statement for one rung. A molecule outside the domain
// is not scored on that rung: fixed baselines abstain, the selector tries
// the next rung.
struct ApplicabilityDomain {
    int max_atoms{20};  // [1, 20], allowlisted XYZ range
    std::vector<std::string> allowed_elements{"H", "C", "N", "O"};
    int min_charge{-1};
    int max_charge{1};
    int min_multiplicity{1};
    int max_multiplicity{2};
    bool gas_only{true};  // all v1 rungs are gas-phase single points
};

// ---------- the ladder ----------

struct LadderRung {
    std::string rung_id;  // stable key, e.g. "rung-semi-xtb-gfn2-v1"
    LadderRungKind kind{LadderRungKind::Semiempirical};
    CalculationRecipe recipe;  // pinned, must be schema-valid
    EngineKind engine{EngineKind::Xtb};
    ApplicabilityDomain applicability;
    // Fixed versioned half-width (kJ/mol) for selection gating. Not fitted
    // here; per-case engine-stated uncertainties travel on computed values.
    double uncertainty_kj{8.0};
    int cost_rank{0};        // 0 cheapest .. 2 most expensive
    double cost_weight{1.0};  // illustrative relative cost (1 / 10 / 100)
    double wall_seconds_estimate{0.5};  // illustrative, never measured here
    std::string provenance;
};

struct RecipeLadder {
    std::string name;  // e.g. "recipe-ladder-v1"
    std::string provenance;
    std::vector<LadderRung> rungs;  // cost-rank order, cheapest first

    [[nodiscard]] const LadderRung* find_rung(std::string_view id) const;
    [[nodiscard]] const LadderRung* find_by_kind(LadderRungKind kind) const;
};

// Validation: ladder name/provenance non-empty; exactly 3 rungs in v1
// (one per kind, cost ranks 0/1/2 strictly increasing); unique rung ids;
// every recipe schema-valid; uncertainty/cost/wall >= 0; applicability
// ranges sane (max_atoms in [1,20], charge within [-5,5], multiplicity
// within [1,5], min <= max, elements allowlisted and non-empty).
[[nodiscard]] std::vector<RecipeIssue> validate_ladder(const RecipeLadder& ladder);

// ---------- molecular descriptors (from allowlisted XYZ) ----------

struct MoleculeDescriptors {
    int num_atoms{0};
    std::vector<std::string> elements;  // in XYZ order
    int charge{0};
    int multiplicity{1};
    int heavy_atom_count{0};  // non-H atoms
    bool has_heteroatom{false};  // N or O present
    bool xyz_valid{false};
    std::string xyz_detail;  // first validation message, or "ok"
};

// Parses allowlisted XYZ (H/C/N/O, 1-20 atoms) and counts atoms/elements.
// Never guesses: invalid XYZ yields xyz_valid=false with the detail kept.
[[nodiscard]] MoleculeDescriptors describe_molecule(
    std::string_view xyz, int charge, int multiplicity);

// True when the descriptors fall inside one rung's applicability domain.
// On false, `reason` names the violated bound.
[[nodiscard]] bool rung_applicable(const LadderRung& rung,
                                  const MoleculeDescriptors& desc,
                                  std::string& reason);

// ---------- selector inputs ----------

// SCF / spin diagnostics where available. Defaults describe the common
// benign case (converged, closed-shell, single-reference). Flags only ever
// escalate away from the cheapest rung or abstain; they never invent a
// number.
struct LadderObservation {
    bool scf_converged{true};
    bool spin_contaminated{false};
    bool multireference_suspected{false};
    std::string notes;  // verbatim diagnostic note, may be empty
};

// Versioned interpretable selector settings. Thresholds are pinned and
// documented, not fitted: tuning means editing this struct under a new
// version and re-running the holdout comparison.
struct SelectorSettings {
    std::string name{"ladder-selector-v1"};
    std::string version{"1.0.0"};
    double max_uncertainty_kj{10.0};  // rungs above this are skipped
    bool require_engine_available{true};
    bool allow_escalation{true};  // false: cheapest rung only, else abstain
    int max_multiplicity_for_semi{2};  // higher multiplicities skip semi
    bool escalate_on_spin_contamination{true};
    bool escalate_on_scf_failure{true};
    std::string provenance;
};

[[nodiscard]] SelectorSettings make_selector_settings_v1();
[[nodiscard]] std::string_view selector_provenance() noexcept;

// ---------- selection (no numbers invented) ----------

struct RungDecision {
    std::string case_id;
    bool abstained{true};
    std::string selected_rung_id;  // empty when abstained
    LadderAbstainReason abstain_reason{LadderAbstainReason::NoApplicableRung};
    std::vector<std::string> reasons;  // human-readable rule trace
    std::string provenance;
};

// Interpretable selection rule (deterministic, cheapest-first):
//  1. invalid XYZ or charge/multiplicity outside [-5,5]/[1,5] -> InvalidInput;
//  2. visit rungs in cost-rank order; the first rung passing every gate wins;
//  3. gates per rung: applicability domain, semi multiplicity cap, spin and
//     SCF escalation flags (semi rung only), engine Available (when
//     require_engine_available), fixed uncertainty cap;
//  4. allow_escalation=false restricts the search to the cheapest rung;
//  5. no winner -> abstain: EngineUnavailable when every otherwise-applicable
//     rung failed availability, UncertaintyTooHigh when every such rung
//     failed the cap, else NoApplicableRung. Every skipped rung leaves one
//     reason line so the choice is auditable.
[[nodiscard]] RungDecision decide_rung(
    const RecipeLadder& ladder, std::string_view case_id,
    const MoleculeDescriptors& desc, const LadderObservation& obs,
    const std::vector<EngineStatus>& engines, const SelectorSettings& settings);

// Fixed-baseline decision: the pinned rung for the strategy is attempted
// with the same gates but WITHOUT escalation. Any gate failure abstains.
[[nodiscard]] RungDecision decide_fixed_rung(
    const RecipeLadder& ladder, LadderStrategy strategy, std::string_view case_id,
    const MoleculeDescriptors& desc, const std::vector<EngineStatus>& engines,
    const SelectorSettings& settings);

// ---------- benchmark cases (molecular fixtures) ----------

// One synthetic per-rung computed value in kJ/mol. Unknown energies stay
// unknown with a failure detail; non-converged numbers are never trusted.
struct LadderComputedValue {
    std::string rung_id;
    TriValue<double> energy_kj;
    std::string convergence;  // "scf-converged" or "not-converged"
    TriValue<double> uncertainty_kj;  // engine-stated half-width when known
    double wall_seconds{0.0};  // synthetic illustrative runtime
    std::string failure_detail;  // non-empty when energy unknown
};

// Experimental outcome label kept SEPARATE from the energy path. Counted in
// OutcomeSummary only; the comparator never sees it.
struct OutcomeLabel {
    std::string label;  // e.g. "high-yield", "" == no outcome recorded
    MeasurementType measurement{MeasurementType::YieldOutcome};
    TriValue<double> value;  // unknown for ProductOutcome / missing data
    std::string units;  // "percent"/"fraction" or "" for product labels
    std::string assay;  // verbatim assay, e.g. "HPLC-yield"
};

struct LadderCase {
    std::string case_id;
    std::string species_id;
    std::string xyz;  // allowlisted XYZ document
    int charge{0};
    int multiplicity{1};
    std::string charge_spin;  // e.g. "0 / singlet"
    GroupingKeys groups;  // paper / patent-family / scaffold holdout keys
    // Synthetic energy reference for barrier/energy metrics (kJ/mol).
    TriValue<double> reference_energy_kj;
    std::string reference_units{"kJ/mol"};
    TriValue<double> reference_uncertainty_kj;
    std::string reference_method;  // verbatim, must not mention "yield"
    std::string reference_citation;
    std::vector<LadderComputedValue> computed;  // one per rung id
    OutcomeLabel outcome;  // experimental label, never scored as energy
    std::string provenance;

    [[nodiscard]] const LadderComputedValue* find_computed(
        std::string_view rung_id) const;
};

struct LadderBenchmarkSet {
    std::string name;
    std::string provenance;
    std::vector<LadderCase> cases;  // set order preserved

    [[nodiscard]] const LadderCase* find(std::string_view id) const;
};

// Validation (pure, offline):
//  * set name/provenance non-empty; case ids unique/non-empty;
//  * species_id, xyz, charge_spin, reference_method/citation, provenance
//    non-empty; charge in [-5,5], multiplicity in [1,5];
//  * xyz must pass validate_xyz; charge_spin must equal
//    format_charge_spin(charge, multiplicity);
//  * scaffold_id non-empty (scaffold holdout needs it);
//  * energy references: known values require energy units; unknown values
//    are allowed (OutcomeOnly cases) but then the outcome label must be set;
//    reference_method must not mention "yield" (yield-to-energy guard);
//  * computed: rung ids unique per case; known energies need convergence
//    "scf-converged"; unknown energies need a failure detail;
//  * outcome labels: empty label carries no value/units; ProductOutcome
//    carries no numeric value/units; other outcomes with known values use
//    "percent" ([0,100]) or "fraction" ([0,1]); energy units rejected.
[[nodiscard]] std::vector<EvalIssue> validate_ladder_benchmark_set(
    const LadderBenchmarkSet& set);

// ---------- fixtures (low-risk, synthetic, deterministic) ----------

[[nodiscard]] RecipeLadder make_recipe_ladder_v1();
[[nodiscard]] LadderBenchmarkSet make_ladder_benchmark_set_v1();
[[nodiscard]] std::string_view ladder_provenance() noexcept;
[[nodiscard]] std::string_view ladder_benchmark_provenance() noexcept;

// ---------- scoring (reuses the verified comparator) ----------

struct LadderCaseScore {
    std::string case_id;
    std::string strategy;  // to_string(LadderStrategy)
    RungDecision decision;
    ComparisonResult comparison;  // from compare_value when a rung is scored
    TriValue<double> abs_error_kj;  // |delta| when scored, else unknown
    double cost_weight{0.0};  // selected rung cost when scored, else 0
    TriValue<double> scored_uncertainty_kj;  // computed/rung half-width
    bool scored{false};
    std::string provenance;
};

// Scores one case under one strategy. Fixed strategies attempt their pinned
// rung; Selector uses decide_rung. The numeric path builds a one-value
// CalibrationSet plus a one-observation EvidenceRegistry and calls
// compare_value, so verdicts, bands and uncertainty-capping match the
// verified comparison exactly. Outcome labels are never consulted here.
[[nodiscard]] LadderCaseScore score_case(
    const RecipeLadder& ladder, const LadderBenchmarkSet& set,
    std::string_view case_id, LadderStrategy strategy,
    const std::vector<EngineStatus>& engines,
    const SelectorSettings& selector, const TolerancePolicy& tolerance,
    const LadderObservation& obs = LadderObservation{});

// ---------- grouped holdout splits (ladder cases) ----------

// Same deterministic group-holdout rule as eval_extract: distinct non-empty
// groups ordered by FNV-1a("salt|dimension|group"), first
// ceil(N*fraction) clamped to [1, N-1] held out; empty-group records stay in
// train with an explicit note.
[[nodiscard]] EvalSplit make_ladder_holdout_split(
    const LadderBenchmarkSet& set, const SplitPolicy& policy);
[[nodiscard]] std::vector<LeakageIssue> check_ladder_split_leakage(
    const LadderBenchmarkSet& set, const EvalSplit& split);

// ---------- grouped holdout metrics ----------

struct LadderHoldoutMetrics {
    std::string strategy;
    std::string split_name;
    HoldoutDimension dimension{HoldoutDimension::Scaffold};
    std::vector<std::string> heldout_groups;  // sorted
    std::vector<EngineStatus> engine_availability;  // actual snapshot scored
    int n_total{0};  // held-out cases
    int n_scored{0};
    int n_abstained{0};
    int n_agreement{0};
    int n_marginal{0};
    int n_disagreement{0};
    int n_abstain_engine_unavailable{0};
    int n_abstain_no_applicable{0};
    TriValue<double> mae_kj;  // mean |delta| over scored, else unknown
    TriValue<double> max_abs_error_kj;
    TriValue<double> mean_cost;  // mean rung cost over scored, else unknown
    TriValue<double> mean_uncertainty_kj;  // mean half-width over scored-known
    // Outcome reporting, kept disjoint from the energy metrics above.
    int n_outcome_labelled{0};
    std::vector<std::string> outcome_labels;  // sorted unique labels held out
    std::string provenance;
};

// Scores every held-out id in the split under one strategy (train ids are
// listed for provenance but never scored). Deterministic: heldout_ids order
// drives scoring; aggregates are order-independent sums.
[[nodiscard]] LadderHoldoutMetrics score_holdout(
    const RecipeLadder& ladder, const LadderBenchmarkSet& set,
    const EvalSplit& split, LadderStrategy strategy,
    const std::vector<EngineStatus>& engines,
    const SelectorSettings& selector, const TolerancePolicy& tolerance);

// Compares all four strategies on one split in fixed order:
// fixed-semiempirical, fixed-dft, fixed-wavefunction, selector.
[[nodiscard]] std::vector<LadderHoldoutMetrics> compare_strategies(
    const RecipeLadder& ladder, const LadderBenchmarkSet& set,
    const EvalSplit& split, const std::vector<EngineStatus>& engines,
    const SelectorSettings& selector, const TolerancePolicy& tolerance);

// ---------- digests ----------

// Canonical string over the benchmark data (provenance labels excluded from
// case bodies but set name included; case order normalised by id). Same case
// multiset ==> identical digest; any data change ==> different digest.
[[nodiscard]] std::string ladder_benchmark_digest(const LadderBenchmarkSet& set);

// One-line availability summary for receipts, e.g.
// "available: xtb@6.7.0; not-installed: cp2k, psi4; not-probed: tblite".
[[nodiscard]] std::string ladder_engine_summary(
    const std::vector<EngineStatus>& engines);

}  // namespace osp
