#!/usr/bin/env python3
# Organic Synthesis Planner - PySCF runner (OSP-ENGINE-06).
# SPDX-License-Identifier: Apache-2.0
#
#   python osp_pyscf_runner.py <job.json> <result.json>
#   python osp_pyscf_runner.py --version
#
# The job holds the geometry (XYZ text), charge, multiplicity and a flat map
# of string parameters validated by the app (src/engines/research_engines.cpp).
# Parameters are only ever passed to PySCF as data: nothing in the job is
# evaluated as code. The result is one JSON document; the PySCF log goes to
# stdout. Exit code 0 = converged result, 3 = calculation failed (reason in
# the result), 2 = bad usage.
import json
import os
import sys
import time

HARTREE_EV = 27.211386245988
# GPUs under WSL2 (/dev/dxg, also in Docker Desktop containers) have no
# concurrent managed-memory access. GPU4PySCF's GPU libxc keeps its functional
# parameters in managed memory and reads them on the CPU while kernels run, which
# is a segmentation fault there. Synchronous launches avoid it; the variable
# must be set before CUDA starts, i.e. before CuPy is imported (OSP-COMPUTE-10).
if os.path.exists("/dev/dxg"):
    os.environ.setdefault("CUDA_LAUNCH_BLOCKING", "1")

# The GPU4PySCF wheels ship kernels for Volta (sm_70) and newer only: on a
# Pascal GPU (sm_60/61) they fail with "no kernel image is available".
MIN_GPU4PYSCF_CC = 70


def version_info(geometric_=True, dispersion=True, gpu=True, solvents=True):
    """Versions of PySCF and its optional parts. A run asks only for the parts
    it used: importing CuPy/GPU4PySCF alone takes over a second."""
    info = {"python": sys.version.split()[0]}
    try:
        import pyscf
        info["pyscf"] = pyscf.__version__
    except Exception as e:  # noqa: BLE001 - report, never raise
        info["error"] = f"PySCF not importable: {type(e).__name__}: {e}"
        return info
    try:
        if not geometric_:
            raise LookupError
        import geometric
        info["geometric"] = geometric.__version__
    except Exception:
        info["geometric"] = None
    try:
        if not dispersion:
            raise LookupError
        import pyscf.dispersion  # noqa: F401
        info["dispersion"] = True
    except Exception:
        info["dispersion"] = False
    if not gpu:
        return info if not solvents else _with_solvents(info)
    try:
        import gpu4pyscf
        info["gpu4pyscf"] = gpu4pyscf.__version__
        import cupy
        n = int(cupy.cuda.runtime.getDeviceCount())
        info["gpu_devices"] = n
        cc = int(cupy.cuda.Device(0).compute_capability) if n > 0 else 0
        info["gpu_compute_capability"] = cc
        # GPU4PySCF's GPU libxc (every GGA, meta-GGA and hybrid functional)
        # needs concurrent managed-memory access. GPUs under WSL2 (including
        # Docker Desktop on Windows) lack it, and the XC kernels then crash
        # with a segmentation fault; HF and LDA would still run (OSP-COMPUTE-10).
        managed = 0
        if n > 0:
            rt = cupy.cuda.runtime
            managed = int(rt.deviceGetAttribute(rt.cudaDevAttrConcurrentManagedAccess, 0))
            info["gpu_concurrent_managed_access"] = bool(managed)
        blocking = os.environ.get("CUDA_LAUNCH_BLOCKING") == "1"
        info["gpu_launch_blocking"] = blocking
        info["gpu4pyscf_usable"] = n > 0 and cc >= MIN_GPU4PYSCF_CC and (managed == 1 or blocking)
        if n > 0 and cc < MIN_GPU4PYSCF_CC:
            info["gpu_note"] = (f"GPU4PySCF needs compute capability {MIN_GPU4PYSCF_CC // 10}."
                                f"{MIN_GPU4PYSCF_CC % 10} or newer; this GPU is sm_{cc}")
        elif n > 0 and managed != 1 and not blocking:
            info["gpu_note"] = ("this GPU has no concurrent managed-memory access (typical under WSL2 "
                                "or Docker Desktop on Windows); GPU4PySCF's DFT functionals crash "
                                "there, so PySCF runs on the CPU")
    except Exception as e:  # noqa: BLE001 - optional GPU stack
        info["gpu4pyscf"] = None
        info["gpu4pyscf_usable"] = False
        info["gpu_note"] = f"{type(e).__name__}: {e}"[:200]
    return _with_solvents(info) if solvents else info


