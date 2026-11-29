// Organic Synthesis Planner - release metadata for install/packaging,
// license inventory and acceptance checks (OSP-RELEASE-01).
// SPDX-License-Identifier: Apache-2.0
//
// Static, deterministic, CPU-only and fully offline. This module reports
// code-side release facts only: project version, optional-component build
// state, open-source license inventory, expected install layout and the
// acceptance checklist. It never probes the filesystem, the network, a GPU
// or a live model endpoint; supervisor build/test/package runs stay outside
// the model and are recorded in docs/RELEASE-CHECKLIST.md with honest
// evidence. All dataset and example references are synthetic low-risk
// educational fixtures (Apache-2.0); no third-party chemistry, prices,
// energetics or literature are copied.
#pragma once

#include <string>
#include <string_view>
#include <vector>

// Project version comes from the top-level CMake project() VERSION via
// compile definitions (see src/core/CMakeLists.txt). Fallbacks keep
// standalone analysis honest when the macros are absent.
#ifndef OSP_PROJECT_VERSION_MAJOR
#define OSP_PROJECT_VERSION_MAJOR 0
#endif
#ifndef OSP_PROJECT_VERSION_MINOR
#define OSP_PROJECT_VERSION_MINOR 1
#endif
#ifndef OSP_PROJECT_VERSION_PATCH
#define OSP_PROJECT_VERSION_PATCH 0
#endif

