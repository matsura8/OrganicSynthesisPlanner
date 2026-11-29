// Organic Synthesis Planner - release metadata implementation.
// SPDX-License-Identifier: Apache-2.0
//
// Static data only: version string, build-state queries, license inventory,
// install layout, acceptance checklist and the static assessment that runs
// every validator. No filesystem, network, GPU or model access.
#include "core/osp/release.hpp"

#include <set>
#include <sstream>

#include "core/osp/scheduler.hpp"
#include "core/rdkit_adapter.hpp"

namespace osp {
namespace {

constexpr std::string_view kReleaseProvenance =
    "release-v1: static release metadata (OSP-RELEASE-01), synthetic refs only";
constexpr std::string_view kInventoryProvenance =
    "release-inventory-v1: mirrors docs/LICENSE-MANIFEST.md (OSP-RELEASE-01)";
constexpr std::string_view kLayoutProvenance =
    "install-layout-v1: cmake --install prefix tree (OSP-RELEASE-01)";
constexpr std::string_view kChecklistProvenance =
    "release-checklist-v1: static acceptance list (OSP-RELEASE-01)";

bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }

bool version_shape_valid(const std::string& v) {
    // Strict "M.m.p" with one or more ASCII digits per part.
    int dots = 0;
    int run = 0;
    if (v.empty()) return false;
    for (char c : v) {
        if (c == '.') {
            if (run == 0) return false;
            run = 0;
            ++dots;
            continue;
        }
        if (!is_ascii_digit(c)) return false;
        ++run;
    }
    return dots == 2 && run > 0;
}

}  // namespace

std::string osp_version_string() {
    std::ostringstream os;
    os << release_version_major() << '.' << release_version_minor() << '.'
       << release_version_patch();
    return os.str();
}

std::string_view release_provenance() noexcept { return kReleaseProvenance; }

ReleaseBuildConfig make_release_build_config() {
    ReleaseBuildConfig cfg;
    cfg.rdkit_built = rdkit_adapter_built();
    cfg.cuda_built = cuda_support_compiled();
    cfg.cpu_offline_supported = true;
    cfg.version = osp_version_string();
    cfg.provenance = std::string(release_provenance());
    return cfg;
}

std::string format_release_build_config(const ReleaseBuildConfig& config) {
    std::ostringstream os;
    os << "version=" << config.version << " rdkit="
       << (config.rdkit_built ? "compiled" : "not-compiled") << " cuda="
       << (config.cuda_built ? "compiled" : "not-compiled") << " cpu-offline="
       << (config.cpu_offline_supported ? "supported" : "UNSUPPORTED")
       << " [" << config.provenance << "]";
    return os.str();
}

