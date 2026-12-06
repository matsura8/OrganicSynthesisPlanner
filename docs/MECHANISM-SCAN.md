# Mechanisms from approach scans (OSP-MECH-01, milestone M1)

**Question.** Put two reactants in space and bring them together. Compute
electron structure along the way: energy, HOMO/LUMO, dipole, charges, Fukui
indices and bond orders. Let bonds break and form freely. Can that give the
mechanism (concerted or stepwise, transition states, intermediates) and
barriers that rank reactions correctly?

M1 is the first of five milestones (M1 and M2 are done). M1 covers relaxed scans at the GFN2-xTB
level for the five reaction classes of OSP-RXN-02, checked against textbook
mechanisms from the Strata knowledge base. Later milestones:
- **M2:** transition-state optimisation, frequencies and IRC; PySCF DFT; Psi4
  SAPT along the approach.
- **M2c (after M2b; owner, 2026-12-02):** truncate molecules before the
  computation. Shorten unbranched saturated chains away from the reacting
  atoms, cap with H, keep a cut only if the xTB barrier of the full molecule
  is reproduced (proposed limit 2 kJ/mol), and record every cut. Owner rule:
  compare with prior full results first, and truncate only where the effect
  is negligible. See "Truncation and charge" below.
- **M3:** metadynamics for unknown mechanisms; optional CP2K
  explicit-solvent dynamics. Includes a **competition step** (owner,
  2026-12-03): compare the barriers of rival paths from the same reactants
  (substitution or elimination, different sites) and report which is favoured
  and whether the difference exceeds the expected error.
  The comparison runs at the **reaction temperature** (owner, 2026-12-03),
  because the favoured path can change with heating. `temperature.py` gives the
  barrier, activation enthalpy and entropy and the rate at any temperature from
  the frequencies saved by `dfts.py`; the solvent model stays at 25 C.
  **Method selection** (owner, 2026-12-03): the sensitivity rules of M2b decide
  which calculations each reaction needs. Order: finish M2b, then M3.
- **M4:** barriers as rxnmodel descriptors; `osp_cli` integration; viewer.
- **M5:** output a visual diagram (picture) of a completed mechanism
  (owner request, 2026-12-02).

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
`POST http://127.0.0.1:18402/search` with
`{"query", "limit"}`. The default targets a local Strata service. Set
`OSP_STRATA_SEARCH` to override the address.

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

## M2: verified transition states, DFT and SAPT (OSP-MECH-02)

### Environment

M2 runs in Linux, which is also what the runners use. On Apache that means
WSL Debian, with one conda-forge environment built by micromamba
(`~/osp-mech`):

| Package | Version | Role |
|---|---|---|
| xtb | 6.8.0 | GFN2-xTB energies, forces, Hessians |
| ASE | 3.30.0 | atoms and calculator interface |
| Sella | 2.6.0 | saddle-point optimisation and IRC |
| PySCF | 2.15.1 (+ pyscf-dispersion) | DFT |
| Psi4 | 1.11 | SAPT0 |
| CREST | 3.0.2 | conformers (installed; not needed by the small benchmark molecules) |
| RDKit | 2026.09.3 | structures |

```bash
micromamba create -p ~/osp-mech -c conda-forge python=3.12 xtb ase sella pyscf psi4 crest rdkit numpy scipy geometric
~/osp-mech/bin/python -m pip install pyscf-dispersion
export OSP_XTB=~/osp-mech/bin/xtb PATH=~/osp-mech/bin:$PATH
python tools/mechscan/mechscan.py bench --out runs/m2 --orientations 3 --refine all --dft all --sapt all
```

### What M2 adds

- **Orientations** (`--orientations N`). Variant 0 is the least crowded
  spin about the approach axis. Further variants turn the partner by 120°
  and, for attack on a plane (ring, carbonyl, Pd), alternate faces. Both
  scan paths run for every orientation, and the lowest highest point wins.
- **Transition-state refinement** (`refine.py`), per elementary step:
  - Sella optimises the scan's highest frame to a saddle point
    (GFN2-xTB forces via `xtbase.py`, same solvent);
  - `xtb --hess` gives the frequencies and the RRHO free-energy correction
    at 298.15 K;
  - a short Sella IRC runs down both sides (at most 40 steps of 0.25), then
    each end is freely optimised with `xtb --ohess`.

  A step is **verified** when the saddle converged, has exactly one
  imaginary mode, and the two IRC minima differ in the bonds the step forms
  and breaks. A mode under 50 cm⁻¹ is flagged as soft, meaning a nearly
  flat saddle. Barriers from the separated reactants include the
  1 atm → 1 M standard-state change (−7.9 kJ/mol).
