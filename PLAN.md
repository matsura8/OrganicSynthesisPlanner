# Organic Synthesis Planner

## Primary research goal

OSP aims to use AI to choose and combine methods from open-source
computational chemistry suites for the question at hand. The workflow will
record reaction conditions, products, byproducts, and mechanisms documented in
the research literature. It will benchmark methods against experimental and
reference data and record calculation settings, uncertainty, and runtime. OSP
will use pattern recognition across these records to choose more efficient
methods for future calculations, future reactions, and build confidence in
calculations for novel reactions.

Choose calculation recipes according to the molecule, reaction class,
available evidence, and accuracy needed for the decision. Compare inexpensive
screening with higher-level calculations where reference data justify the
additional cost.

1. **Advance retrosynthetic planning.** Use reaction precedents and computed
   evidence to evaluate candidate disconnections and rank multistep routes.
2. **Determine mechanisms.** Compare candidate pathways, intermediates,
   transition states, and activation barriers against appropriate evidence.
3. **Reduce thermodynamic and process energy costs.** Use calculated
   thermodynamic quantities to screen alternatives, and evaluate batch heating
   and cooling duties under comparable conditions.
4. **Increase yields.** Evaluate whether computed descriptors and model-guided
   method choices improve the prioritization of higher-yield candidates on
   held-out experimental data.
5. **Find novel reactions.** Propose and rank candidate transformations for
   experimental validation, with provenance and uncertainty attached.

Evaluate method selection against fixed computational recipes. Track accuracy,
runtime, convergence, uncertainty, and the experimental or numerical references
used to judge each result. Use the calibration milestone below to define
when a method choice is supported.

## Project and first draft

Build a cross-platform, local-first C++20/CMake application in its own folder on the Windows build host. Keep all project source in this new Git repository. Use Qt 6 Widgets and RDKit C++ for the desktop workbench. Plan Apache-2.0 source licensing and publish a dependency and data license manifest. Keep the core buildable with no network and make GUI/scientific dependencies optional at configure time. Only use curated low-risk educational examples throughout development.

Implement this first draft end to end: a dependency-light C++ core and command-line demo showing route comparison using explicitly synthetic fixtures, a native Qt shell if Qt is locally available, and CTest checks. Represent stereochemistry explicitly in the molecule input contract and leave real parsing to an RDKit adapter. Implement user-selectable reagent cost, energy, and step-count ranking with unknown values kept explicit. Implement the safer-reagents toggle as a data-driven filter with unknown hazard status visible. Keep all chemistry and real-world property values in this milestone as illustrative synthetic fixture data, never present placeholders as predictions. Include sensible handling of ties, missing values and no eligible routes. Document how to build on Windows, Linux, and macOS and exactly what was exercised. Commit the completed scaffold to the local repo.

## Full application roadmap

1. Qt editor with stereo-aware drawing, editing and round-trips for SMILES and MOL/SDF. RDKit C++ molecular representation, CAS checksum and source-aware DSSTox/PubChem lookup with offline cache. CAS Common Chemistry is optional and must respect the API terms. Account for salts, mixtures, unknown stereo and ambiguous matches.
2. C++ multistep route graph for a curated supported chemistry scope, review-based evidence and bounded search. Show distinct routes and all four user objectives, evidence gaps, stage counts, and inventory/price provenance. Add local RAG with source and operation-specific permissions for ORD, Lowe and permitted open literature.
3. Per-step chemoselectivity, competing-site flags, solvent/impurity evidence and LC/distillation feasibility. Keep experimental, computed and predicted data distinct. Separate molecular enthalpy/barriers from batch-dependent heat added, heat removed, peak cooling demand and purchased utility energy including purification.
4. Typed isolated adapters for RDKit, tblite/xTB and CP2K. Multicore scheduling and optional CUDA. Plan the independent opt-in C++ compute worker with typed jobs, authenticated transport, resource limits, retry and result-validation semantics. Keep private inputs local by default.
5. Optional local evidence assistant and chemistry specialist via configurable inference adapter. The workstation where Codex is being used will host ether0 Q6_K, llama.cpp GPU offload auto, 16,384 context, one slot, Flash Attention and Q8_0 K/V cache, with 32,768 context as a measured secondary profile. Keep the first draft deterministic and use a test double for adapter tests. Before requesting live inference, notify the operator that model integration is ready. Keep the endpoint private and configurable. No training or public publishing in this task.