def _with_solvents(info):
    from pyscf import dft, gto
    probe = dft.RKS(gto.M(atom="H 0 0 0; H 0 0 0.74", basis="sto-3g", verbose=0))
    info["solvents"] = [n for n in ("PCM", "ddCOSMO", "SMD") if hasattr(probe, n)]
    return info


def flag(p, key):
    return str(p.get(key, "")).lower() in ("1", "true", "yes", "on")


def num(p, key, kind=float, default=None):
    v = str(p.get(key, "")).strip()
    return kind(v) if v else default


def parse_xyz(text):
    lines = [l for l in text.strip().splitlines()]
    n = int(lines[0].split()[0])
    atoms = []
    for l in lines[2:2 + n]:
        f = l.split()
        atoms.append((f[0], float(f[1]), float(f[2]), float(f[3])))
    if len(atoms) != n:
        raise ValueError(f"XYZ declares {n} atoms but has {len(atoms)}")
    return atoms


def basis_spec(p):
    base = str(p.get("basis", "def2-SVP")).strip()
    over = str(p.get("basis_overrides", "")).strip()
    if not over:
        return base
    spec = {"default": base}
    for item in over.split(","):
        if not item.strip():
            continue
        el, bas = item.split("=", 1)
        spec[el.strip()] = bas.strip()
    return spec


def build_mean_field(mol, p, method, info):
    from pyscf import dft, scf
    ref = p.get("reference", "auto")
    if ref == "auto":
        ref = "restricted" if mol.spin == 0 else "unrestricted"
    if method == "DFT":
        cls = {"restricted": dft.RKS, "unrestricted": dft.UKS, "restricted-open": dft.ROKS}[ref]
        mf = cls(mol)
        mf.xc = str(p.get("xc", "B3LYP"))
        if any(tag in mf.xc.lower() for tag in ("-d3", "-d4")):
            import pyscf.dispersion  # noqa: F401 - dispersion named inside the functional
        mf.grids.level = num(p, "grid_level", int, 3)
    else:
        cls = {"restricted": scf.RHF, "unrestricted": scf.UHF, "restricted-open": scf.ROHF}[ref]
        mf = cls(mol)
    info["reference"] = ref
    disp = p.get("dispersion", "none")
    if disp != "none":
        mf.disp = disp
    if flag(p, "density_fit"):
        aux = str(p.get("auxbasis", "")).strip() or None
        mf = mf.density_fit(auxbasis=aux)
    solvent = p.get("solvent_model", "none")
    if solvent != "none":
        eps = num(p, "solvent_eps", float, None)
        if solvent == "ddCOSMO":
            mf = mf.ddCOSMO()
            mf.with_solvent.eps = eps
        elif solvent == "SMD":
            mf = mf.SMD()
            mf.with_solvent.solvent = str(p.get("solvent", "water"))
        else:
            mf = mf.PCM()
            mf.with_solvent.method = solvent
            mf.with_solvent.eps = eps
    mf.conv_tol = num(p, "conv_tol", float, 1e-9)
    g = num(p, "conv_tol_grad", float, None)
    if g:
        mf.conv_tol_grad = g
    mf.max_cycle = num(p, "max_cycle", int, 100)
    mf.init_guess = p.get("init_guess", "minao")
    mf.level_shift = num(p, "level_shift", float, 0.0)
    mf.damp = num(p, "damp", float, 0.0)
    mf.diis_space = num(p, "diis_space", int, 8)
    diis = p.get("diis", "cdiis")
    if diis == "adiis":
        mf.DIIS = scf.ADIIS
    elif diis == "ediis":
        mf.DIIS = scf.EDIIS
    elif diis == "none":
        mf.diis = False
    if flag(p, "newton"):
        mf = mf.newton()
    return mf


def ecp_spec(atoms, basis):
    """def2 basis sets use effective core potentials beyond Kr (OSP-COMPUTE-10)."""
    from pyscf.data import elements
    if not isinstance(basis, str) or not basis.lower().startswith("def2"):
        return {}
    return {el: basis for el in {a[0] for a in atoms} if elements.charge(el) > 36}


