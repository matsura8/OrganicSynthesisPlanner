# Licensed evidence retrieval (OSP-APP-03)

Local-first RAG over approved source records with source-specific
permissions. Offline, CPU-only, Apache-2.0. All records are synthetic
low-risk educational fixtures; no external corpora, credentials or staged
data. The core API is declared in `src/core/osp/retrieval.hpp` and
implemented in `src/core/retrieval.cpp`.

## Approved sources

`make_licensed_demo_index()` (`licensed-retrieval-v1`) registers:

- `ord-snapshot-v1@v1` (synthetic ORD-like): index/display/quote/local
  retrieval/redistribution permitted, training denied. Review +
  attribution required.
- `lowe-v1@v1` (synthetic Lowe-like): index/display/local retrieval
  permitted; quote/training/redistribution denied. Review + attribution
  required.
- `permitted-lit-v1@v1` (synthetic permitted literature): all six
  operations permitted. Review + attribution required.
- `restricted-lit-v1@v1`: nothing permitted (index denied, never a hit).
- `no-retrieval-v1@v1`: index permitted but local retrieval denied (never
  a hit, exercises the retrieval gate separately from indexing).
- `no-display-v1@v1`: index + local retrieval permitted, display/quote
  denied (hits return with blanked title/quote).
- `unknown-lit-v1`: intentionally **absent** from the registry. Unknown
  sources are denied, never assumed.

License labels (`CC BY-SA 4.0`, `CC BY 4.0`, demo-only) and terms refs
are synthetic demo strings, not real corpus terms.

## Permissions

`SourcePermissions` carries six operation flags (default deny):

- `allow_index` / `allow_local_retrieval`: both must be true for a record
  to be searchable. Either denied (or an unknown source) skips the doc
  entirely (`skipped_unpermitted`); it never appears as a hit.
- `allow_display`: title shown only when permitted (else blanked).
- `allow_quote`: excerpt returned only when permitted (else empty).
- `allow_training` / `allow_redistribution`: reported per hit
  (`training`, `redistribution`), never gating retrieval. Use
  `check_operation(index, source, op)` for explicit pre-flight checks;
  unknown sources yield `UnknownSource`.

`retrieve()` is deterministic token overlap (lowercase alphanumeric),
score desc then doc-id asc. Training/redistribution denials do not hide
hits; index/retrieval denials do.

## Versioned provenance

- Registry entries pin `source_version`, `license` and `provenance`.
- Records carry `source_version` and `provenance`, preserved verbatim
  into hits even when display/quote are denied.
- `validate_licensed_index()` / `import_licensed_records()` report:
  empty names, duplicate ids/keys, empty `terms_ref`, licensed sources
  missing version/license/provenance, unknown sources, version
  mismatches, and missing review/citation/provenance where required.
- `import_licensed_records(approved_sources, records, name, provenance)`
  keeps **all** records (even denied/unknown) so query-time enforcement
  stays testable; `issues` describes every problem. No I/O, no network.

## Review and attribution

Licensed ORD/Lowe/permitted-lit sources set `requires_review` and
`requires_attribution`. Records must carry `review_ref` and `citation`;
when either is missing, `retrieve()` forces that hit's `display` and
`quote_permission` to denied (title blanked, quote empty) even if the
flags permit them. `format_licensed_attribution(hit)` always renders
citation (or an explicit missing marker) plus source, version, license,
terms, review and provenance, so attribution survives denials.

The demo index deliberately includes `lic-ord-missing-review-0`,
`lic-lit-missing-citation-0`, `lic-ord-version-mismatch-0` and
`lic-unknown-0` to exercise these paths. `validate_licensed_index()`
reports exactly four issues on the demo index.

## Entry points

- Import: `import_licensed_records()`, `validate_licensed_index()`.
- Query: `retrieve(index, query)`, `check_operation(index, source, op)`.
- Fixtures: `make_licensed_demo_index()`,
  `licensed_retrieval_provenance()`, `format_licensed_attribution()`.
- Legacy `make_demo_retrieval_index()` is unchanged in behavior (3
  indexed docs, pinned baselines B5/B6 hold); it stays unversioned with
  no review enforcement.

## CLI (offline, synthetic only)

```sh
osp_cli --list-licensed-sources
osp_cli --retrieve-licensed "esterification"
osp_cli --retrieve-licensed "licensed"
osp_cli --retrieve-licensed "missingreviewtoken"
osp_cli --retrieve-licensed "nodisplaytoken"
osp_cli --retrieve "esterification"
```

Windows CMD uses `build\src\cli\osp_cli.exe` with drive-letter paths.
`--retrieve-licensed` prints validation issues to stderr, then hits with
attribution strings and all six permission decisions.

## Tests (offline)

- `tests/test_licensed_retrieval.cpp`: provenance/version pins,
  all-operation checks incl. deny/unknown, skip gates (8 indexed / 3
  skipped), per-hit quote/display/training/redistribution, review and
  attribution enforcement, provenance preservation, attribution gaps,
  import validation (4 demo issues), duplicate/empty/version-pin
  rejections, empty-query counts, determinism.
- Existing `test_retrieval` / `test_baselines` / `test_assessments`
  keep passing unchanged (legacy demo behavior preserved).

## Limitations (explicit, not silent)

- No real ORD/Lowe/literature content: synthetic token-overlap demo
  only, no embeddings, no reranking.
- No live corpus loading: import is in-memory from caller-supplied
  records; file/network loaders are out of scope and no paths or
  credentials are staged.
- Review/attribution are string-presence checks on synthetic refs, not
  real editorial review.
- Training/redistribution flags are advisory RAG metadata; downstream
  training or publishing pipelines must re-check via `check_operation()`.
