# Mechanisms from approach scans (OSP-MECH-01, milestone M1)

**Question.** Put two reactants in space and bring them together. Compute
electron structure along the way: energy, HOMO/LUMO, dipole, charges, Fukui
indices and bond orders. Let bonds break and form freely. Can that give the
mechanism (concerted or stepwise, transition states, intermediates) and
barriers that rank reactions correctly?

M1 is the first of four milestones. It covers relaxed scans at the GFN2-xTB
level for the five reaction classes of OSP-RXN-02, checked against textbook
mechanisms from the Strata knowledge base. Later milestones:
- **M2:** transition-state optimisation, frequencies and IRC; PySCF DFT; Psi4
  SAPT along the approach.
- **M3:** metadynamics for unknown mechanisms; optional CP2K
  explicit-solvent dynamics.
- **M4:** barriers as rxnmodel descriptors; `osp_cli` integration; viewer.

## Owner decisions (2026-12-01)

| Topic | Decision |
|---|---|
| DFT | PySCF is the main engine (runner pool). Psi4 joins in M2 for SAPT and reference energies. CP2K waits for M3 (explicit solvent, Docker on Linux runners). |
| New tools | ASE + Sella + CREST, run as separate processes or Python tools and never linked, so the core stays Apache-2.0. Used from M2. |
| M1 scope | The five rxnmodel classes: amide, Suzuki, SNAr C–N, Williamson, N-alkylation. |
| Validation | Literature experimental barriers where they exist, and Psi4 CCSD(T) for the rest. Mechanisms are also checked against the reference mechanisms in the Strata knowledge base. |

## How a scan works

Code: `tools/mechscan/` (`build.py` species and placement, `scan.py` stages,
`analyze.py` mechanism, `xtbio.py` xtb I/O, `refs.py` references and
benchmark, `mechscan.py` CLI).

1. **Species.** The reacting atoms are found with the rxnmodel SMARTS. Some
   classes react through another species than the ORD reactants:
   - amide: the acid is modelled as its acyl chloride (an activated acid);
   - Williamson: the phenol reacts as phenoxide;
   - Suzuki: the oxidative addition of ArBr to Pd(PMe3)2, the step that
     usually decides the rate.

   Each species is optimised separately with GFN2-xTB in implicit solvent
   (ALPB). Their summed energy is the zero of the profile.
2. **Placement.** The attacking atom is put 3.2 Å from the attack point along
   the class's approach direction, with its lone pair facing the target:
   - backside of C–X for SN2;
   - normal to the ring for SNAr;
   - Bürgi–Dunitz angle at the carbonyl;
   - above the C–Br bond for Pd.

   Of 12 rotations about the approach axis, the least crowded is kept.
3. **Stage 1, approach.** A relaxed scan of the forming bond (0.08 Å steps) to
   its bond length. Everything else is free, so other bonds may break on
   their own.
4. **Intermediate test.** If the leaving group is still bonded, the end
   point is optimised freely. If the new bond survives, this is an
   intermediate.
5. **Stage 2, leaving.** The breaking bond is stretched by 1.8 Å.
6. **Product.** The last frame is optimised freely.
7. **Per frame**, a GFN2-xTB single point with Fukui indices:
   - energy, HOMO, LUMO, gap and dipole;
   - charges, and the charge moved to the partner;
   - f+ and f−;
   - all Wiberg bond orders.
8. **Mechanism.**
   - A bond takes part if its order changes by at least 0.3 along the path.
     A bond counts as formed at an order of 0.5 or more, and as partial
     between 0.15 and 0.85.
   - Changes of the bond graph are events. Minima at least 4 kJ/mol deep
     between events are intermediates, and they split the path into
     elementary steps.
   - The highest frame of each step is its transition-state guess.

Output per reaction:
- `frames.xyz`: all frames, viewable as an animation;
- `profile.csv`: one row per frame;
- `result.json`: mechanism, steps, partial bonds at each TS, barriers.

```bat
set OSP_XTB=C:\workspace\osp-deps\xtb\Library\bin\xtb.exe
python tools\mechscan\mechscan.py scan --class n_alkyl --el CBr --nu CNC --out runs\mebr
python tools\mechscan\mechscan.py bench --out runs\bench
python -m unittest discover -s tools\mechscan -p "test_*.py"
```

It needs xtb plus a Python with RDKit and NumPy (the rxnmodel environment).

## Reference mechanisms

`refs.py` queries the Strata chemistry search:
`POST $OSP_STRATA_SEARCH` with
`{"query", "limit"}`. It is LAN only and needs no credentials; set
`OSP_STRATA_SEARCH` to its address (no default; without it citations are reported as unavailable).

Each expectation states what a textbook says in words, the query that finds
the passage, and the required source. The benchmark re-runs the query and
stores the citation (title, page, URL, licence). The texts are
CC BY-NC-SA 4.0: OSP cites them and never copies them.

The search index splits tables into chunks, so numerical relative rates
can't be retrieved. M1 therefore checks **orderings and mechanism types**.
The knowledge base has no text on Pd cross-coupling (checked 2026-12-01), so
the Suzuki expectation is unreferenced until a source is added.

