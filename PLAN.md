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