Use Windows's programming terminal for source changes and validation. Report final paths, local Git commit, tests, and next milestone.

## ORD-validated computational chemistry calibration

Place this milestone after the calculation adapters and before learned route ranking. Use reviewed low-risk reaction families and versioned open-source engines.

- **Evidence.** Read the pinned ORD snapshot using its DATASETS.jsonl and SNAPSHOT.json manifests. Treat reported product, conversion, selectivity, and yield as outcome evidence with assay and citation. Separate experimental, patent-derived, missing, and computed observations. Validate barriers and energies against matched kinetics, thermochemistry, or high-level references such as suitable GMTKN55 cases. Do not infer barriers from yields or treat a proposed mechanism as measured.
- **Recipe search.** Compare tblite/xTB screening, CP2K/Psi4 DFT and available wavefunction reference methods. Record engine, functional, basis, dispersion, solvent, charge/spin, conformers, numerical convergence and thermal corrections. Match species, conditions and standard states. Record failures, error and wall time.
- **Pattern recognition.** Implement an interpretable C++ method ranker using molecular and reaction descriptors, SCF convergence, spin diagnostics where applicable and reference applicability. Learn when to rerank, escalate or abstain. Compare against fixed screening, DFT and wavefunction baselines. Tune selector settings first. Keep upstream engines as controls; isolate any justified engine patches and test them for regressions.
- **Evaluation.** Deduplicate and hold out papers, patent families and related scaffolds as groups. Score outcome/selectivity ranking on curated experimental records and numerical barrier/energy error on matched reference data. Report runtime, convergence, uncertainty and abstention. Promote only on held-out gains or lower cost at comparable accuracy. Expose confidence and fall back to a validated recipe where coverage is insufficient.

Sources: https://docs.open-reaction-database.org/en/latest/data.html and https://goerigk.chemistry.unimelb.edu.au/research/the-gmtkn55-database/

## Mechanism-search refinements (M2b and M3)

These tests extend the [mechanism milestones](docs/MECHANISM-SCAN.md). Run the two M2b comparisons first.

