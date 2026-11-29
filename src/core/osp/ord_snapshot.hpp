// Organic Synthesis Planner - pinned ORD snapshot manifest reader/validator
// (ORD-calibration metadata increment: manifests only).
// SPDX-License-Identifier: Apache-2.0
//
// Reads and validates the pinned Linux host ORD snapshot *metadata manifests*
// (SNAPSHOT.json and DATASETS.jsonl): file inventory, revisions, license and
// per-dataset row identity/size/checksum fields. This increment deliberately
// stops at manifest metadata:
//
//  * no reaction-record parsing, no dataset downloads, no network;
//  * no yield fitting, no route modeling, no condition optimization, no
//    rankings, no live inference;
//  * unknown stays unknown: an explicit JSON null for an optional checksum
//    is preserved as unknown, never zero-filled or silently dropped.
//
// The structs reflect the pinned Linux host manifests. Validation requires
// the observed fields, ignores extra keys and accepts variable row counts.
// See docs/ORD-SNAPSHOT-READER.md for the verification receipt.
//
// Determinism: parsing the same bytes twice yields identical structs and
// identical digests; every failure is an explicit OrdManifestIssue naming
// the file, line (JSONL rows), field path and reason. Real manifests stay
// out-of-tree (see .gitignore); tests use synthetic fixtures only.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osp {

// ---------- pinned-lock constants ----------

// Snapshot license required by the pinned lock. A manifest stating any other
// license fails validation with an explicit mismatch issue.
inline constexpr std::string_view kOrdSnapshotExpectedLicense = "CC BY-SA 4.0";

// Observed pinned DATASETS.jsonl row count. Informational only: the reader
// accepts any row count and never requires 94 (see the header note).
inline constexpr std::int64_t kOrdSnapshotObservedRowCount = 94;

// ---------- manifest structs (observed schema) ----------

// One entry of SNAPSHOT.json "files": {"path", "bytes", "sha256",
// "remote_lfs_sha256"}. The LFS checksum is optional: an explicit JSON null
// (as observed in the pinned snapshot files list) decodes to nullopt and
// stays unknown.
struct OrdSnapshotFileEntry {
    std::string path;
    std::int64_t bytes{0};
    std::string sha256;
    std::optional<std::string> remote_lfs_sha256;  // nullopt == JSON null
};

// SNAPSHOT.json: {"repository", "hugging_face_revision", "github_revision",
// "license", "files": [...]}. `provenance` names the source label,
// revisions and license; it is metadata about the read, not manifest data.
struct OrdSnapshotManifest {
    std::string repository;
    std::string hugging_face_revision;
    std::string github_revision;
    std::string license;
    std::vector<OrdSnapshotFileEntry> files;  // manifest order preserved
    std::string provenance;
};

// One DATASETS.jsonl row: {"dataset_id", "name", "description", "path",
// "source", "bytes", "records", "sha256", "remote_lfs_sha256"}.
// `source_line` is the 1-based JSONL line the row was read from (0 when the
// row was built programmatically rather than parsed).
struct OrdDatasetRow {
    std::string dataset_id;
    std::string name;
    std::string description;  // may be empty; must still be a JSON string
    std::string path;
    std::string source;
    std::int64_t bytes{0};
    std::int64_t records{0};
    std::string sha256;
    std::string remote_lfs_sha256;
    std::int64_t source_line{0};
};

// All DATASETS.jsonl rows in file order.
struct OrdDatasetCatalog {
    std::vector<OrdDatasetRow> rows;
    std::string provenance;
};

// ---------- explicit validation issues ----------

// One metadata problem. `file` is the caller-supplied source label
// ("SNAPSHOT.json", a filesystem path, or "crosscheck"); `line` is the
// 1-based JSONL row (or SNAPSHOT.json text line for whole-document syntax
// errors), 0 when the issue is not line-specific; `field` is a JSON field
// path such as "files[2].sha256", "datasets[syn-x].bytes", or
// "datasets[line12].bytes" when the row id itself is unknown.
struct OrdManifestIssue {
    std::string file;
    std::int64_t line{0};
    std::string field;
    std::string message;
};

struct OrdSnapshotParseResult {
    OrdSnapshotManifest manifest;
    std::vector<OrdManifestIssue> issues;  // empty == valid
    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
};

struct OrdDatasetParseResult {
    OrdDatasetCatalog catalog;
    std::vector<OrdManifestIssue> issues;  // empty == valid
    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
};

// ---------- parsing (pure, offline, deterministic) ----------

