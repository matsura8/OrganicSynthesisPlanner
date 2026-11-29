// Organic Synthesis Planner - per-step evidence and separations implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/step_evidence.hpp"

#include <algorithm>
#include <iomanip>
#include <optional>
#include <sstream>

namespace osp {
namespace {

TriValue<double> tri(double v, const char* source) {
    TriValue<double> t;
    t.value = v;
    t.source = source;
    return t;
}

TriValue<double> unk(const char* source) {
    TriValue<double> t;
    t.source = source;
    return t;
}

[[nodiscard]] bool contains_token(std::string_view haystack,
                                 std::string_view needle) noexcept {
    return haystack.find(needle) != std::string_view::npos;
}

[[nodiscard]] std::string join_ids(const std::vector<std::string>& ids) {
    std::string out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) out += ", ";
        out += ids[i];
    }
    return out.empty() ? "(none)" : out;
}

[[nodiscard]] std::string fmt_c(double v) {
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(1);
    os << v;
    return os.str();
}

[[nodiscard]] std::string fmt_rf(double v) {
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(3);
    os << v;
    return os.str();
}

[[nodiscard]] std::string fmt_amount(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(3);
    os << *v.value;
    return os.str();
}

[[nodiscard]] std::string fmt_temp(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(1);
    os << *v.value << " C";
    return os.str();
}

[[nodiscard]] std::string fmt_time(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(1);
    os << *v.value << " h";
    return os.str();
}

[[nodiscard]] std::string fmt_conc(const TriValue<double>& v) {
    if (!v.known()) return "<unknown>";
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << *v.value << " M";
    return os.str();
}

// Caps High/Medium to Low when the measurement uncertainty is unknown.
[[nodiscard]] Confidence cap_for_provisional(Confidence c) noexcept {
    if (c == Confidence::High || c == Confidence::Medium)
        return Confidence::Low;
    return c;
}

}  // namespace

// ---------- functional-group registry ----------

std::vector<std::string> demo_group_vocabulary() {
    return {"carboxylic-acid", "amine", "alcohol", "ester", "amide"};
}

const MoleculeGroupRecord* GroupRegistry::find(
    std::string_view molecule_id) const {
    for (const auto& r : records)
        if (r.molecule_id == molecule_id) return &r;
    return nullptr;
}

std::string_view demo_group_registry_provenance() noexcept {
    return "demo-groups-v1: synthetic per-molecule functional-group "
           "annotations - illustrative demo labels, not SMILES perception "
           "and not real chemistry predictions";
}

GroupRegistry make_demo_group_registry() {
    GroupRegistry g;
    g.name = "demo-groups-v1";
    g.provenance = std::string(demo_group_registry_provenance());
    const Confidence conf = Confidence::Medium;
    // mol-sm-a: acetic-acid-like, carboxylic acid only.
    g.records.push_back({"mol-sm-a",
                         {"carboxylic-acid"},
                         "demo-groups-v1",
                         EvidenceKind::ReviewedTemplate,
                         conf,
                         "review:demo-groups-v1#mol-sm-a",
                         "demo note: synthetic acid feedstock"});
    // mol-sm-b: alanine-fragment-like PLUS a demo alcohol site so the T2
    // mixed-sites flag (amine vs alcohol) is a true positive. Synthetic
    // demo annotation, not a claim about real alanine.
    g.records.push_back({"mol-sm-b",
                         {"amine", "alcohol", "carboxylic-acid"},
                         "demo-groups-v1",
                         EvidenceKind::ReviewedTemplate,
                         conf,
                         "review:demo-groups-v1#mol-sm-b",
                         "demo note: synthetic mixed-nucleophile feedstock"});
    g.records.push_back({"mol-intermediate",
                         {"ester"},
                         "demo-groups-v1",
                         EvidenceKind::ReviewedTemplate,
                         conf,
                         "review:demo-groups-v1#mol-intermediate",
                         "demo note: synthetic ester intermediate"});
    g.records.push_back({"mol-target",
                         {"ester"},
                         "demo-groups-v1",
                         EvidenceKind::ReviewedTemplate,
                         conf,
                         "review:demo-groups-v1#mol-target",
                         "demo note: synthetic ester target"});
    g.records.push_back({"mol-other-target",
                         {"amine"},
                         "demo-groups-v1",
                         EvidenceKind::ReviewedTemplate,
                         conf,
                         "review:demo-groups-v1#mol-other-target",
                         "demo note: synthetic amine target"});
    // mol-blocked deliberately has NO record: registry-unknown path.
    return g;
}

std::vector<ValidationIssue> validate_group_registry(const GroupRegistry& reg,
                                                     const Dataset& ds) {
    std::vector<ValidationIssue> out;
    if (reg.name.empty())
        out.push_back({reg.name, "group registry name must be non-empty"});
    if (reg.provenance.find("synthetic") == std::string::npos)
        out.push_back({reg.name.empty() ? "<registry>" : reg.name,
                       "provenance must state 'synthetic'"});
    const std::vector<std::string> vocab = demo_group_vocabulary();
    auto in_vocab = [&](std::string_view id) {
        for (const auto& v : vocab)
            if (v == id) return true;
        return false;
    };
    std::vector<std::string> seen;
    for (const auto& r : reg.records) {
        if (r.molecule_id.empty()) {
            out.push_back({"<record>", "molecule_id must be non-empty"});
            continue;
        }
        if (ds.find_molecule(r.molecule_id) == nullptr)
            out.push_back({r.molecule_id,
                           "group record for unknown molecule id"});
        if (std::find(seen.begin(), seen.end(), r.molecule_id) != seen.end())
            out.push_back({r.molecule_id,
                           "duplicate group record for molecule"});
        else
            seen.push_back(r.molecule_id);
        for (const auto& gid : r.group_ids)
            if (!in_vocab(gid))
                out.push_back(
                    {r.molecule_id,
                     "unknown functional group '" + gid + "'"});
        if (r.source.empty())
            out.push_back({r.molecule_id, "source must be non-empty"});
        if (r.citation.empty())
            out.push_back({r.molecule_id, "citation must be non-empty"});
    }
    return out;
}

