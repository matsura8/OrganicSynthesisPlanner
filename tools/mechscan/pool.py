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
from concurrent.futures import ThreadPoolExecutor

SOLVENT_WORDS = {"gas": "gas"}


def transient_transport(message):
    return "transport:" in message or ("UtilAcceptVsock" in message and "failed 110" in message)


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
    def __init__(self, address=None, cli=None, poll_s=3.0, timeout_s=86400):
        address = address or os.environ.get("OSP_DFT_POOL", "")
        if ":" not in address:
            raise ValueError("pool address must be host:port")
        self.host, self.port = address.rsplit(":", 1)
        self.cli = cli or os.environ.get("OSP_CLI", "osp_cli")
        self.poll_s, self.timeout_s = poll_s, timeout_s

    def _windows_cli_from_wsl(self):
        return self.cli.lower().endswith(".exe") and os.name != "nt"

    def _env(self):
        env = dict(os.environ)
        if self._windows_cli_from_wsl():
            # A Windows osp_cli.exe started from WSL only sees variables listed
            # in WSLENV; the token file is given as a Windows path already.
            win = env.get("OSP_WORKER_TOKEN_FILE_WIN") or env.get("OSP_WORKER_TOKEN_FILE", "")
            if win:
                env["OSP_WORKER_TOKEN_FILE"] = win
                env["WSLENV"] = ":".join(x for x in (env.get("WSLENV", ""), "OSP_WORKER_TOKEN_FILE") if x)
        return env

    def _tmpdir(self):
        if self._windows_cli_from_wsl():
            d = os.environ.get("OSP_POOL_TMP", "/mnt/c/workspace/scratch/osp-pool")
            os.makedirs(d, exist_ok=True)
            return d
        return None

    def _cli_path(self, path):
        if self._windows_cli_from_wsl():
            return subprocess.run(["wslpath", "-w", path], capture_output=True, text=True,
                                  check=True).stdout.strip()
        return path

    def _run(self, args):
        try:
            p = subprocess.run([self.cli] + args, capture_output=True, text=True, timeout=180,
                               env=self._env())
        except subprocess.TimeoutExpired:
            return 1, "", "transport: local pool client timed out"
        return p.returncode, p.stdout.strip(), p.stderr.strip()

    def submit(self, items, charge, method, solvent):
        """items: list of (sym, xyz). Returns (job id, labels in order)."""
        mols, labels = [], []
        for sym, xyz in items:
            lab = label(sym, xyz, charge, method, solvent)
            labels.append(lab)
            mols.append({"id": lab, "xyz": xyz_block(sym, xyz)})
        # Runners take their assigned batch parts first, in job-id order, and
        # unassigned jobs last. An optimisation step waits for one structure at a
        # time, so it goes in as a one-part batch (assigned) whose id sorts ahead
        # of the Hessian batches ("mech-0-" < "mech-00..."). Small batches of up to
        # 8 structures (single-point sets) go ahead too. OSP_POOL_PRIORITY=0
        # turns this off. It changes when and where a job runs, not the method.
        first = len(items) <= 8 and os.environ.get("OSP_POOL_PRIORITY", "1") != "0"
        job = ("mech-0-" if first else "mech-") + hashlib.sha1("".join(labels).encode()).hexdigest()[:10] + \
              f"-{int(time.time() * 1000) % 100000000}"
        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False, encoding="ascii",
                                         dir=self._tmpdir()) as f:
            json.dump({"molecules": mols}, f)
            path = f.name
        try:
            args = ["--worker-submit-xyz", self.host, self.port, job, self._cli_path(path),
                    "--engine", "pyscfprops",
                    "--method", method, "--solvent", solvent, "--charge-spin", f"{charge} / singlet"]
            if len(items) > 1 or first:
                args.append("--split")
            # Busy runners send no heartbeat, so a fully busy pool looks empty
            # and rejects submissions: wait for a runner instead of failing.
            t0 = time.time()
            while True:
                code, out, err = self._run(args)
                if code != 0 and transient_transport(out + err):
                    # No answer: the job may have arrived. Ask before resending.
                    time.sleep(10)
                    c2, o2, e2 = self._run(["--worker-status", self.host, self.port, job])
                    if c2 == 0:
                        code = 0
                        break
                    if time.time() - t0 <= self.timeout_s:
                        continue
                if code == 0 or "no active runner" not in out + err                         or time.time() - t0 > self.timeout_s:
                    break
                time.sleep(15)
        finally:
            os.unlink(path)
        if code != 0:
            raise RuntimeError(f"pool submit failed: {out} {err}"[:400])
        return job, labels

    def wait(self, job, labels):
        t0 = time.time()
        pause = self.poll_s
        while True:
            # One status call per poll. --worker-result opens a connection per
            # batch part, and the coordinator serves connections one at a time:
            # polling with it starves the runners' heartbeats.
            code, out, err = self._run(["--worker-status", self.host, self.port, job])
            fields = dict(ln.split(": ", 1) for ln in out.splitlines() if ": " in ln)
            if code != 0 and transient_transport(out + err) and time.time() - t0 <= self.timeout_s:
                time.sleep(15)                   # busy or restarting coordinator
                continue
            if code != 0:
                raise RuntimeError(f"pool status failed: {out or err}"[:400])
            if fields.get("state") in ("cancelled", "expired"):
                raise RuntimeError(f"pool job {job} was {fields['state']}")
            if fields.get("state") != "done" and fields.get("batch_failed", "0") == "0":
                if time.time() - t0 > self.timeout_s:
                    raise TimeoutError(f"pool job {job} not done after {self.timeout_s} s")
                time.sleep(pause)
                pause = min(pause * 1.3, 20.0)
                continue
            code, out, err = self._run(["--worker-result", self.host, self.port, job])
            doc = json.loads(out) if out.startswith("{") else {"error": out or err}
            if transient_transport(str(doc.get("error", "")) + err) and time.time() - t0 <= self.timeout_s:
                time.sleep(15)
                continue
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

    def compute(self, items, charge, method, solvent, chunk=64):
        """All results in order; batches above `chunk` structures are split
        into several divided jobs that run at the same time."""
        jobs = [self.submit(items[i:i + chunk], charge, method, solvent)
                for i in range(0, len(items), chunk)]
        out, ran = [], []
        # Wait for all batches at once: the coordinator forgets a finished batch
        # after 60 minutes, so an early finisher must be fetched straight away.
        with ThreadPoolExecutor(len(jobs) or 1) as ex:
            done = list(ex.map(lambda j: self.wait(*j), jobs))
        for props, r in done:
            out += props
            ran.append(r)
        return out, "; ".join(x for x in ran if x)


def enabled():
    return bool(os.environ.get("OSP_DFT_POOL"))