std::vector<ReleaseInventoryEntry> make_release_inventory() {
    return {
        {"osp-source", "Apache-2.0", ReleaseDepStatus::Project,
         "Project source in this repository (LICENSE + SPDX headers)."},
        {"synthetic-fixtures", "Apache-2.0", ReleaseDepStatus::Project,
         "In-code illustrative low-risk educational fixtures (datasets, "
         "boards, XYZ, payloads); no third-party chemistry copied."},
        {"cmake", "BSD-3-Clause", ReleaseDepStatus::BuiltTool,
         "Build tool (>= 3.22), not linked or redistributed."},
        {"ninja", "Apache-2.0", ReleaseDepStatus::BuiltTool,
         "Build tool, not linked or redistributed."},
        {"cxx-toolchain", "per-toolchain (MSVC/GCC/Clang + STL)",
         ReleaseDepStatus::BuiltTool,
         "Compiler + standard library, not redistributed."},
        {"qt6-widgets", "LGPL-3.0-or-later OR commercial",
         ReleaseDepStatus::Optional,
         "GUI shell only when OSP_BUILD_GUI=ON; dynamic link; review LGPL "
         "obligations before shipping a GUI binary."},
        {"rdkit-cpp", "BSD-3-Clause", ReleaseDepStatus::Optional,
         "Structure codec only when OSP_WITH_RDKIT=ON and found; core-only "
         "build reports codec-unavailable/not-compiled."},
        {"cuda-toolkit", "NVIDIA CUDA EULA", ReleaseDepStatus::Optional,
         "Native probe only when OSP_WITH_CUDA=ON; default build links no "
         "CUDA; Toolkit never redistributed."},
        {"xtb", "per-upstream (review before installing)",
         ReleaseDepStatus::Optional,
         "External screening process via allowlisted runner; not linked; "
         "operator install with upstream parameter data."},
        {"tblite", "per-upstream (review before installing)",
         ReleaseDepStatus::Optional,
         "Library-only at this milestone: validated configs + parsed "
         "captures only, nothing linked."},
        {"cp2k", "GPL-family (review before installing)",
         ReleaseDepStatus::Optional,
         "External DFT process via allowlisted runner; never linked by the "
         "core; operator install with BASIS_SET/POTENTIAL data."},
        {"psi4", "per-upstream (review before installing)",
         ReleaseDepStatus::Optional,
         "External DFT/wavefunction reference process; never linked; "
         "operator install."},
        {"llamacpp", "MIT", ReleaseDepStatus::Planned,
         "Operator install for future live inference; private endpoint; "
         "build and tests never probe it."},
        {"ether0-q6k", "model license per release",
         ReleaseDepStatus::Planned,
         "Operator-provided weights; never committed, downloaded or probed "
         "by the build."},
        {"ord-snapshot", "CC BY-SA 4.0 (expected)",
         ReleaseDepStatus::ExternalData,
         "Pinned snapshot manifests supplied out-of-tree; repo holds only "
         "synthetic manifest-shaped fixtures."},
        {"dsstox-pubchem-cascc", "source terms; CAS CC opt-in",
         ReleaseDepStatus::ExternalData,
         "Lookup transports offline by default with test doubles; no live "
         "calls, keys or cache files committed."},
    };
}

std::string_view release_inventory_provenance() noexcept {
    return kInventoryProvenance;
}

std::vector<ReleaseInventoryIssue> validate_release_inventory(
    const std::vector<ReleaseInventoryEntry>& entries) {
    std::vector<ReleaseInventoryIssue> issues;
    std::set<std::string> seen;
    bool has_source = false;
    bool has_fixtures = false;
    for (const auto& e : entries) {
        if (e.name.empty())
            issues.push_back({"(empty)", "name", "inventory name empty"});
        else if (!seen.insert(e.name).second)
            issues.push_back(
                {e.name, "name", "duplicate inventory name"});
        if (e.spdx.empty())
            issues.push_back(
                {e.name, "spdx", "license expression empty"});
        if (e.note.empty())
            issues.push_back({e.name, "note", "release note empty"});
        const bool gplish =
            e.spdx.find("GPL") != std::string::npos ||
            e.spdx.find("AGPL") != std::string::npos;
        if (gplish &&
            (e.status == ReleaseDepStatus::Project ||
             e.status == ReleaseDepStatus::BuiltTool))
            issues.push_back({e.name, "status",
                              "GPL/AGPL row must stay Optional/Planned/"
                              "ExternalData, never linked"});
        if (e.name == "osp-source") {
            has_source = true;
            if (e.status != ReleaseDepStatus::Project)
                issues.push_back({e.name, "status",
                                  "project source must be Project"});
            if (e.spdx != "Apache-2.0")
                issues.push_back(
                    {e.name, "spdx", "project source must be Apache-2.0"});
        }
        if (e.name == "synthetic-fixtures") {
            has_fixtures = true;
            if (e.status != ReleaseDepStatus::Project)
                issues.push_back({e.name, "status",
                                  "synthetic fixtures must be Project"});
            if (e.spdx != "Apache-2.0")
                issues.push_back({e.name, "spdx",
                                  "synthetic fixtures must be Apache-2.0"});
        }
    }
    if (!has_source)
        issues.push_back(
            {"osp-source", "name", "project source row missing"});
    if (!has_fixtures)
        issues.push_back({"synthetic-fixtures", "name",
                          "synthetic fixture row missing"});
    return issues;
}