// ---------- competing-group check ----------

GroupCheck check_competing_groups(const SearchStep& step,
                                 const ChemoAssessment& chemo,
                                 const GroupRegistry& registry) {
    GroupCheck g;
    g.step_key = step.template_id + "@" + std::to_string(step.depth);
    g.template_id = step.template_id;
    g.reactant_ids = step.reactant_molecule_ids;
    g.board_verdict = chemo.verdict;
    g.source = chemo.source.empty() ? std::string("demo-groups-v1")
                                    : chemo.source;
    g.citation = chemo.citation;

    // Present groups: union over reactants WITH a registry record.
    std::vector<std::string> present;
    std::vector<std::string> missing;
    for (const auto& rid : step.reactant_molecule_ids) {
        const MoleculeGroupRecord* rec = registry.find(rid);
        if (rec == nullptr) {
            missing.push_back(rid);
            continue;
        }
        for (const auto& gid : rec->group_ids)
            if (std::find(present.begin(), present.end(), gid) == present.end())
                present.push_back(gid);
    }
    // Vocabulary order for determinism.
    const std::vector<std::string> vocab = demo_group_vocabulary();
    std::sort(present.begin(), present.end(),
              [&](const std::string& a, const std::string& b) {
                  auto ia = std::find(vocab.begin(), vocab.end(), a);
                  auto ib = std::find(vocab.begin(), vocab.end(), b);
                  return ia < ib;
              });
    if (!missing.empty()) g.registry_unknown = true;

    // Flagged groups: vocabulary ids named (substring) in any site label.
    std::vector<std::string> flagged;
    for (const auto& site : chemo.competing_sites)
        for (const auto& v : vocab)
            if (contains_token(site.site_label, v) &&
                std::find(flagged.begin(), flagged.end(), v) == flagged.end())
                flagged.push_back(v);

    g.flagged_groups = flagged;
    for (const auto& f : flagged) {
        if (std::find(present.begin(), present.end(), f) != present.end())
            g.matched_groups.push_back(f);
        else
            g.spurious_groups.push_back(f);
    }
    for (const auto& p : present)
        if (std::find(flagged.begin(), flagged.end(), p) == flagged.end())
            g.unflagged_present.push_back(p);

    if (chemo.verdict == ChemoVerdict::UnknownChemo) {
        g.flag_upheld = false;
        g.false_positive = false;
        g.confidence = Confidence::Unknown;
        g.note = "chemoselectivity unknown - no flag to validate";
        if (g.registry_unknown)
            g.note += "; registry unknown for " + join_ids(missing);
        return g;
    }
    if (chemo.verdict == ChemoVerdict::SiteSelective) {
        g.flag_upheld = false;
        g.false_positive = false;
        g.confidence = chemo.confidence;
        if (!flagged.empty()) {
            g.note = "inconsistent board row: site-selective verdict carries " +
                     std::to_string(flagged.size()) +
                     " flagged group(s) (" + join_ids(flagged) +
                     ") - kept visible, not upheld";
            g.confidence = Confidence::Unknown;
        } else {
            g.note = "site-selective: no competing flag raised";
        }
        if (g.registry_unknown)
            g.note += "; registry unknown for " + join_ids(missing) +
                      " (present groups may be incomplete)";
        return g;
    }
    // MixedSites: a flag was raised.
    if (flagged.empty()) {
        g.unmapped_label = true;
        g.flag_upheld = false;
        g.false_positive = false;
        g.confidence = Confidence::Unknown;
        g.note =
            "mixed-sites flag text names no known group - mapping unknown, "
            "not guessed";
        if (g.registry_unknown)
            g.note += "; registry unknown for " + join_ids(missing);
        return g;
    }
    if (!g.matched_groups.empty()) {
        g.flag_upheld = true;
        g.false_positive = false;
        g.confidence = chemo.confidence;
        g.note = "flag upheld: " + join_ids(g.matched_groups) + " present";
        if (!g.spurious_groups.empty())
            g.note += "; spurious: " + join_ids(g.spurious_groups) +
                      " (flagged but absent)";
        if (g.registry_unknown)
            g.note += "; registry unknown for " + join_ids(missing) +
                      " (spurious list provisional)";
        return g;
    }
    // No flagged group present on any known reactant.
    if (g.registry_unknown) {
        g.flag_upheld = false;
        g.false_positive = false;
        g.confidence = Confidence::Unknown;
        g.note = "flagged groups (" + join_ids(flagged) +
                 ") absent from known reactants but registry unknown for " +
                 join_ids(missing) + " - false positive cannot be ruled in";
        return g;
    }
    g.flag_upheld = false;
    g.false_positive = true;
    g.confidence = chemo.confidence;
    g.note = "FALSE POSITIVE: flagged groups (" + join_ids(flagged) +
             ") absent from all stated reactants (" +
             join_ids(step.reactant_molecule_ids) + ") - flag not upheld";
    return g;
}

std::vector<GroupCheck> check_route_groups(const SearchRoute& route,
                                           const RouteAssessments& assessments,
                                           const GroupRegistry& registry) {
    std::vector<GroupCheck> out;
    const bool aligned = assessments.chemo.size() == route.steps.size();
    for (std::size_t i = 0; i < route.steps.size(); ++i) {
        if (aligned) {
            out.push_back(
                check_competing_groups(route.steps[i], assessments.chemo[i],
                                       registry));
        } else {
            ChemoAssessment unknown;
            unknown.step_key = route.steps[i].template_id + "@" +
                               std::to_string(route.steps[i].depth);
            unknown.verdict = ChemoVerdict::UnknownChemo;
            unknown.confidence = Confidence::Unknown;
            unknown.source = "demo-groups-v1";
            unknown.citation = "(assessment size mismatch - unknown)";
            out.push_back(
                check_competing_groups(route.steps[i], unknown, registry));
        }
    }
    return out;
}

// ---------- reaction conditions ----------

