# Organic Synthesis Planner - DFT on the runner pool (OSP-MECH-02b, uses
# OSP-COMPUTE-10 pyscfprops). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Send structures to the compute coordinator as pyscfprops jobs and collect
energies, orbitals, dipoles, Mulliken charges, Mayer bond orders and (for
"+grad" methods) gradients.

  OSP_DFT_POOL=host:port      coordinator (enables the pool in dft.py)
  OSP_CLI=path/to/osp_cli     client program (default: osp_cli on PATH)
  OSP_WORKER_TOKEN_FILE       coordinator token file, read by osp_cli itself

The token is never read or passed on the command line here; osp_cli reads
it from its own environment."""
import hashlib
import json
import os
import subprocess
import tempfile
import time

SOLVENT_WORDS = {"gas": "gas"}


def method_string(xc, basis, dispersion=None, gradient=False):
    """pyscfprops method. wB97X-D3BJ carries its dispersion in the name (the
    Najibi-Goerigk functional, same as the local runs); others may add one."""
    m = f"{xc}/{basis}" + (f"/{dispersion}" if dispersion else "")
    return m + ("+grad" if gradient else "")


def solvent_string(solvent):
    return "gas" if not solvent or solvent == "gas" else f"pcm({solvent})"


def label(sym, xyz, charge, method, solvent):
    h = hashlib.sha1(f"{method}|{solvent}|{charge}|".encode())
    for s, p in zip(sym, xyz):
        h.update(f"{s} {p[0]:.6f} {p[1]:.6f} {p[2]:.6f};".encode())
    return "m-" + h.hexdigest()[:24]


def xyz_block(sym, xyz, comment="osp mechscan"):
    lines = [str(len(sym)), comment]
    lines += [f"{s} {p[0]:.8f} {p[1]:.8f} {p[2]:.8f}" for s, p in zip(sym, xyz)]
    return "\n".join(lines) + "\n"


class Pool:
    def __init__(self, address=None, cli=None, poll_s=3.0, timeout_s=7200):
        address = address or os.environ.get("OSP_DFT_POOL", "")
        if ":" not in address:
            raise ValueError("pool address must be host:port")
        self.host, self.port = address.rsplit(":", 1)
        self.cli = cli or os.environ.get("OSP_CLI", "osp_cli")
        self.poll_s, self.timeout_s = poll_s, timeout_s

    def _run(self, args):
        p = subprocess.run([self.cli] + args, capture_output=True, text=True, timeout=120)
        return p.returncode, p.stdout.strip(), p.stderr.strip()

    def submit(self, items, charge, method, solvent):
        """items: list of (sym, xyz). Returns (job id, labels in order)."""
        mols, labels = [], []
        for sym, xyz in items:
            lab = label(sym, xyz, charge, method, solvent)
            labels.append(lab)
            mols.append({"id": lab, "xyz": xyz_block(sym, xyz)})
        job = "mech-" + hashlib.sha1("".join(labels).encode()).hexdigest()[:10] + \
              f"-{int(time.time() * 1000) % 100000000}"
        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False, encoding="ascii") as f:
            json.dump({"molecules": mols}, f)
            path = f.name
        try:
            args = ["--worker-submit-xyz", self.host, self.port, job, path, "--engine", "pyscfprops",
                    "--method", method, "--solvent", solvent, "--charge-spin", f"{charge} / singlet"]
            if len(items) > 1:
                args.append("--split")
            code, out, err = self._run(args)
        finally:
            os.unlink(path)
        if code != 0:
            raise RuntimeError(f"pool submit failed: {out} {err}"[:400])
        return job, labels

    def wait(self, job, labels):
        t0 = time.time()
        while True:
            code, out, err = self._run(["--worker-result", self.host, self.port, job])
            doc = json.loads(out) if out.startswith("{") else {"error": out or err}
            if "error" in doc:
                raise RuntimeError(f"pool result failed: {doc['error']}"[:400])
            if doc["failures"]:
                raise RuntimeError(f"pool job {job} failed: {doc['failures']}"[:600])
            if doc["state"] == "done":
                got = {r["id"]: r["properties"] for r in doc["results"]}
                missing = [lab for lab in labels if lab not in got]
                if missing:
                    raise RuntimeError(f"pool job {job} returned no result for {missing}")
                return [got[lab] for lab in labels], doc.get("ran", "")
            if time.time() - t0 > self.timeout_s:
                raise TimeoutError(f"pool job {job} not done after {self.timeout_s} s")
            time.sleep(self.poll_s)

    def compute(self, items, charge, method, solvent):
        job, labels = self.submit(items, charge, method, solvent)
        return self.wait(job, labels)


def enabled():
    return bool(os.environ.get("OSP_DFT_POOL"))
