// Organic Synthesis Planner - evaluation-extract ingest implementation
// (OSP-CALIB-03: validation, manifest linkage, dedup, splits, leakage).
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/eval_extract.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace osp {
namespace {

void sig_field(std::string& out, std::string_view name, std::string_view v) {
    out += name;
    out += '=';
    out += std::to_string(v.size());
    out += ':';
    out += v;
    out += ';';
}

void digest_field(std::string& out, std::string_view name, std::string_view v) {
    sig_field(out, name, v);
}

std::string lower_copy(std::string_view v) {
    std::string out;
    out.reserve(v.size());
    for (const char c : v)
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool contains_ci(std::string_view hay, std::string_view needle_lower) {
    return lower_copy(hay).find(needle_lower) != std::string::npos;
}

// Deterministic double rendering: scientific with 17 significant digits, so
// the same IEEE value always renders identically across runs/platforms.
std::string format_double(double v) {
    std::ostringstream os;
    os << std::scientific << std::setprecision(17) << v;
    return os.str();
}

bool is_energy_units(std::string_view u) {
    return u == "kJ/mol" || u == "kcal/mol" || u == "J/mol" || u == "eV" ||
           u == "Hartree" || u == "hartree";
}

bool is_outcome_units(std::string_view u) {
    return u == "percent" || u == "fraction";
}

std::string group_for(HoldoutDimension dim, const GroupingKeys& g) {
    switch (dim) {
        case HoldoutDimension::Paper: return g.paper_id;
        case HoldoutDimension::PatentFamily: return g.patent_family_id;
        case HoldoutDimension::Scaffold: return g.scaffold_id;
    }
    return "";
}

// FNV-1a 64-bit over bytes: deterministic across platforms and runs.
std::uint64_t fnv1a64(std::string_view v) {
    std::uint64_t h = 14695981039346656037ULL;
    for (const auto c : v) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        h *= 1099511628211ULL;
    }
    return h;
}

std::string bundle_label(const OrdExtractBundle& b) {
    return b.name.empty() ? std::string("(bundle)") : b.name;
}

std::string set_label(const NumericalReferenceSet& s) {
    return s.name.empty() ? std::string("(numerical-set)") : s.name;
}

bool ord_kind_allowed(EvidenceKind k) {
    return k == EvidenceKind::Experimental || k == EvidenceKind::PatentDerived ||
           k == EvidenceKind::SyntheticFixture;
}

}  // namespace

std::string AssayConditions::signature() const {
    std::string s;
    sig_field(s, "assay", assay);
    sig_field(s, "temp", temperature);
    sig_field(s, "solvent", solvent);
    sig_field(s, "conc", concentration);
    sig_field(s, "dur", duration);
    sig_field(s, "notes", notes);
    return s;
}

const OrdEvidenceExtract* OrdExtractBundle::find(std::string_view id) const {
    for (const auto& e : extracts)
        if (e.extract_id == id) return &e;
    return nullptr;
}

const NumericalReferenceEntry* NumericalReferenceSet::find(
    std::string_view id) const {
    for (const auto& r : refs)
        if (r.ref_id == id) return &r;
    return nullptr;
}

std::string OrdEvidenceExtract::canonical_key() const {
    std::string k;
    sig_field(k, "dataset", dataset_id);
    sig_field(k, "path", dataset_path);
    sig_field(k, "rxn", reaction_ref);
    k += "measurement=";
    k += to_string(measurement);
    k += ';';
    k += "kind=";
    k += to_string(kind);
    k += ';';
    sig_field(k, "assay_sig", assay.signature());
    if (value.known())
        sig_field(k, "value", format_double(*value.value));
    else
        k += "value=unknown;";
    sig_field(k, "units", units);
    sig_field(k, "product", product_label);
    return k;
}

std::string NumericalReferenceEntry::canonical_key() const {
    std::string k;
    sig_field(k, "suite", suite);
    sig_field(k, "entry", entry_id);
    k += "measurement=";
    k += to_string(measurement);
    k += ';';
    sig_field(k, "quantity", quantity);
    sig_field(k, "species", species_id);
    if (value.known())
        sig_field(k, "value", format_double(*value.value));
    else
        k += "value=unknown;";
    sig_field(k, "units", units);
    sig_field(k, "method", method);
    return k;
}

std::vector<EvalIssue> validate_ord_extract_bundle(const OrdExtractBundle& b) {
    std::vector<EvalIssue> issues;
    const std::string blabel = bundle_label(b);
    auto add = [&](std::string id, std::string field, std::string msg) {
        issues.push_back({std::move(id), std::move(field), std::move(msg)});
    };
    if (b.name.empty())
        add(blabel, "name", "bundle name must be non-empty");
    if (b.provenance.empty())
        add(blabel, "provenance", "bundle provenance must be non-empty");
    if (b.snapshot_digest.empty())
        add(blabel, "snapshot_digest",
            "bundle must pin the verified snapshot digest");
    if (b.datasets_digest.empty())
        add(blabel, "datasets_digest",
            "bundle must pin the verified datasets digest");

    for (std::size_t i = 0; i < b.extracts.size(); ++i) {
        const auto& e = b.extracts[i];
        const std::string id = e.extract_id.empty() ? "(extract@" +
                                   std::to_string(i) + ")"
                                                   : e.extract_id;
        for (std::size_t j = 0; j < i; ++j)
            if (!e.extract_id.empty() &&
                b.extracts[j].extract_id == e.extract_id) {
                add(id, "extract_id",
                    "duplicate extract id '" + e.extract_id + "'");
                break;
            }
        if (e.extract_id.empty())
            add(id, "extract_id", "extract id must be non-empty");
        if (e.dataset_id.empty())
            add(id, "dataset_id", "dataset id must be non-empty");
        if (e.dataset_path.empty())
            add(id, "dataset_path", "dataset path must be non-empty");
        if (e.reaction_ref.empty())
            add(id, "reaction_ref", "reaction ref must be non-empty");
        if (!ord_kind_allowed(e.kind))
            add(id, "kind",
                "kind '" + std::string(to_string(e.kind)) +
                    "' does not belong in an ORD-derived extract bundle "
                    "(experimental, patent-derived or synthetic-fixture only)");
        if (e.assay.assay.empty())
            add(id, "assay.assay", "assay method must be non-empty");
        if (e.citation.empty())
            add(id, "citation", "citation must be non-empty");
        if (e.reviewer.empty())
            add(id, "reviewer",
                "reviewer must be non-empty (pre-reviewed extracts only)");
        if (e.provenance.empty())
            add(id, "provenance", "provenance must be non-empty");

        // Measurement-family placement: high-level reference kinds live in
        // the separately sourced numerical set, never in an ORD bundle.
        if (e.measurement == MeasurementType::ReactionEnergy ||
            e.measurement == MeasurementType::BarrierReference)
            add(id, "measurement",
                "measurement '" + std::string(to_string(e.measurement)) +
                    "' belongs in the separately sourced numerical reference "
                    "set, not in an ORD-derived bundle");

        // Yield-to-energy guard: any energy value whose assay mentions yield
        // is rejected, whatever the registry claims.
        if (is_energy_measurement(e.measurement) &&
            contains_ci(e.assay.assay, "yield"))
            add(id, "assay.assay",
                "energy measurement with a yield-derived assay: must not "
                "infer energy from yield");

        if (e.measurement == MeasurementType::ProductOutcome) {
            if (e.value.known())
                add(id, "value",
                    "product-outcome records must not carry a numeric value");
            if (!e.units.empty())
                add(id, "units",
                    "product-outcome records must not carry numeric units");
            if (e.uncertainty.known())
                add(id, "uncertainty",
                    "product-outcome records must not carry numeric "
                    "uncertainty");
            if (e.product_label.empty())
                add(id, "product_label",
                    "product-outcome records must name the observed product");
        } else {
            if (!e.product_label.empty())
                add(id, "product_label",
                    "only product-outcome records may carry a product label");
            if (is_outcome_measurement(e.measurement)) {
                if (e.value.known()) {
                    if (!is_outcome_units(e.units))
                        add(id, "units",
                            "outcome values must use 'percent' or 'fraction' "
                            "(got '" +
                                e.units + "')");
                    else if (e.units == "percent" &&
                             (*e.value.value < 0.0 || *e.value.value > 100.0))
                        add(id, "value",
                            "percent outcome must lie in [0, 100]");
                    else if (e.units == "fraction" &&
                             (*e.value.value < 0.0 || *e.value.value > 1.0))
                        add(id, "value",
                            "fraction outcome must lie in [0, 1]");
                } else if (!e.units.empty() && !is_outcome_units(e.units)) {
                    add(id, "units",
                        "outcome records must use 'percent' or 'fraction' "
                        "units (got '" +
                            e.units + "')");
                }
                if (is_energy_units(e.units))
                    add(id, "units",
                        "outcome records must not carry energy units");
            } else if (e.measurement == MeasurementType::RateKinetics) {
                if (e.value.known()) {
                    if (e.units.empty())
                        add(id, "units",
                            "a known rate value must state its units");
                    if (*e.value.value <= 0.0)
                        add(id, "value", "rate values must be positive");
                }
            } else {  // BarrierFromKinetics / ReactionEnthalpy in ORD bundle
                const bool names_method =
                    contains_ci(e.assay.assay, "kinetics") ||
                    contains_ci(e.assay.assay, "eyring") ||
                    contains_ci(e.assay.assay, "calorimetry") ||
                    contains_ci(e.assay.assay, "thermochemistry");
                if (!names_method)
                    add(id, "assay.assay",
                        "kinetics/thermo ORD values must name their method "
                        "('kinetics', 'eyring', 'calorimetry' or "
                        "'thermochemistry')");
                if (e.value.known() && !is_energy_units(e.units))
                    add(id, "units",
                        "kinetics/thermo energy values must use energy units "
                        "(got '" +
                            e.units + "')");
                else if (!e.value.known() && !e.units.empty() &&
                         !is_energy_units(e.units))
                    add(id, "units",
                        "kinetics/thermo records must use energy units (got '" +
                            e.units + "')");
            }
        }

        if (e.uncertainty.known() && *e.uncertainty.value < 0.0)
            add(id, "uncertainty", "uncertainty must be >= 0");

        if (e.permission.source_key.empty())
            add(id, "permission.source_key",
                "permission source key must be non-empty");
        if (e.permission.license.empty())
            add(id, "permission.license",
                "permission license must be non-empty");
        else if (e.permission.license != kOrdSnapshotExpectedLicense)
            add(id, "permission.license",
                "ORD extract license '" + e.permission.license +
                    "' must equal the pinned snapshot license '" +
                    std::string(kOrdSnapshotExpectedLicense) + "'");
        if (e.permission.terms_ref.empty())
            add(id, "permission.terms_ref",
                "permission terms ref must be non-empty");
        if (!e.permission.allow_eval_use)
            add(id, "permission.allow_eval_use",
                "extract is not permitted for evaluation use");

        if (e.groups.scaffold_id.empty())
            add(id, "groups.scaffold_id",
                "scaffold id must be non-empty (scaffold holdout needs it)");
        if (e.groups.paper_id.empty() && e.groups.patent_family_id.empty())
            add(id, "groups.paper_id",
                "paper id or patent-family id must be non-empty");
    }
    return issues;
}

std::vector<EvalIssue> validate_numerical_reference_set(
    const NumericalReferenceSet& s) {
    std::vector<EvalIssue> issues;
    const std::string slabel = set_label(s);
    auto add = [&](std::string id, std::string field, std::string msg) {
        issues.push_back({std::move(id), std::move(field), std::move(msg)});
    };
    if (s.name.empty()) add(slabel, "name", "set name must be non-empty");
    if (s.provenance.empty())
        add(slabel, "provenance", "set provenance must be non-empty");

    for (std::size_t i = 0; i < s.refs.size(); ++i) {
        const auto& r = s.refs[i];
        const std::string id =
            r.ref_id.empty() ? "(ref@" + std::to_string(i) + ")" : r.ref_id;
        for (std::size_t j = 0; j < i; ++j)
            if (!r.ref_id.empty() && s.refs[j].ref_id == r.ref_id) {
                add(id, "ref_id", "duplicate ref id '" + r.ref_id + "'");
                break;
            }
        if (r.ref_id.empty()) add(id, "ref_id", "ref id must be non-empty");
        if (r.suite.empty())
            add(id, "suite", "suite must be non-empty");
        else if (contains_ci(r.suite, "ord"))
            add(id, "suite",
                "numerical suite '" + r.suite +
                    "' must be separately sourced (must not name ORD)");
        if (r.entry_id.empty())
            add(id, "entry_id", "entry id must be non-empty");
        if (r.quantity.empty())
            add(id, "quantity", "quantity must be non-empty");
        if (r.species_id.empty())
            add(id, "species_id", "species id must be non-empty");
        if (r.method.empty())
            add(id, "method", "reference method must be non-empty");
        else if (is_energy_measurement(r.measurement) &&
                 contains_ci(r.method, "yield"))
            add(id, "method",
                "energy reference with a yield-derived method: must not "
                "infer energy from yield");
        if (r.citation.empty())
            add(id, "citation", "citation must be non-empty");
        if (r.provenance.empty())
            add(id, "provenance", "provenance must be non-empty");

        if (is_outcome_measurement(r.measurement))
            add(id, "measurement",
                "measurement '" + std::string(to_string(r.measurement)) +
                    "' is outcome evidence and belongs in the ORD bundle, "
                    "not in the numerical reference set");
        else if (is_energy_measurement(r.measurement)) {
            if (r.value.known() && !is_energy_units(r.units))
                add(id, "units",
                    "numerical energy values must use energy units (got '" +
                        r.units + "')");
            else if (!r.value.known() && !r.units.empty() &&
                     !is_energy_units(r.units))
                add(id, "units",
                    "numerical energy records must use energy units (got '" +
                        r.units + "')");
        } else {  // RateKinetics
            if (r.value.known() && r.units.empty())
                add(id, "units",
                    "a known rate value must state its units");
            if (r.value.known() && *r.value.value <= 0.0)
                add(id, "value", "rate values must be positive");
        }

        if (r.uncertainty.known() && *r.uncertainty.value < 0.0)
            add(id, "uncertainty", "uncertainty must be >= 0");

        if (r.permission.source_key.empty())
            add(id, "permission.source_key",
                "permission source key must be non-empty");
        if (r.permission.license.empty())
            add(id, "permission.license",
                "permission license must be non-empty");
        if (r.permission.terms_ref.empty())
            add(id, "permission.terms_ref",
                "permission terms ref must be non-empty");
        if (!r.permission.allow_eval_use)
            add(id, "permission.allow_eval_use",
                "reference is not permitted for evaluation use");

        if (r.groups.scaffold_id.empty())
            add(id, "groups.scaffold_id",
                "scaffold id must be non-empty (scaffold holdout needs it)");
    }
    return issues;
}

std::vector<EvalIssue> link_extracts_to_manifest(
    const OrdExtractBundle& bundle, const OrdSnapshotManifest& manifest,
    const OrdDatasetCatalog& catalog) {
    std::vector<EvalIssue> issues;
    const std::string blabel = bundle_label(bundle);
    auto add = [&](std::string id, std::string field, std::string msg) {
        issues.push_back({std::move(id), std::move(field), std::move(msg)});
    };

    if (bundle.snapshot_digest != ord_snapshot_digest(manifest))
        add(blabel, "snapshot_digest",
            "bundle snapshot digest does not match the verified manifest");
    if (bundle.datasets_digest != ord_datasets_digest(catalog))
        add(blabel, "datasets_digest",
            "bundle datasets digest does not match the verified catalog");
    if (manifest.license != kOrdSnapshotExpectedLicense)
        add(blabel, "manifest.license",
            "manifest license '" + manifest.license +
                "' does not match the pinned lock '" +
                std::string(kOrdSnapshotExpectedLicense) + "'");

    for (const auto& e : bundle.extracts) {
        const OrdDatasetRow* row = nullptr;
        for (const auto& r : catalog.rows)
            if (r.dataset_id == e.dataset_id) {
                row = &r;
                break;
            }
        if (row == nullptr) {
            add(e.extract_id, "dataset_id",
                "dataset id '" + e.dataset_id +
                    "' is not listed in the verified catalog");
            continue;
        }
        if (e.dataset_path != row->path)
            add(e.extract_id, "dataset_path",
                "extract path '" + e.dataset_path + "' does not match "
                "catalog path '" +
                    row->path + "' for dataset '" + e.dataset_id + "'");
        bool in_snapshot = false;
        for (const auto& f : manifest.files)
            if (!f.path.empty() && f.path == row->path) {
                in_snapshot = true;
                break;
            }
        if (!in_snapshot)
            add(e.extract_id, "dataset_path",
                "catalog path '" + row->path +
                    "' is not listed in the snapshot file inventory");
        if (e.permission.license != manifest.license)
            add(e.extract_id, "permission.license",
                "extract license '" + e.permission.license +
                    "' does not match manifest license '" + manifest.license +
                    "'");
    }
    return issues;
}

OrdDedupReport deduplicate_ord_extracts(const OrdExtractBundle& bundle) {
    struct Row {
        std::string key;
        std::string id;
        const OrdEvidenceExtract* rec;
    };
    std::vector<Row> rows;
    rows.reserve(bundle.extracts.size());
    for (const auto& e : bundle.extracts)
        rows.push_back({e.canonical_key(), e.extract_id, &e});
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.key != b.key) return a.key < b.key;
        return a.id < b.id;
    });
    OrdDedupReport report;
    std::size_t i = 0;
    while (i < rows.size()) {
        std::size_t j = i + 1;
        while (j < rows.size() && rows[j].key == rows[i].key) ++j;
        report.unique.push_back(*rows[i].rec);
        if (j - i > 1) {
            DuplicateGroup g;
            g.canonical_key = rows[i].key;
            g.kept_id = rows[i].id;
            for (std::size_t k = i; k < j; ++k)
                g.record_ids.push_back(rows[k].id);
            report.duplicates.push_back(std::move(g));
        }
        i = j;
    }
    std::sort(report.unique.begin(), report.unique.end(),
              [](const OrdEvidenceExtract& a, const OrdEvidenceExtract& b) {
                  return a.extract_id < b.extract_id;
              });
    std::sort(report.duplicates.begin(), report.duplicates.end(),
              [](const DuplicateGroup& a, const DuplicateGroup& b) {
                  return a.canonical_key < b.canonical_key;
              });
    return report;
}