std::string_view demo_conditions_provenance() noexcept {
    return "demo-conditions-v1: synthetic per-step solvent/temperature/time/"
           "concentration records - illustrative demo review, not real "
           "reaction conditions";
}

ConditionsBoard make_demo_conditions_board() {
    ConditionsBoard b;
    b.name = "demo-conditions-v1";
    b.provenance = std::string(demo_conditions_provenance());
    b.covered_scopes = {"acyl-transfer", "c-c-bond"};
    const char* src = "fixture:demo-conditions-v1";
    b.rows.push_back({"tpl-T1",
                      "demo-ethanol",
                      tri(60.0, src),
                      tri(2.0, src),
                      tri(0.50, src),
                      EvidenceKind::Experimental,
                      Confidence::Medium,
                      "demo-conditions-v1",
                      "review:demo-conditions-v1#T1",
                      "demo note: gentle reflux stand-in"});
    b.rows.push_back({"tpl-T2",
                      "demo-caution-solvent",
                      tri(80.0, src),
                      tri(4.0, src),
                      tri(0.20, src),
                      EvidenceKind::Experimental,
                      Confidence::Low,
                      "demo-conditions-v1",
                      "review:demo-conditions-v1#T2",
                      "demo note: usable only with recovery (matches board "
                      "caveat)"});
    b.rows.push_back({"tpl-T3",
                      "demo-ethanol",
                      tri(25.0, src),
                      tri(1.0, src),
                      tri(1.00, src),
                      EvidenceKind::Experimental,
                      Confidence::Medium,
                      "demo-conditions-v1",
                      "review:demo-conditions-v1#T3",
                      "demo note: room-temperature stand-in"});
    // T4: partial record on purpose - solvent + time known, temp/conc
    // unknown. Exercises incomplete-data handling (unknowns stay unknown).
    b.rows.push_back({"tpl-T4",
                      "demo-ethanol",
                      unk(src),
                      tri(1.0, src),
                      unk(src),
                      EvidenceKind::SyntheticFixture,
                      Confidence::Unknown,
                      "demo-conditions-v1",
                      "review:demo-conditions-v1#T4",
                      "demo note: partial record - temp/conc not curated"});
    // tpl-T5 (photoredox) out of scope; tpl-T6 in scope but no row.
    return b;
}

const StepConditionsRow* ConditionsBoard::find_row(
    std::string_view template_id) const {
    for (const auto& r : rows)
        if (r.template_id == template_id) return &r;
    return nullptr;
}

bool ConditionsBoard::scope_covered(std::string_view scope) const noexcept {
    for (const auto& s : covered_scopes)
        if (s == scope) return true;
    return false;
}

std::vector<ValidationIssue> validate_conditions_board(
    const ConditionsBoard& board) {
    std::vector<ValidationIssue> out;
    const std::string owner =
        board.name.empty() ? "<conditions>" : board.name;
    if (board.name.empty())
        out.push_back({owner, "conditions board name must be non-empty"});
    if (board.provenance.find("synthetic") == std::string::npos)
        out.push_back({owner, "provenance must state 'synthetic'"});
    if (board.covered_scopes.empty())
        out.push_back({owner, "covered_scopes must be non-empty"});
    std::vector<std::string> seen;
    for (const auto& r : board.rows) {
        if (r.template_id.empty()) {
            out.push_back({owner, "template_id must be non-empty"});
            continue;
        }
        if (std::find(seen.begin(), seen.end(), r.template_id) != seen.end())
            out.push_back({r.template_id, "duplicate conditions row"});
        else
            seen.push_back(r.template_id);
        if (r.solvent_name.empty())
            out.push_back({r.template_id, "solvent_name must be non-empty "
                                          "(use literal 'unknown')"});
        if (r.source.empty())
            out.push_back({r.template_id, "source must be non-empty"});
        if (r.citation.empty())
            out.push_back({r.template_id, "citation must be non-empty"});
    }
    return out;
}

std::vector<StepConditions> assess_conditions(const SearchRoute& route,
                                             const ConditionsBoard& board) {
    std::vector<StepConditions> out;
    for (const auto& step : route.steps) {
        const std::string key =
            step.template_id + "@" + std::to_string(step.depth);
        StepConditions c;
        c.step_key = key;
        const bool covered = board.scope_covered(step.scope);
        const StepConditionsRow* row = board.find_row(step.template_id);
        if (!covered) {
            c.solvent_name = "unknown";
            c.temp_c = unk("no curated conditions");
            c.time_h = unk("no curated conditions");
            c.conc_M = unk("no curated conditions");
            c.kind = EvidenceKind::SyntheticFixture;
            c.confidence = Confidence::Unknown;
            c.source = "demo-conditions-v1";
            c.citation = "(scope not covered)";
            c.record_present = false;
            c.out_of_scope = true;
            c.note = "scope " + step.scope +
                     " not covered by conditions board - unknown, not guessed";
        } else if (row == nullptr) {
            c.solvent_name = "unknown";
            c.temp_c = unk("no curated conditions");
            c.time_h = unk("no curated conditions");
            c.conc_M = unk("no curated conditions");
            c.kind = EvidenceKind::SyntheticFixture;
            c.confidence = Confidence::Unknown;
            c.source = "demo-conditions-v1";
            c.citation = "(no curated row)";
            c.record_present = false;
            c.out_of_scope = false;
            c.note = "no curated conditions row for " + step.template_id +
                     " - unknown, not guessed";
        } else {
            c.solvent_name = row->solvent_name;
            c.temp_c = row->temp_c;
            c.time_h = row->time_h;
            c.conc_M = row->conc_M;
            c.kind = row->kind;
            c.confidence = row->confidence;
            c.source = row->source;
            c.citation = row->citation;
            c.record_present = true;
            c.out_of_scope = false;
            const bool any_unknown =
                row->solvent_name == "unknown" || !row->temp_c.known() ||
                !row->time_h.known() || !row->conc_M.known();
            c.note = any_unknown
                         ? "partial conditions record - unknowns kept explicit"
                         : "conditions record present";
            if (!row->note.empty()) c.note += " (" + row->note + ")";
        }
        out.push_back(std::move(c));
    }
    return out;
}