1. **M2b — Diagnose and correct search-mode drift.** Measure the overlap between Sella's lowest-curvature mode and the direction implied by the declared forming and breaking bonds. Compare standard Sella with bond-guided steering on low-overlap cases. Use the unverified `amide_bz` pathway as a failure case and the verified `sn2_et` pathway as a control. Match the seed geometry and DFT settings. Compare intended endpoint recovery and total DFT gradient calls, including retries. Test transfer from the published surface-catalysis benchmark to OSP's solution chemistry. [Bond-Aware Sella](https://doi.org/10.1038/s41524-026-02228-1)
2. **M2b — Compare starting-Hessian cost.** On the same seeds, compare the full finite-difference starting Hessian with a lower-level Hessian or partial-curvature estimate. Record starting-Hessian cost, optimization calls, elapsed time and verified pathway recovery. Use the same final DFT frequencies and endpoint checks for both arms. Adopt a cheaper start only if it lowers total cost at comparable pathway recovery. [HORM](https://arxiv.org/abs/2505.12447) · [VASP force-field lecture](https://www.youtube.com/watch?v=bzzHpTBwxbA&t=2596s)
3. **M2b to M3 — Test solvent-dependent pathway changes.** For selected piperidine SNAr discrepancies, reoptimize the candidate intermediate and check both saddle endpoints in each solvent. Compare intermediate existence, endpoint connectivity and barrier shifts on the same reference basis. Record changes between concerted and stepwise pathways separately from barrier shifts. Use the results to select cases for explicit-solvent follow-up in M3. [ORCA solvent comparison](https://www.youtube.com/watch?v=v8rqV1rFCNU&t=197s)
4. **M3 — Benchmark paired substitution and elimination channels.** Choose low-risk reference cases with both SN2 and E2 candidates from the same reactants. Match solvent, temperature, standard state and reactant reference. Record recovery of each verified channel, the barrier difference and agreement with the reference ordering where available. Report unresolved ordering when the difference falls within the established method error. [Reaction-QM, pp. 2–4 and ref. 65](https://doi.org/10.1038/s41597-026-07325-w)

For M2b pathway quality, track forming and breaking contacts by distance and bond order. Confirm a graph change on consecutive frames and use persistent unexpected formation without progress on the declared edits to flag drift. Prefer an already evaluated alternative that completes the declared edits without drift. List scan-only minima as candidates. Promote a relaxed intermediate only after minimum and charge-aware valence checks, and keep ambiguous or unsupported graphs as candidates.

For the local-to-ACCESS comparison, record workflow and case versions, fresh starts or checkpoint resumes, pathway verification, gradient calls, elapsed time and Anvil billed units where applicable. Compare identical workflows across hosts to measure throughput. Compare baseline and refined workflows on paired cases to measure pathway recovery and compute cost.

The [SSH/Slurm connector](docs/EXTERNAL-SLURM.md) provides job staging, scheduling, status, cancellation and retrieval for external resources. The first site milestone is a small authenticated run on the intended allocation, followed by a matched local-to-ACCESS benchmark with verified outputs and billed units.

## M3 reaction feasibility and training data

Given reactants and stated conditions, OSP should propose chemically plausible products, identify competing sites and pathways, and show the evidence behind each assessment. Use the same assessment for proposed steps in route search. Start with the curated SN2, E2, SNAr and acyl-substitution scope. Use the first ACCESS award for calculations, benchmark validation and data refinement. Model training is a later milestone.

- [ ] Enumerate atom-mapped forward candidates with versioned reaction templates and RDKit in the C++ reaction library. Reuse ORD precedent lookup and the existing route evidence interface. Include competing sites, stereochemical alternatives and pathway types when supported by the reaction family.
- [ ] Check atom and total-charge balance for fully specified reactions and charge-aware valence for stable species. Preserve partial bond orders along the pathway. Mark missing conditions, uncertain structures and unsupported families as unresolved.
- [ ] Rank candidates with interpretable scores using matched precedent, the local reaction environment, and solvent, temperature, base and other relevant conditions. Record the conditions, evidence and rule version for every ranking. Show experimental observations and computed support as distinct evidence.
- [ ] Send uncertain or closely ranked pathways through the existing xTB and DFT workflows. Compare barriers from a common reactant reference under matched conditions and verify transition-state endpoints before assigning mechanistic support. Record optimization failures as search outcomes. Record reported nonreaction or a disfavored pathway only within its tested conditions and evidence limits.
- [ ] Store each candidate, including lower-ranked and unverified alternatives, with atom mapping, conditions, candidate-generation rule, method settings, verification status, experimental outcome if available, and links to citations and saved calculation frames. Retain unsuccessful calculations for learning when a search method needs a different seed or level of theory.
- [ ] Benchmark on grouped, held-out reaction families or scaffolds and papers or patent families, as appropriate to the generalization claim. Compare against precedent-only and fixed-recipe baselines on the same cases. Measure recovery of the observed product among candidates, top-ranked product and site agreement, and compute cost and abstention rate. Add evidence-supported rule changes after paired review.
- [ ] Export a versioned dataset with reproducible split assignments and provenance. Define separate model targets for experimental product or site ranking and for calculation routing. Mark computed support, missing outcomes and verified experimental negatives explicitly so a future model can learn from the appropriate evidence for each target.

The first benchmark should include both SN2 and E2 candidates from the same reactants and an SNAr substrate with two candidate substitution sites. Use the results to check whether the planner recovers experimentally observed products, explains close calls, and spends calculation time on the cases where it changes the assessment.