NumericalDedupReport deduplicate_numerical_refs(
    const NumericalReferenceSet& set) {
    struct Row {
        std::string key;
        std::string id;
        const NumericalReferenceEntry* rec;
    };
    std::vector<Row> rows;
    rows.reserve(set.refs.size());
    for (const auto& r : set.refs)
        rows.push_back({r.canonical_key(), r.ref_id, &r});
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.key != b.key) return a.key < b.key;
        return a.id < b.id;
    });
    NumericalDedupReport report;
    std::size_t idx = 0;
    while (idx < rows.size()) {
        std::size_t j = idx + 1;
        while (j < rows.size() && rows[j].key == rows[idx].key) ++j;
        report.unique.push_back(*rows[idx].rec);
        if (j - idx > 1) {
            DuplicateGroup g;
            g.canonical_key = rows[idx].key;
            g.kept_id = rows[idx].id;
            for (std::size_t k = idx; k < j; ++k)
                g.record_ids.push_back(rows[k].id);
            report.duplicates.push_back(std::move(g));
        }
        idx = j;
    }
    std::sort(report.unique.begin(), report.unique.end(),
              [](const NumericalReferenceEntry& a,
                 const NumericalReferenceEntry& b) {
                  return a.ref_id < b.ref_id;
              });
    std::sort(report.duplicates.begin(), report.duplicates.end(),
              [](const DuplicateGroup& a, const DuplicateGroup& b) {
                  return a.canonical_key < b.canonical_key;
              });
    return report;
}