// ---------- byproduct reporting ----------

std::vector<std::string> demo_byproduct_origins() {
    return {"stoichiometric-byproduct", "side-reaction", "SM carry-over",
            "solvent residue", "degradation"};
}

std::string_view demo_byproduct_provenance() noexcept {
    return "demo-byproducts-v1: synthetic per-step byproduct/impurity "
           "records with illustrative amounts - demo review, not real "
           "stoichiometry or impurity profiles";
}

ByproductBoard make_demo_byproduct_board() {
    ByproductBoard b;
    b.name = "demo-byproducts-v1";
    b.provenance = std::string(demo_byproduct_provenance());
    b.covered_scopes = {"acyl-transfer", "c-c-bond"};
    const char* amt_src = "fixture:demo-byproducts-v1";
    // T1: one carry-over pathway, experimental demo kind.
    {
        ByproductTemplateRow r;
        r.template_id = "tpl-T1";
        r.record_present = true;
        r.confidence = Confidence::Medium;
        r.source = "demo-byproducts-v1";
        r.citation = "review:demo-byproducts-v1#T1";
        r.byproducts.push_back(
            {"unreacted SM B carry-over", "SM carry-over",
             tri(0.050, amt_src), tri(0.020, amt_src),
             EvidenceKind::Experimental, Confidence::Medium,
             "demo-byproducts-v1", "review:demo-byproducts-v1#T1",
             "demo note: excess acyl donor assumed"});
        b.rows.push_back(std::move(r));
    }
    // T2: diacylated by-product (computed demo kind) + solvent residue
    // (predicted demo kind, amount unknown on purpose). Kinds stay
    // distinct so the evidence layer can be tested for collapsing.
    {
        ByproductTemplateRow r;
        r.template_id = "tpl-T2";
        r.record_present = true;
        r.confidence = Confidence::Medium;
        r.source = "demo-byproducts-v1";
        r.citation = "review:demo-byproducts-v1#T2";
        r.byproducts.push_back(
            {"diacylated by-product", "side-reaction",
             tri(0.120, amt_src), tri(0.040, amt_src),
             EvidenceKind::Computed, Confidence::Low,
             "demo-byproducts-v1", "review:demo-byproducts-v1#T2a",
             "demo note: second acylation at the amine site (demo "
             "calculation stand-in)"});
        r.byproducts.push_back(
            {"caution solvent residue", "solvent residue",
             unk(amt_src), unk(amt_src),
             EvidenceKind::Predicted, Confidence::Low,
             "demo-byproducts-v1", "review:demo-byproducts-v1#T2b",
             "demo note: high-boiling solvent may persist (demo model "
             "stand-in); amount unknown"});
        b.rows.push_back(std::move(r));
    }
    // T3: curated "none expected".
    {
        ByproductTemplateRow r;
        r.template_id = "tpl-T3";
        r.record_present = true;
        r.confidence = Confidence::Medium;
        r.source = "demo-byproducts-v1";
        r.citation = "review:demo-byproducts-v1#T3";
        b.rows.push_back(std::move(r));
    }
    // T4: row present but record absent -> unknown (partial-data path).
    {
        ByproductTemplateRow r;
        r.template_id = "tpl-T4";
        r.record_present = false;
        r.confidence = Confidence::Unknown;
        r.source = "demo-byproducts-v1";
        r.citation = "review:demo-byproducts-v1#T4";
        b.rows.push_back(std::move(r));
    }
    // tpl-T5 out of scope; tpl-T6 in scope but no row.
    return b;
}

const ByproductTemplateRow* ByproductBoard::find_row(
    std::string_view template_id) const {
    for (const auto& r : rows)
        if (r.template_id == template_id) return &r;
    return nullptr;
}

bool ByproductBoard::scope_covered(std::string_view scope) const noexcept {
    for (const auto& s : covered_scopes)
        if (s == scope) return true;
    return false;
}

std::vector<ValidationIssue> validate_byproduct_board(
    const ByproductBoard& board) {
    std::vector<ValidationIssue> out;
    const std::string owner =
        board.name.empty() ? "<byproducts>" : board.name;
    if (board.name.empty())
        out.push_back({owner, "byproduct board name must be non-empty"});
    if (board.provenance.find("synthetic") == std::string::npos)
        out.push_back({owner, "provenance must state 'synthetic'"});
    if (board.covered_scopes.empty())
        out.push_back({owner, "covered_scopes must be non-empty"});
    const std::vector<std::string> origins = demo_byproduct_origins();
    std::vector<std::string> seen;
    for (const auto& r : board.rows) {
        if (r.template_id.empty()) {
            out.push_back({owner, "template_id must be non-empty"});
            continue;
        }
        if (std::find(seen.begin(), seen.end(), r.template_id) != seen.end())
            out.push_back({r.template_id, "duplicate byproduct row"});
        else
            seen.push_back(r.template_id);
        if (r.source.empty())
            out.push_back({r.template_id, "source must be non-empty"});
        if (r.citation.empty())
            out.push_back({r.template_id, "citation must be non-empty"});
        for (const auto& bp : r.byproducts) {
            if (bp.label.empty())
                out.push_back({r.template_id,
                               "byproduct label must be non-empty"});
            if (std::find(origins.begin(), origins.end(), bp.origin) ==
                origins.end())
                out.push_back({r.template_id,
                               "unknown byproduct origin '" + bp.origin +
                                   "'"});
            if (bp.amount_mol_per_mol.known() &&
                *bp.amount_mol_per_mol.value < 0.0)
                out.push_back({r.template_id,
                               "byproduct amount must be >= 0"});
            if (bp.uncertainty.known() && *bp.uncertainty.value < 0.0)
                out.push_back({r.template_id,
                               "byproduct uncertainty must be >= 0"});
            if (bp.source.empty())
                out.push_back({r.template_id,
                               "byproduct source must be non-empty"});
            if (bp.citation.empty())
                out.push_back({r.template_id,
                               "byproduct citation must be non-empty"});
        }
    }
    return out;
}

