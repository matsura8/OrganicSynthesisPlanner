// Organic Synthesis Planner - molecule workbench implementation.
// SPDX-License-Identifier: Apache-2.0
#include "core/osp/workbench.hpp"

#include <unordered_set>
#include <utility>

namespace osp {
namespace {

constexpr const char* kWorkbenchProvenance =
    "synthetic-workbench-v1: curated illustrative editing-session data, "
    "not chemistry predictions or parsed real-world records";

}  // namespace

void Workbench::add_curated(Molecule m, std::string source) {
    WorkbenchEntry e;
    e.molecule = std::move(m);
    e.source = std::move(source);
    e.structure_text = e.molecule.smiles_hint;  // display label only
    entries_.push_back(std::move(e));
}

DecodeStatus Workbench::add_from_structure(std::string_view structure,
                                           StructureFormat format,
                                           std::string source) {
    if (!codec_) return DecodeStatus::CodecUnavailable;
    DecodeStatus status = DecodeStatus::Ok;
    std::optional<Molecule> decoded = codec_(structure, format, status);
    if (!decoded || status != DecodeStatus::Ok)
        return status == DecodeStatus::Ok ? DecodeStatus::Unparsable : status;

    WorkbenchEntry e;
    e.molecule = std::move(*decoded);
    e.source = std::move(source);
    e.structure_text = std::string(structure);
    e.format = format;
    entries_.push_back(std::move(e));
    return DecodeStatus::Ok;
}

std::vector<ValidationIssue> Workbench::validate() const {
    std::vector<ValidationIssue> issues;

    std::vector<Molecule> molecules;
    molecules.reserve(entries_.size());
    for (const auto& e : entries_) molecules.push_back(e.molecule);

    // Reuse the molecule contract verbatim; its unknown-stereo reporting and
    // duplicate-id rules apply unchanged inside the workbench.
    for (const auto& i : validate_molecules(molecules)) issues.push_back(i);

    std::unordered_set<std::string> seen_entry_ids;
    for (const auto& e : entries_) {
        if (e.source.empty())
            issues.push_back({e.molecule.id,
                              "workbench entry has no source label "
                              "(provenance is never implied)"});
        if (!e.molecule.id.empty() &&
            !seen_entry_ids.insert(e.molecule.id).second)
            issues.push_back({e.molecule.id,
                              "duplicate molecule id in workbench session"});
    }
    return issues;
}

std::vector<WorkbenchEntry> make_synthetic_workbench_entries() {
    auto curated = [](std::string id, std::string name, std::string smiles,
                      StereoStatus stereo, std::vector<Atom> atoms) {
        Molecule m;
        m.id = std::move(id);
        m.name = std::move(name);
        m.smiles_hint = std::move(smiles);
        m.stereo = stereo;
        m.atoms = std::move(atoms);
        WorkbenchEntry e;
        e.molecule = std::move(m);
        e.source = "fixture:synthetic-workbench-v1";
        e.structure_text = e.molecule.smiles_hint;
        return e;
    };

    return {
        curated("wb-sm-a", "Workbench SM A", "CC(=O)O", StereoStatus::Absent,
                {{"C", 0, false, {}}, {"C", 1, false, {}},
                 {"O", 2, false, {}}, {"O", 3, false, {}}}),
        curated("wb-sm-b", "Workbench SM B (stereo specified)",
                "C[C@H](N)C(=O)O", StereoStatus::Specified,
                {{"C", 0, false, {}}, {"C", 1, true, {"@@"}}, {"N", 2, false, {}},
                 {"C", 3, false, {}}, {"O", 4, false, {}}, {"O", 5, false, {}}}),
        curated("wb-intermediate", "Workbench Intermediate", "CC(=O)OC",
                StereoStatus::Unspecified,
                {{"C", 0, false, {}}, {"C", 1, false, {}}, {"O", 2, false, {}},
                 {"C", 3, true, {}}}),
        curated("wb-target", "Workbench Target (stereo unknown)", "CC(C)OC(=O)C",
                StereoStatus::Unknown,
                {{"C", 0, false, {}}, {"C", 1, true, {}}, {"C", 2, false, {}},
                 {"O", 3, false, {}}, {"C", 4, false, {}}, {"O", 5, false, {}}}),
    };
}

std::string_view synthetic_workbench_provenance() noexcept {
    return kWorkbenchProvenance;
}

}  // namespace osp
