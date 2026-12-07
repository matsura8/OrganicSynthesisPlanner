-- Organic Synthesis Planner - PostgreSQL-only additions to the calculation
-- database (OSP-CALCDB-01). Apply after schema.sql on a server with the RDKit
-- cartridge (https://www.rdkit.org/docs/Cartridge.html). Not used by SQLite.
-- Not yet run against a server: check on the first PostgreSQL install.
-- SPDX-License-Identifier: Apache-2.0

CREATE EXTENSION IF NOT EXISTS rdkit;

-- Structure search on species: substructure (@>), similarity on Morgan
-- fingerprints (%), exact match (@=).
ALTER TABLE molecules ADD COLUMN IF NOT EXISTS mol mol;
UPDATE molecules SET mol = mol_from_smiles(smiles::cstring) WHERE smiles IS NOT NULL AND mol IS NULL;
CREATE INDEX IF NOT EXISTS ix_molecules_mol ON molecules USING gist (mol);
ALTER TABLE molecules ADD COLUMN IF NOT EXISTS mfp bfp;
UPDATE molecules SET mfp = morganbv_fp(mol) WHERE mol IS NOT NULL AND mfp IS NULL;
CREATE INDEX IF NOT EXISTS ix_molecules_mfp ON molecules USING gist (mfp);

-- JSON columns as jsonb for indexed queries on results.
ALTER TABLE calculations ALTER COLUMN results TYPE jsonb USING results::jsonb;
