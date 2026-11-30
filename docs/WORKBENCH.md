# Molecule workbench and RDKit round trips (OSP-APP-01)

Qt 6 molecule editor with stereo-aware drawing, editing and validated
SMILES/MOL/SDF round trips. Offline, CPU-only, Apache-2.0. All fixture
structures are synthetic low-risk educational examples (ethanol-like,
acetic-acid-like, alanine-fragment-like, E/Z alkenes, ethanol/ethane
mixture, Na+/Cl- salt, dummy-atom unknown).

## Contract

- `StereoStatus` stays four-state (`absent` / `specified` / `unspecified` /
  `unknown`). `Unknown` means the record cannot support even an
  unspecified determination (dummy `*` atoms, `CHI_OTHER`, `Unknown` bonds,
  failed perception). `Unspecified` means stereogenic elements exist but
  carry no configuration (unconfigured centres, `Either` bonds).
- `Bond` adds explicit connectivity with `BondOrder` (single/double/triple/
  aromatic/unknown) and `BondStereo` (none/up/down/E/Z/either/unknown).
- Mixtures are explicit: `mixture_known`, `is_mixture`, `fragment_count`
  and optional per-fragment SMILES. `mixture_known == false` uses
  `fragment_count == 0` and claims no mixture. Validation reports mixtures
  (`mixture with N fragments`) so multi-component records are never
  silently flattened.
- `Molecule::canonical_smiles`, `mol_block`, `sdf_text` and
  `codec_provenance` cache validated codec payloads; the core never parses
  them itself.

## Codecs

Codec selection is identical in the Qt GUI, the CLI verbs and the tests:

1. RDKit (`make_rdkit_codec_set()`) when compiled with
   `OSP_WITH_RDKIT=ON` and RDKit found. Validated sanitisation, explicit
   stereo perception (`AssignStereochemistry` + `_ChiralityPossible` +
   wedge/E/Z mapping), fragment counting via `GetMolFrags`, SDF split on
   `$$$$`. The encoder rebuilds an `RWMol` from explicit atoms/bonds/
   charges/stereo over a closed element vocabulary
   (H B C N O F Na Mg P S Cl K Ca Br I plus `*` dummy) and sanitises
   before serialising.
2. Fixture allowlist (`make_fixture_codec_set()`, always available,
   dependency-free) for 12 SMILES, 4 MOL blocks and 1 two-record SDF (see
   `fixture_example_smiles()`, `fixture_mol_*()`, `fixture_sdf_two_records()`
   in `src/core/osp/workbench.hpp`). Same-format round trips are stable;
   mapped cross-format pairs (ethanol-like, chiral specified/unspecified,
   ethanol/ethane mixture, ethanol+chiral SDF) also convert. Everything
   else is `Unparsable` (decode) or an explicit allowlist detail (encode).
3. No codec (core-only without fixture): `codec-unavailable`, curated and
   hand-drawn entries remain usable.

`rdkit_adapter_provenance()` always names the RDKit build state, and the
workbench `codec_provenance()` names the active pair, so the GUI shows
both (`rdkit: ...` + `active: ...`).

## Editing workflow (same Workbench methods everywhere)

- `add_from_structure` / `update_from_structure` (decode + add/replace;
  update keeps id/name; failures leave state unchanged).
- `remove_entry`, `clear`, `duplicate_entry`, `rename_entry`,
  `reidentify_entry`, `find_by_id`, `add_empty`.
- `encode_entry` / `round_trip_entry` with `RoundTripReport::stable()`
  (stereo + mixture + fragment counts + atom/bond counts must survive).
- Manual drawing: `add_atom_to_entry`, `remove_atom_from_entry`,
  `add_bond_to_entry`, `remove_bond_from_entry`, `set_atom_stereo`,
  `set_bond_stereo`, `set_atom_charge`, `set_entry_mixture`. Manual edits
  clear stale codec payloads, refresh stereo via `infer_stereo_status()`
  and, when bonds exist, refresh fragments via connectivity. Bond-less
  salt drawings keep their fragment count until `set_entry_mixture()`
  marks them explicitly.
