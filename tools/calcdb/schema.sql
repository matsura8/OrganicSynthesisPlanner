-- Organic Synthesis Planner - central calculation database (OSP-CALCDB-01).
-- See docs/CALC-DATABASE.md.
-- SPDX-License-Identifier: Apache-2.0
--
-- Portable SQL: runs unchanged on SQLite (development, tests, a single
-- site) and PostgreSQL (the shared server). PostgreSQL-only additions
-- (RDKit cartridge columns and indexes) are in schema_pg_extras.sql.
-- JSON columns hold text; values that are searched on have their own column.

CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT);

-- A chemical species (connectivity + charge), independent of geometry.
CREATE TABLE IF NOT EXISTS molecules (
  id INTEGER PRIMARY KEY,
  identity_key TEXT NOT NULL UNIQUE,   -- InChIKey, or 'conn:<hash>' when bond orders are unknown
  identity_kind TEXT NOT NULL,         -- inchikey | connectivity
  smiles TEXT, formula TEXT NOT NULL, charge INTEGER NOT NULL, multiplicity INTEGER NOT NULL
);

-- One exact geometry. Minima, complexes and transition states alike.
CREATE TABLE IF NOT EXISTS structures (
  id INTEGER PRIMARY KEY,
  geometry_hash TEXT NOT NULL UNIQUE,  -- symbols + coordinates rounded to 1e-5 A + charge + multiplicity
  kind TEXT NOT NULL,                  -- minimum | complex | ts | irc_endpoint | cluster
  molecule_id INTEGER REFERENCES molecules(id),   -- NULL for transition states
  fragment_keys TEXT,                  -- JSON list of molecule identity keys (complexes, endpoints)
  symbols TEXT NOT NULL, coords_ang TEXT NOT NULL, n_atoms INTEGER NOT NULL, n_heavy INTEGER NOT NULL,
  charge INTEGER NOT NULL, multiplicity INTEGER NOT NULL,
  origin TEXT                          -- how it was made: 'xtb opt', 'dft ts opt', 'irc +', ...
);

-- Everything that changes a number: one row per distinct method setting.
CREATE TABLE IF NOT EXISTS specifications (
  id INTEGER PRIMARY KEY,
  spec_hash TEXT NOT NULL UNIQUE,
  program TEXT NOT NULL, program_version TEXT,
  method TEXT NOT NULL, basis TEXT, dispersion TEXT, density_fit TEXT, auxbasis TEXT,
  grid TEXT, conv_tol TEXT, solvent_model TEXT NOT NULL, solvent TEXT, solvent_params TEXT,
  complete INTEGER NOT NULL,           -- 1 when every field that changes the number is known
  label TEXT NOT NULL                  -- short human-readable name
);

-- One calculation on one structure with one specification.
CREATE TABLE IF NOT EXISTS calculations (
  id INTEGER PRIMARY KEY,
  structure_id INTEGER NOT NULL REFERENCES structures(id),
  spec_id INTEGER NOT NULL REFERENCES specifications(id),
  driver TEXT NOT NULL,                -- energy | gradient | hessian | properties | optimization | ts_optimization
  energy_eh REAL, g_rrho_eh REAL,
  results TEXT,                        -- JSON: frequencies, Mayer orders, dipole, HOMO/LUMO, ...
  status TEXT NOT NULL,                -- ok | failed | not_converged
  wall_s REAL, hardware TEXT, contributor TEXT, osp_commit TEXT,
  source TEXT NOT NULL,                -- file or bundle it came from
  source_sha256 TEXT,
  quarantine INTEGER NOT NULL DEFAULT 1,   -- 1 until reproduced or from a trusted pipeline
  created_at TEXT NOT NULL,
  n_runs INTEGER NOT NULL DEFAULT 1,       -- independent runs of this exact calculation
  spread_eh REAL NOT NULL DEFAULT 0,       -- max - min energy over the runs
  confidence TEXT NOT NULL DEFAULT 'single',   -- single | reproduced | discrepant
  UNIQUE (structure_id, spec_id, driver)
);

-- Every run of a calculation; the calculation row holds the consensus
-- (median energy) and the confidence derived from these.
CREATE TABLE IF NOT EXISTS calculation_runs (
  id INTEGER PRIMARY KEY,
  calculation_id INTEGER NOT NULL REFERENCES calculations(id),
  energy_eh REAL, g_rrho_eh REAL, wall_s REAL,
  hardware TEXT, contributor TEXT, osp_commit TEXT,
  source TEXT NOT NULL, source_sha256 TEXT,
  created_at TEXT NOT NULL
);