std::vector<ByproductAssessment> assess_byproducts(
    const SearchRoute& route, const ByproductBoard& board) {
    std::vector<ByproductAssessment> out;
    for (const auto& step : route.steps) {
        const std::string key =
            step.template_id + "@" + std::to_string(step.depth);
        ByproductAssessment a;
        a.step_key = key;
        const bool covered = board.scope_covered(step.scope);
        const ByproductTemplateRow* row = board.find_row(step.template_id);
        if (!covered) {
            a.record_present = false;
            a.out_of_scope = true;
            a.confidence = Confidence::Unknown;
            a.source = "demo-byproducts-v1";
            a.citation = "(scope not covered)";
            a.note = "scope " + step.scope +
                     " not covered by byproduct board - unknown, not guessed";
        } else if (row == nullptr || !row->record_present) {
            a.record_present = false;
            a.out_of_scope = false;
            a.confidence = Confidence::Unknown;
            a.source = row != nullptr ? row->source
                                      : std::string("demo-byproducts-v1");
            a.citation = row != nullptr ? row->citation
                                        : std::string("(no curated row)");
            a.note = "no curated byproduct record for " + step.template_id +
                     " - unknown, not guessed";
        } else {
            a.byproducts = row->byproducts;
            a.record_present = true;
            a.out_of_scope = false;
            a.confidence = row->confidence;
            a.source = row->source;
            a.citation = row->citation;
            if (row->byproducts.empty())
                a.note = "curated: none expected (no byproducts)";
            else
                a.note = "curated: " +
                         std::to_string(row->byproducts.size()) +
                         " byproduct pathway(s)";
        }
        out.push_back(std::move(a));
    }
    return out;
}

// ---------- LC / distillation separation feasibility ----------

std::string_view demo_separation_provenance() noexcept {
    return "demo-separation-v1: synthetic per-step boiling-point and "
           "retention-factor gaps with uncertainties - illustrative demo "
           "measurements, not real separations data";
}

SeparationBoard make_demo_separation_board() {
    SeparationBoard b;
    b.name = "demo-separation-v1";
    b.provenance = std::string(demo_separation_provenance());
    b.covered_scopes = {"acyl-transfer", "c-c-bond"};
    const char* src = "fixture:demo-separation-v1";
    // T1: close boiling range (Limited distillation), clean LC (Feasible).
    b.rows.push_back({"tpl-T1",
                      tri(18.0, src), tri(2.0, src),
                      tri(0.200, src), tri(0.020, src),
                      false, false,
                      EvidenceKind::Experimental, Confidence::Medium,
                      "demo-separation-v1",
                      "review:demo-separation-v1#T1",
                      "demo note: target/SM B close boiling range"});
    // T2: narrow gaps both ways (Infeasible distillation, Limited LC).
    b.rows.push_back({"tpl-T2",
                      tri(5.0, src), tri(1.0, src),
                      tri(0.090, src), tri(0.010, src),
                      false, false,
                      EvidenceKind::Experimental, Confidence::Medium,
                      "demo-separation-v1",
                      "review:demo-separation-v1#T2",
                      "demo note: demo azeotrope blocks simple distillation; "
                      "diacylated by-product close-retention"});
    // T3: wide gaps (both Feasible). Computed demo kind to keep the
    // experimental/computed/predicted classes visibly distinct.
    b.rows.push_back({"tpl-T3",
                      tri(45.0, src), tri(3.0, src),
                      tri(0.300, src), tri(0.030, src),
                      false, false,
                      EvidenceKind::Computed, Confidence::Medium,
                      "demo-separation-v1",
                      "review:demo-separation-v1#T3",
                      "demo note: demo calculation stand-in"});
    // T4: record present but gaps unknown (incomplete data stays unknown).
    b.rows.push_back({"tpl-T4",
                      unk(src), unk(src),
                      unk(src), unk(src),
                      false, false,
                      EvidenceKind::SyntheticFixture, Confidence::Unknown,
                      "demo-separation-v1",
                      "review:demo-separation-v1#T4",
                      "demo note: gaps not curated"});
    // tpl-T5 out of scope; tpl-T6 in scope but no row.
    return b;
}

const SeparationRow* SeparationBoard::find_row(
    std::string_view template_id) const {
    for (const auto& r : rows)
        if (r.template_id == template_id) return &r;
    return nullptr;
}

bool SeparationBoard::scope_covered(std::string_view scope) const noexcept {
    for (const auto& s : covered_scopes)
        if (s == scope) return true;
    return false;
}

std::vector<ValidationIssue> validate_separation_board(
    const SeparationBoard& board) {
    std::vector<ValidationIssue> out;
    const std::string owner =
        board.name.empty() ? "<separation>" : board.name;
    if (board.name.empty())
        out.push_back({owner, "separation board name must be non-empty"});
    if (board.provenance.find("synthetic") == std::string::npos)
        out.push_back({owner, "provenance must state 'synthetic'"});
    if (board.covered_scopes.empty())
        out.push_back({owner, "covered_scopes must be non-empty"});
    std::vector<std::string> seen;
    for (const auto& r : board.rows) {
        if (r.template_id.empty()) {
            out.push_back({owner, "template_id must be non-empty"});
            continue;
        }
        if (std::find(seen.begin(), seen.end(), r.template_id) != seen.end())
            out.push_back({r.template_id, "duplicate separation row"});
        else
            seen.push_back(r.template_id);
        if (r.delta_bp_c.known() && *r.delta_bp_c.value < 0.0)
            out.push_back({r.template_id, "delta_bp_c must be >= 0"});
        if (r.delta_bp_uncertainty_c.known() &&
            *r.delta_bp_uncertainty_c.value < 0.0)
            out.push_back(
                {r.template_id, "delta_bp_uncertainty_c must be >= 0"});
        if (r.delta_rf.known() &&
            (*r.delta_rf.value < 0.0 || *r.delta_rf.value > 1.0))
            out.push_back({r.template_id, "delta_rf must be in [0, 1]"});
        if (r.delta_rf_uncertainty.known() &&
            *r.delta_rf_uncertainty.value < 0.0)
            out.push_back(
                {r.template_id, "delta_rf_uncertainty must be >= 0"});
        if (r.source.empty())
            out.push_back({r.template_id, "source must be non-empty"});
        if (r.citation.empty())
            out.push_back({r.template_id, "citation must be non-empty"});
    }
    return out;
}

