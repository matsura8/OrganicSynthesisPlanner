// Organic Synthesis Planner - reviewed evaluation-extract ingest contract
// (OSP-CALIB-03: small pre-reviewed ORD-derived evidence extracts linked to
// the verified manifest, plus separately sourced numerical references).
// SPDX-License-Identifier: Apache-2.0
//
// Ingest and evaluation-input contract ONLY. This increment deliberately
// stops before any model fitting, ranking, or engine execution:
//
//  * no reaction-record parsing, no dataset downloads, no network;
//  * no yield fitting, no route modeling, no condition optimisation;
//  * unknown stays unknown (TriValue), never zero-filled;
//  * outcome evidence (yield/conversion/selectivity/product) is kept in a
//    different family from numerical barrier/energy values, and energy MUST
//    NOT be inferred from yield (enforced by validation);
//  * ORD-derived extracts link to the pinned manifest digests and dataset
//    rows; the unrestricted reaction dataset is never opened here;
//  * numerical references are separately sourced (never ORD) and validated
//    in their own registry.
//
// Determinism: validation, canonical keys, digests, deduplication and
// holdout splits are pure, offline and order-stable. Same input bytes ==
// identical outputs. Every failure is an explicit EvalIssue naming the
// record, field and reason. Tests use synthetic fixtures only.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/osp/evidence.hpp"      // EvidenceKind, Confidence
#include "core/osp/ord_snapshot.hpp"  // manifest types + license lock
#include "core/osp/route.hpp"         // TriValue

namespace osp {

// ---------- closed measurement vocabulary ----------

// What was measured or referenced. Outcome kinds describe reported reaction
// outcomes; kinetics/thermo kinds describe directly measured rate or thermal
// data; reference kinds describe high-level computed values from a separate
// suite (GMTKN55-style). There is deliberately NO "barrier-from-yield" kind.
enum class MeasurementType : std::uint8_t {
    ProductOutcome,      // reported product identity (no numeric value)
    YieldOutcome,        // reported yield (percent or fraction)
    ConversionOutcome,   // reported conversion (percent or fraction)
    SelectivityOutcome,  // reported selectivity (percent or fraction)
    RateKinetics,        // measured rate constant k(T)
    BarrierFromKinetics, // barrier derived from kinetics with stated method
    ReactionEnthalpy,    // measured reaction enthalpy (calorimetry/thermo)
    ReactionEnergy,      // high-level reference reaction energy (separate suite)
    BarrierReference,    // high-level reference barrier (separate suite)
};

[[nodiscard]] constexpr std::string_view to_string(MeasurementType m) noexcept {
    switch (m) {
        case MeasurementType::ProductOutcome:      return "product-outcome";
        case MeasurementType::YieldOutcome:        return "yield-outcome";
        case MeasurementType::ConversionOutcome:   return "conversion-outcome";
        case MeasurementType::SelectivityOutcome:  return "selectivity-outcome";
        case MeasurementType::RateKinetics:        return "rate-kinetics";
        case MeasurementType::BarrierFromKinetics: return "barrier-from-kinetics";
        case MeasurementType::ReactionEnthalpy:    return "reaction-enthalpy";
        case MeasurementType::ReactionEnergy:      return "reaction-energy";
        case MeasurementType::BarrierReference:    return "barrier-reference";
    }
    return "invalid";
}

// Coarse family used to keep outcome ranking inputs apart from numerical
// barrier/energy error inputs.
enum class MeasurementFamily : std::uint8_t {
    Outcome,            // product/yield/conversion/selectivity
    KineticsThermo,     // rate / kinetics-derived barrier / measured enthalpy
    NumericalReference,  // separately sourced high-level energy/barrier
};

[[nodiscard]] constexpr MeasurementFamily measurement_family(
    MeasurementType m) noexcept {
    switch (m) {
        case MeasurementType::ProductOutcome:
        case MeasurementType::YieldOutcome:
        case MeasurementType::ConversionOutcome:
        case MeasurementType::SelectivityOutcome:
            return MeasurementFamily::Outcome;
        case MeasurementType::RateKinetics:
        case MeasurementType::BarrierFromKinetics:
        case MeasurementType::ReactionEnthalpy:
            return MeasurementFamily::KineticsThermo;
        case MeasurementType::ReactionEnergy:
        case MeasurementType::BarrierReference:
            return MeasurementFamily::NumericalReference;
    }
    return MeasurementFamily::Outcome;
}

[[nodiscard]] constexpr std::string_view to_string(MeasurementFamily f) noexcept {
    switch (f) {
        case MeasurementFamily::Outcome:            return "outcome";
        case MeasurementFamily::KineticsThermo:     return "kinetics-thermo";
        case MeasurementFamily::NumericalReference: return "numerical-reference";
    }
    return "invalid";
}

[[nodiscard]] constexpr bool is_outcome_measurement(MeasurementType m) noexcept {
    return measurement_family(m) == MeasurementFamily::Outcome;
}

[[nodiscard]] constexpr bool is_energy_measurement(MeasurementType m) noexcept {
    return m == MeasurementType::BarrierFromKinetics ||
           m == MeasurementType::ReactionEnthalpy ||
           m == MeasurementType::ReactionEnergy ||
           m == MeasurementType::BarrierReference;
}

// ---------- assay / conditions (kept verbatim, unknown stays explicit) ----------

// How the value was obtained and under what conditions. Every field is a
// verbatim string from the review note; "unknown" is written literally when
// the source does not state it, never left to be guessed.
struct AssayConditions {
    std::string assay;         // e.g. "HPLC-yield", "stopped-flow-kinetics"
    std::string temperature;   // e.g. "298.15 K", "unknown"
    std::string solvent;       // e.g. "ethanol", "unknown"
    std::string concentration;  // e.g. "0.1 M", "unknown"
    std::string duration;      // e.g. "2 h", "unknown"
    std::string notes;         // free review note, may be empty