-- Evidence that a transition state or mechanism is (or is not) what
-- experiment shows. Direct evidence tests the TS or intermediate itself
-- (KIE, trapped or observed intermediate, stereochemical or isotope-label
-- outcome); indirect evidence tests a consequence (measured barrier, ORD
-- product, textbook mechanism class).
CREATE TABLE IF NOT EXISTS validations (
  id INTEGER PRIMARY KEY,
  step_id INTEGER NOT NULL REFERENCES elementary_steps(id),
  evidence TEXT NOT NULL,              -- kie | intermediate_observed | stereochemistry | isotope_label |
                                       -- measured_barrier | ord_product | literature_mechanism | other
  directness TEXT NOT NULL,            -- direct | indirect
  status TEXT NOT NULL,                -- supports | consistent | contradicts | reference
  computed_value REAL, measured_value REAL, unit TEXT, tolerance REAL,
  reference TEXT NOT NULL,             -- DOI, citation or database record
  source TEXT NOT NULL,                -- who or what recorded it (auto:<rule>, reviewer name)
  note TEXT, created_at TEXT NOT NULL,
  UNIQUE (step_id, evidence, reference, source)
);

-- A transition state with the structures it connects.
CREATE TABLE IF NOT EXISTS elementary_steps (
  id INTEGER PRIMARY KEY,
  step_key TEXT NOT NULL UNIQUE,
  ts_structure_id INTEGER NOT NULL REFERENCES structures(id),
  reaction_key TEXT NOT NULL,          -- sorted reactant keys >> sorted product keys | bond changes
  template TEXT,                       -- class + element pairs of bonds formed/broken
  formed TEXT, broken TEXT,            -- JSON atom-pair labels
  verified INTEGER NOT NULL,           -- one imaginary mode and IRC connects
  level TEXT NOT NULL,                 -- level the TS was located at
  source TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS step_members (
  step_id INTEGER NOT NULL REFERENCES elementary_steps(id),
  role TEXT NOT NULL,                  -- reactant | reactant_complex | product_complex | irc_plus | irc_minus
  structure_id INTEGER NOT NULL REFERENCES structures(id),
  PRIMARY KEY (step_id, role, structure_id)
);

-- Barriers as reported by a workflow (may combine levels, e.g. DFT//xTB or
-- single-point corrections on fixed geometries).
CREATE TABLE IF NOT EXISTS step_barriers (
  step_id INTEGER NOT NULL REFERENCES elementary_steps(id),
  level TEXT NOT NULL, quantity TEXT NOT NULL,   -- dG_from_separated | dE_from_complex | ...
  value_kj REAL NOT NULL, source TEXT NOT NULL,
  PRIMARY KEY (step_id, level, quantity)
);

-- Measured reference values, with the fixed calibration / held-out role.
CREATE TABLE IF NOT EXISTS measurements (
  id INTEGER PRIMARY KEY,
  reaction_id TEXT NOT NULL UNIQUE,    -- OSP reaction id (same as the results store)
  step_id INTEGER REFERENCES elementary_steps(id),
  quantity TEXT NOT NULL, value REAL NOT NULL, unit TEXT NOT NULL,
  solvent TEXT, t_k REAL, role TEXT NOT NULL, source TEXT, note TEXT
);

-- Links to records in other databases (ORD, QCArchive, ...).
CREATE TABLE IF NOT EXISTS external_links (
  id INTEGER PRIMARY KEY,
  local_kind TEXT NOT NULL,            -- step | molecule | measurement
  local_id INTEGER NOT NULL,
  database TEXT NOT NULL,              -- ord | qcarchive | ...
  external_id TEXT NOT NULL,
  match TEXT NOT NULL,                 -- same_reactants_and_product | same_reactants | same_product | ...
  details TEXT,                        -- JSON: yield, temperature, source of the external record
  UNIQUE (local_kind, local_id, database, external_id)
);

CREATE INDEX IF NOT EXISTS ix_struct_mol ON structures (molecule_id);
CREATE INDEX IF NOT EXISTS ix_calc_struct ON calculations (structure_id, spec_id);
CREATE INDEX IF NOT EXISTS ix_step_reaction ON elementary_steps (reaction_key);
CREATE INDEX IF NOT EXISTS ix_step_template ON elementary_steps (template);
CREATE INDEX IF NOT EXISTS ix_links ON external_links (database, external_id);
CREATE INDEX IF NOT EXISTS ix_runs_calc ON calculation_runs (calculation_id);
CREATE INDEX IF NOT EXISTS ix_valid_step ON validations (step_id);