def mayer_bond_orders(mf, threshold=0.05):
    """Mayer bond orders [[i, j, order], ...] (0-based atoms) above threshold."""
    import numpy as np
    mol = mf.mol
    s = mol.intor("int1e_ovlp")
    dm = mf.make_rdm1()
    if getattr(dm, "ndim", 2) == 3:          # unrestricted: alpha and beta
        mats = [2.0 * (d @ s) for d in dm]
    else:
        mats = [dm @ s]
    sl = mol.aoslice_by_atom()
    out = []
    for i in range(mol.natm):
        a0, a1 = sl[i][2], sl[i][3]
        for j in range(i + 1, mol.natm):
            c0, c1 = sl[j][2], sl[j][3]
            b = sum(float(np.sum(ps[a0:a1, c0:c1] * ps[c0:c1, a0:a1].T)) for ps in mats)
            if len(mats) == 2:
                b /= 2.0
            if b >= threshold:
                out.append([i, j, round(b, 4)])
    return out


def frontier(mf):
    import numpy as np
    e, occ = mf.mo_energy, mf.mo_occ
    if isinstance(e, (list, tuple)) or getattr(e, "ndim", 1) == 2:
        e_all = np.concatenate([np.asarray(e[0]), np.asarray(e[1])])
        o_all = np.concatenate([np.asarray(occ[0]), np.asarray(occ[1])])
    else:
        e_all, o_all = np.asarray(e), np.asarray(occ)
    occd, virt = e_all[o_all > 1e-6], e_all[o_all <= 1e-6]
    homo = float(occd.max()) * HARTREE_EV if occd.size else None
    lumo = float(virt.min()) * HARTREE_EV if virt.size else None
    return homo, lumo