std::string format_release_inventory(
    const std::vector<ReleaseInventoryEntry>& entries) {
    std::ostringstream os;
    for (const auto& e : entries)
        os << "- " << e.name << " [" << to_string(e.status) << "] " << e.spdx
           << ": " << e.note << "\n";
    os << "provenance: " << release_inventory_provenance() << "\n";
    return os.str();
}

std::string_view install_layout_provenance() noexcept {
    return kLayoutProvenance;
}

std::vector<ReleaseInstallEntry> make_install_layout(bool with_gui) {
    std::vector<ReleaseInstallEntry> entries = {
        {"osp_cli", "bin/osp_cli", "binary"},
        {"osp_export_routes", "bin/osp_export_routes", "binary"},
        {"osp_core", "lib/osp_core", "library"},
        {"headers-osp", "include/core/osp", "header"},
        {"headers-adapter", "include/core/rdkit_adapter.hpp", "header"},
        {"doc-readme", "share/doc/OrganicSynthesisPlanner/README.md", "doc"},
        {"doc-plan", "share/doc/OrganicSynthesisPlanner/PLAN.md", "doc"},
        {"doc-license-manifest",
         "share/doc/OrganicSynthesisPlanner/LICENSE-MANIFEST.md", "doc"},
        {"doc-build", "share/doc/OrganicSynthesisPlanner/BUILD.md", "doc"},
        {"doc-release-checklist",
         "share/doc/OrganicSynthesisPlanner/RELEASE-CHECKLIST.md", "doc"},
        {"license", "share/licenses/OrganicSynthesisPlanner/LICENSE",
         "license"},
        {"notice", "share/licenses/OrganicSynthesisPlanner/NOTICE",
         "license"},
    };
    if (with_gui)
        entries.insert(entries.begin() + 2,
                       {"osp_gui", "bin/osp_gui", "binary"});
    return entries;
}

std::vector<ReleaseInstallIssue> validate_install_layout(
    const std::vector<ReleaseInstallEntry>& entries, bool with_gui) {
    std::vector<ReleaseInstallIssue> issues;
    std::set<std::string> seen;
    bool has_gui = false;
    for (const auto& e : entries) {
        if (e.component.empty())
            issues.push_back(
                {"(empty)", "component", "install component empty"});
        else if (!seen.insert(e.component).second)
            issues.push_back({e.component, "component",
                              "duplicate install component"});
        if (e.path.empty())
            issues.push_back(
                {e.component, "path", "install path empty"});
        else if (e.path.find('\\') != std::string::npos)
            issues.push_back({e.component, "path",
                              "install path must use forward slashes"});
        if (e.kind != "binary" && e.kind != "library" &&
            e.kind != "header" && e.kind != "doc" && e.kind != "license")
            issues.push_back({e.component, "kind",
                              "unknown install kind (binary|library|header|"
                              "doc|license)"});
        if (e.component == "osp_gui") has_gui = true;
    }
    const char* required[] = {
        "osp_cli",           "osp_export_routes", "osp_core",
        "headers-osp",       "headers-adapter",   "doc-readme",
        "doc-plan",          "doc-license-manifest", "doc-build",
        "doc-release-checklist", "license",       "notice",
    };
    for (const char* want : required) {
        if (seen.count(want) == 0)
            issues.push_back(
                {want, "component", "required install row missing"});
    }
    if (with_gui && !has_gui)
        issues.push_back({"osp_gui", "component",
                          "GUI row missing but with_gui=true"});
    if (!with_gui && has_gui)
        issues.push_back({"osp_gui", "component",
                          "GUI row present but with_gui=false"});
    return issues;
}