    [[nodiscard]] std::string signature() const;
};

// ---------- source / data-use permission (kept per record) ----------

// Operation-specific permission carried by every extract/reference. Evaluation
// use must be explicitly permitted; anything else stays denied unless the
// record says otherwise. `license` names the governing license label and
// `terms_ref` points at the human-readable terms note.
struct DataUsePermission {
    std::string source_key;  // e.g. "ord-snapshot-v1:syn-demo-001"
    std::string license;     // e.g. "CC BY-SA 4.0"
    bool allow_eval_use{false};
    bool allow_train_use{false};
    bool allow_display{false};
    bool allow_redistribute{false};
    std::string terms_ref;  // e.g. "terms:ord-cc-by-sa-4.0"
};

// ---------- holdout grouping keys (paper / patent family / scaffold) ----------

// Group identities used for holdout splits. At least the scaffold id is
// required on every record; ORD extracts additionally require a paper id or
// a patent-family id (patent-only records carry an empty paper id).
struct GroupingKeys {
    std::string paper_id;          // e.g. "PAPER-SYN-001", may be empty
    std::string patent_family_id;  // e.g. "FAM-SYN-A", may be empty
    std::string scaffold_id;       // e.g. "SCAF-ESTER-01", required
};

// ---------- ORD-derived evidence extract ----------

// One small pre-reviewed low-risk evidence record derived from a pinned ORD
// dataset row. `dataset_id`/`dataset_path` name the manifest row; the
// reaction-record bytes themselves are never opened by this contract.
// `reaction_ref` is an opaque locator (record id/index) meaningful only
// alongside the pinned snapshot.
struct OrdEvidenceExtract {
    std::string extract_id;    // unique within the bundle
    std::string dataset_id;    // must exist in DATASETS.jsonl
    std::string dataset_path;  // must match that row's path
    std::string reaction_ref;  // opaque record locator, non-empty
    MeasurementType measurement{MeasurementType::YieldOutcome};
    EvidenceKind kind{EvidenceKind::SyntheticFixture};
    AssayConditions assay;
    TriValue<double> value;      // unknown for ProductOutcome / missing data
    std::string units;           // "percent"/"fraction", energy, rate, or empty
    TriValue<double> uncertainty;  // stated half-width when available
    std::string uncertainty_note;
    std::string product_label;  // required iff ProductOutcome, else empty
    DataUsePermission permission;
    GroupingKeys groups;
    std::string citation;    // required review citation (synthetic in fixtures)
    std::string reviewer;    // who pre-reviewed this extract, non-empty
    std::string provenance;  // extraction note, always states synthetic/demo

