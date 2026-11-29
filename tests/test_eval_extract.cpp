// Organic Synthesis Planner - evaluation-extract ingest tests (OSP-CALIB-03).
// All fixtures are synthetic low-risk educational records; no real ORD data
// is used or needed. Expectations are pinned exactly (deterministic).
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <string>
#include <vector>

#include "core/osp/eval_extract.hpp"
#include "core/osp/ord_snapshot.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

bool has_issue(const std::vector<EvalIssue>& issues, const std::string& id_sub,
               const std::string& field_sub, const std::string& msg_sub = "") {
    for (const auto& i : issues) {
        if (i.record_id.find(id_sub) == std::string::npos) continue;
        if (i.field.find(field_sub) == std::string::npos) continue;
        if (!msg_sub.empty() && i.message.find(msg_sub) == std::string::npos)
            continue;
        return true;
    }
    return false;
}

bool has_leak(const std::vector<LeakageIssue>& issues, const std::string& detail_sub,
              const std::string& group = "") {
    for (const auto& i : issues) {
        if (i.detail.find(detail_sub) == std::string::npos) continue;
        if (!group.empty() && i.group_value != group) continue;
        return true;
    }
    return false;
}

std::string split_digest(const EvalSplit& s) {
    std::string d = s.name + "|" + std::string(to_string(s.dimension)) + "\n";
    for (const auto& id : s.train_ids) d += "T " + id + "\n";
    for (const auto& id : s.heldout_ids) d += "H " + id + "\n";
    for (const auto& g : s.heldout_groups) d += "G " + g + "\n";
    for (const auto& n : s.notes) d += "N " + n + "\n";
    return d;
}

}  // namespace

// ---------- fixtures validate and link cleanly ----------

TEST_CASE(eval_fixtures_validate_cleanly_and_link_to_manifest) {
    const auto bundle = make_synthetic_ord_extract_bundle();
    const auto refs = make_synthetic_numerical_reference_set();
    CHECK(validate_ord_extract_bundle(bundle).empty());
    CHECK(validate_numerical_reference_set(refs).empty());

    const auto manifest = make_synthetic_ord_snapshot();
    const auto catalog = make_synthetic_ord_datasets();
    CHECK(validate_ord_snapshot(manifest, "fixture").empty());
    CHECK(validate_ord_datasets(catalog, "fixture").empty());
    CHECK(link_extracts_to_manifest(bundle, manifest, catalog).empty());

    CHECK(bundle.extracts.size() == 6u);
    CHECK(refs.refs.size() == 4u);
    CHECK(bundle.find("ex-syn-001") != nullptr);
    CHECK(refs.find("ref-syn-001") != nullptr);
    CHECK(bundle.find("no-such-id") == nullptr);
}

TEST_CASE(eval_measurement_families_are_closed) {
    CHECK(measurement_family(MeasurementType::YieldOutcome) ==
          MeasurementFamily::Outcome);
    CHECK(measurement_family(MeasurementType::ProductOutcome) ==
          MeasurementFamily::Outcome);
    CHECK(measurement_family(MeasurementType::RateKinetics) ==
          MeasurementFamily::KineticsThermo);
    CHECK(measurement_family(MeasurementType::BarrierFromKinetics) ==
          MeasurementFamily::KineticsThermo);
    CHECK(measurement_family(MeasurementType::ReactionEnergy) ==
          MeasurementFamily::NumericalReference);
    CHECK(is_outcome_measurement(MeasurementType::SelectivityOutcome));
    CHECK(!is_outcome_measurement(MeasurementType::ReactionEnthalpy));
    CHECK(is_energy_measurement(MeasurementType::BarrierReference));
    CHECK(!is_energy_measurement(MeasurementType::YieldOutcome));
    CHECK(!is_energy_measurement(MeasurementType::RateKinetics));
}

// ---------- the yield-to-energy guard ----------

TEST_CASE(eval_yield_to_energy_guard_rejects) {
    auto bundle = make_synthetic_ord_extract_bundle();
    // Kinetics-derived barrier relabelled with a yield assay: rejected.
    bundle.extracts[5].assay.assay = "HPLC-yield-derived";
    const auto issues = validate_ord_extract_bundle(bundle);
    CHECK(has_issue(issues, "ex-syn-006", "assay.assay", "yield"));

    auto refs = make_synthetic_numerical_reference_set();
    refs.refs[0].method = "yield-derived estimate (not a reference)";
    const auto rissues = validate_numerical_reference_set(refs);
    CHECK(has_issue(rissues, "ref-syn-001", "method", "yield"));
}

// ---------- ORD placement rules ----------