- `compute_layout()` gives the deterministic schematic grid used by the Qt
  canvas (connectivity view, not a chemical 2D depiction).

## Qt GUI

`src/gui/main.cpp` (single file, no MOC custom classes): ranking table
(unchanged) plus entry list, structure editor (`QTextEdit` for MOL/SDF),
fixture examples loader, add/update, encode/round-trip preview, schematic
canvas (`MoleculeCanvas`) and manual drawing controls. All buttons drive
the Workbench methods above; validation issues, codec labels, stereo and
mixture flags are always visible. Offscreen-safe (no dialogs, no network).

## CLI verbs

```sh
./build/src/cli/osp_cli --decode smiles "CCO.CC"
./build/src/cli/osp_cli --roundtrip smiles "C[C@H](N)C"
./build/src/cli/osp_cli --decode-file mol /tmp/fixture.mol
./build/src/cli/osp_cli --roundtrip-file sdf /tmp/two.sdf
```

Windows CMD equivalents use `build\src\cli\osp_cli.exe` with
drive-letter paths.

## Tests

- `tests/test_molecule.cpp`: bond/mixture contracts, `infer_stereo_status`,
  connected fragments, mixture/unknown reporting.
- `tests/test_workbench.cpp`: GUI-action sequences (add/update/duplicate/
  rename/reidentify/remove), id generation, manual drawing, layout
  determinism, RDKit build-state reporting.
- `tests/test_roundtrip.cpp`: fixture SMILES/MOL/SDF stability,
  unknown-vs-unspecified distinction, out-of-allowlist explicitness, and
  (when `rdkit_adapter_built()`) native RDKit SMILES/MOL/SDF round trips
  incl. hand-drawn rebuilds.

## Limitations (explicit, not silent)

- Unspecified E/Z potential (e.g. `CC=CC` with no `/` marks) decodes as
  `Absent` under both codecs: neither marks potential E/Z without
  annotation. Explicit `/` (SMILES) and E/Z (core/RDKit) round-trip.
- MOL E/Z without 2D coordinates may not survive a MOL round trip (V2000
  infers E/Z from coordinates); SMILES preserves E/Z. RDKit MOL encode
  does not run a 2D depictor in this milestone.
- RDKit SDF encode is single-record (`MOL + $$$$`); multi-record inputs
  decode to a combined mixture and re-encode as one disconnected record
  with the same fragment count.
- The RDKit rebuild path supports a closed element vocabulary (see above);
  anything else fails encoding with an explicit detail string.
- The fixture encoder covers only its allowlist; hand-drawn molecules
  need RDKit for encoding.

## Automatic geometry optimisation (OSP-UI-02)

`core/osp/geometry.hpp` (`optimize_geometry`) turns a drawn connectivity
graph into a 3D geometry with realistic bond lengths and angles:

- Bond targets: a table of typical covalent bond lengths by element pair and
  order (CRC Handbook / Allen et al. 1987 averages, e.g. C-C 1.54, C=C 1.34,
  C#C 1.20, aromatic C:C 1.40, C=O 1.21, C#N 1.16 A). Pairs outside the
  table use Cordero 2008 covalent radii with the Pauling order correction
  d(n) = d(1) - 0.60 log10(n); unknown elements are flagged.
- Angle targets: hybridisation inferred from the bonds - sp 180, sp2 120,
  sp3 109.47 deg - plus planarity for three-coordinate sp2 centres.
- A small force field (bond stretch, angle bend, planarity, steric
  repulsion between atoms three or more bonds apart and between fragments)
  is minimised with FIRE from the 2D drawing coordinates. Deterministic.
- Results: per-bond length vs target with its data source, per-angle value
  vs target, rms deviations, convergence, and a best-plane 2D projection
  used by the canvas. Strained rings report their deviation honestly
  (cyclopropane stays at 60 deg); cyclohexane relaxes to a 109.5 deg chair.

In the Drawing tab this estimate is used only when xtb is unavailable or
fails after "Done" (see OSP-ENGINE-05 below); the CLI prints the same report
with `osp_cli --geometry <SMILES|starters>`.
Heavy atoms are used as drawn (no implicit hydrogens). This is an estimate
for display and teaching, not a quantum-chemical optimisation.

## Automatic structure checks (OSP-UI-03)

`core/osp/structure_check.hpp` (`check_structure`) verifies that a drawn
molecule has a valid number of bonds at every atom and a well-formed bond
graph, and reports each problem with its location:

- Valence: each atom's bond-order sum (single 1, double 2, triple 3,
  aromatic 1.5) against the element's common covalent valences (C 4, N 3,
  O 2, halogens 1, P 3/5, S 2/4/6, ...), adjusted for formal charge (N+ 4,
  O- 1, C+/C- 3, B- 4, Na+ 0). Too many bonds is an error; fewer bonds are
  filled with implicit hydrogens and reported as notes.