namespace {

// Shared split core over (id, group) rows. Rows are visited in id order so
// train/heldout outputs are sorted and stable.
EvalSplit make_split_from_rows(
    const std::vector<std::pair<std::string, std::string>>& rows,
    const SplitPolicy& policy, std::string_view source_name) {
    EvalSplit split;
    split.dimension = policy.dimension;
    split.name = std::string(to_string(policy.dimension)) + "-holdout-v1";

    std::vector<std::string> ids;
    ids.reserve(rows.size());
    for (const auto& r : rows) ids.push_back(r.first);
    std::sort(ids.begin(), ids.end());

    if (!(policy.holdout_fraction > 0.0 && policy.holdout_fraction < 1.0)) {
        split.train_ids = ids;
        split.notes.push_back("holdout fraction " +
                              std::to_string(policy.holdout_fraction) +
                              " is outside (0, 1): no holdout assigned");
        std::ostringstream prov;
        prov << "eval-split " << split.name << " over " << source_name
             << ": invalid fraction, all " << ids.size() << " in train";
        split.provenance = prov.str();
        return split;
    }

    std::set<std::string> group_set;
    std::map<std::string, std::string> id_to_group;
    for (const auto& r : rows) {
        id_to_group[r.first] = r.second;
        if (!r.second.empty()) group_set.insert(r.second);
    }
    std::vector<std::string> groups(group_set.begin(), group_set.end());
    if (groups.size() < 2) {
        split.train_ids = ids;
        split.notes.push_back(
            "fewer than two non-empty groups for dimension '" +
            std::string(to_string(policy.dimension)) +
            "': no holdout assigned");
        std::ostringstream prov;
        prov << "eval-split " << split.name << " over " << source_name
             << ": single-group, all " << ids.size() << " in train";
        split.provenance = prov.str();
        return split;
    }

    struct Hashed {
        std::uint64_t hash;
        std::string group;
    };
    std::vector<Hashed> hashed;
    hashed.reserve(groups.size());
    for (const auto& g : groups) {
        const std::string preimage = policy.salt + "|" +
                                     std::string(to_string(policy.dimension)) +
                                     "|" + g;
        hashed.push_back({fnv1a64(preimage), g});
    }
    std::sort(hashed.begin(), hashed.end(),
              [](const Hashed& a, const Hashed& b) {
                  if (a.hash != b.hash) return a.hash < b.hash;
                  return a.group < b.group;
              });
    std::size_t n_holdout = static_cast<std::size_t>(std::ceil(
        static_cast<double>(groups.size()) * policy.holdout_fraction));
    if (n_holdout < 1) n_holdout = 1;
    if (n_holdout > groups.size() - 1) n_holdout = groups.size() - 1;

    std::set<std::string> heldout_set;
    for (std::size_t i = 0; i < n_holdout; ++i)
        heldout_set.insert(hashed[i].group);
    split.heldout_groups.assign(heldout_set.begin(), heldout_set.end());

    for (const auto& id : ids) {
        const std::string& g = id_to_group[id];
        if (g.empty()) {
            split.train_ids.push_back(id);
            split.notes.push_back("record '" + id +
                                  "' has an empty group for dimension '" +
                                  std::string(to_string(policy.dimension)) +
                                  "': kept in train");
        } else if (heldout_set.count(g) > 0) {
            split.heldout_ids.push_back(id);
        } else {
            split.train_ids.push_back(id);
        }
    }
    std::ostringstream prov;
    prov << "eval-split " << split.name << " over " << source_name << ": salt="
         << policy.salt << " fraction=" << policy.holdout_fraction << " groups="
         << groups.size() << " heldout-groups=" << split.heldout_groups.size()
         << " train=" << split.train_ids.size()
         << " heldout=" << split.heldout_ids.size();
    split.provenance = prov.str();
    return split;
}

std::vector<LeakageIssue> check_split_from_rows(
    const std::vector<std::pair<std::string, std::string>>& rows,
    const EvalSplit& split) {
    std::vector<LeakageIssue> issues;
    std::map<std::string, std::string> id_to_group;
    for (const auto& r : rows) id_to_group[r.first] = r.second;

    std::set<std::string> train_set(split.train_ids.begin(), split.train_ids.end());
    std::set<std::string> held_set(split.heldout_ids.begin(),
                                   split.heldout_ids.end());

    if (train_set.size() != split.train_ids.size()) {
        LeakageIssue li;
        li.split_name = split.name;
        li.detail = "train ids contain duplicates";
        issues.push_back(std::move(li));
    }
    if (held_set.size() != split.heldout_ids.size()) {
        LeakageIssue li;
        li.split_name = split.name;
        li.detail = "heldout ids contain duplicates";
        issues.push_back(std::move(li));
    }
    for (const auto& id : split.train_ids) {
        if (id_to_group.count(id) == 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail = "train id '" + id + "' is not in the source records";
            li.train_ids.push_back(id);
            issues.push_back(std::move(li));
        }
        if (held_set.count(id) > 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail =
                "record '" + id + "' appears on both sides of the split";
            li.train_ids.push_back(id);
            li.heldout_ids.push_back(id);
            issues.push_back(std::move(li));
        }
    }
    for (const auto& id : split.heldout_ids)
        if (id_to_group.count(id) == 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail = "heldout id '" + id + "' is not in the source records";
            li.heldout_ids.push_back(id);
            issues.push_back(std::move(li));
        }
    for (const auto& kv : id_to_group)
        if (train_set.count(kv.first) == 0 && held_set.count(kv.first) == 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.detail =
                "record '" + kv.first + "' is on neither side of the split";
            issues.push_back(std::move(li));
        }

    std::map<std::string, std::vector<std::string>> train_groups;
    std::map<std::string, std::vector<std::string>> held_groups;
    for (const auto& id : split.train_ids) {
        auto it = id_to_group.find(id);
        if (it != id_to_group.end() && !it->second.empty())
            train_groups[it->second].push_back(id);
    }
    for (const auto& id : split.heldout_ids) {
        auto it = id_to_group.find(id);
        if (it != id_to_group.end() && !it->second.empty())
            held_groups[it->second].push_back(id);
    }
    for (const auto& kv : held_groups)
        if (train_groups.count(kv.first) > 0) {
            LeakageIssue li;
            li.split_name = split.name;
            li.group_value = kv.first;
            li.detail = "group '" + kv.first + "' for dimension '" +
                        std::string(to_string(split.dimension)) +
                        "' appears on both sides of the split";
            li.train_ids = train_groups[kv.first];
            li.heldout_ids = kv.second;
            std::sort(li.train_ids.begin(), li.train_ids.end());
            std::sort(li.heldout_ids.begin(), li.heldout_ids.end());
            issues.push_back(std::move(li));
        }

    std::set<std::string> actual;
    for (const auto& kv : held_groups) actual.insert(kv.first);
    std::set<std::string> recorded(split.heldout_groups.begin(),
                                   split.heldout_groups.end());
    if (actual != recorded) {
        LeakageIssue li;
        li.split_name = split.name;
        li.detail =
            "recorded heldout groups do not match the groups actually held out";
        issues.push_back(std::move(li));
    }
    return issues;
}

}  // namespace