std::string format_install_layout(
    const std::vector<ReleaseInstallEntry>& entries) {
    std::ostringstream os;
    for (const auto& e : entries)
        os << "- " << e.component << " [" << e.kind << "] " << e.path
           << "\n";
    os << "provenance: " << install_layout_provenance() << "\n";
    os << "note: Windows adds the usual .exe suffix at install time.\n";
    return os.str();
}

std::vector<ReleaseCheckItem> make_release_checklist() {
    return {
        {"offline-build", "Core-only offline build (C++20 + CMake, no net)",
         true, "cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake "
               "--build build (Linux/macOS shell; Windows CMD + vcvars64 + "
               "Ninja)."},
        {"ctest-core", "Offline CTest suite passes (no Qt/RDKit/CUDA)", true,
         "ctest --test-dir build --output-on-failure."},
        {"example-cli", "Example CLI workflows over synthetic fixtures", true,
         "osp_cli default/energy/safer/list-targets + --search-routes "
         "(mol-target approved) + --list-workbench + --decode/--roundtrip "
         "smiles CCO.CC."},
        {"export-repro", "Route export reproducibility (byte-identical)", true,
         "Two osp_export_routes runs compared (cmp/fc /b); default v1 + "
         "--accounting --target mol-target."},
        {"workbench-offline", "Workbench offline (fixture allowlist)", true,
         "CLI --decode/--roundtrip + test_roundtrip fixture cases; RDKit "
         "gap reports codec-unavailable/not-compiled."},
        {"install-local", "Local install tree (cmake --install)", true,
         "cmake --install build --prefix <local-prefix> (outside Git); "
         "layout matches make_install_layout()."},
        {"package-local", "Local packaging (CPack TGZ/ZIP, outside Git)", true,
         "cpack -G TGZ / cpack -G ZIP in build dir; artifacts outside Git; "
         "no upload or publication."},
        {"license-notices", "LICENSE/NOTICE/SPDX + manifest inventory", true,
         "LICENSE + NOTICE installed; every source file carries SPDX; "
         "docs/LICENSE-MANIFEST.md covers OSP-RELEASE-01."},
        {"docs-build", "Reproducible build docs (BUILD.md)", true,
         "docs/BUILD.md gives pinned offline + native Qt/RDKit/CUDA/engine "
         "steps for Linux/Windows/macOS."},
        {"qt-rdkit-native", "Real Qt/RDKit on Windows (isolated SDK)", true,
         "Windows CMD: OSP_BUILD_GUI=ON OSP_WITH_RDKIT=ON with "
         "C:/osp/osp-deps/sdk/Library; ctest incl. native SMILES; "
         "offscreen osp_gui smoke."},
        {"linux-strata", "Linux (Linux host) build + ctest", true,
         "Linux host shell: offline build + ctest + CLI/export receipts; file "
         "receipt outside Git."},
        {"windows-apache", "Windows (Windows MSVC) build + ctest", true,
         "Windows CMD: vcvars64 + Ninja Release build + ctest + CLI/export "
         "receipts; file receipt outside Git."},
        {"macos-build", "macOS build + ctest (best-effort)", false,
         "macOS shell: offline build + ctest; documented but untested here "
         "(no host claimed)."},
        {"cuda-fallback", "CUDA CPU fallback offline (NotProbed)", true,
         "Default OSP_WITH_CUDA=OFF: --compute-capabilities/dispatch show "
         "not-compiled + cpu fallback; suite passes."},
        {"cuda-native", "Native CUDA Toolkit + GPU (optional)", false,
         "Toolkit + nvidia-smi + -DOSP_WITH_CUDA=ON build + ctest + CLI; "
         "NotInstalled/ProbeFailed with CPU fallback is an honest pass."},
        {"engines-offline", "External adapters offline (no spawns)", true,
         "test_external_compute + compute dispatch over synthetic runners; "
         "no engine binary spawned."},
        {"engines-live", "Live engine runs (manual, out-of-tree)", false,
         "Allowlisted xtb/cp2k/psi4 single-points under osp-scratch with "
         "version/convergence/wall-time receipt outside Git."},
        {"model-offline", "Private inference offline (no live calls)", true,
         "--inference-demo/eval/export/readiness over test doubles; "
         "10/10 eval; endpoint never probed."},
        {"model-live", "Live llama.cpp/ether0 (operator, opt-in)", false,
         "Operator starts pinned ether0 Q6_K server, health-probes it, "
         "then runs reviewed live queries; ready-to-connect until then."},
        {"no-publication", "No publication, no secrets in Git", true,
         "No repo publication step; no credentials/cache/weights/exports/"
         "receipts committed; .gitignore covers packaging."},
        {"hardware-honesty", "Hardware claims only with evidence", true,
         "GPU/model/engine presence claimed only from nvidia-smi/version/"
         "health receipts filed outside Git."},
    };
}