namespace osp {

// ---------- project version ----------

[[nodiscard]] constexpr int release_version_major() noexcept {
    return OSP_PROJECT_VERSION_MAJOR;
}
[[nodiscard]] constexpr int release_version_minor() noexcept {
    return OSP_PROJECT_VERSION_MINOR;
}
[[nodiscard]] constexpr int release_version_patch() noexcept {
    return OSP_PROJECT_VERSION_PATCH;
}

// Dotted version string, e.g. "0.1.0". Deterministic.
[[nodiscard]] std::string osp_version_string();

// Provenance label for the release module itself.
[[nodiscard]] std::string_view release_provenance() noexcept;

// ---------- build configuration ----------

// What this binary was compiled with. The CPU-only offline build is always
// supported; RDKit/CUDA report the compiled state honestly (never assumed).
struct ReleaseBuildConfig {
    bool rdkit_built{false};
    bool cuda_built{false};
    bool cpu_offline_supported{true};
    std::string version;
    std::string provenance;
};

// Queries rdkit_adapter_built() and cuda_support_compiled() so the report
// always matches the running binary. Deterministic, offline, no probing.
[[nodiscard]] ReleaseBuildConfig make_release_build_config();

// Human-readable one-block rendering for the CLI receipt.
[[nodiscard]] std::string format_release_build_config(
    const ReleaseBuildConfig& config);

// ---------- license and dependency/data inventory ----------

// Release status of one inventory row. Only Project rows are compiled from
// this repository; tools are never linked or redistributed; optional and
// planned rows stay operator installs; external data stays out-of-tree.
enum class ReleaseDepStatus : unsigned char {
    Project,       // built from this repository (Apache-2.0)
    BuiltTool,     // toolchain used to build, not linked/redistributed
    Optional,      // configure-time opt-in, operator install, never required
    Planned,       // future/operator prerequisite, not linked yet
    ExternalData,  // out-of-tree data, never committed or redistributed
};

[[nodiscard]] constexpr std::string_view to_string(
    ReleaseDepStatus s) noexcept {
    switch (s) {
        case ReleaseDepStatus::Project: return "project";
        case ReleaseDepStatus::BuiltTool: return "built-tool";
        case ReleaseDepStatus::Optional: return "optional";
        case ReleaseDepStatus::Planned: return "planned";
        case ReleaseDepStatus::ExternalData: return "external-data";
    }
    return "invalid";
}

struct ReleaseInventoryEntry {
    std::string name;    // stable key, e.g. "rdkit-cpp"
    std::string spdx;    // license expression or terms label, non-empty
    ReleaseDepStatus status{ReleaseDepStatus::Optional};
    std::string note;    // release-relevant note, non-empty
};

// Static release inventory (deterministic order). Mirrors
// docs/LICENSE-MANIFEST.md: project source + synthetic fixtures are
// Apache-2.0; Qt/RDKit/CUDA/engines/model/snapshot entries are optional,
// planned or external-data and are never redistributed from this repo.
[[nodiscard]] std::vector<ReleaseInventoryEntry> make_release_inventory();
[[nodiscard]] std::string_view release_inventory_provenance() noexcept;

struct ReleaseInventoryIssue {
    std::string name;
    std::string field;
    std::string message;
};

// Inventory validation (pure, offline):
//   * names unique/non-empty; spdx/note non-empty;
//   * project source row present with Apache-2.0;
//   * synthetic fixture row present with Apache-2.0;
//   * no GPL/AGPL row marked Project or BuiltTool (CP2K stays Optional
//     external-process, never linked).
// Empty result == valid.
[[nodiscard]] std::vector<ReleaseInventoryIssue> validate_release_inventory(
    const std::vector<ReleaseInventoryEntry>& entries);

// Human-readable rendering for the CLI receipt.
[[nodiscard]] std::string format_release_inventory(
    const std::vector<ReleaseInventoryEntry>& entries);

// ---------- install layout ----------

// One expected installed artifact. Paths use portable forward slashes
// relative to the install prefix (CMAKE_INSTALL_* layout); Windows adds
// the usual .exe suffix at install time.
struct ReleaseInstallEntry {
    std::string component;  // stable key, e.g. "osp_cli"
    std::string path;       // prefix-relative path, non-empty
    std::string kind;       // "binary" | "library" | "header" | "doc" | "license"
};

[[nodiscard]] std::string_view install_layout_provenance() noexcept;

// Expected install tree for `cmake --install`. `with_gui` adds the optional
// osp_gui binary row; every other row is always present. Deterministic
// order, offline, no filesystem access.
[[nodiscard]] std::vector<ReleaseInstallEntry> make_install_layout(
    bool with_gui);

struct ReleaseInstallIssue {
    std::string component;
    std::string field;
    std::string message;
};

// Layout validation (pure, offline):
//   * components unique/non-empty; paths non-empty; kinds in vocabulary;
//   * osp_cli, osp_export_routes, osp_core, headers, README, PLAN,
//     LICENSE-MANIFEST, BUILD, RELEASE-CHECKLIST, LICENSE and NOTICE rows
//     always present; osp_gui present iff with_gui.
// Empty result == valid.
[[nodiscard]] std::vector<ReleaseInstallIssue> validate_install_layout(
    const std::vector<ReleaseInstallEntry>& entries, bool with_gui);

// Human-readable rendering for the CLI receipt.
[[nodiscard]] std::string format_install_layout(
    const std::vector<ReleaseInstallEntry>& entries);

// ---------- acceptance checklist ----------

struct ReleaseCheckItem {
    std::string id;        // stable key, e.g. "offline-build"
    std::string name;      // short acceptance statement, non-empty
    bool required{true};   // false == best-effort/optional with honest gap
    std::string evidence;  // how to evidence it (command or receipt), non-empty
};

// Static acceptance checklist (deterministic order). Required rows gate the
// release; optional rows (macOS build, native CUDA, live engines, live
// model) record honest gaps and never block on missing hardware. The list
// itself is static: supervisor runs evidence each row separately in
// docs/RELEASE-CHECKLIST.md.
[[nodiscard]] std::vector<ReleaseCheckItem> make_release_checklist();
[[nodiscard]] std::string_view release_checklist_provenance() noexcept;

struct ReleaseCheckIssue {
    std::string id;
    std::string field;
    std::string message;
};

// Checklist validation (pure, offline): ids unique/non-empty, names and
// evidence non-empty, required core rows present (offline-build, ctest-core,
// example-cli, export-repro, install-local, package-local, license-notices,
// no-publication). Empty result == valid.
[[nodiscard]] std::vector<ReleaseCheckIssue> validate_release_checklist(
    const std::vector<ReleaseCheckItem>& items);

// Human-readable rendering for the CLI receipt.
[[nodiscard]] std::string format_release_checklist(
    const std::vector<ReleaseCheckItem>& items);

// ---------- static assessment (no probing) ----------

struct ReleaseStaticAssessment {
    bool version_valid{false};
    bool inventory_valid{false};
    bool layout_valid{false};
    bool checklist_valid{false};
    bool all_valid{false};
    std::string provenance;
};

// Runs every static validator above (inventory, install layout for the
// given GUI flag, checklist, version shape). Never touches the filesystem,
// network, GPU or model endpoint: supervisor build/test/package runs are
// evidenced separately. Deterministic.
[[nodiscard]] ReleaseStaticAssessment assess_release_static(bool with_gui);

// Human-readable rendering for the CLI receipt.
[[nodiscard]] std::string format_static_assessment(
    const ReleaseStaticAssessment& assessment);

}  // namespace osp
