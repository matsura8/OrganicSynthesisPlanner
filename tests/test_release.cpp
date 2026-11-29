// Organic Synthesis Planner - release metadata checks (OSP-RELEASE-01).
// SPDX-License-Identifier: Apache-2.0
//
// Static, deterministic checks over version, build config, license
// inventory, install layout, acceptance checklist and the static
// assessment. No filesystem, network, GPU or model access: the whole file
// runs offline.
#include "core/osp/release.hpp"

#include <cstddef>
#include <string>
#include <vector>

#include "core/osp/scheduler.hpp"
#include "core/rdkit_adapter.hpp"
#include "test_framework.hpp"

namespace {

using namespace osp;

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool looks_like_dotted_triplet(const std::string& v) {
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
        if (!is_digit(c)) return false;
        ++run;
    }
    return dots == 2 && run > 0;
}

// 1. Version string matches the compiled triplet and keeps its shape.
TEST_CASE(release_version_matches_triplet) {
    const std::string v = osp_version_string();
    CHECK(looks_like_dotted_triplet(v));
    CHECK(!std::string(release_provenance()).empty());
    // Rebuilt from parts: same string, deterministic.
    const std::string rebuilt = std::to_string(release_version_major()) +
                                "." +
                                std::to_string(release_version_minor()) +
                                "." +
                                std::to_string(release_version_patch());
    CHECK_EQ(v, rebuilt);
    CHECK_EQ(osp_version_string(), v);
    // Project is at 0.1.0 (top-level CMake project() VERSION).
    CHECK(release_version_major() == 0);
    CHECK(release_version_minor() == 1);
    CHECK(release_version_patch() == 0);
}

// 2. Build config honestly reports the running binary.
TEST_CASE(release_build_config_is_honest) {
    const ReleaseBuildConfig cfg = make_release_build_config();
    CHECK(cfg.rdkit_built == rdkit_adapter_built());
    CHECK(cfg.cuda_built == cuda_support_compiled());
    CHECK(cfg.cpu_offline_supported);
    CHECK_EQ(cfg.version, osp_version_string());
    CHECK(!cfg.provenance.empty());
    const std::string text = format_release_build_config(cfg);
    CHECK(text.find(cfg.version) != std::string::npos);
    CHECK(text.find(cfg.provenance) != std::string::npos);
    CHECK(text.find("cpu-offline=supported") != std::string::npos);
    // Deterministic rendering.
    CHECK_EQ(format_release_build_config(make_release_build_config()), text);
}

// 3. The shipped inventory is valid, static and fully synthetic-safe.
TEST_CASE(release_inventory_is_valid) {
    const auto entries = make_release_inventory();
    CHECK(!entries.empty());
    CHECK(validate_release_inventory(entries).empty());
    CHECK(!std::string(release_inventory_provenance()).empty());
    // Deterministic content: same call, same rows in order.
    const auto again = make_release_inventory();
    CHECK_EQ(again.size(), entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        CHECK_EQ(again[i].name, entries[i].name);
        CHECK_EQ(again[i].spdx, entries[i].spdx);
    }
    const std::string text = format_release_inventory(entries);
    CHECK(text.find("osp-source") != std::string::npos);
    CHECK(text.find("Apache-2.0") != std::string::npos);
    CHECK(text.find("synthetic-fixtures") != std::string::npos);
    CHECK(text.find(std::string(release_inventory_provenance())) !=
          std::string::npos);
}

// 4. Inventory validation catches malformed rows.
TEST_CASE(release_inventory_validation_catches_problems) {
    const auto good = make_release_inventory();

    auto dup = good;
    dup[1].name = dup[0].name;
    CHECK(!validate_release_inventory(dup).empty());

    auto empty_spdx = good;
    empty_spdx[0].spdx.clear();
    CHECK(!validate_release_inventory(empty_spdx).empty());

    auto empty_note = good;
    empty_note[0].note.clear();
    CHECK(!validate_release_inventory(empty_note).empty());

    std::vector<ReleaseInventoryEntry> missing;
    for (const auto& e : good) {
        if (e.name != "osp-source") missing.push_back(e);
    }
    CHECK(!validate_release_inventory(missing).empty());

    auto gpl_project = good;
    for (auto& e : gpl_project) {
        if (e.name == "cp2k") {
            e.status = ReleaseDepStatus::Project;
            e.spdx = "GPL-3.0-only";
        }
    }
    CHECK(!validate_release_inventory(gpl_project).empty());
}