std::string_view release_checklist_provenance() noexcept {
    return kChecklistProvenance;
}

std::vector<ReleaseCheckIssue> validate_release_checklist(
    const std::vector<ReleaseCheckItem>& items) {
    std::vector<ReleaseCheckIssue> issues;
    std::set<std::string> seen;
    for (const auto& it : items) {
        if (it.id.empty())
            issues.push_back({"(empty)", "id", "checklist id empty"});
        else if (!seen.insert(it.id).second)
            issues.push_back(
                {it.id, "id", "duplicate checklist id"});
        if (it.name.empty())
            issues.push_back({it.id, "name", "checklist name empty"});
        if (it.evidence.empty())
            issues.push_back(
                {it.id, "evidence", "checklist evidence empty"});
    }
    const char* required[] = {
        "offline-build", "ctest-core",   "example-cli", "export-repro",
        "install-local", "package-local", "license-notices",
        "no-publication",
    };
    for (const char* want : required) {
        if (seen.count(want) == 0)
            issues.push_back(
                {want, "id", "required checklist row missing"});
    }
    return issues;
}

std::string format_release_checklist(
    const std::vector<ReleaseCheckItem>& items) {
    std::ostringstream os;
    for (const auto& it : items)
        os << "- [" << (it.required ? "required" : "optional") << "] "
           << it.id << ": " << it.name << " (evidence: " << it.evidence
           << ")\n";
    os << "provenance: " << release_checklist_provenance() << "\n";
    return os.str();
}

ReleaseStaticAssessment assess_release_static(bool with_gui) {
    ReleaseStaticAssessment a;
    a.provenance = std::string(release_provenance());
    a.version_valid = version_shape_valid(osp_version_string());
    a.inventory_valid =
        validate_release_inventory(make_release_inventory()).empty();
    a.layout_valid =
        validate_install_layout(make_install_layout(with_gui), with_gui)
            .empty();
    a.checklist_valid =
        validate_release_checklist(make_release_checklist()).empty();
    a.all_valid = a.version_valid && a.inventory_valid && a.layout_valid &&
                  a.checklist_valid;
    return a;
}

std::string format_static_assessment(
    const ReleaseStaticAssessment& assessment) {
    std::ostringstream os;
    os << "release static assessment: "
       << (assessment.all_valid ? "PASS" : "FAIL") << "\n";
    os << "  version:   " << (assessment.version_valid ? "ok" : "FAIL")
       << " (" << osp_version_string() << ")\n";
    os << "  inventory: " << (assessment.inventory_valid ? "ok" : "FAIL")
       << "\n";
    os << "  layout:    " << (assessment.layout_valid ? "ok" : "FAIL")
       << "\n";
    os << "  checklist: " << (assessment.checklist_valid ? "ok" : "FAIL")
       << "\n";
    os << "provenance: " << assessment.provenance << "\n";
    os << "note: static code-side checks only; supervisor build/test/"
          "package runs are evidenced separately.\n";
    return os.str();
}

}  // namespace osp