EvalSplit make_ord_holdout_split(const OrdExtractBundle& bundle,
                                 const SplitPolicy& policy) {
    std::vector<std::pair<std::string, std::string>> rows;
    rows.reserve(bundle.extracts.size());
    for (const auto& e : bundle.extracts)
        rows.emplace_back(e.extract_id, group_for(policy.dimension, e.groups));
    return make_split_from_rows(rows, policy, bundle.name);
}

EvalSplit make_numerical_holdout_split(const NumericalReferenceSet& set,
                                       const SplitPolicy& policy) {
    std::vector<std::pair<std::string, std::string>> rows;
    rows.reserve(set.refs.size());
    for (const auto& r : set.refs)
        rows.emplace_back(r.ref_id, group_for(policy.dimension, r.groups));
    return make_split_from_rows(rows, policy, set.name);
}

std::vector<LeakageIssue> check_ord_split_leakage(const OrdExtractBundle& bundle,
                                                 const EvalSplit& split) {
    std::vector<std::pair<std::string, std::string>> rows;
    rows.reserve(bundle.extracts.size());
    for (const auto& e : bundle.extracts)
        rows.emplace_back(e.extract_id, group_for(split.dimension, e.groups));
    return check_split_from_rows(rows, split);
}

std::vector<LeakageIssue> check_numerical_split_leakage(
    const NumericalReferenceSet& set, const EvalSplit& split) {
    std::vector<std::pair<std::string, std::string>> rows;
    rows.reserve(set.refs.size());
    for (const auto& r : set.refs)
        rows.emplace_back(r.ref_id, group_for(split.dimension, r.groups));
    return check_split_from_rows(rows, split);
}