// 5. Install layouts (core-only and GUI) are valid and deterministic.
TEST_CASE(release_install_layout_is_valid) {
    const auto core = make_install_layout(false);
    CHECK(validate_install_layout(core, false).empty());
    const auto gui = make_install_layout(true);
    CHECK(validate_install_layout(gui, true).empty());
    CHECK(!std::string(install_layout_provenance()).empty());
    // GUI adds exactly one row (osp_gui binary).
    CHECK_EQ(gui.size(), core.size() + 1);
    const std::string text = format_install_layout(core);
    CHECK(text.find("osp_cli") != std::string::npos);
    CHECK(text.find("bin/osp_cli") != std::string::npos);
    CHECK(text.find("osp_export_routes") != std::string::npos);
    CHECK(text.find("LICENSE") != std::string::npos);
    CHECK(text.find(std::string(install_layout_provenance())) !=
          std::string::npos);
    CHECK_EQ(format_install_layout(make_install_layout(false)), text);
}

// 6. Layout validation catches missing rows, GUI mismatch and bad paths.
TEST_CASE(release_install_layout_validation_catches_problems) {
    const auto core = make_install_layout(false);

    std::vector<ReleaseInstallEntry> missing;
    for (const auto& e : core) {
        if (e.component != "osp_cli") missing.push_back(e);
    }
    CHECK(!validate_install_layout(missing, false).empty());

    // GUI row with the wrong flag is an error either way.
    CHECK(!validate_install_layout(core, true).empty());
    CHECK(!validate_install_layout(make_install_layout(true), false).empty());

    auto backslash = core;
    backslash[0].path = "bin\\osp_cli";
    CHECK(!validate_install_layout(backslash, false).empty());

    auto bad_kind = core;
    bad_kind[0].kind = "firmware";
    CHECK(!validate_install_layout(bad_kind, false).empty());
}

// 7. The acceptance checklist is valid, static and complete.
TEST_CASE(release_checklist_is_valid) {
    const auto items = make_release_checklist();
    CHECK(!items.empty());
    CHECK(validate_release_checklist(items).empty());
    CHECK(!std::string(release_checklist_provenance()).empty());
    const auto again = make_release_checklist();
    CHECK_EQ(again.size(), items.size());
    for (std::size_t i = 0; i < items.size(); ++i)
        CHECK_EQ(again[i].id, items[i].id);
    const std::string text = format_release_checklist(items);
    CHECK(text.find("offline-build") != std::string::npos);
    CHECK(text.find("qt-rdkit-native") != std::string::npos);
    CHECK(text.find("required") != std::string::npos);
    CHECK(text.find("optional") != std::string::npos);
    CHECK(text.find(std::string(release_checklist_provenance())) !=
          std::string::npos);
}

// 8. Checklist validation catches malformed lists.
TEST_CASE(release_checklist_validation_catches_problems) {
    const auto good = make_release_checklist();

    auto dup = good;
    dup[1].id = dup[0].id;
    CHECK(!validate_release_checklist(dup).empty());

    auto empty_evidence = good;
    empty_evidence[0].evidence.clear();
    CHECK(!validate_release_checklist(empty_evidence).empty());

    std::vector<ReleaseCheckItem> missing;
    for (const auto& it : good) {
        if (it.id != "offline-build") missing.push_back(it);
    }
    CHECK(!validate_release_checklist(missing).empty());
}

// 9. The static assessment passes for both GUI flags and renders honestly.
TEST_CASE(release_static_assessment_passes) {
    const ReleaseStaticAssessment core = assess_release_static(false);
    CHECK(core.version_valid);
    CHECK(core.inventory_valid);
    CHECK(core.layout_valid);
    CHECK(core.checklist_valid);
    CHECK(core.all_valid);
    CHECK(!core.provenance.empty());
    const ReleaseStaticAssessment gui = assess_release_static(true);
    CHECK(gui.all_valid);
    const std::string text = format_static_assessment(core);
    CHECK(text.find("PASS") != std::string::npos);
    CHECK(text.find(osp_version_string()) != std::string::npos);
    CHECK(text.find(core.provenance) != std::string::npos);
    CHECK_EQ(format_static_assessment(assess_release_static(false)), text);
}

}  // namespace