TEST_CASE(eval_ord_placement_rules_reject_misplaced_records) {
    auto bundle = make_synthetic_ord_extract_bundle();

    // High-level reference kinds belong in the numerical set.
    bundle.extracts[0].measurement = MeasurementType::ReactionEnergy;
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001",
                    "measurement", "numerical reference"));
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].measurement = MeasurementType::BarrierReference;
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001",
                    "measurement", "numerical reference"));

    // Computed predictions are not ORD-derived evidence.
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].kind = EvidenceKind::Computed;
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001", "kind",
                    "does not belong"));

    // Product records carry no numeric value, units or uncertainty.
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[4].value = TriValue<double>{50.0, "x"};
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-005", "value",
                    "must not carry"));
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[4].product_label.clear();
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-005",
                    "product_label", "must name"));

    // Outcomes use percent/fraction, never energy units.
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].units = "kJ/mol";
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001", "units",
                    "percent"));
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].value = TriValue<double>{150.0, "x"};
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001", "value",
                    "[0, 100]"));

    // Kinetics/thermo ORD values must name their method.
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[5].assay.assay = "unspecified demo assay";
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-006",
                    "assay.assay", "must name"));

    // Groups and permissions are required.
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].groups.scaffold_id.clear();
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001",
                    "scaffold", "non-empty"));
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[2].groups.patent_family_id.clear();
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-003",
                    "paper_id", "patent-family"));
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].permission.allow_eval_use = false;
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001",
                    "allow_eval_use", "not permitted"));
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].permission.license = "MIT";
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001",
                    "license", "pinned snapshot"));
    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[1].extract_id = "ex-syn-001";
    CHECK(has_issue(validate_ord_extract_bundle(bundle), "ex-syn-001",
                    "extract_id", "duplicate"));
}

TEST_CASE(eval_numerical_placement_rules_reject_outcomes_and_ord) {
    auto refs = make_synthetic_numerical_reference_set();

    refs.refs[0].measurement = MeasurementType::YieldOutcome;
    CHECK(has_issue(validate_numerical_reference_set(refs), "ref-syn-001",
                    "measurement", "ORD bundle"));

    refs = make_synthetic_numerical_reference_set();
    refs.refs[0].suite = "ord-snapshot-derived";
    CHECK(has_issue(validate_numerical_reference_set(refs), "ref-syn-001",
                    "suite", "separately sourced"));

    refs = make_synthetic_numerical_reference_set();
    refs.refs[0].units = "percent";
    CHECK(has_issue(validate_numerical_reference_set(refs), "ref-syn-001",
                    "units", "energy units"));

    refs = make_synthetic_numerical_reference_set();
    refs.refs[0].method.clear();
    CHECK(has_issue(validate_numerical_reference_set(refs), "ref-syn-001",
                    "method", "non-empty"));

    refs = make_synthetic_numerical_reference_set();
    refs.refs[1].ref_id = "ref-syn-001";
    CHECK(has_issue(validate_numerical_reference_set(refs), "ref-syn-001",
                    "ref_id", "duplicate"));

    refs = make_synthetic_numerical_reference_set();
    refs.refs[0].permission.allow_eval_use = false;
    CHECK(has_issue(validate_numerical_reference_set(refs), "ref-syn-001",
                    "allow_eval_use", "not permitted"));
}

// ---------- manifest linkage ----------

TEST_CASE(eval_linkage_detects_digest_and_dataset_mismatch) {
    const auto manifest = make_synthetic_ord_snapshot();
    const auto catalog = make_synthetic_ord_datasets();

    auto bundle = make_synthetic_ord_extract_bundle();
    bundle.snapshot_digest = "tampered";
    CHECK(has_issue(link_extracts_to_manifest(bundle, manifest, catalog),
                    "synthetic-eval-bundle-v1", "snapshot_digest", "match"));

    bundle = make_synthetic_ord_extract_bundle();
    bundle.datasets_digest = "tampered";
    CHECK(has_issue(link_extracts_to_manifest(bundle, manifest, catalog),
                    "synthetic-eval-bundle-v1", "datasets_digest", "match"));

    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].dataset_id = "syn-no-such-dataset";
    CHECK(has_issue(link_extracts_to_manifest(bundle, manifest, catalog),
                    "ex-syn-001", "dataset_id", "not listed"));

    bundle = make_synthetic_ord_extract_bundle();
    bundle.extracts[0].dataset_path = "datasets/synthetic-demo/wrong.json";
    CHECK(has_issue(link_extracts_to_manifest(bundle, manifest, catalog),
                    "ex-syn-001", "dataset_path", "does not match"));
}

// ---------- deduplication ----------