std::vector<LeakageIssue> check_cross_source_scaffold_overlap(
    const OrdExtractBundle& bundle, const NumericalReferenceSet& set) {
    std::map<std::string, std::vector<std::string>> ord_by_scaffold;
    std::map<std::string, std::vector<std::string>> num_by_scaffold;
    for (const auto& e : bundle.extracts)
        if (!e.groups.scaffold_id.empty())
            ord_by_scaffold[e.groups.scaffold_id].push_back(e.extract_id);
    for (const auto& r : set.refs)
        if (!r.groups.scaffold_id.empty())
            num_by_scaffold[r.groups.scaffold_id].push_back(r.ref_id);
    std::vector<LeakageIssue> issues;
    for (const auto& kv : ord_by_scaffold) {
        auto it = num_by_scaffold.find(kv.first);
        if (it == num_by_scaffold.end()) continue;
        LeakageIssue li;
        li.split_name = "cross-source-scaffold";
        li.group_value = kv.first;
        li.detail = "scaffold '" + kv.first +
                    "' appears in both the ORD-derived bundle and the "
                    "separately sourced numerical set; keep evaluation sides "
                    "disjoint or justify explicitly";
        li.train_ids = kv.second;
        li.heldout_ids = it->second;
        std::sort(li.train_ids.begin(), li.train_ids.end());
        std::sort(li.heldout_ids.begin(), li.heldout_ids.end());
        issues.push_back(std::move(li));
    }
    std::sort(issues.begin(), issues.end(),
              [](const LeakageIssue& a, const LeakageIssue& b) {
                  return a.group_value < b.group_value;
              });
    return issues;
}