// Parses SNAPSHOT.json text. Reports JSON syntax errors, missing keys and
// wrong JSON types, plus the schema rules from validate_ord_snapshot().
// `source_label` only names the origin in issues/provenance (e.g. a path).
[[nodiscard]] OrdSnapshotParseResult parse_ord_snapshot_json(
    std::string_view text, std::string_view source_label);

// Parses DATASETS.jsonl text (one JSON object per non-blank line; blank
// lines are skipped, a trailing newline is fine). A line that fails JSON
// syntax still yields its line number; valid rows are always kept, so
// callers can inspect partial content alongside issues.
[[nodiscard]] OrdDatasetParseResult parse_ord_datasets_jsonl(
    std::string_view text, std::string_view source_label);

// ---------- schema validation over parsed/programmatic structs ----------

// Rules (both functions):
//  * required strings non-empty (dataset `description` excepted: it must be
//    present as a string when parsed, but may be empty);
//  * bytes/records are integers >= 0 (a JSON 2.5 or "2048" is a type error,
//    reported at parse time);
//  * sha256 / remote_lfs_sha256 strings are 64 hex chars (a JSON null for a
//    snapshot file's remote_lfs_sha256 is allowed and stays unknown);
//  * snapshot file paths unique; dataset ids unique; dataset paths unique
//    (empty values are reported as empty, never as duplicates of each other);
//  * snapshot license must equal kOrdSnapshotExpectedLicense exactly.
// An empty files array and any row count are valid shapes; extra JSON keys
// are ignored by the parser and invisible here. Each problem yields exactly
// one issue (parse-time structural issues suppress the matching semantic
// re-report for the same field).
[[nodiscard]] std::vector<OrdManifestIssue> validate_ord_snapshot(
    const OrdSnapshotManifest& manifest, std::string_view source_label);
[[nodiscard]] std::vector<OrdManifestIssue> validate_ord_datasets(
    const OrdDatasetCatalog& catalog, std::string_view source_label);

// ---------- cross-manifest consistency ----------

// Checks dataset rows against the snapshot file inventory:
//  * every dataset row `path` must appear in snapshot `files`;
//  * stated bytes/sha256 must match exactly on both sides;
//  * a snapshot null remote_lfs_sha256 skips that checksum comparison
//    (unknown stays unknown); two stated values must match exactly.
// Snapshot entries with no dataset row (e.g. DATASETS.jsonl itself) are
// allowed. Issues carry file "crosscheck". Run this only on schema-valid
// inputs: when either side already has issues, crosscheck noise is the
// caller's to filter.
[[nodiscard]] std::vector<OrdManifestIssue> crosscheck_ord_manifests(
    const OrdSnapshotManifest& manifest, const OrdDatasetCatalog& catalog);

// ---------- deterministic digests ----------

// Canonical strings over manifest *data* (provenance labels and JSONL line
// numbers excluded, so the same rows digest identically whatever label or
// blank-line layout named them). Same input ==> identical digest; any data
// change ==> different digest. Length-prefixed so embedded separators can
// never collide.
[[nodiscard]] std::string ord_snapshot_digest(
    const OrdSnapshotManifest& manifest);
[[nodiscard]] std::string ord_datasets_digest(const OrdDatasetCatalog& catalog);

// ---------- thin file loaders (offline; no network) ----------

// Read a whole file and parse it. I/O failures yield one explicit issue and
// an empty manifest/catalog. Callers must keep real snapshot paths
// out-of-tree (see .gitignore); these helpers never write.
[[nodiscard]] OrdSnapshotParseResult load_ord_snapshot_file(
    const std::string& path);
[[nodiscard]] OrdDatasetParseResult load_ord_datasets_file(
    const std::string& path);

// ---------- synthetic fixtures (low-risk, in-code, no real ORD data) ----------

// Minimal valid manifests shaped like the observed schema with synthetic
// ids/paths/checksums. The snapshot inventory covers exactly the fixture
// dataset rows (plus the DATASETS.jsonl entry) so crosscheck passes, and
// parsing the JSON fixtures yields the same data as the struct fixtures
// (provenance labels aside - compare with the digests).
[[nodiscard]] OrdSnapshotManifest make_synthetic_ord_snapshot();
[[nodiscard]] OrdDatasetCatalog make_synthetic_ord_datasets();
[[nodiscard]] std::string make_synthetic_snapshot_json();
[[nodiscard]] std::string make_synthetic_datasets_jsonl();
[[nodiscard]] std::string_view ord_snapshot_fixture_provenance() noexcept;

}  // namespace osp