TEST_CASE(eval_ord_dedup_is_deterministic_and_groups_duplicates) {
    const auto bundle = make_synthetic_ord_extract_bundle();
    const auto a = deduplicate_ord_extracts(bundle);
    const auto b = deduplicate_ord_extracts(bundle);
    CHECK(a.unique.size() == 5u);  // 6 records, one duplicate pair
    CHECK(a.duplicates.size() == 1u);
    CHECK(a.duplicates[0].kept_id == "ex-syn-001");
    CHECK(a.duplicates[0].record_ids.size() == 2u);
    CHECK(a.duplicates[0].record_ids[0] == "ex-syn-001");
    CHECK(a.duplicates[0].record_ids[1] == "ex-syn-002");
    // Deterministic: identical report on repeat.
    CHECK(a.unique.size() == b.unique.size());
    for (std::size_t i = 0; i < a.unique.size(); ++i)
        CHECK(a.unique[i].extract_id == b.unique[i].extract_id);
    CHECK(a.duplicates[0].canonical_key == b.duplicates[0].canonical_key);

    // Order-stable: reversing the input yields the same kept set and group.
    auto reversed = bundle;
    std::reverse(reversed.extracts.begin(), reversed.extracts.end());
    const auto c = deduplicate_ord_extracts(reversed);
    CHECK(c.unique.size() == 5u);
    CHECK(c.duplicates.size() == 1u);
    CHECK(c.duplicates[0].kept_id == "ex-syn-001");
    CHECK(c.duplicates[0].canonical_key == a.duplicates[0].canonical_key);
}

TEST_CASE(eval_numerical_dedup_groups_duplicates) {
    const auto set = make_synthetic_numerical_reference_set();
    const auto rep = deduplicate_numerical_refs(set);
    CHECK(rep.unique.size() == 3u);  // 4 refs, one duplicate pair
    CHECK(rep.duplicates.size() == 1u);
    CHECK(rep.duplicates[0].kept_id == "ref-syn-001");
    CHECK(rep.duplicates[0].record_ids.size() == 2u);
}

// ---------- holdout splits ----------

TEST_CASE(eval_splits_are_deterministic_disjoint_and_cover_all) {
    const auto bundle = make_synthetic_ord_extract_bundle();
    const HoldoutDimension dims[] = {HoldoutDimension::Paper,
                                     HoldoutDimension::PatentFamily,
                                     HoldoutDimension::Scaffold};
    for (const auto dim : dims) {
        SplitPolicy policy;
        policy.dimension = dim;
        policy.holdout_fraction = 0.25;
        const auto a = make_ord_holdout_split(bundle, policy);
        const auto c = make_ord_holdout_split(bundle, policy);
        CHECK(split_digest(a) == split_digest(c));  // deterministic
        CHECK(a.heldout_groups.size() == 1u);       // 3 groups -> 1 held out
        CHECK(!a.heldout_ids.empty());
        CHECK(!a.train_ids.empty());
        // Partition: every id exactly once, no side overlap.
        CHECK(a.train_ids.size() + a.heldout_ids.size() ==
              bundle.extracts.size());
        for (const auto& id : a.train_ids)
            CHECK(std::find(a.heldout_ids.begin(), a.heldout_ids.end(), id) ==
                  a.heldout_ids.end());
        // Sorted outputs.
        CHECK(std::is_sorted(a.train_ids.begin(), a.train_ids.end()));
        CHECK(std::is_sorted(a.heldout_ids.begin(), a.heldout_ids.end()));
        // Clean splits pass the leakage check.
        CHECK(check_ord_split_leakage(bundle, a).empty());
    }

    // Numerical refs split the same deterministic way.
    const auto refs = make_synthetic_numerical_reference_set();
    SplitPolicy policy;
    policy.dimension = HoldoutDimension::Scaffold;
    policy.holdout_fraction = 0.5;
    const auto s = make_numerical_holdout_split(refs, policy);
    CHECK(!s.heldout_ids.empty());
    CHECK(check_numerical_split_leakage(refs, s).empty());
}

TEST_CASE(eval_paper_split_keeps_empty_group_in_train_with_note) {
    const auto bundle = make_synthetic_ord_extract_bundle();
    SplitPolicy policy;
    policy.dimension = HoldoutDimension::Paper;
    const auto split = make_ord_holdout_split(bundle, policy);
    // ex-syn-003 is patent-only (empty paper id): pinned to train.
    CHECK(std::find(split.train_ids.begin(), split.train_ids.end(),
                    "ex-syn-003") != split.train_ids.end());
    CHECK(std::find(split.heldout_ids.begin(), split.heldout_ids.end(),
                    "ex-syn-003") == split.heldout_ids.end());
    bool noted = false;
    for (const auto& n : split.notes)
        if (n.find("ex-syn-003") != std::string::npos &&
            n.find("empty group") != std::string::npos)
            noted = true;
    CHECK(noted);
    CHECK(check_ord_split_leakage(bundle, split).empty());
}