std::string ord_extract_bundle_digest(const OrdExtractBundle& bundle) {
    std::vector<const OrdEvidenceExtract*> sorted;
    sorted.reserve(bundle.extracts.size());
    for (const auto& e : bundle.extracts) sorted.push_back(&e);
    std::sort(sorted.begin(), sorted.end(),
              [](const OrdEvidenceExtract* a, const OrdEvidenceExtract* b) {
                  return a->extract_id < b->extract_id;
              });
    std::string d;
    digest_field(d, "name", bundle.name);
    digest_field(d, "snapshot", bundle.snapshot_digest);
    digest_field(d, "datasets", bundle.datasets_digest);
    d += "n=" + std::to_string(sorted.size()) + ";";
    for (const auto* e : sorted) {
        digest_field(d, "id", e->extract_id);
        digest_field(d, "key", e->canonical_key());
        if (e->uncertainty.known())
            digest_field(d, "unc", format_double(*e->uncertainty.value));
        else
            d += "unc=unknown;";
        digest_field(d, "unc_note", e->uncertainty_note);
        digest_field(d, "perm_key", e->permission.source_key);
        digest_field(d, "perm_lic", e->permission.license);
        d += std::string("perm_eval=") + (e->permission.allow_eval_use ? "1;" : "0;");
        d += std::string("perm_train=") + (e->permission.allow_train_use ? "1;" : "0;");
        d += std::string("perm_disp=") + (e->permission.allow_display ? "1;" : "0;");
        d += std::string("perm_redist=") +
             (e->permission.allow_redistribute ? "1;" : "0;");
        digest_field(d, "terms", e->permission.terms_ref);
        digest_field(d, "paper", e->groups.paper_id);
        digest_field(d, "family", e->groups.patent_family_id);
        digest_field(d, "scaffold", e->groups.scaffold_id);
        digest_field(d, "citation", e->citation);
        digest_field(d, "reviewer", e->reviewer);
    }
    return d;
}