- Bond graph: bonds to missing atoms, self-bonds, duplicate bonds,
  aromatic bonds outside a ring, aromatic atoms with 1 or more than 3
  aromatic bonds, unknown elements, placeholder atoms, unbonded atoms in a
  molecule not marked as a mixture.
- Each issue carries a severity, a stable code, the atom (`a<N>`) and/or
  bond (`b<N>`) it concerns, and a message naming the element, the bonds
  involved and a fix, e.g. "Too many bonds at atom a0 (C): bond order sum 5
  (b0 single to a1 (C), ...) exceeds the maximum of 4 for carbon. Remove a
  bond, lower a bond order or set a formal charge at a0."

The check runs automatically after every edit. The Drawing tab lists all
issues (click one to load its atom/bond number into the controls), outlines
problem atoms and bonds in red and puts the first error in the status
message of the edit that caused it; the Molecules tab shows a one-line
summary and errors/warnings appear in workbench validation. CLI:
`osp_cli --check <SMILES|starters>` (exit code 1 when errors are found).

## xtb geometry optimisation of drawn molecules (OSP-ENGINE-02)

The Drawing tab's "Done" button (and `osp_cli --xtb-opt
<SMILES|starter-id> [gfn1|gfn2]`) runs a real xtb geometry optimisation
(`engines/osp/xtb_runner.hpp`, `optimize_with_xtb`):

1. The structure check must pass (errors are reported instead of running).
2. Implicit hydrogens become explicit atoms (`with_explicit_hydrogens`).
3. The built-in force field supplies a deterministic start geometry.
4. The core XYZ allowlist applies (H, C, N, O; at most 1000 atoms incl. H
   for drawn molecules, see OSP-ENGINE-05);
   total charge comes from formal charges and the multiplicity from the
   electron count (odd -> doublet).
5. `xtb input.xyz --gfn 2 --opt` runs in an isolated scratch directory with
   a hard timeout. Only "GEOMETRY OPTIMIZATION CONVERGED" with normal
   termination is accepted; xtb also exits normally after "FAILED TO
   CONVERGE GEOMETRY OPTIMIZATION", which is reported as a failure.
6. `xtbopt.xyz` is read back (atom count and element order checked) and
   measured (`measure_geometry`): every bond (including X-H) and angle is
   listed next to its reference target, the canvas shows the xtb shape with
   hydrogens, and "Copy XYZ" puts the coordinates on the clipboard.

The run happens in the background; the result stays attached to the
molecule until it is edited. The optimisation is local: it finds the
minimum nearest the start geometry, which is not always the lowest
conformer (acetic acid can end in the trans-OH form, about 6 mEh above the
cis form). If xtb is not on PATH/OSP_XTB the button asks for the
executable once and remembers it.

## Conformer search with xtb (OSP-ENGINE-03)

A single xtb optimisation finds the minimum nearest its start. With
"Search conformers" ticked (default) the Drawing tab's "Done"
(and `osp_cli --xtb-conformers <SMILES|starter-id> [gfn1|gfn2] [--max N]`)
looks for the lowest-energy shape instead (`search_conformers_xtb`):

1. Rotatable bonds (`find_rotors`): single, not in a ring, both ends bonded
   onward; bonds to a symmetric XH3 top (methyl, NH3+) are skipped because
   rotating them gives the same shape. O-H/N-H/S-H rotors use 60 degree
   steps, all others 120 degrees.
2. Start geometries (`conformer_starts`): the force-field geometry plus
   every rotor combination when they fit in `max_starts` (default 24),
   otherwise a deterministic sample; starts with non-bonded atoms closer
   than 0.7 A are dropped.
3. Every start is optimised with `xtb --opt` (parallel single-threaded xtb
   processes); only converged runs count.
4. Minima within 2e-5 Eh (0.05 kJ/mol) are merged; the rest are ranked with
   relative energies and Boltzmann populations at 298.15 K (starts that
   reached the same minimum count as its degeneracy).

The lowest conformer is shown; the picker next to the button switches to
the others. Checks on Windows (xtb 6.8.0, GFN2): acetic acid cis below trans
by 25.4 kJ/mol; butane anti below gauche by 2.5 kJ/mol; ethylene glycol 7
distinct minima, lowest the intramolecularly hydrogen-bonded gauche form;
each search took 0.3-2.2 s. This is a systematic rotor scan, not a full
metadynamics search such as CREST (not packaged for Windows); ring
conformations are not enumerated.

## Ring conformers (OSP-ENGINE-04)

The conformer search also varies ring shapes. `find_rings` finds the
smallest ring through every bond; rings of 5-8 atoms without aromatic
bonds are flexible (`find_flexible_rings`) and get pucker patterns:

- six-membered: chair, flipped chair and the three boats (both faces);
- five-membered: an envelope with each atom up or down;
- seven/eight-membered: crown, flipped crown and single-corner flips.

A pattern sets each ring atom's offset from the ring's mean plane; every
exocyclic atom moves with the ring atom it hangs from, so substituents stay
on their face and a chair flip turns axial into equatorial without changing
configuration. Ring patterns combine with the rotor steps (all combinations
up to `max_starts`, default 36; otherwise every single change first and a
deterministic sample of mixtures).

Distorted starts can make xtb rearrange the molecule. Every result is
checked (`connectivity_problem`): heavy-atom bonds must stay within -25% /
+30% of their reference length with no new heavy-atom contacts, each
hydrogen must sit on a heavy atom with the drawn H count per atom, and no
H...H contact may form. Hydrogens that merely swapped places between atoms
are the same molecule and are relabelled; anything else is discarded and
reported ("N rearranged (discarded)" plus the first reasons).

Checks on Windows (xtb 6.8.0, GFN2): cyclohexane chair lowest, twist-boat
+22.5 kJ/mol (literature about 23); cyclohexanol 5 minima with the two
ring-opened results discarded; THF pseudorotation minima within 0.2 kJ/mol.
Since OSP-ENGINE-05 larger rings work too: cycloheptane (21 atoms) chair
lowest with a second minimum +14.6 kJ/mol; methylcyclohexane (21 atoms)
searched in 1.8 s.

## Done button, calculated geometry and atom limit (OSP-ENGINE-05)

Nothing is recalculated while drawing: the canvas shows the plain drawing
layout until "Done - optimise geometry" is pressed. Done then

1. refuses with the first structure error if the check finds one;
2. optimises the drawing with xtb in the background (with "Search
   conformers" ticked: the rotor + ring-pucker search; otherwise a single
   optimisation), hydrogens added automatically;
3. shows the calculated geometry - the table column reads "Calculated
   (xtb)" with the reference value beside it for comparison;
4. falls back to the reference-data estimate (column "Estimate") only when
   xtb is not found or fails, and says why. "Locate xtb..." appears when xtb
   is not on PATH/OSP_XTB.

Editing the molecule afterwards returns to the drawing layout with "Edited
since the last optimisation - press Done to optimise again".

Atom limit: drawn molecules may have up to 1000 atoms including hydrogens
(`kMaxXyzAtomsDrawn`, per-run `XtbConfig::max_atoms`); worker, benchmark and
recipe inputs keep the 20-atom default. Size and elements (H, C, N, O) are
checked before any start geometry is built. The xtb time limit scales with
size (5 min + 3 s per atom). Large molecules are slow: a single GFN2
optimisation of hexadecane (50 atoms) needed 97 cycles, and conformer
searches multiply that by the number of starts.