- **DFT** (`dft.py`). PySCF single points at the xTB stationary points
  (DFT//xTB):
  - level: ωB97X-D3BJ/def2-SVP with density fitting, def2 ECP for Pd;
  - solvation: IEF-PCM with the solvent's dielectric constant;
  - free energies: G = E(DFT) + G_RRHO(xTB);
  - per point: Mayer bond orders of the bonds that change, Mulliken
    charges, dipole, HOMO/LUMO;
  - per TS: a density-difference cube, ρ(TS) − ρ(electrophile) − ρ(partner)
    at the TS geometry (`dft/ts1_deltarho.cube`).

  **Deviation from the plan:** SMD isn't compiled into the conda-forge
  PySCF build (its non-electrostatic part raises an error), so solvation
  is electrostatic PCM.
- **SAPT** (`sapt.py`). Psi4 SAPT0/jun-cc-pVDZ in the gas phase on up to six
  approach frames where the forming bond's Wiberg order is still below 0.1.
  This is the encounter region; SAPT isn't valid once the bond forms.
  - It splits the attraction into electrostatics, exchange, induction and
    dispersion.
  - Systems with Pd are skipped, because Psi4's SAPT needs all-electron
    basis sets.

### First results (single reactions)

**SN2, Me2NH + CH3Br:**
- Verified TS (one mode at −469 cm⁻¹; the IRC connects the encounter
  complex and the ion pair).
- ΔG‡ from the separated reactants (1 M): 74 kJ/mol with xTB, **83 kJ/mol
  with DFT**. From the encounter complex: 66 (xTB) and 69 (DFT).
- Mayer bond orders at the TS: C–N 0.39, C–Br 0.47.
- SAPT from 3.2 to 2.5 Å: electrostatics grows from about −18 to
  −54 kJ/mol and stays the largest attraction, ahead of dispersion and
  induction. Exchange repulsion grows faster (25 → 105 kJ/mol) and turns
  the total positive at 2.5 Å, just before the scan's bond orders start to
  change.

**SNAr, Me2NH + 2,4-dinitrochlorobenzene:**
- Both steps verified: the Meisenheimer intermediate is a real minimum.
- Addition: ΔG‡ 4 kJ/mol from the complex, a soft −29 cm⁻¹ mode, so
  nearly barrierless.
- Chloride loss: 15 kJ/mol (−80 cm⁻¹).
- Four orientations gave scan peaks between −46 and −25 kJ/mol; the
  lowest was kept.

### Benchmark (run of 2026-12-01, WSL Debian on Apache, 8 cores)

**Setup.** All 17 reactions, 3 orientations each, TS refinement for all.
DFT ran on 9 reactions covering every class and the key orderings, and SAPT
on 4 (Pd systems excluded). Total time was about 5 h. Per reaction:

| Stage | Time |
|---|---|
| Scan | 19–330 s |
| Refinement | 1.5–30 min |
| DFT | 11–92 min (Pd slowest) |
| SAPT | 2–14 min |

**Barriers.** Energetic span in kJ/mol: each verified TS above the lowest
state before it (separated reactants at 1 M, encounter complex or
intermediate). The highest span is the rate-limiting barrier.

| Reaction | Mechanism | TS status | Scan | xTB ΔG‡ | DFT ΔG‡ |
|---|---|---|---|---|---|
| Me2NH + CH3Br | concerted | verified | 49.9 | 74.4 | 82.7 |
| Me2NH + EtBr | concerted | verified | 64.8 | 92.0 | 93.4 |
| Me2NH + iPrBr | concerted | verified | 103.3 | 109.1 | 102.2 |
| Me2NH + neopentyl Br | concerted | verified | 129.5 | 133.0 | – |
| PhO− + CH3Br | concerted | verified | 30.1 | 37.9 | 80.3 |
| PhO− + EtBr | concerted | verified | 38.2 | 45.3 | – |
| PhO− + iPrBr | concerted | verified | 54.6 | 60.5 | – |
| Me2NH + PhCl | concerted | verified | 90.9 | 127.7 | – |
| Me2NH + 3-nitro-PhCl | concerted | verified | 64.3 | 99.6 | 138.9 |
| Me2NH + 2-nitro-PhCl | concerted | verified | 22.3 | 45.4 | – |
| Me2NH + 4-nitro-PhCl | concerted | verified | 22.6 | 54.1 | 101.1 |
| Me2NH + 2,4-dinitro-PhCl | stepwise (Meisenheimer) | failed / verified | 0.0 | 14.8 | not defined (see below) |
| MeNH2 + acetyl chloride | stepwise | barrierless / verified | 0.0 | 8.9 | 24.4 |
| MeNH2 + benzoyl chloride | concerted | failed | 0.0 | – | – |
| PhBr + Pd(PMe3)2 | concerted three-centre | verified | 18.9 | 15.7 | 62.0 |
| 4-MeO-PhBr + Pd(PMe3)2 | concerted | verified | 21.0 | 17.2 | – |
| 4-NO2-PhBr + Pd(PMe3)2 | concerted | verified | 13.0 | 11.8 | – |

**Checks against the references.**

| Level | Agree | Rate |
|---|---|---|
| Scan | 17/19 | 89 % |
| Verified xTB TS | 17/19 | 89 % |
| DFT (subset) | 12/14 | 86 % |

The historic DFT row used DFT for barrier ordering and inherited the scan
verdict for mechanism labels. New reports count a mechanism in the DFT
column only when independently verified DFT pathway evidence is present.
Scores over the original mixed-evidence cohort should retain that label
when reproduced for comparison.

Transition-state steps: 16 of 19 verified (84 %), 1 barrierless, 2 failed.

The two misses are the same at every level:
- **4-nitro SNAr comes out concerted**, where the textbook says stepwise.
  This agrees with Kwan, Jacobsen et al. (Nature Chemistry 2018): most SNAr
  reactions with Cl/Br leaving groups are concerted, and Meisenheimer
  intermediates are a minimum only on strongly activated rings. That is
  what the scans find (stepwise only for 2,4-dinitro).
- **Benzoyl chloride + amine shows no tetrahedral intermediate.** Its TS
  refinement failed, and the model has no base for the proton.

**What the levels show.**
- **Orderings.** Steric order (methyl < ethyl < isopropyl < neopentyl),
  nitro activation (4-nitro < 3-nitro < H) and aryl substituents in
  oxidative addition (NO2 < H < OMe) agree at every level where computed.
  DFT keeps the SN2 series (83 < 93 < 102) and the nitro effect (101 vs
  139).
- **Where xTB is unreliable, and DFT corrects it:**
  - Anionic SN2: xTB gives 38 for phenoxide + CH3Br, DFT 80.
  - The Pd–arene precomplex: xTB binds it by about 115 kJ/mol, DFT has it
    unbound (+44). The DFT oxidative-addition barrier is 62 against 16 at
    xTB. Mayer orders at the TS: C–Br 0.52, Pd–Br 0.53, Pd–C 0.60, a
    three-centre TS.
- **Dinitro SNAr at DFT.** The xTB chloride-loss TS falls below the xTB
  intermediate on the DFT surface, so DFT//xTB gives no barrier for that
  step. The highest DFT point is the addition region (55 kJ/mol, with the
  Meisenheimer complex at 52), but the xTB saddle for the addition did not
  refine (soft −44 cm⁻¹ mode). Settling it needs a TS search at the DFT
  level.
- **Amide (acetyl chloride).** The IRC from the first saddle stays in the
  adduct basin, so the amine addition is barrierless and the reactant
  complex is the tetrahedral-type adduct. Chloride loss costs about 2 kJ/mol
  at DFT.

**SAPT0 along the approach** (gas phase, kJ/mol, closest frame before the
bond forms):

| Reaction | Distance (Å) | Electrostatics | Exchange | Induction | Dispersion | Total |
|---|---|---|---|---|---|---|
| Me2NH + CH3Br | 2.42 | −66 | +131 | −21 | −26 | +18 |
| PhO− + CH3Br | 2.43 | −78 | +90 | −35 | −20 | −43 |
| Me2NH + 4-nitro-PhCl | 2.81 | −34 | +69 | −9 | −34 | −7 |
| MeNH2 + acetyl chloride | 2.81 | −41 | +46 | −8 | −16 | −19 |

- Electrostatics is the largest attraction in all four.
- The phenoxide adds strong induction (an anion polarising the substrate)
  and stays bound all the way in. The neutral amine with CH3Br turns
  repulsive at about 2.5 Å, where exchange overtakes everything, and that's
  where bonds start to change.
- For SNAr, dispersion equals electrostatics from 3.2 to 2.8 Å: the amine
  stacks over the π system before electrostatics takes over.

## M2b: anions, DFT on the pool, curated kinetics (in progress, 2026-12-02)

See the [development plan](../PLAN.md#mechanism-search-refinements-m2b-and-m3) for the M2b search-mode and starting-Hessian comparisons and the M3 pathway benchmarks.

### DFT on the runner pool (OSP-COMPUTE-10)

- **The `pyscfprops` pool job** carries its own structures and runs PySCF
  single points with gradients, Mayer orders and charges. See
  [RUNNER-DOCKER.md](RUNNER-DOCKER.md).
- **Pool client.** `pool.py` submits the jobs; `dft.py` and `dfts.py` use it
  when `OSP_DFT_POOL=host:port` is set. From WSL it calls the Windows
  `osp_cli.exe` (set `OSP_CLI`, `OSP_WORKER_TOKEN_FILE_WIN`, and
  optionally `OSP_POOL_TMP`).
- **Rollout (2026-12-01):** the coordinator on Apache and all four runners
  run it. Pool results match local PySCF to 1e-10 Eh. An 8-structure
  ωB97X-D3BJ/def2-SVPD gradient batch took 52 s across the pool, against
  155 s per structure on Apache.
- **Functional name.** `wB97X-D3BJ` is the Najibi-Goerigk functional.
  Plain `wB97X` plus `d3bj` is a different functional (0.18 Eh apart for
  phenoxide), so the pool refuses plain `wB97X`.

### GPUs

- **GPU4PySCF's GPU libxc** (every GGA, meta-GGA and hybrid functional) needs
  concurrent managed-memory access.
- **GPUs under WSL2, including Docker Desktop on Windows, lack it.** On
  zen5 (RTX 4080, sm_89) the XC kernels crashed with a segmentation fault;
  HF and LDA still ran.
- **The PySCF runner now checks** `cudaDevAttrConcurrentManagedAccess` and
  reports the GPU as unusable, with a note, instead of crashing and
  falling back on every job.
- **Usable GPU for DFT today:** only Strata's A4000 (native Linux).
  winserver's P4000 is below sm_70.

### DFT transition states (`dfts.py`)

- **Search.** Sella with DFT forces, each force call one pool job. The TS,
  the reactant complex and both separated reactants are optimised in
  parallel.
- **Starting Hessian.** Saddle searches start from a finite-difference DFT
  Hessian built in one parallel pool batch (`fdhess.py`, 6N gradients).
  Without it, Sella's serial curvature exploration took about 45 min for
  25 atoms.
- **Frequencies and thermochemistry.** Finite-difference Hessians at every
  stationary point, in the same solvent model. RRHO at 298.15 K with soft
  modes raised to 100 cm⁻¹, 1 M standard state.
- **Verification.**
  1. Sella converged.
  2. Exactly one imaginary mode under -50 cm⁻¹.
  3. Short downhill optimisations from TS ± 0.15 Å along that mode end in
     basins that differ in the bonds the step forms and breaks.
- **Resume.** Sella trajectories are saved (`*.traj`), and a rerun
  continues from the last geometry.
- **Anions** use def2-SVPD (diffuse functions) automatically.

### Pathway bond tracking and intermediate checks

The scan records distances and Wiberg orders for the expected bond changes.
Two consecutive frames confirm a change in the bond graph. Partial contacts
remain visible, and persistent unexpected formation during a stall is flagged
as possible drift. An already evaluated clean path that completes the expected
edits takes precedence over a drifting candidate. Pooled DFT records the same
diagnostics from the Mayer orders already returned at optimizer steps.

A scan minimum is a candidate. To list an intermediate as verified, the xTB
endpoint must converge, pass the frequency minimum check and admit a valid
charge-consistent bond graph. Ambiguous or unsupported connectivity remains a
candidate. DFT reports a corresponding check for optimized and frequency-tested
intermediate starting complexes where their Mayer data are available.

### CCSD(T) check (`ccsdt.py`)

- **Method.** DF-CCSD(T)/aug-cc-pVDZ (Psi4) against ωB97X-D3BJ on
  identical xTB geometries, gas phase.
- **Resume.** Each finished point is cached (`ccsdt/points-cache.json`) and
  skipped on reruns.
- **Status.** The phenoxide + CH3Br TS point took 5.8 h on Apache; the
  other three points are pending.

### Curated experimental kinetics (`refs.CURATED`)

ΔG‡ values are computed from the published rate constants (Eyring, 1 M):

| Dataset | System | Use |
|---|---|---|
| Jutand, Eur. J. Inorg. Chem. 2003, 2017 | PhX + Pd(PPh3)4, DMF, 20 °C | ΔΔG‡(PhBr − PhI) = 23.7 kJ/mol |
| Abraham & Grellier, Perkin Trans. 2 1976, 1735 (Table 2) | Et3N + EtI in 9 solvents, 298 K | absolute Menshutkin barriers and solvent trend (90.5–104.3 kJ/mol) |
| Mancini, Martinez, Vottero & Nudelman, Perkin Trans. 2 1984, 1133 (Table 3) | piperidine + 2,4-dinitrochlorobenzene in 6 solvents, 25 °C | absolute SNAr barriers and solvent trend (71.4–79.3 kJ/mol); no base catalysis, so addition is rate-limiting |
| Fauvarque, Pflüger & Troupel, J. Organomet. Chem. 1981, 208, 419 | ArI + Pd0(PPh3)n, THF, 25 °C | Hammett ρ = +2 (4-NO2 −8.9, 4-OMe +3.1 kJ/mol vs PhI) |

**First result.** PhBr vs PhI: DFT 31.3 kJ/mol (+7.6), verified xTB TS
12.0 (−11.7), against 23.7 measured.

**Source texts.** The papers are in the Strata knowledge base (collection
`organic-chemistry-literature`, 32 PDFs). Values are cited, not copied.
The phenoxide reference (Cook et al. 1966) is not among them.

## Functional choice: first evidence (M2b, 2026-12-03)

Two independent checks agree. Both are small, so the rule below is provisional.

**Against measured barriers** (5 verified DFT transition states from two
reactions: Et3N + EtI in DMSO and THF, piperidine + DNCB in DMSO, DMF and
acetone; def2-TZVPD single points on the wB97X-D3BJ/def2-SVP geometries,
thermal corrections from the optimisation level, `optsens.py`):

| Functional | Mean error | MAE (kJ/mol) |
|---|---|---|
| M06-2X | 0.0 | 1.9 |
| wB97X-D3BJ | +7.9 | 7.9 |
| PBE0-D3 | -9.5 | 9.5 |
| B3LYP-D3 | -12.9 | 12.9 |

**Against DF-CCSD(T)/aug-cc-pVDZ** (phenoxide + CH3Br and sn2_me, gas phase,
same basis and xTB geometries, barriers from the complex and from the separated
reactants, `ccfunc.py`): MAE M06-2X 2.5, PBE0-D3 3.7, wB97X-D3BJ 9.5 (always too
high), B3LYP-D3 11.5 kJ/mol.

Other findings on optimised transition states: def2-SVP puts SNAr barriers
23-25 kJ/mol too low (def2-TZVP and TZVPD agree within 1.2 kJ/mol); the
piperidine activation entropy matches experiment (-168.7 against -167.8
J/(mol K)); SMD does not shrink the exaggerated Menshutkin solvent spread
obtained on xTB geometries.

**Provisional rule (main-group reactions, no metals):** optimise with
wB97X-D3BJ/def2-SVP (def2-SVPD when charged), then M06-2X/def2-TZVPD single
points. Not yet tested for Pd, anions against experiment, or other reaction
classes; the measured points cover only two reactions.

## Calibrated final barrier for piperidine SNAr (2026-12-03)

A verified first C–N addition saddle for piperidine with
2,4-dinitrochlorobenzene in acetone, DMF, DMSO, or THF gets an automatic
M06-2X/def2-TZVPD single-point refinement when the pool is available. The
workflow retains the original ωB97X-D3BJ/def2-SVP geometries and thermal
corrections. The JSON records the result separately as
`barrier_refinement`; `ts_from_separated_kj` preserves the original barrier
and the temperature sweep uses the original level. If a refinement fails,
the report retains the original value and records the failure.

Across the four supported solvent conditions, the refined barriers
(74.7, 74.2, 74.6, and 75.2 kJ/mol, respectively) had an absolute error
of 0.1–3.2 kJ/mol against the rate-derived 298.15 K barriers
([Mancini et al., 1984](https://doi.org/10.1039/P29840001133)). The
original errors were 15.2–19.5 kJ/mol. Chloroform regressed with the
same refinement. The calibration applies only to this pair of reactants,
the verified addition step, and the tested solvents. Other reactions,
charged fragments, metal-containing systems, and other solvents require
their own evidence.

## Dipole orientation on saved transition states

Run dipole_orientation.py with a verified dft_ts.json and an output path.
The calculation reports the DFT dipole of the transition state, the dipoles
of the neutral fragments at their frozen positions, their angle, and the
dipole change projected along each forming or breaking bond. The calculation
uses a common coordinate frame and the geometry recipe's solvent and basis.
It records the descriptors alongside the mechanism evidence and leaves the
barrier evaluation to the electronic-energy calculations.

## Truncation and charge (pilot for M2c, 2026-12-02)

Error in the GFN2-xTB reaction energy (kJ/mol) when a straight chain is
shortened, against the C8 chain (`truncation_study.py`):

| Centre | Medium | C1 | C2 | C3 | C4 | C5 | C6 |
|---|---|---|---|---|---|---|---|
| neutral (RBr + PhO-) | gas | -0.4 | -1.4 | -0.1 | -0.1 | 0.0 | 0.0 |
| neutral (RBr + PhO-) | DMF | +0.4 | -1.0 | +0.1 | -0.1 | +0.1 | -0.1 |
| anionic (RO- + MeBr) | gas | -11.7 | -7.1 | -3.9 | -1.7 | -0.8 | -0.3 |
| anionic (RO- + MeBr) | DMF | +14.4 | +2.8 | +1.2 | +1.3 | +1.0 | +0.6 |
| cationic (RNH2 + MeBr) | gas | +14.7 | +5.2 | +3.4 | +1.6 | +0.8 | +0.4 |
| cationic (RNH2 + MeBr) | DMF | -6.1 | -3.2 | -0.5 | -0.3 | 0.0 | +0.1 |

- **Charge on the chain's end matters.** Charged centres polarise the chain, so
  they need longer stubs than neutral ones, above all in the gas phase.
- **The charge of the reacting atom is not a sufficient test.** It is converged
  to 0.006 e at C3 while the gas-phase anion energy is still off by 3.9 kJ/mol.
  The test has to be an energy.
- **Starting rule (proposed):** keep at least C3 at neutral centres, C4 at
  charged centres in solvent and C5 in the gas phase; never cut a charged
  centre's alpha or beta carbon.
- **Limits of the pilot:** reaction energies, not barriers; one series per
  centre; straight chains; xTB only. Barriers, branched chains and a DFT
  cross-check come with M2c.

## Limits and next steps

- **Absolute barriers are not yet validated.** The checks are orderings and
  mechanism types. A curated list of experimental ΔG‡ values (Menshutkin,
  Williamson and SNAr kinetics) is needed. The Psi4 CCSD(T) reference
  energies agreed for the remaining reactions are not run yet.
- **DFT is single points on xTB geometries.** Where the xTB and DFT surfaces
  differ (dinitro SNAr), that gives no barrier. Next: Sella TS searches with
  PySCF forces for such cases.
- **Solvation is IEF-PCM, not SMD** (SMD isn't in the conda-forge PySCF
  build). SAPT is gas phase.
- **DFT runs locally in WSL**, not yet on the runner pool. The longest
  point (Pd) takes 25 min, so pool jobs (OSP-COMPUTE-08) are the next speed
  step.
- **No explicit proton transfer, base or solvent molecules.** This affects
  amide coupling and leaves amine products as ammonium salts. M3 adds
  explicit molecules and, optionally, CP2K dynamics.
- **One conformer per reactant.** CREST is installed, but the benchmark
  molecules have no flexible chains; conformers matter for real substrates.
- **Suzuki covers oxidative addition only.** Transmetalation and reductive
  elimination come in M3. The knowledge base still has no Pd coupling
  source.