std::string numerical_reference_digest(const NumericalReferenceSet& set) {
    std::vector<const NumericalReferenceEntry*> sorted;
    sorted.reserve(set.refs.size());
    for (const auto& r : set.refs) sorted.push_back(&r);
    std::sort(sorted.begin(), sorted.end(),
              [](const NumericalReferenceEntry* a,
                 const NumericalReferenceEntry* b) {
                  return a->ref_id < b->ref_id;
              });
    std::string d;
    digest_field(d, "name", set.name);
    d += "n=" + std::to_string(sorted.size()) + ";";
    for (const auto* r : sorted) {
        digest_field(d, "id", r->ref_id);
        digest_field(d, "key", r->canonical_key());
        if (r->uncertainty.known())
            digest_field(d, "unc", format_double(*r->uncertainty.value));
        else
            d += "unc=unknown;";
        digest_field(d, "perm_key", r->permission.source_key);
        digest_field(d, "perm_lic", r->permission.license);
        d += std::string("perm_eval=") + (r->permission.allow_eval_use ? "1;" : "0;");
        digest_field(d, "terms", r->permission.terms_ref);
        digest_field(d, "paper", r->groups.paper_id);
        digest_field(d, "family", r->groups.patent_family_id);
        digest_field(d, "scaffold", r->groups.scaffold_id);
        digest_field(d, "citation", r->citation);
    }
    return d;
}

std::string_view eval_extract_fixture_provenance() noexcept {
    return "synthetic-eval-extract-v1: SYNTHETIC pre-reviewed-style ORD "
           "evidence extracts (illustrative low-risk educational chemistry, "
           "no real ORD records) plus separately sourced synthetic numerical "
           "references; evaluation-input contract fixtures only";
}

namespace {

DataUsePermission ord_fixture_permission(const std::string& dataset_id) {
    DataUsePermission p;
    p.source_key = "ord-snapshot-v1:" + dataset_id;
    p.license = std::string(kOrdSnapshotExpectedLicense);
    p.allow_eval_use = true;
    p.allow_train_use = false;
    p.allow_display = true;
    p.allow_redistribute = false;
    p.terms_ref = "terms:ord-cc-by-sa-4.0-synthetic-fixture";
    return p;
}

DataUsePermission numerical_fixture_permission() {
    DataUsePermission p;
    p.source_key = "synthetic-suite:synthetic-thermo-like-v1";
    p.license = "Apache-2.0 (synthetic fixture)";
    p.allow_eval_use = true;
    p.allow_train_use = false;
    p.allow_display = true;
    p.allow_redistribute = false;
    p.terms_ref = "terms:synthetic-fixture";
    return p;
}

AssayConditions assay_outcome(std::string assay) {
    AssayConditions a;
    a.assay = std::move(assay);
    a.temperature = "298.15 K";
    a.solvent = "ethanol (synthetic demo)";
    a.concentration = "0.1 M (synthetic demo)";
    a.duration = "2 h (synthetic demo)";
    return a;
}

OrdEvidenceExtract base_extract(std::string id, std::string dataset_id,
                                std::string dataset_path, std::string rxn,
                                MeasurementType m, EvidenceKind kind) {
    OrdEvidenceExtract e;
    e.extract_id = std::move(id);
    e.dataset_id = std::move(dataset_id);
    e.dataset_path = std::move(dataset_path);
    e.reaction_ref = std::move(rxn);
    e.measurement = m;
    e.kind = kind;
    e.citation = "synthetic demo review record (fixture, not literature)";
    e.reviewer = "synthetic-review-board-v1";
    e.provenance = std::string(eval_extract_fixture_provenance());
    return e;
}

}  // namespace