std::vector<SeparationAssessment> assess_separation(
    const SearchRoute& route, const SeparationBoard& board) {
    std::vector<SeparationAssessment> out;
    for (const auto& step : route.steps) {
        const std::string key =
            step.template_id + "@" + std::to_string(step.depth);
        SeparationAssessment s;
        s.step_key = key;
        const bool covered = board.scope_covered(step.scope);
        const SeparationRow* row = board.find_row(step.template_id);
        if (!covered) {
            s.lc = SeparationVerdict::Unknown;
            s.distillation = SeparationVerdict::Unknown;
            s.lc_reason = "scope " + step.scope +
                          " not covered - unknown, not guessed";
            s.distillation_reason = s.lc_reason;
            s.delta_bp_c = unk("no curated separation");
            s.delta_bp_uncertainty_c = unk("no curated separation");
            s.delta_rf = unk("no curated separation");
            s.delta_rf_uncertainty = unk("no curated separation");
            s.kind = EvidenceKind::SyntheticFixture;
            s.confidence = Confidence::Unknown;
            s.source = "demo-separation-v1";
            s.citation = "(scope not covered)";
            s.record_present = false;
            s.out_of_scope = true;
            s.note = "scope " + step.scope +
                     " not covered by separation board - unknown";
            out.push_back(std::move(s));
            continue;
        }
        if (row == nullptr) {
            s.lc = SeparationVerdict::Unknown;
            s.distillation = SeparationVerdict::Unknown;
            s.lc_reason = "no curated separation row for " +
                          step.template_id + " - unknown, not guessed";
            s.distillation_reason = s.lc_reason;
            s.delta_bp_c = unk("no curated separation");
            s.delta_bp_uncertainty_c = unk("no curated separation");
            s.delta_rf = unk("no curated separation");
            s.delta_rf_uncertainty = unk("no curated separation");
            s.kind = EvidenceKind::SyntheticFixture;
            s.confidence = Confidence::Unknown;
            s.source = "demo-separation-v1";
            s.citation = "(no curated row)";
            s.record_present = false;
            s.out_of_scope = false;
            s.note = "no curated separation row for " + step.template_id;
            out.push_back(std::move(s));
            continue;
        }
        s.delta_bp_c = row->delta_bp_c;
        s.delta_bp_uncertainty_c = row->delta_bp_uncertainty_c;
        s.delta_rf = row->delta_rf;
        s.delta_rf_uncertainty = row->delta_rf_uncertainty;
        s.thermally_labile = row->thermally_labile;
        s.silica_sensitive = row->silica_sensitive;
        s.kind = row->kind;
        s.confidence = row->confidence;
        s.source = row->source;
        s.citation = row->citation;
        s.record_present = true;
        s.out_of_scope = false;

        bool provisional = false;
        // Distillation.
        if (row->thermally_labile) {
            s.distillation = SeparationVerdict::Unsupported;
            s.distillation_reason =
                "thermally labile mixture - distillation unsupported "
                "(demo record)";
        } else if (!row->delta_bp_c.known()) {
            s.distillation = SeparationVerdict::Unknown;
            s.distillation_reason =
                "boiling-point gap unknown - distillation unknown, not "
                "guessed";
        } else {
            const double gap = *row->delta_bp_c.value;
            const bool unc_known = row->delta_bp_uncertainty_c.known();
            const double eff =
                unc_known ? gap - *row->delta_bp_uncertainty_c.value : gap;
            if (!unc_known) provisional = true;
            std::string base = "delta-Tb " + fmt_c(gap) + " C (effective " +
                               fmt_c(eff) + " C)";
            if (eff >= kDistillFeasibleMinDeltaC) {
                s.distillation = SeparationVerdict::Feasible;
                s.distillation_reason =
                    base + " >= " + fmt_c(kDistillFeasibleMinDeltaC) + " C";
            } else if (eff >= kDistillLimitedMinDeltaC) {
                s.distillation = SeparationVerdict::Limited;
                s.distillation_reason = base + " >= " +
                                        fmt_c(kDistillLimitedMinDeltaC) +
                                        " C (close boiling range)";
            } else {
                s.distillation = SeparationVerdict::Infeasible;
                s.distillation_reason =
                    base + " < " + fmt_c(kDistillLimitedMinDeltaC) + " C";
            }
            if (!unc_known)
                s.distillation_reason +=
                    " (uncertainty unknown - provisional)";
        }
        // LC.
        if (row->silica_sensitive) {
            s.lc = SeparationVerdict::Unsupported;
            s.lc_reason =
                "silica-sensitive mixture - LC unsupported (demo record)";
        } else if (!row->delta_rf.known()) {
            s.lc = SeparationVerdict::Unknown;
            s.lc_reason =
                "retention-factor gap unknown - LC unknown, not guessed";
        } else {
            const double gap = *row->delta_rf.value;
            const bool unc_known = row->delta_rf_uncertainty.known();
            const double eff =
                unc_known ? gap - *row->delta_rf_uncertainty.value : gap;
            if (!unc_known) provisional = true;
            std::string base = "delta-Rf " + fmt_rf(gap) + " (effective " +
                               fmt_rf(eff) + ")";
            if (eff >= kLcFeasibleMinDeltaRf) {
                s.lc = SeparationVerdict::Feasible;
                s.lc_reason = base + " >= " + fmt_rf(kLcFeasibleMinDeltaRf);
            } else if (eff >= kLcLimitedMinDeltaRf) {
                s.lc = SeparationVerdict::Limited;
                s.lc_reason = base + " >= " + fmt_rf(kLcLimitedMinDeltaRf) +
                              " (close retention)";
            } else {
                s.lc = SeparationVerdict::Infeasible;
                s.lc_reason =
                    base + " < " + fmt_rf(kLcLimitedMinDeltaRf);
            }
            if (!unc_known)
                s.lc_reason += " (uncertainty unknown - provisional)";
        }
        if (provisional) {
            s.confidence = cap_for_provisional(s.confidence);
            s.note =
                "measurement uncertainty unknown - verdicts provisional, "
                "confidence capped at low";
        } else if (!row->note.empty()) {
            s.note = row->note;
        } else {
            s.note = "separation record present";
        }
        out.push_back(std::move(s));
    }
    return out;
}