def run(job):
    t0 = time.time()
    p = {k: str(v) for k, v in job["params"].items()}
    from pyscf import cc, gto, lib, mp
    lib.num_threads(num(p, "threads", int, 1))
    atoms = parse_xyz(job["xyz"])
    mol = gto.M(atom=[(a[0], a[1:]) for a in atoms], unit="Angstrom", basis=basis_spec(p),
                ecp=ecp_spec(atoms, basis_spec(p)),
                charge=int(job["charge"]), spin=int(job["multiplicity"]) - 1,
                symmetry=flag(p, "symmetry"), max_memory=num(p, "memory_mb", int, 4000),
                verbose=4)
    method = p.get("method", "DFT")
    info = {}
    out = {"ok": False, "method": method, "nao": int(mol.nao), "nelectron": int(mol.nelectron)}

    device = p.get("device", "cpu")
    gpu = device == "gpu"
    if device == "auto":
        # The GPU pays off only for larger jobs: below a few hundred basis
        # functions CUDA start-up costs more than the SCF itself.
        threshold = num(p, "gpu_min_basis", int, 150)
        if mol.nao < threshold:
            info["device_reason"] = f"{mol.nao} basis functions < {threshold}: CPU"
        else:
            v = version_info(geometric_=False, dispersion=False, solvents=False)
            gpu = bool(v.get("gpu4pyscf_usable"))
            info["device_reason"] = (f"{mol.nao} basis functions >= {threshold}: " +
                                     ("GPU" if gpu else "CPU, " + v.get("gpu_note", "no usable GPU")))
    elif gpu:
        v = version_info(geometric_=False, dispersion=False, solvents=False)
        if not v.get("gpu4pyscf_usable"):
            raise RuntimeError("device=gpu is not available here: " +
                               v.get("gpu_note", "GPU4PySCF/CuPy found no usable CUDA GPU") +
                               " (use device=cpu)")
    info["device"] = "gpu" if gpu else "cpu"

    def on_device(m):
        # GPU4PySCF runs the SCF (and its gradients) on CUDA.
        return m.to_gpu() if gpu else m

    mf = on_device(build_mean_field(mol, p, method if method == "DFT" else "HF", info))
    task = p.get("task", "energy")
    if task == "optimize":
        from pyscf.geomopt.geometric_solver import optimize
        conv = p.get("opt_convergence", "GAU")
        target = mf
        if method == "MP2":
            mf.kernel()
            target = mp.MP2(mf)
        steps = {"n": 0}

        def cb(envs):
            steps["n"] += 1

        mol_eq = optimize(target, maxsteps=num(p, "opt_max_steps", int, 100), callback=cb,
                          convergence_set=conv)
        out["opt_steps"] = steps["n"]
        coords = mol_eq.atom_coords(unit="Angstrom")
        lines = [str(mol_eq.natm), "optimised with PySCF"]
        for i in range(mol_eq.natm):
            x, y, z = coords[i]
            lines.append(f"{mol_eq.atom_pure_symbol(i)} {x:.8f} {y:.8f} {z:.8f}")
        out["optimised_xyz"] = "\n".join(lines) + "\n"
        mol = mol_eq
        mf = on_device(build_mean_field(mol, p, method if method == "DFT" else "HF", info))

    e_tot = mf.kernel()
    want_grad = task == "gradient" and method not in ("MP2", "CCSD", "CCSD(T)")
    gradient = None
    if gpu:
        if want_grad and mf.converged:
            # Before to_cpu(): the gradient is most of the work, and after the
            # conversion it would run on the CPU (it did until 2026-12-02).
            try:
                g = mf.nuc_grad_method().kernel()
                gradient = g.get() if hasattr(g, "get") else g
                info["gradient_device"] = "gpu"
            except Exception as e:  # noqa: BLE001 - fall back to the CPU gradient
                info["gradient_device"] = "cpu"
                info["gpu_gradient_error"] = f"{type(e).__name__}: {e}"[:200]
        mf = mf.to_cpu()  # properties and post-HF on the CPU
    out["scf_converged"] = bool(mf.converged)
    out["scf_cycles"] = getattr(mf, "cycles", None)
    out["scf_energy"] = float(e_tot)
    converged = bool(mf.converged)
    if method in ("MP2", "CCSD", "CCSD(T)"):
        frozen = None
        if flag(p, "frozen_core"):
            from pyscf.data import elements
            frozen = elements.chemcore(mol)
        if method == "MP2":
            pt = mp.MP2(mf, frozen=frozen)
            pt.kernel()
            e_tot = pt.e_tot
        else:
            mycc = cc.CCSD(mf, frozen=frozen)
            mycc.max_cycle = num(p, "max_cycle", int, 100)
            mycc.kernel()
            converged = converged and bool(mycc.converged)
            e_tot = mycc.e_tot
            if method == "CCSD(T)":
                e_tot += mycc.ccsd_t()
    out["energy"] = float(e_tot)
    out["converged"] = converged
    homo, lumo = frontier(mf)
    out["homo_ev"], out["lumo_ev"] = homo, lumo
    try:
        import numpy as np
        dip = mf.dip_moment(unit="Debye", verbose=0)
        out["dipole_debye"] = float(np.linalg.norm(dip))
        out["mulliken"] = [float(q) for q in mf.mulliken_pop(verbose=0)[1]]
    except Exception:  # noqa: BLE001 - optional properties
        pass
    # OSP-COMPUTE-10: bond orders and gradients for the mechanism scans.
    if flag(p, "mayer"):
        out["mayer"] = mayer_bond_orders(mf)
    if want_grad:
        if gradient is None:
            gradient = mf.nuc_grad_method().kernel()
        out["gradient"] = [round(float(v), 10) for v in gradient.ravel()]   # Eh/bohr, atom-major
    out.update(info)
    out["versions"] = version_info(geometric_=p.get("task") == "optimize",
                                   dispersion=p.get("dispersion", "none") != "none",
                                   gpu=gpu, solvents=False)
    out["wall_seconds"] = time.time() - t0
    out["ok"] = converged
    if not converged:
        out["error"] = "the calculation did not converge (raise max_cycle, add damping or a " \
                       "level shift, or try newton/adiis)"
    return out


def main(argv):
    if len(argv) == 2 and argv[1] == "--version":
        print(json.dumps(version_info()))
        return 0
    if len(argv) != 3:
        print(__doc__ or "usage: osp_pyscf_runner.py job.json result.json", file=sys.stderr)
        return 2
    with open(argv[1], encoding="utf-8") as f:
        job = json.load(f)
    threads = str(job.get("params", {}).get("threads", "1"))
    os.environ.setdefault("OMP_NUM_THREADS", threads)
    try:
        result = run(job)
    except Exception as e:  # noqa: BLE001 - every failure becomes a result
        result = {"ok": False, "error": f"{type(e).__name__}: {e}"}
    with open(argv[2], "w", encoding="utf-8") as f:
        json.dump(result, f)
    return 0 if result.get("ok") else 3


if __name__ == "__main__":
    sys.exit(main(sys.argv))