    // Deterministic canonical key: identical key <=> same underlying
    // observation for dedup purposes (identity/citation/provenance excluded).
    [[nodiscard]] std::string canonical_key() const;
};

// One bundle of ORD-derived extracts pinned to a verified manifest pair via
// the recorded digests (see ord_snapshot_digest / ord_datasets_digest).
struct OrdExtractBundle {
    std::string name;
    std::string provenance;
    std::string snapshot_digest;  // expected ord_snapshot_digest value
    std::string datasets_digest;  // expected ord_datasets_digest value
    std::vector<OrdEvidenceExtract> extracts;  // bundle order preserved

    [[nodiscard]] const OrdEvidenceExtract* find(std::string_view id) const;
};

// ---------- separately sourced numerical reference ----------

// One high-level numerical reference value from a suite that is NOT the ORD
// snapshot (GMTKN55-style). Kept in its own registry so outcome evidence and
// numerical error inputs can never be mixed silently.
struct NumericalReferenceEntry {
    std::string ref_id;      // unique within the set
    std::string suite;       // e.g. "synthetic-thermo-like-v1" (never ORD)
    std::string entry_id;    // suite-local entry key, non-empty
    MeasurementType measurement{MeasurementType::ReactionEnergy};
    std::string quantity;    // e.g. "reaction-energy", "barrier"
    std::string species_id;  // curated species/reaction key for calibration
    TriValue<double> value;
    std::string units;
    TriValue<double> uncertainty;
    std::string method;  // reference method, verbatim, non-empty
    DataUsePermission permission;
    GroupingKeys groups;  // scaffold required; paper/family optional here
    std::string citation;
    std::string provenance;

    [[nodiscard]] std::string canonical_key() const;
};

struct NumericalReferenceSet {
    std::string name;
    std::string provenance;
    std::vector<NumericalReferenceEntry> refs;  // set order preserved