// ---------- per-step aggregate ----------

RouteStepEvidence assess_route_evidence(
    const SearchRoute& route, const RouteAssessments& assessments,
    const GroupRegistry& groups, const ConditionsBoard& conditions,
    const ByproductBoard& byproducts, const SeparationBoard& separation) {
    RouteStepEvidence ev;
    ev.route_id = route.id;
    const std::vector<GroupCheck> group_checks =
        check_route_groups(route, assessments, groups);
    const std::vector<StepConditions> conds =
        assess_conditions(route, conditions);
    const std::vector<ByproductAssessment> bys =
        assess_byproducts(route, byproducts);
    const std::vector<SeparationAssessment> seps =
        assess_separation(route, separation);
    if (assessments.out_of_scope) ev.out_of_scope = true;
    for (std::size_t i = 0; i < route.steps.size(); ++i) {
        PerStepEvidence p;
        p.step_key = route.steps[i].template_id + "@" +
                     std::to_string(route.steps[i].depth);
        p.template_id = route.steps[i].template_id;
        p.groups = group_checks[i];
        p.conditions = conds[i];
        p.byproducts = bys[i];
        p.separation = seps[i];
        if (p.conditions.out_of_scope || p.byproducts.out_of_scope ||
            p.separation.out_of_scope)
            ev.out_of_scope = true;
        if (p.groups.false_positive) ++ev.false_positive_count;
        if (p.separation.lc == SeparationVerdict::Unsupported)
            ++ev.unsupported_count;
        if (p.separation.distillation == SeparationVerdict::Unsupported)
            ++ev.unsupported_count;
        // Unknown facets (each at most once per step facet).
        if (p.groups.board_verdict == ChemoVerdict::UnknownChemo ||
            p.groups.registry_unknown || p.groups.unmapped_label)
            ++ev.unknown_fields;
        if (!p.conditions.record_present ||
            p.conditions.solvent_name == "unknown" ||
            !p.conditions.temp_c.known() || !p.conditions.time_h.known() ||
            !p.conditions.conc_M.known())
            ++ev.unknown_fields;
        if (!p.byproducts.record_present) ++ev.unknown_fields;
        if (!p.separation.record_present ||
            p.separation.lc == SeparationVerdict::Unknown ||
            p.separation.distillation == SeparationVerdict::Unknown)
            ++ev.unknown_fields;

        if (p.groups.false_positive)
            ev.notes.push_back(p.step_key + ": " + p.groups.note);
        else if (p.groups.registry_unknown || p.groups.unmapped_label ||
                 p.groups.board_verdict == ChemoVerdict::UnknownChemo)
            ev.notes.push_back(p.step_key + ": competing groups unknown (" +
                               p.groups.note + ")");
        if (!p.conditions.record_present)
            ev.notes.push_back(p.step_key + ": conditions unknown (" +
                               p.conditions.note + ")");
        else if (p.conditions.solvent_name == "unknown" ||
                 !p.conditions.temp_c.known() ||
                 !p.conditions.time_h.known() ||
                 !p.conditions.conc_M.known())
            ev.notes.push_back(p.step_key +
                               ": conditions incomplete - unknowns kept "
                               "explicit");
        if (!p.byproducts.record_present)
            ev.notes.push_back(p.step_key + ": byproducts unknown (" +
                               p.byproducts.note + ")");
        if (!p.separation.record_present ||
            p.separation.lc == SeparationVerdict::Unknown ||
            p.separation.distillation == SeparationVerdict::Unknown)
            ev.notes.push_back(p.step_key + ": separation unknown (" +
                               p.separation.note + ")");
        if (p.separation.lc == SeparationVerdict::Unsupported)
            ev.notes.push_back(p.step_key + ": LC unsupported (" +
                               p.separation.lc_reason + ")");
        if (p.separation.distillation == SeparationVerdict::Unsupported)
            ev.notes.push_back(p.step_key + ": distillation unsupported (" +
                               p.separation.distillation_reason + ")");
        ev.steps.push_back(std::move(p));
    }
    return ev;
}

bool step_evidence_complete(const RouteStepEvidence& ev) noexcept {
    for (const auto& p : ev.steps) {
        if (p.groups.board_verdict == ChemoVerdict::UnknownChemo)
            return false;
        if (p.groups.registry_unknown || p.groups.unmapped_label)
            return false;
        if (!p.conditions.record_present) return false;
        if (p.conditions.solvent_name == "unknown") return false;
        if (!p.conditions.temp_c.known() || !p.conditions.time_h.known() ||
            !p.conditions.conc_M.known())
            return false;
        if (!p.byproducts.record_present) return false;
        if (!p.separation.record_present) return false;
        if (p.separation.lc == SeparationVerdict::Unknown) return false;
        if (p.separation.distillation == SeparationVerdict::Unknown)
            return false;
    }
    return true;
}

