// Organic Synthesis Planner - pinned ORD snapshot manifest reader tests
// (metadata only). All fixtures are synthetic records shaped like the
// operator-observed manifest fields; no real ORD data is used or needed.
// SPDX-License-Identifier: Apache-2.0
#include <sstream>
#include <string>

#include "core/osp/ord_snapshot.hpp"
#include "test_framework.hpp"

using namespace osp;

namespace {

std::string hex64(char c) { return std::string(64, c); }

// Minimal valid SNAPSHOT.json document with caller-supplied files array.
std::string snapshot_doc(const std::string& files_json,
                         const std::string& license = "CC BY-SA 4.0") {
    std::ostringstream os;
    os << "{\"repository\":\"syn-test-mirror\","
       << "\"hugging_face_revision\":\"syn-hf-1\","
       << "\"github_revision\":\"syn-gh-1\",\"license\":\"" << license
       << "\",\"files\":" << files_json << "}";
    return os.str();
}

std::string snapshot_entry(const std::string& path, const std::string& bytes,
                           const std::string& sha, const std::string& lfs) {
    std::ostringstream os;
    os << "{\"path\":\"" << path << "\",\"bytes\":" << bytes << ",\"sha256\":"
       << sha << ",\"remote_lfs_sha256\":" << lfs << "}";
    return os.str();
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// Minimal valid DATASETS.jsonl row (keys alphabetical, as observed).
std::string dataset_row(const std::string& id, const std::string& path,
                        const std::string& bytes = "10",
                        const std::string& records = "1") {
    std::ostringstream os;
    os << "{\"bytes\":" << bytes << ",\"dataset_id\":\"" << id
       << "\",\"description\":\"synthetic test row\",\"name\":\"synthetic "
          "test\",\"path\":\""
       << path << "\",\"records\":" << records << ",\"remote_lfs_sha256\":"
       << quoted(hex64('1')) << ",\"sha256\":" << quoted(hex64('2'))
       << ",\"source\":\"synthetic-fixture\"}";
    return os.str();
}

bool has_issue(const std::vector<OrdManifestIssue>& issues,
               const std::string& field_sub, const std::string& msg_sub = "",
               std::int64_t line = -1) {
    for (const auto& i : issues) {
        if (i.field.find(field_sub) == std::string::npos) continue;
        if (!msg_sub.empty() && i.message.find(msg_sub) == std::string::npos)
            continue;
        if (line >= 0 && i.line != line) continue;
        return true;
    }
    return false;
}

}  // namespace

// ---------- happy paths: synthetic fixtures parse cleanly ----------

TEST_CASE(ord_snapshot_fixture_json_parses_cleanly) {
    const auto res =
        parse_ord_snapshot_json(make_synthetic_snapshot_json(), "SNAPSHOT.json");
    CHECK(res.ok());
    CHECK(res.issues.empty());
    CHECK(res.manifest.repository == "synthetic-ord-mirror");
    CHECK(res.manifest.hugging_face_revision == "synthetic-hf-revision-001");
    CHECK(res.manifest.github_revision == "synthetic-github-revision-001");
    CHECK(res.manifest.license == "CC BY-SA 4.0");
    CHECK(res.manifest.files.size() == 3u);
    // Explicit JSON nulls stay unknown; stated checksums are kept verbatim.
    CHECK(!res.manifest.files[0].remote_lfs_sha256.has_value());
    CHECK(res.manifest.files[1].remote_lfs_sha256.has_value());
    CHECK(*res.manifest.files[1].remote_lfs_sha256 == hex64('c'));
    CHECK(!res.manifest.files[2].remote_lfs_sha256.has_value());
    CHECK(res.manifest.provenance.find("SNAPSHOT.json") != std::string::npos);
    CHECK(res.manifest.provenance.find("no reaction records") !=
          std::string::npos);
}

TEST_CASE(ord_datasets_fixture_jsonl_parses_cleanly) {
    const auto res = parse_ord_datasets_jsonl(make_synthetic_datasets_jsonl(),
                                              "DATASETS.jsonl");
    CHECK(res.ok());
    CHECK(res.catalog.rows.size() == 2u);
    CHECK(res.catalog.rows[0].dataset_id == "syn-demo-001");
    CHECK(res.catalog.rows[0].bytes == 2048);
    CHECK(res.catalog.rows[0].records == 3);
    CHECK(res.catalog.rows[0].source_line == 1);
    // Empty description is allowed (still a JSON string).
    CHECK(res.catalog.rows[1].description.empty());
    CHECK(res.catalog.rows[1].source_line == 2);
    CHECK(res.catalog.provenance.find("DATASETS.jsonl") != std::string::npos);
}

TEST_CASE(ord_struct_fixtures_match_json_fixtures) {
    const auto snap = parse_ord_snapshot_json(make_synthetic_snapshot_json(),
                                              "SNAPSHOT.json");
    CHECK(snap.ok());
    // Digests exclude provenance labels, so struct and parsed fixtures must
    // agree exactly when they describe the same data.
    CHECK(ord_snapshot_digest(snap.manifest) ==
          ord_snapshot_digest(make_synthetic_ord_snapshot()));
    const auto data =
        parse_ord_datasets_jsonl(make_synthetic_datasets_jsonl(), "DATASETS.jsonl");
    CHECK(data.ok());
    CHECK(ord_datasets_digest(data.catalog) ==
          ord_datasets_digest(make_synthetic_ord_datasets()));
    CHECK(validate_ord_snapshot(make_synthetic_ord_snapshot(), "fixture").empty());
    CHECK(validate_ord_datasets(make_synthetic_ord_datasets(), "fixture").empty());
}

// ---------- determinism ----------

TEST_CASE(ord_parsing_is_deterministic) {
    const std::string snap_json = make_synthetic_snapshot_json();
    const auto a = parse_ord_snapshot_json(snap_json, "label-a");
    const auto b = parse_ord_snapshot_json(snap_json, "label-b");
    CHECK(a.ok() && b.ok());
    // Same bytes ==> same digest whatever label named them.
    CHECK(ord_snapshot_digest(a.manifest) == ord_snapshot_digest(b.manifest));
    const std::string data_json = make_synthetic_datasets_jsonl();
    const auto c = parse_ord_datasets_jsonl(data_json, "label-a");
    const auto d = parse_ord_datasets_jsonl(data_json, "label-b");
    CHECK(c.ok() && d.ok());
    CHECK(ord_datasets_digest(c.catalog) == ord_datasets_digest(d.catalog));
}

TEST_CASE(ord_digest_changes_when_data_changes) {
    const auto snap = make_synthetic_ord_snapshot();
    const std::string base = ord_snapshot_digest(snap);
    auto mutated = snap;
    mutated.files[1].bytes += 1;
    CHECK(ord_snapshot_digest(mutated) != base);
    mutated = snap;
    mutated.files[0].remote_lfs_sha256 = hex64('f');  // null -> stated
    CHECK(ord_snapshot_digest(mutated) != base);
    mutated = snap;
    mutated.license = "MIT";
    CHECK(ord_snapshot_digest(mutated) != base);

    const auto data = make_synthetic_ord_datasets();
    const std::string dbase = ord_datasets_digest(data);
    auto dm = data;
    dm.rows[0].description += "x";
    CHECK(ord_datasets_digest(dm) != dbase);
    dm = data;
    dm.rows[1].records += 1;
    CHECK(ord_datasets_digest(dm) != dbase);
}

// ---------- SNAPSHOT.json malformed inputs ----------

TEST_CASE(ord_snapshot_missing_key_is_one_explicit_issue) {
    const std::string text =
        "{\"repository\":\"r\",\"hugging_face_revision\":\"h\","
        "\"license\":\"CC BY-SA 4.0\",\"files\":[]}";  // no github_revision
    const auto res = parse_ord_snapshot_json(text, "SNAPSHOT.json");
    CHECK(!res.ok());
    CHECK(res.issues.size() == 1u);  // no semantic re-report of the same gap
    CHECK(res.issues[0].field == "github_revision");
    CHECK(res.issues[0].message.find("missing") != std::string::npos);
}

TEST_CASE(ord_snapshot_wrong_type_is_explicit) {
    const std::string entry =
        snapshot_entry("p.json", quoted("2048"), quoted(hex64('a')), "null");
    const auto res =
        parse_ord_snapshot_json(snapshot_doc("[" + entry + "]"), "SNAPSHOT.json");
    CHECK(!res.ok());
    CHECK(res.issues.size() == 1u);
    CHECK(res.issues[0].field == "files[0].bytes");
    CHECK(res.issues[0].message.find("integer") != std::string::npos);
}

TEST_CASE(ord_snapshot_bad_sha_is_explicit) {
    const std::string entry =
        snapshot_entry("p.json", "5", quoted("xyz"), "null");
    const auto res =
        parse_ord_snapshot_json(snapshot_doc("[" + entry + "]"), "SNAPSHOT.json");
    CHECK(!res.ok());
    CHECK(has_issue(res.issues, "files[0].sha256", "64 hex"));
}

TEST_CASE(ord_snapshot_license_lock_is_enforced) {
    const auto res = parse_ord_snapshot_json(snapshot_doc("[]", "MIT"),
                                             "SNAPSHOT.json");
    CHECK(!res.ok());
    CHECK(has_issue(res.issues, "license", "CC BY-SA 4.0"));
    const auto empty = parse_ord_snapshot_json(snapshot_doc("[]", ""),
                                               "SNAPSHOT.json");
    CHECK(!empty.ok());
    CHECK(has_issue(empty.issues, "license", "non-empty"));
}

TEST_CASE(ord_snapshot_duplicate_path_is_rejected) {
    const std::string entry =
        snapshot_entry("dup.json", "5", quoted(hex64('a')), "null");
    const auto res = parse_ord_snapshot_json(
        snapshot_doc("[" + entry + "," + entry + "]"), "SNAPSHOT.json");
    CHECK(!res.ok());
    CHECK(has_issue(res.issues, "files[1].path", "duplicate"));
}

TEST_CASE(ord_snapshot_malformed_json_and_roots_are_explicit) {
    const auto truncated = parse_ord_snapshot_json("{", "SNAPSHOT.json");
    CHECK(!truncated.ok());
    CHECK(has_issue(truncated.issues, "", "invalid JSON"));

    const auto trailing = parse_ord_snapshot_json(
        snapshot_doc("[]") + " garbage", "SNAPSHOT.json");
    CHECK(!trailing.ok());
    CHECK(has_issue(trailing.issues, "", "trailing characters"));

    const auto array_root = parse_ord_snapshot_json("[1,2]", "SNAPSHOT.json");
    CHECK(!array_root.ok());
    CHECK(has_issue(array_root.issues, "", "must be a JSON object"));
}

TEST_CASE(ord_snapshot_reports_excessive_json_nesting) {
    const auto input = std::string(128, '[') + "0" + std::string(128, ']');
    const auto result = parse_ord_snapshot_json(input, "SNAPSHOT.json");
    CHECK(!result.ok());
    CHECK(has_issue(result.issues, "", "JSON nesting limit exceeded"));
}

TEST_CASE(ord_snapshot_non_object_entry_is_one_explicit_issue) {
    const std::string entry =
        snapshot_entry("ok.json", "5", quoted(hex64('a')), "null");
    const auto res = parse_ord_snapshot_json(
        snapshot_doc("[" + entry + ",42]"), "SNAPSHOT.json");
    CHECK(!res.ok());
    // The placeholder keeps files[1] aligned but its empties must not echo.
    CHECK(res.issues.size() == 1u);
    CHECK(res.issues[0].field == "files[1]");
    CHECK(res.issues[0].message.find("JSON object") != std::string::npos);
}

// ---------- DATASETS.jsonl malformed inputs ----------

TEST_CASE(ord_datasets_bad_line_reports_line_and_keeps_valid_rows) {
    const std::string text = dataset_row("syn-a", "a.json") + "\n{oops\n" +
                             dataset_row("syn-b", "b.json") + "\n";
    const auto res = parse_ord_datasets_jsonl(text, "DATASETS.jsonl");
    CHECK(!res.ok());
    CHECK(has_issue(res.issues, "datasets[line2]", "invalid JSON", 2));
    CHECK(res.catalog.rows.size() == 2u);  // lines 1 and 3 survive
    CHECK(res.catalog.rows[0].source_line == 1);
    CHECK(res.catalog.rows[1].source_line == 3);
}

TEST_CASE(ord_datasets_missing_field_is_one_explicit_issue) {
    // Row without "sha256" but with a known id: extraction and validation
    // must name the same field so the gap reports exactly once.
    std::ostringstream os;
    os << "{\"bytes\":10,\"dataset_id\":\"syn-x\",\"description\":\"d\","
       << "\"name\":\"n\",\"path\":\"p.json\",\"records\":1,"
       << "\"remote_lfs_sha256\":" << quoted(hex64('1'))
       << ",\"source\":\"s\"}";
    const auto res = parse_ord_datasets_jsonl(os.str(), "DATASETS.jsonl");
    CHECK(!res.ok());
    CHECK(res.issues.size() == 1u);
    CHECK(res.issues[0].field == "datasets[syn-x].sha256");
    CHECK(res.issues[0].line == 1);
    CHECK(res.issues[0].message.find("missing") != std::string::npos);
}

TEST_CASE(ord_datasets_negative_and_float_numbers_are_rejected) {
    const std::string text = dataset_row("syn-neg", "a.json", "-5") + "\n" +
                             dataset_row("syn-flt", "b.json", "10", "2.5") +
                             "\n";
    const auto res = parse_ord_datasets_jsonl(text, "DATASETS.jsonl");
    CHECK(!res.ok());
    CHECK(has_issue(res.issues, "datasets[syn-neg].bytes", ">= 0", 1));
    CHECK(has_issue(res.issues, "datasets[syn-flt].records", "integer", 2));
}

TEST_CASE(ord_datasets_duplicate_ids_and_paths_are_rejected) {
    const std::string dup_id = dataset_row("syn-dup", "a.json") + "\n" +
                               dataset_row("syn-dup", "b.json") + "\n";
    const auto res_id = parse_ord_datasets_jsonl(dup_id, "DATASETS.jsonl");
    CHECK(!res_id.ok());
    CHECK(has_issue(res_id.issues, "datasets[syn-dup].dataset_id",
                    "duplicate", 2));

    const std::string dup_path = dataset_row("syn-1", "same.json") + "\n" +
                                 dataset_row("syn-2", "same.json") + "\n";
    const auto res_path = parse_ord_datasets_jsonl(dup_path, "DATASETS.jsonl");
    CHECK(!res_path.ok());
    CHECK(has_issue(res_path.issues, "datasets[syn-2].path", "duplicate", 2));
}

TEST_CASE(ord_datasets_blank_lines_are_skipped) {
    const std::string text = "\n" + dataset_row("syn-a", "a.json") + "\n\n" +
                             dataset_row("syn-b", "b.json") + "\n";
    const auto res = parse_ord_datasets_jsonl(text, "DATASETS.jsonl");
    CHECK(res.ok());
    CHECK(res.catalog.rows.size() == 2u);
    CHECK(res.catalog.rows[0].source_line == 2);
    CHECK(res.catalog.rows[1].source_line == 4);
}

TEST_CASE(ord_datasets_non_object_line_is_explicit) {
    const std::string text =
        dataset_row("syn-a", "a.json") + "\n[1,2]\n";
    const auto res = parse_ord_datasets_jsonl(text, "DATASETS.jsonl");
    CHECK(!res.ok());
    CHECK(has_issue(res.issues, "datasets[line2]", "JSON object", 2));
    CHECK(res.catalog.rows.size() == 1u);
}

// ---------- cross-manifest consistency ----------

TEST_CASE(ord_crosscheck_clean_for_matching_fixtures) {
    const auto snap = parse_ord_snapshot_json(make_synthetic_snapshot_json(),
                                              "SNAPSHOT.json");
    const auto data =
        parse_ord_datasets_jsonl(make_synthetic_datasets_jsonl(), "DATASETS.jsonl");
    CHECK(snap.ok() && data.ok());
    CHECK(crosscheck_ord_manifests(snap.manifest, data.catalog).empty());
}

TEST_CASE(ord_crosscheck_reports_missing_path_and_mismatches) {
    const auto snap = make_synthetic_ord_snapshot();
    auto data = make_synthetic_ord_datasets();

    auto missing = data;
    missing.rows[0].path = "datasets/synthetic-demo/not-pinned.json";
    const auto miss_issues = crosscheck_ord_manifests(snap, missing);
    CHECK(miss_issues.size() == 1u);
    CHECK(miss_issues[0].file == "crosscheck");
    CHECK(miss_issues[0].message.find("not listed") != std::string::npos);

    auto bad_bytes = data;
    bad_bytes.rows[1].bytes += 1;
    CHECK(has_issue(crosscheck_ord_manifests(snap, bad_bytes),
                    "datasets[syn-demo-002].bytes", "!="));

    auto bad_sha = data;
    bad_sha.rows[0].sha256 = hex64('f');
    CHECK(has_issue(crosscheck_ord_manifests(snap, bad_sha),
                    "datasets[syn-demo-001].sha256", "differs"));
}

TEST_CASE(ord_crosscheck_null_lfs_skips_but_stated_must_match) {
    const auto snap = make_synthetic_ord_snapshot();
    // Row syn-demo-002 maps to a snapshot entry with null LFS: any stated
    // row value passes without an LFS issue.
    auto data = make_synthetic_ord_datasets();
    data.rows[1].remote_lfs_sha256 = hex64('f');
    CHECK(crosscheck_ord_manifests(snap, data).empty());
    // Row syn-demo-001 maps to a stated LFS value: a mismatch reports.
    data = make_synthetic_ord_datasets();
    data.rows[0].remote_lfs_sha256 = hex64('f');
    CHECK(has_issue(crosscheck_ord_manifests(snap, data),
                    "datasets[syn-demo-001].remote_lfs_sha256", "differs"));
}

// ---------- provenance and file loaders ----------

TEST_CASE(ord_fixture_provenance_declares_synthetic) {
    CHECK(std::string(ord_snapshot_fixture_provenance()).find("SYNTHETIC") !=
          std::string::npos);
    CHECK(make_synthetic_ord_snapshot().repository.find("synthetic") !=
          std::string::npos);
    const auto snap = parse_ord_snapshot_json(make_synthetic_snapshot_json(),
                                              "SNAPSHOT.json");
    CHECK(snap.manifest.provenance.find("synthetic-hf-revision-001") !=
          std::string::npos);
    CHECK(snap.manifest.provenance.find("no reaction records") !=
          std::string::npos);
}

TEST_CASE(ord_loaders_report_missing_files_explicitly) {
    // Nonexistent paths only: no fixture files are read or created.
    const auto snap =
        load_ord_snapshot_file("ord-manifest-missing/SNAPSHOT.json");
    CHECK(!snap.ok());
    CHECK(snap.issues.size() == 1u);
    CHECK(snap.issues[0].message.find("cannot read") != std::string::npos);
    CHECK(snap.manifest.provenance.find("unreadable") != std::string::npos);

    const auto data =
        load_ord_datasets_file("ord-manifest-missing/DATASETS.jsonl");
    CHECK(!data.ok());
    CHECK(data.issues.size() == 1u);
    CHECK(data.issues[0].message.find("cannot read") != std::string::npos);
}
