# Research engines with editable parameters (OSP-ENGINE-06)

The **Calculations** tab (and `osp_cli --research`) runs two quantum-chemistry
programs. Every setting of each program is a named parameter that you can
edit. The goal is to make studies of computational methods easy: change one
setting, rerun, and compare the results in one table. Each result keeps the
complete parameter set that produced it.

| Engine | What it is | License | How OSP runs it |
|---|---|---|---|
| **PySCF** | Ab initio and DFT: HF, DFT, MP2, CCSD, CCSD(T) | Apache-2.0 | Python + PySCF, through the bundled runner script `share/osp/engines/osp_pyscf_runner.py` (JSON in, JSON out) |
| **tblite** | GFN1/GFN2/IPEA1 xTB tight binding with implicit solvent models | LGPL-3.0 | the `tblite` program, as a separate process |

Both run as separate processes, with an argument list rather than a shell
command, an isolated scratch folder and a hard timeout. Free-text values
such as the functional or the basis are checked for allowed characters
before use. The PySCF runner passes them to PySCF as data and never runs
them as code.

## Parameters

`osp_cli --research-params pyscf` and `osp_cli --research-params tblite`
list every parameter with its default, its allowed values or range, and a
help line. The GUI builds its form from the same schema
(`src/engines/osp/research_engines.hpp`).

**PySCF**
- *General*: task (`energy`, `optimize`), method, reference (auto,
  restricted, unrestricted, restricted-open).
- *DFT*: functional (any PySCF/libxc name, or a custom mix such as
  `0.25*HF + 0.75*PBE, PBE`), grid level 0–9, dispersion (`d3bj`,
  `d3zero`, `d3bjm`, `d3zerom`, `d4`).
- *Basis*: basis set, per-element overrides (`O=aug-cc-pVDZ,H=cc-pVDZ`),
  density fitting (RI) and auxiliary basis.
- *SCF*: energy and gradient thresholds, max cycles, initial guess, level
  shift, damping, accelerator (`cdiis`, `adiis`, `ediis`, `none`), DIIS
  space, second-order (Newton) SCF, symmetry.
- *Correlation*: frozen core for MP2 and CC.
- *Solvation*: IEF-PCM, C-PCM, COSMO, SS(V)PE, ddCOSMO, SMD; a named
  solvent or a custom dielectric constant.
- *Optimisation*: geomeTRIC convergence set and step limit (HF, DFT, MP2).
- *Resources*: device (`cpu`; `gpu` = GPU4PySCF on CUDA for the SCF and
  gradients; `auto` = the GPU only from `gpu_min_basis` basis functions up,
  default 150, since smaller jobs finish faster on the CPU), threads and
  memory. GPU4PySCF needs compute capability 7.0 or newer.

**tblite**
- *General*: method, plus a custom parametrization file (`--param`,
  `.toml`). This lets you tune the xTB Hamiltonian itself.
- *SCF*: accuracy, electronic temperature, max iterations, guess (`sad`,
  `eeq`, `eeqbc`, `ceh`), mixer damping and memory, solver (`gvd`, `gvr`),
  spin-polarized Hamiltonian.
- *Solvation*: ALPB, GBSA, GBE, GB, COSMO, CPCM, PCM; solvent name or custom
  dielectric constant; Born kernel (`p16`, `still`); solution state
  (`gsolv`, `bar1mol`, `reference`). With a solvent model OSP also runs the
  gas phase and reports the solvation energy, E(solvent) − E(gas).
- *Field*: homogeneous electric field `x,y,z` in V/Å.

CPCM, PCM and COSMO in tblite need a tblite built with ddX. The tblite
0.8.0 in the Windows SDK was built without it: the app reports this
(`probe` and run errors) and ALPB, GBSA, GB and GBE still work. PySCF
provides the PCM family, COSMO, ddCOSMO and SMD.

## GUI

Using the **Calculations** tab:

1. Choose a workbench molecule and its geometry. You can use the xtb
   geometry from *Done* on the Drawing tab (else the force-field
   geometry), or an XYZ file. *Use optimised geometry* takes the geometry
   from a PySCF optimisation run, for example to compute a single point at
   a higher level. Charge and multiplicity come from the structure unless
   you set them.
2. Choose the engine. The status line shows the program version, or why it
   is unavailable. *Program...* chooses the tblite executable or the
   Python interpreter.
3. Edit the parameters. Tooltips show help, ranges and the parameter key.
4. Use presets if you like. Built-in starting points include B3LYP-D3(BJ)/def2-SVP,
   PBE0-D3(BJ)/def2-TZVP with RI, ωB97X-D3(BJ), MP2/cc-pVTZ, CCSD(T)/cc-pVDZ,
   SMD water, and GFN2/GFN1 with ALPB, GBSA or CPCM. *Save preset...* stores
   your own. The last settings used with each engine are remembered.
5. Run. The **Runs** table collects energy, solvation energy, HOMO–LUMO gap,
   dipole, SCF cycles and time, with the details for each run. *Copy
   settings (JSON)* gives a preset that reproduces the run. *Export CSV...*
   writes every run together with its full settings.

## CLI

```bash
osp_cli --research-params pyscf
osp_cli --research pyscf water.xyz method=MP2 basis=cc-pVTZ density_fit=true
osp_cli --research pyscf "CCO" task=optimize xc=wB97X-D3BJ basis=def2-SVP
osp_cli --research tblite water.xyz solvation=alpb solvent=dmso etemp=1000
osp_cli --research tblite mol.xyz --params preset.json --charge -1 --mult 2
```

## Installing the programs

**tblite** is found in this order: `OSP_TBLITE`, next to the xtb executable
(the conda-forge xtb package ships it), then PATH.

**PySCF** is found in this order: `OSP_PYSCF_PYTHON` or the GUI setting,
then `python3`/`python` on PATH. The interpreter must have PySCF installed.
Recommended packages:

```bash
python3 -m venv ~/osp-pyscf
~/osp-pyscf/bin/pip install pyscf geometric pyscf-dispersion
export OSP_PYSCF_PYTHON=~/osp-pyscf/bin/python
```

PySCF publishes no Windows builds. On Windows, install it inside WSL and
enter `wsl:<distro>:<python path inside WSL>` in *Program...*, for example
`wsl:Debian:/home/you/osp-pyscf/bin/python`. Inputs and outputs then pass
through `/mnt/c/...`. You can also run calculations on a Linux computer.

The reference setup is on the Linux build VM, at
`~/osp-pyscf`: PySCF 2.15.1, geomeTRIC
1.1.1 and pyscf-dispersion.

## Verified

- Linux, PySCF 2.15.1: MP2/cc-pVDZ with C-PCM methanol on water (1.3 s);
  ωB97X-D3BJ/def2-SVP optimisation of ethanol from SMILES with RI (9 steps,
  28 s); PBE0-D3BJ/def2-SVP with IEF-PCM water optimisation (4 steps).
  Non-convergence is reported with remedies.
- Windows, tblite 0.8.0 in the GUI: GFN2 with ALPB water (solvation
  −35.4 kJ/mol) and GFN1 with ALPB DMSO (−51.9 kJ/mol). The CPCM request is
  refused with the ddX explanation.
- Tests: `tests/test_research_engines.cpp` covers the schema, validation,
  JSON, argument lists and output parsing, with live tblite and PySCF runs
  when the programs are installed.
