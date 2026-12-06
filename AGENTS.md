# OSP development instructions

## Scope and architecture

- Read [README.md](README.md), [PLAN.md](PLAN.md), and the guide for the area being changed. Record validation in [docs/RUN-LOG.md](docs/RUN-LOG.md).
- Use C++20 for application code and CMake for build integration. Keep the existing Python workflows for scientific engines and mechanism analysis. Prefer C++ or Rust for new standalone native tools when the project needs them.
- Keep the chemistry and route core dependency-light and offline by default. Reuse the existing opt-in network seams. OpenSSH process execution belongs in the `osp_engines` adapter. Keep Qt, RDKit, CUDA, engine executables, model endpoints, and external clusters optional.
- Preserve existing CLI and GUI entry points and result formats unless the task changes them. Use the existing test framework and offline fixtures for deterministic validation.

## Chemistry evidence

- Use curated low-risk examples. Label synthetic fixtures, experimental observations, and computed results with their sources and applicable conditions.
- Keep unconverged jobs and missing evidence explicit. Preserve calculation method, basis, solvent, charge/spin, geometry, timestamps, and solver status where available.
- Treat scanned geometries as candidates until convergence, frequency, and connectivity evidence supports the assigned role. Preserve partial bond orders along reaction paths and evaluate formal valence at stable structures.
- Compare changes to calculation defaults on paired cases with compatible conditions and report verification, accuracy, and compute cost separately. Use grouped holdouts for claims of transfer to unseen reactions.
- Preserve license, attribution, and allowed-use metadata when moving reference material or preparing a training export.

## Build and compute

- Run `cmake -S . -B build -DOSP_BUNDLE_REACTION_DB=OFF`, `cmake --build build`, and `ctest --test-dir build --output-on-failure` for relevant native changes. Test the Qt/RDKit configuration when editing the editor or codec.
- Use the existing mechanism unit suite for changes under `tools/mechscan`. Run it from that directory with the chemistry environment activated using `python -m unittest test_mechscan`.
- Exercise remote transport behavior with test doubles or a controlled test endpoint. Use only authorized accounts and allocations for real submissions. Record the site, allocation label, job ID, resource request, and outcome in the private run record when executing real jobs.
- Use OpenSSH configuration, environment variables, or private files for credentials. Keep tokens, keys, real account identifiers, unpublished inputs, and generated engine output out of Git and container contexts.
- Record the checks actually performed, their outcomes, and any required site-specific validation. Keep historical receipts identifiable and preserve the conditions behind scientific comparisons.