OrdExtractBundle make_synthetic_ord_extract_bundle() {
    OrdExtractBundle b;
    b.name = "synthetic-eval-bundle-v1";
    b.provenance = std::string(eval_extract_fixture_provenance());
    b.snapshot_digest = ord_snapshot_digest(make_synthetic_ord_snapshot());
    b.datasets_digest = ord_datasets_digest(make_synthetic_ord_datasets());

    constexpr std::string_view kPath1 =
        "datasets/synthetic-demo/syn-demo-001.json";
    constexpr std::string_view kPath2 =
        "datasets/synthetic-demo/syn-demo-002.json";

    // EX-001: experimental yield outcome (HPLC assay).
    auto ex1 = base_extract("ex-syn-001", "syn-demo-001", std::string(kPath1),
                            "syn-record-001", MeasurementType::YieldOutcome,
                            EvidenceKind::Experimental);
    ex1.assay = assay_outcome("HPLC-yield");
    ex1.value = TriValue<double>{78.0, "fixture:synthetic-eval-bundle-v1"};
    ex1.units = "percent";
    ex1.uncertainty = TriValue<double>{2.0, "fixture:stated"};
    ex1.uncertainty_note = "synthetic stated half-width 2.0 percent";
    ex1.permission = ord_fixture_permission("syn-demo-001");
    ex1.groups.paper_id = "PAPER-SYN-001";
    ex1.groups.patent_family_id = "FAM-SYN-A";
    ex1.groups.scaffold_id = "SCAF-ESTER-01";
    b.extracts.push_back(ex1);

    // EX-002: exact duplicate of EX-001 under a different id (dedup check).
    auto ex2 = ex1;
    ex2.extract_id = "ex-syn-002";
    b.extracts.push_back(std::move(ex2));

    // EX-003: patent-derived conversion (patent-only: empty paper id, shared
    // family and scaffold with EX-001 for holdout/leakage coverage).
    auto ex3 = base_extract("ex-syn-003", "syn-demo-002", std::string(kPath2),
                            "syn-record-002", MeasurementType::ConversionOutcome,
                            EvidenceKind::PatentDerived);
    ex3.assay = assay_outcome("GC-conversion");
    ex3.value = TriValue<double>{0.82, "fixture:synthetic-eval-bundle-v1"};
    ex3.units = "fraction";
    ex3.uncertainty = TriValue<double>{0.03, "fixture:stated"};
    ex3.permission = ord_fixture_permission("syn-demo-002");
    ex3.groups.paper_id.clear();
    ex3.groups.patent_family_id = "FAM-SYN-A";
    ex3.groups.scaffold_id = "SCAF-ESTER-01";
    b.extracts.push_back(std::move(ex3));

    // EX-004: experimental selectivity outcome.
    auto ex4 = base_extract("ex-syn-004", "syn-demo-001", std::string(kPath1),
                            "syn-record-003", MeasurementType::SelectivityOutcome,
                            EvidenceKind::Experimental);
    ex4.assay = assay_outcome("HPLC-selectivity");
    ex4.value = TriValue<double>{91.0, "fixture:synthetic-eval-bundle-v1"};
    ex4.units = "percent";
    ex4.uncertainty = TriValue<double>{1.5, "fixture:stated"};
    ex4.permission = ord_fixture_permission("syn-demo-001");
    ex4.groups.paper_id = "PAPER-SYN-002";
    ex4.groups.patent_family_id = "FAM-SYN-B";
    ex4.groups.scaffold_id = "SCAF-AMIDE-01";
    b.extracts.push_back(std::move(ex4));

    // EX-005: experimental product observation (no numeric value).
    auto ex5 = base_extract("ex-syn-005", "syn-demo-002", std::string(kPath2),
                            "syn-record-004", MeasurementType::ProductOutcome,
                            EvidenceKind::Experimental);
    ex5.assay = assay_outcome("LCMS-product-confirmation");
    ex5.units.clear();
    ex5.product_label = "syn-ester-product (synthetic demo)";
    ex5.permission = ord_fixture_permission("syn-demo-002");
    ex5.groups.paper_id = "PAPER-SYN-002";
    ex5.groups.patent_family_id = "FAM-SYN-B";
    ex5.groups.scaffold_id = "SCAF-AMIDE-01";
    b.extracts.push_back(std::move(ex5));

    // EX-006: kinetics-derived barrier with a stated kinetics assay (the only
    // allowed energy-from-measurement path inside an ORD bundle).
    auto ex6 = base_extract("ex-syn-006", "syn-demo-001", std::string(kPath1),
                            "syn-record-005", MeasurementType::BarrierFromKinetics,
                            EvidenceKind::Experimental);
    ex6.assay = assay_outcome("stopped-flow-kinetics + Eyring");
    ex6.assay.temperature = "298.15 K (thermostatted, synthetic demo)";
    ex6.value = TriValue<double>{72.5, "fixture:synthetic-eval-bundle-v1"};
    ex6.units = "kJ/mol";
    ex6.uncertainty = TriValue<double>{2.5, "fixture:stated"};
    ex6.uncertainty_note = "synthetic stated half-width 2.5 kJ/mol";
    ex6.permission = ord_fixture_permission("syn-demo-001");
    ex6.groups.paper_id = "PAPER-SYN-003";
    ex6.groups.patent_family_id = "FAM-SYN-C";
    ex6.groups.scaffold_id = "SCAF-ESTER-02";
    b.extracts.push_back(std::move(ex6));

    return b;
}

NumericalReferenceSet make_synthetic_numerical_reference_set() {
    NumericalReferenceSet s;
    s.name = "synthetic-numerical-refs-v1";
    s.provenance = std::string(eval_extract_fixture_provenance());

    auto base_ref = [](std::string id, std::string entry, MeasurementType m,
                       std::string quantity, std::string species, double v,
                       double unc, std::string scaffold) {
        NumericalReferenceEntry r;
        r.ref_id = std::move(id);
        r.suite = "synthetic-thermo-like-v1";
        r.entry_id = std::move(entry);
        r.measurement = m;
        r.quantity = std::move(quantity);
        r.species_id = std::move(species);
        r.value = TriValue<double>{v, "fixture:synthetic-numerical-refs-v1"};
        r.units = "kJ/mol";
        r.uncertainty = TriValue<double>{unc, "fixture:stated"};
        r.method = "DLPNO-CCSD(T)/CBS(synthetic demo)";
        r.permission = numerical_fixture_permission();
        r.groups.scaffold_id = std::move(scaffold);
        r.citation = "synthetic demo high-level reference (fixture)";
        r.provenance = std::string(eval_extract_fixture_provenance());
        return r;
    };

    // REF-001/002: exact-duplicate pair over an ORD-overlapping scaffold.
    auto ref1 = base_ref("ref-syn-001", "SYN-TH-001",
                         MeasurementType::ReactionEnergy, "reaction-energy",
                         "mol-ester", -32.0, 1.0, "SCAF-ESTER-01");
    s.refs.push_back(ref1);
    auto ref2 = ref1;
    ref2.ref_id = "ref-syn-002";
    s.refs.push_back(std::move(ref2));

    // REF-003: barrier reference over the second overlapping scaffold.
    s.refs.push_back(base_ref("ref-syn-003", "SYN-BH-001",
                              MeasurementType::BarrierReference, "barrier",
                              "mol-amide", 85.0, 2.0, "SCAF-AMIDE-01"));

    // REF-004: enthalpy reference over a disjoint scaffold.
    s.refs.push_back(base_ref("ref-syn-004", "SYN-TH-002",
                              MeasurementType::ReactionEnthalpy,
                              "reaction-enthalpy", "mol-ether", -15.0, 0.8,
                              "SCAF-ETHER-01"));

    return s;
}

}  // namespace osp