TEST_CASE(eval_leakage_check_detects_overlap_and_partition_faults) {
    const auto bundle = make_synthetic_ord_extract_bundle();
    SplitPolicy policy;
    policy.dimension = HoldoutDimension::Scaffold;
    const auto clean = make_ord_holdout_split(bundle, policy);
    CHECK(check_ord_split_leakage(bundle, clean).empty());

    // Both-sides duplicate: the first heldout id also listed in train.
    auto both = clean;
    both.train_ids.push_back(both.heldout_ids.front());
    CHECK(has_leak(check_ord_split_leakage(bundle, both), "both sides"));

    // Missing record: drop one train id entirely.
    auto missing = clean;
    missing.train_ids.pop_back();
    CHECK(has_leak(check_ord_split_leakage(bundle, missing), "neither side"));

    // Group overlap: hand-built scaffold split sharing SCAF-ESTER-01.
    EvalSplit overlap;
    overlap.dimension = HoldoutDimension::Scaffold;
    overlap.name = "scaffold-holdout-v1";
    overlap.train_ids = {"ex-syn-001", "ex-syn-004", "ex-syn-005",
                         "ex-syn-006"};
    overlap.heldout_ids = {"ex-syn-002", "ex-syn-003"};  // same scaffold
    overlap.heldout_groups = {"SCAF-ESTER-01"};
    const auto overlap_issues = check_ord_split_leakage(bundle, overlap);
    CHECK(has_leak(overlap_issues, "both sides", "SCAF-ESTER-01"));

    // Recorded groups must match the groups actually held out.
    auto tampered = clean;
    tampered.heldout_groups = {"SCAF-NO-SUCH-GROUP"};
    CHECK(has_leak(check_ord_split_leakage(bundle, tampered),
                   "do not match"));
}

TEST_CASE(eval_cross_source_overlap_reports_shared_scaffolds) {
    const auto bundle = make_synthetic_ord_extract_bundle();
    const auto refs = make_synthetic_numerical_reference_set();
    const auto overlaps = check_cross_source_scaffold_overlap(bundle, refs);
    CHECK(overlaps.size() == 2u);  // SCAF-ESTER-01 and SCAF-AMIDE-01
    CHECK(overlaps[0].group_value == "SCAF-AMIDE-01");
    CHECK(overlaps[1].group_value == "SCAF-ESTER-01");
    CHECK(overlaps[0].split_name == "cross-source-scaffold");
    CHECK(!overlaps[0].train_ids.empty());
    CHECK(!overlaps[0].heldout_ids.empty());

    // A disjoint numerical set reports no overlap.
    auto disjoint = refs;
    for (auto& r : disjoint.refs) r.groups.scaffold_id += "-DISJOINT";
    CHECK(check_cross_source_scaffold_overlap(bundle, disjoint).empty());
}

TEST_CASE(eval_digests_are_order_stable_and_change_with_data) {
    const auto bundle = make_synthetic_ord_extract_bundle();
    const auto refs = make_synthetic_numerical_reference_set();
    const std::string base = ord_extract_bundle_digest(bundle);
    const std::string rbase = numerical_reference_digest(refs);

    auto reversed = bundle;
    std::reverse(reversed.extracts.begin(), reversed.extracts.end());
    CHECK(ord_extract_bundle_digest(reversed) == base);

    auto mutated = bundle;
    mutated.extracts[0].uncertainty = TriValue<double>{9.0, "x"};
    CHECK(ord_extract_bundle_digest(mutated) != base);
    mutated = bundle;
    mutated.extracts[0].groups.scaffold_id = "SCAF-OTHER";
    CHECK(ord_extract_bundle_digest(mutated) != base);
    mutated = bundle;
    mutated.extracts[0].permission.allow_train_use = true;
    CHECK(ord_extract_bundle_digest(mutated) != base);

    auto rmut = refs;
    rmut.refs[0].value = TriValue<double>{0.0, "x"};
    CHECK(numerical_reference_digest(rmut) != rbase);
}

TEST_CASE(eval_fixture_provenance_declares_synthetic) {
    CHECK(std::string(eval_extract_fixture_provenance()).find("SYNTHETIC") !=
          std::string::npos);
    const auto bundle = make_synthetic_ord_extract_bundle();
    CHECK(bundle.provenance.find("SYNTHETIC") != std::string::npos);
    CHECK(bundle.name.find("synthetic") != std::string::npos);
    for (const auto& e : bundle.extracts)
        CHECK(e.provenance.find("SYNTHETIC") != std::string::npos);
    const auto refs = make_synthetic_numerical_reference_set();
    CHECK(refs.provenance.find("SYNTHETIC") != std::string::npos);
}