std::vector<EvidenceRecord> step_evidence_records(
    const RouteStepEvidence& ev, const RetrievalIndex& index) {
    std::vector<EvidenceRecord> out;
    int n = 0;
    auto push = [&](const std::string& subject_id, const std::string& note,
                    const std::string& source, const std::string& citation,
                    EvidenceKind kind, Confidence conf) {
        EvidenceRecord rec;
        rec.id = "stepev-" + std::to_string(n++);
        rec.kind = kind;
        rec.confidence = conf;
        rec.subject_type = "step";
        rec.subject_id = subject_id;
        rec.source = source;
        rec.citation = citation;
        rec.note = note;
        const SourcePermissions* perm = index.permissions_for(source);
        rec.display = (perm && perm->allow_display)
                          ? PermissionDecision::Permitted
                          : PermissionDecision::DeniedByPermission;
        out.push_back(std::move(rec));
    };
    for (const auto& p : ev.steps) {
        push(p.step_key,
             "competing groups: board " +
                 std::string(to_string(p.groups.board_verdict)) + "; " +
                 p.groups.note,
             p.groups.source, p.groups.citation,
             EvidenceKind::ReviewedTemplate, p.groups.confidence);
        push(p.step_key,
             "conditions: solvent=" + p.conditions.solvent_name +
                 " temp=" + fmt_temp(p.conditions.temp_c) +
                 " time=" + fmt_time(p.conditions.time_h) +
                 " conc=" + fmt_conc(p.conditions.conc_M) + " (" +
                 p.conditions.note + ")",
             p.conditions.source, p.conditions.citation, p.conditions.kind,
             p.conditions.confidence);
        if (!p.byproducts.record_present) {
            push(p.step_key,
                 "byproducts: no curated record (unknown) (" +
                     p.byproducts.note + ")",
                 p.byproducts.source, p.byproducts.citation,
                 EvidenceKind::SyntheticFixture,
                 Confidence::Unknown);
        } else if (p.byproducts.byproducts.empty()) {
            push(p.step_key, "byproducts: curated none expected",
                 p.byproducts.source, p.byproducts.citation,
                 EvidenceKind::ReviewedTemplate, p.byproducts.confidence);
        } else {
            for (const auto& bp : p.byproducts.byproducts) {
                push(p.step_key,
                     "byproduct: " + bp.label + " [" + bp.origin +
                         "] amount=" + fmt_amount(bp.amount_mol_per_mol) +
                         " mol/mol (" + bp.note + ")",
                     bp.source, bp.citation, bp.kind, bp.confidence);
            }
        }
        push(p.step_key,
             "LC separation: " + std::string(to_string(p.separation.lc)) +
                 " (" + p.separation.lc_reason + ")",
             p.separation.source, p.separation.citation, p.separation.kind,
             p.separation.confidence);
        push(p.step_key,
             "distillation separation: " +
                 std::string(to_string(p.separation.distillation)) + " (" +
                 p.separation.distillation_reason + ")",
             p.separation.source, p.separation.citation, p.separation.kind,
             p.separation.confidence);
    }
    return out;
}

// ---------- presentation ----------

std::string format_group_check(const GroupCheck& g) {
    std::ostringstream os;
    os << g.step_key << " board=" << to_string(g.board_verdict);
    if (g.false_positive)
        os << " FALSE-POSITIVE";
    else if (g.flag_upheld)
        os << " upheld[" << join_ids(g.matched_groups) << "]";
    else if (g.unmapped_label)
        os << " unmapped";
    else if (g.registry_unknown)
        os << " registry-unknown";
    else
        os << " no-flag";
    if (!g.spurious_groups.empty())
        os << " spurious[" << join_ids(g.spurious_groups) << "]";
    os << " (" << g.note << ")";
    return os.str();
}

std::string format_conditions(const StepConditions& c) {
    std::ostringstream os;
    os << c.step_key << " solvent=" << c.solvent_name
       << " temp=" << fmt_temp(c.temp_c) << " time=" << fmt_time(c.time_h)
       << " conc=" << fmt_conc(c.conc_M) << " kind="
       << to_string(c.kind) << " conf=" << to_string(c.confidence);
    if (!c.record_present) os << " NO-RECORD";
    if (c.out_of_scope) os << " OUT-OF-SCOPE";
    return os.str();
}

std::string format_byproducts(const ByproductAssessment& b) {
    std::ostringstream os;
    os << b.step_key;
    if (!b.record_present) {
        os << " byproducts=<unknown> (" << b.note << ")";
        if (b.out_of_scope) os << " OUT-OF-SCOPE";
        return os.str();
    }
    if (b.byproducts.empty()) {
        os << " byproducts=none-curated";
        return os.str();
    }
    os << " byproducts=" << b.byproducts.size();
    for (const auto& bp : b.byproducts)
        os << " [" << bp.label << "|" << bp.origin << "|"
           << fmt_amount(bp.amount_mol_per_mol) << "|" << to_string(bp.kind)
           << "]";
    return os.str();
}

std::string format_separation(const SeparationAssessment& s) {
    std::ostringstream os;
    os << s.step_key << " LC=" << to_string(s.lc) << " dist="
       << to_string(s.distillation) << " kind=" << to_string(s.kind)
       << " conf=" << to_string(s.confidence);
    if (!s.record_present) os << " NO-RECORD";
    if (s.out_of_scope) os << " OUT-OF-SCOPE";
    os << " (LC: " << s.lc_reason << "; dist: " << s.distillation_reason
       << ")";
    return os.str();
}

std::string format_route_step_evidence(const RouteStepEvidence& ev) {
    std::ostringstream os;
    os << "route " << ev.route_id << " steps=" << ev.steps.size()
       << " complete=" << (step_evidence_complete(ev) ? "yes" : "no")
       << " unknowns=" << ev.unknown_fields
       << " unsupported=" << ev.unsupported_count
       << " false-positives=" << ev.false_positive_count;
    if (ev.out_of_scope) os << " OUT-OF-SCOPE";
    for (const auto& p : ev.steps) {
        os << "\n  " << format_group_check(p.groups);
        os << "\n  " << format_conditions(p.conditions);
        os << "\n  " << format_byproducts(p.byproducts);
        os << "\n  " << format_separation(p.separation);
    }
    for (const auto& note : ev.notes) os << "\n  note: " << note;
    return os.str();
}

}  // namespace osp
