# CAS lookup, offline cache and transports (OSP-APP-02)

Source-aware CAS Registry Number checksum + lookup with a persistent
offline cache, explicit ambiguity and mixture/salt handling, and optional
DSSTox / PubChem / CAS Common Chemistry transports behind test doubles.
Offline, CPU-only, Apache-2.0. All fixture substance labels are synthetic
low-risk educational examples; CAS *numbers* are checksum-valid keys (some
well-known, some made up) used to exercise validation.

## Contract

- `CasNumber` is only built via `parse_cas_number()` /
  `make_cas_number()`, which enforce digit limits and the modulo-10 check
  digit (rightmost body digit ×1, next ×2, ...; sum % 10). Failures report
  `CasRejectReason`, never a bare bool.
- `LookupRecord` carries `record_id`, validated `cas`, names, `confidence`,
  `source`, `source_ref`, `provenance`, plus mixture / salt / stereo:
  `mixture_known` / `is_mixture` / `fragment_count` / `component_cas`,
  `salt_known` / `is_salt`, `stereo` (`StereoStatus`, `Unknown` is valid)
  and `substance_note`. Mixtures are never flattened.
- `validate_lookup_record()` / `validate_lookup_table()` enforce ids,
  provenance, CAS checksums, the mixture/salt contract and component CAS
  validity. `substance_summary()` renders one line for display.
- `LookupTable::lookup()` is pure and deterministic: exact-CAS, then
  synonym, then prefix; within a tier by CAS digits then record id.
  `ambiguous` is set when >1 top-tier candidate exists; callers never
  silently take the first.

## Fixtures

`make_synthetic_cas_lookup_table()` (9 records, `synthetic-cas-v1`):

- Digit lengths 5-9, confidence Exact / NameMatch / Unknown, stereo Absent
  / Specified / Unspecified / Unknown.
- Ambiguous synonym `synthetic solvent isomer mix` (2 records) and prefix
  pair `Synthetic Solvent ...` (2 records).
- Salt `syn-cas-008` (7647-14-5, 2 fragments, ions, no component CAS) and
  mixture `syn-cas-009` (800-70-4, 2 components 64-17-5 + 67-56-1, stereo
  unknown, not flattened).

## Persistent cache

`CasCache` (`src/core/osp/cas_cache.hpp`, `src/core/cas_cache.cpp`):

- `upsert()` rewrites non-cache records to `LocalCache` with a provenance
  chain (`cached from <orig> (<ref>); <orig provenance>`), so cached/source
  choice stays visible. Replaces by `record_id`, never duplicates.
- `serialize()` / `parse()` / `save_file()` / `load_file()` use versioned
  TSV (`# osp-cas-cache-v1 provenance=...`, 17 tab-separated escaped
  fields, `1`/`0` bools, `;`-joined lists, enum tokens as in `to_string()`).
  Corrupt lines are skipped with `CasCacheIssue` (line, field, reason);
  valid lines are kept. Missing version warns but still parses;
  unsupported version loads nothing.
- `lookup()` delegates to `LookupTable` semantics over cached records.
- Default path: `$OSP_CAS_CACHE_PATH` or `osp-cas-cache.tsv` in the working
  directory (run from `build/`, ignored). Cache files, credentials and
  generated artifacts stay outside Git (see `.gitignore`). No credentials
  are ever written to the cache.

## Transports (optional, doubles in tests)

`src/core/osp/sources.hpp`, `src/core/sources.cpp`. The core never performs
network I/O; every transport takes `HttpGet` and tests inject
`make_canned_http_double()` (never live requests).

- URLs (no network in core): PubChem
  `<base>/compound/name/<enc>/property/Title,SMILES/JSON`, DSSTox
  `<base>/search/by-name/<enc>`, CAS CC `<base>/search?q=<enc>`
  (`url_encode()` is deterministic; API keys never appear in URLs).
- Payloads (synthetic in tests, shaped like the real APIs):
  PubChem `{"PropertyTable":{"Properties":[{"Title","SMILES"}]}}`,
  DSSTox `{"results":[{"casrn","preferredName","smiles","mixture","salt",
  "stereo","components"}]}`, CAS CC `{"results":[{"rn","name",...}]}`.