    [[nodiscard]] const NumericalReferenceEntry* find(std::string_view id) const;
};

// ---------- explicit validation issues ----------

struct EvalIssue {
    std::string record_id;
    std::string field;
    std::string message;
};

// ---------- validation (pure, offline, deterministic) ----------

// Rules (ORD bundle):
//  * bundle name/provenance/digests non-empty; extract ids unique/non-empty;
//  * dataset_id/path/reaction_ref, assay.assay, citation, reviewer,
//    provenance non-empty;
//  * kind must be Experimental, PatentDerived or SyntheticFixture (Computed,
//    Predicted, NumericalReference and ReviewedTemplate do not belong here);
//  * ProductOutcome: value MUST be unknown, units empty, product_label set;
//    every other outcome with a known value uses "percent" (0-100) or
//    "fraction" (0-1); energy units are rejected on outcomes;
//  * ReactionEnergy/BarrierReference MUST NOT appear in an ORD bundle (they
//    belong in the separately sourced numerical set);
//  * BarrierFromKinetics/ReactionEnthalpy in an ORD bundle require a kinetics
//    or thermochemistry assay naming ("kinetics", "eyring", "calorimetry" or
//    "thermochemistry", case-insensitive) and MUST NOT mention "yield";
//    any energy measurement whose assay mentions "yield" is rejected as a
//    yield-to-energy inference, whatever the registry;
//  * uncertainty, when known, must be >= 0;
//  * permission source_key/license/terms_ref non-empty, license must equal
//    the pinned snapshot license, and allow_eval_use must be true;
//  * scaffold_id non-empty; paper_id or patent_family_id non-empty.
[[nodiscard]] std::vector<EvalIssue> validate_ord_extract_bundle(
    const OrdExtractBundle& bundle);

// Rules (numerical set):
//  * set name/provenance non-empty; ref ids unique/non-empty;
//  * suite/entry_id/quantity/species_id/method/citation/provenance non-empty;
//  * suite MUST NOT name the ORD snapshot (case-insensitive "ord" rejected);
//  * outcome measurements MUST NOT appear here (they belong in the ORD
//    bundle); energy kinds require energy units ("kJ/mol", "kcal/mol",
//    "J/mol", "eV", "Hartree"); RateKinetics requires non-empty units;
//  * the same yield-to-energy assay guard applies: no energy value whose
//    method or citation context claims a yield derivation is accepted - the
//    method field MUST NOT mention "yield" (case-insensitive);
//  * uncertainty, when known, must be >= 0;
//  * permission source_key/license/terms_ref non-empty and allow_eval_use
//    must be true (license is suite-specific, not the ORD lock);
//  * scaffold_id non-empty.
[[nodiscard]] std::vector<EvalIssue> validate_numerical_reference_set(
    const NumericalReferenceSet& set);

// ---------- linkage to the verified manifest (metadata only) ----------

// Checks one extract bundle against an already-parsed manifest pair:
//  * bundle digests must equal ord_snapshot_digest / ord_datasets_digest;
//  * every extract's dataset_id must exist in the catalog with a matching
//    path, and that path must be listed in the snapshot file inventory;
//  * the manifest license must equal the pinned lock and every extract's
//    permission license must match it.
// Reaction-record bytes are never opened; only manifest metadata is read.
[[nodiscard]] std::vector<EvalIssue> link_extracts_to_manifest(
    const OrdExtractBundle& bundle, const OrdSnapshotManifest& manifest,
    const OrdDatasetCatalog& catalog);

// ---------- deterministic deduplication ----------

struct DuplicateGroup {
    std::string canonical_key;
    std::vector<std::string> record_ids;  // all ids sharing the key, sorted
    std::string kept_id;                  // first in (key, id) order
};

struct OrdDedupReport {
    std::vector<OrdEvidenceExtract> unique;  // kept records, sorted by id
    std::vector<DuplicateGroup> duplicates;  // one per key with >1 record
};

struct NumericalDedupReport {
    std::vector<NumericalReferenceEntry> unique;  // kept, sorted by id
    std::vector<DuplicateGroup> duplicates;
};

// Sorts records by (canonical_key, record id); the first per key is kept.
// Fully deterministic: same input multiset ==> identical report whatever the
// input order. Uncertainty/permission/citation/provenance differences do not
// split a duplicate group (they annotate the same observation).
[[nodiscard]] OrdDedupReport deduplicate_ord_extracts(
    const OrdExtractBundle& bundle);
[[nodiscard]] NumericalDedupReport deduplicate_numerical_refs(
    const NumericalReferenceSet& set);

// ---------- paper / patent-family / scaffold holdout splits ----------

enum class HoldoutDimension : std::uint8_t {
    Paper,
    PatentFamily,
    Scaffold,
};

[[nodiscard]] constexpr std::string_view to_string(HoldoutDimension d) noexcept {
    switch (d) {
        case HoldoutDimension::Paper:        return "paper";
        case HoldoutDimension::PatentFamily: return "patent-family";
        case HoldoutDimension::Scaffold:     return "scaffold";
    }
    return "invalid";
}

struct SplitPolicy {
    HoldoutDimension dimension{HoldoutDimension::Paper};
    double holdout_fraction{0.25};  // (0, 1) exclusive
    std::string salt{"eval-split-v1"};  // version pin for the hash order
};

struct EvalSplit {
    HoldoutDimension dimension{HoldoutDimension::Paper};
    std::string name;  // e.g. "paper-holdout-v1"
    std::vector<std::string> train_ids;      // sorted
    std::vector<std::string> heldout_ids;    // sorted
    std::vector<std::string> heldout_groups;  // sorted group values held out
    std::vector<std::string> notes;  // empty-group / single-group statements
    std::string provenance;
};

// Deterministic group holdout: distinct non-empty groups are ordered by the
// FNV-1a hash of "salt|dimension|group" (ties broken by group id), then the
// first ceil(N*fraction) groups - clamped to [1, N-1] - are held out.
// Records with an empty group for the split dimension stay in train with an
// explicit note. Same inputs ==> identical split.
[[nodiscard]] EvalSplit make_ord_holdout_split(const OrdExtractBundle& bundle,
                                              const SplitPolicy& policy);
[[nodiscard]] EvalSplit make_numerical_holdout_split(
    const NumericalReferenceSet& set, const SplitPolicy& policy);

// ---------- leakage checks ----------

struct LeakageIssue {
    std::string split_name;
    std::string group_value;  // overlapping group, or "" for partition faults
    std::string detail;
    std::vector<std::string> train_ids;    // train side of the overlap
    std::vector<std::string> heldout_ids;  // held-out side of the overlap
};

// Checks one split against its source records:
//  * every record id appears exactly once across train+heldout (missing,
//    duplicated-across-sides and unknown ids all report);
//  * no non-empty group value for the split dimension appears on both sides;
//  * the recorded heldout_groups must match the groups actually held out.
// Empty result == clean split.
[[nodiscard]] std::vector<LeakageIssue> check_ord_split_leakage(
    const OrdExtractBundle& bundle, const EvalSplit& split);
[[nodiscard]] std::vector<LeakageIssue> check_numerical_split_leakage(
    const NumericalReferenceSet& set, const EvalSplit& split);

// Cross-source scaffold overlap: every scaffold appearing in BOTH the ORD
// bundle and the numerical set is reported (split_name
// "cross-source-scaffold", ORD ids in train_ids, numerical ids in
// heldout_ids). Shared scaffolds across separately sourced inputs must stay
// disjoint for evaluation or be explicitly justified.
[[nodiscard]] std::vector<LeakageIssue> check_cross_source_scaffold_overlap(
    const OrdExtractBundle& bundle, const NumericalReferenceSet& set);

// ---------- deterministic digests ----------

// Canonical strings over bundle/set *data* (provenance labels excluded from
// the record bodies but bundle/set names included; record order normalised
// by id). Same record multiset ==> identical digest; any data change ==>
// different digest. Length-prefixed so separators can never collide.
[[nodiscard]] std::string ord_extract_bundle_digest(const OrdExtractBundle& bundle);
[[nodiscard]] std::string numerical_reference_digest(const NumericalReferenceSet& set);

// ---------- synthetic fixtures (low-risk, in-code, no real ORD data) ----------

// Small pre-reviewed-style bundle (6 extracts, one exact-duplicate pair,
// shared paper/family/scaffold groups, one kinetics-derived barrier) pinned
// to the synthetic manifest digests so linkage passes. Benign
// esterification/amide-style demo chemistry with illustrative numbers only.
[[nodiscard]] OrdExtractBundle make_synthetic_ord_extract_bundle();
// Separately sourced numerical set (4 refs, one exact-duplicate pair, two
// scaffolds intentionally overlapping the ORD bundle for the cross-source
// check plus one disjoint scaffold). Illustrative numbers only.
[[nodiscard]] NumericalReferenceSet make_synthetic_numerical_reference_set();
[[nodiscard]] std::string_view eval_extract_fixture_provenance() noexcept;

}  // namespace osp