## Results (benchmark run of 2026-12-01, Apache)

**Setup.** 17 reactions, GFN2-xTB 6.8.0 with ALPB solvent. Run time was
17 to 147 s per reaction with 2 workers × 2 threads; the Pd cases are the
slowest. "Barrier" is the highest point minus the encounter complex, in
kJ/mol, on the better of the two paths. It's an upper bound from relaxed
scans, not a TS energy (that comes in M2).

| Reaction | Mechanism found | Barrier | Path (other path) |
|---|---|---|---|
| Me2NH + CH3Br | concerted | 49.9 | sequential (synchronous 114) |
| Me2NH + EtBr | concerted | 64.8 | sequential (105) |
| Me2NH + iPrBr | concerted | 110.2 | synchronous (sequential 234) |
| Me2NH + neopentyl Br | concerted | 129.5 | synchronous (sequential 240) |
| PhO− + CH3Br | concerted | 29.6 | sequential (99) |
| PhO− + EtBr | concerted | 39.2 | sequential (83) |
| PhO− + iPrBr | concerted | 54.6 | sequential (83) |
| Me2NH + PhCl | concerted | 90.9 | sequential |
| Me2NH + 3-nitro-PhCl | concerted | 64.3 | sequential |
| Me2NH + 2-nitro-PhCl | **stepwise**, 1 intermediate | 49.5 | sequential |
| Me2NH + 4-nitro-PhCl | concerted | 21.9 | sequential |
| Me2NH + 2,4-dinitro-PhCl | **stepwise**, 1 intermediate | 33.0 | sequential |
| MeNH2 + acetyl chloride | stepwise | < 5 (barrierless) | sequential |
| MeNH2 + benzoyl chloride | concerted | < 5 (barrierless) | sequential |
| PhBr + Pd(PMe3)2 | concerted (Pd–C and Pd–Br form as C–Br breaks) | 18.9 | sequential |
| 4-MeO-PhBr + Pd(PMe3)2 | concerted | 20.9 | sequential |
| 4-NO2-PhBr + Pd(PMe3)2 | concerted | 13.1 | sequential |

**Checks against the references: 16 of 19 agree.**

| Expectation | Agree | Reference |
|---|---|---|
| SN2 steric order: methyl < ethyl < isopropyl; neopentyl slower than ethyl | 3/3 | McMurry Ch 11, p363 |
| Same order for phenoxide (Williamson) | 2/2 | McMurry Ch 11, p363 |
| SN2 is one step without intermediates | 3/3 | McMurry Ch 11, p361 |
| SNAr: ortho/para nitro activate, meta does not; dinitro fastest | 3/4 | McMurry Ch 16, p561 |
| SNAr goes through an anion intermediate | 1/2 | McMurry Ch 16, p565 |
| Amide formation goes through a tetrahedral intermediate | 1/2 | McMurry Ch 21, p768 |
| Pd oxidative addition is concerted | 3/3 | none in the knowledge base |

What the run shows:
- **Steric and activation trends come out right**, including the effect of
  branching one carbon away (neopentyl). The electronic effect of the
  substituents also comes out right: 4-nitro is far below 3-nitro and
  below PhCl; EWG Ar–Br adds faster to Pd than EDG Ar–Br.
- **Both scan paths are needed.** For hindered SN2, the sequential path
  forces a five-bonded carbon and overestimates the barrier about twofold.
  The synchronous path halves it. Elsewhere the sequential path is far
  lower.
- **SNAr mechanism disagreements look like chemistry, not code.** The
  scans find Meisenheimer intermediates only for the most activated rings
  (2-nitro, 2,4-dinitro). Moderately activated rings come out concerted.
  This matches the finding that many SNAr reactions with Cl/Br leaving groups
  are concerted (Kwan, Jacobsen et al., Nature Chemistry 2018). It's a
  known limit of the textbook two-step picture. The one ordering miss:
  2,4-dinitro (33.0) came out above 4-nitro (21.9), likely from the ortho
  nitro group's steric clash on the sequential path.
- **Amides:** at this level, the addition of an amine to an acyl chloride is
  nearly barrierless (a hump of about 4 kJ/mol), and the tetrahedral
  adduct isn't always a minimum. Without a base, HCl can't leave, so the
  product stays an ion pair. The class needs explicit proton transfer and
  DFT (M2).
- **Absolute barriers aren't validated yet.** The search can't return
  numerical rate tables, and no literature ΔG‡ list is curated yet. xTB is
  known to underestimate SN2 barriers; the M2 DFT and TS refinement
  address both.

## Limits and next steps (M2)

- Scans give upper bounds. M2 adds TS optimisation (Sella), frequencies,
  IRC, PySCF DFT on the runner pool, and Psi4 SAPT along the approach.
- One conformer and one orientation per reaction. CREST conformers and
  several orientations come in M2.
- No explicit proton transfer, base or solvent molecules. That affects
  amide coupling and the amine products (left as ammonium salts).
- Suzuki covers oxidative addition only. Transmetalation and reductive
  elimination come in M3, and a knowledge-base source for Pd coupling is
  still needed.
- A curated list of experimental ΔG‡ values is needed for absolute
  validation.