- Statuses: disabled/missing-key/null-HttpGet/nullopt payload →
  `Unreachable` (HttpGet never called when disabled or key/terms missing);
  empty/missing-array/malformed-JSON/invalid-CAS → `MalformedPayload`;
  empty array → `NotFound`; 1 hit → `Found`; >1 → `Ambiguous` (all kept,
  sorted, never picked). CAS queries keep exact-CAS hits only (DSSTox/CC).
- DSSTox requires `api_key` (caller loads `$OSP_DSSTOX_API_KEY` outside
  Git); PubChem is public but still optional (`enabled` flag). CAS Common
  Chemistry requires `enabled` + `terms_accepted` (after reviewing the API
  terms) + `api_key` (`$OSP_CAS_CC_API_KEY`); otherwise `Unreachable` with
  the opt-in note and HttpGet never called.
- Fixture-backed `pubchem_smiles_lookup()` / `dsstox_cas_lookup()` are kept
  unchanged for backward compatibility (offline tables, payload ignored).

## Resolver

`CasResolver` (`src/core/osp/cas_resolver.hpp`): cache-first, single-source
winner, explicit selection. Order: cache (first or after fixtures per
policy) → fixtures → DSSTox → CAS CC (PubChem is SMILES-only, n/a for CAS).
First hit wins; transports run only on offline miss. `CasResolution`
reports `chosen_source`, `from_cache`, full `provenance` (query parse,
cache hit/miss, per-source statuses, truncation, mixture notes),
`needs_selection` when ambiguous, and `transport_statuses`. `select(index)`
requires an explicit index; `try_single()` succeeds only for exactly one
candidate. `max_candidates` truncates explicitly.

## Workbench, GUI and CLI

- `WorkbenchEntry::cas` (`CasAnnotation`) stores the explicitly selected
  record plus `chosen_source`, `from_cache`, `ambiguous`,
  `candidate_count`, `resolution_provenance` and `query`.
  `attach_cas_record()` / `clear_cas_annotation()` /
  `cas_summary()` / `cas_source_label()` drive the GUI, CLI and tests;
  `validate()` checks record validity, provenance, ambiguous/count
  agreement, and reports mixture/salt/unknown-stereo/ambiguity so nothing
  is flattened or hidden.
- Qt GUI (`src/gui/main.cpp`): codec label shows cache path/count +
  `transports: offline`; entry details include `cas=[summary]`; the CAS
  panel resolves via fixtures + cache (transports disabled), lists
  candidates with substance summaries, and attaches only an explicitly
  selected row.
- CLI (`src/cli/main.cpp`): `--cas-lookup <query>` (cache-first, full
  provenance), `--cas-resolve <query> --select N [--cache <path>]`
  (explicit pick, never auto-picks), `--cas-cache-path`,
  `--cas-cache-init <path>`, `--cas-cache-stats <path>`,
  `--list-workbench` now shows `cas=[summary]` per entry. Windows CMD uses
  `build\src\cli\osp_cli.exe` with drive-letter paths.

## Tests (offline, no live requests)

- `tests/test_cas_cache.cpp`: fixture validation + mixture/salt/stereo
  coverage, contract checks, cache upsert chain, TSV round trip +
  determinism, corrupt/missing/unsupported handling, lookup parity, file
  round trip + missing-file issue, env default path, CRLF acceptance,
  resolver cache-first / fallback / ambiguity / truncation / offline
  transports / DSSTox-hit / CC-opted-in-hit / mixture provenance,
  workbench attach/clear/summary/validation incl. cached (local-cache)
  annotations.
- `tests/test_cas_transport.cpp`: URL encoding + shapes (keys never in
  URLs), PubChem parse/ambiguity/NotFound/malformed/offline/disabled,
  DSSTox mixture/components/CAS-filter/invalid-CAS/key/offline, CAS CC
  3-way opt-in gating (never calls when pending) + opted-in parse.
- Existing `test_cas` / `test_sources` / `test_workbench` keep passing
  unchanged (new records use distinct names so ambiguity counts hold).

## Limitations (explicit, not silent)

- No live registry data: fixtures + cache + canned doubles only; live
  DSSTox/PubChem/CC field mapping and production `HttpGet` clients are
  future work.
- CAS Common Chemistry stays opt-in pending terms + credentials; the core
  never stores keys (env/file outside Git, header-only in production).
- Cache TSV is unencrypted local storage; treat it as scratch (ignored,
  out-of-tree) and re-validate on load (corrupt lines skipped loudly).
