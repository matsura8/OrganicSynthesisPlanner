# Organic Synthesis Planner - checks on contributed result bundles before they
# are merged into the shared results repository (OSP-LEARN-05).
# See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""A bundle is one directory per reaction:

  <bundle>/provenance.json   required, see REQUIRED below
  <bundle>/result.json       mechanism scan result (class, solvent, indices)
  <bundle>/frames.xyz        atoms in OSP order
  <bundle>/dft_ts*/dft_ts.json, optsens.json, cluster/cluster.json  (any of them)

  python contrib.py check <bundle> [...] [--store FILE] [--changed changed.txt] [--json]
  python contrib.py spot-sample <bundle> [...] [--rate 10]

Blocking checks: schema and provenance, file hashes, license, UMA exclusion,
physical sanity, secrets and personal data, protected paths. Flags (review,
not block): disagreement with the store. Exit code 1 when anything blocks."""
import argparse
import glob
import hashlib
import json
import os
import re
import sys

REQUIRED = ("osp_commit", "method", "software", "hardware", "contributor", "license", "files")
LICENSES = {"CC0-1.0", "CC-BY-4.0", "CC-BY-SA-4.0", "MIT", "Apache-2.0"}
PROTECTED = ("split/", "measured/", "CODEOWNERS", ".github/")
TEXT_EXT = (".json", ".xyz", ".log", ".txt", ".csv", ".md", ".out")
SECRET_PATTERNS = [
    ("private IPv4 address", re.compile(r"\b(10\.\d{1,3}|192\.168|172\.(1[6-9]|2\d|3[01]))\.\d{1,3}\.\d{1,3}\b")),
    ("host name", re.compile(r"\b[a-z0-9-]+\.(local|lan|internal|corp|home)\b", re.I)),
    ("user home path", re.compile(r"(/home/[^/\s\"]+|/Users/[^/\s\"]+|[A-Za-z]:\\\\?Users\\\\?[^\\\s\"]+)")),
    ("token or key", re.compile(r"(?i)(token|secret|password|api[_-]?key)\s*[\"']?\s*[:=]\s*[\"']?[A-Za-z0-9_\-]{12,}")),
    ("private key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----")),
    ("e-mail address", re.compile(r"\b[\w.+-]+@[\w-]+\.[\w.]+\b")),
]
TOLERANCE_KJ = 4.0


def sha1(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def check_provenance(bundle, prov, out):
    for k in REQUIRED:
        if not prov.get(k):
            out["block"].append(f"provenance: missing {k}")
    if prov.get("license") and prov["license"] not in LICENSES:
        out["block"].append(f"license {prov['license']!r} not in {sorted(LICENSES)}")
    text = json.dumps({k: prov.get(k) for k in ("method", "software")}).lower()
    if re.search(r"\buma\b|fairchem|omol25", text):
        out["block"].append("results made with UMA/fairchem cannot enter OSP data (FAIR Chemistry License)")
    listed = prov.get("files") or {}
    for rel, digest in listed.items():
        p = os.path.join(bundle, rel)
        if not os.path.isfile(p):
            out["block"].append(f"listed file missing: {rel}")
        elif sha1(p) != digest:
            out["block"].append(f"hash mismatch: {rel}")
    for p in glob.glob(os.path.join(bundle, "**", "*"), recursive=True):
        rel = os.path.relpath(p, bundle).replace(os.sep, "/")
        if os.path.isfile(p) and rel != "provenance.json" and rel not in listed:
            out["block"].append(f"file not listed in provenance: {rel}")


def check_physics(bundle, out):
    found = False
    for f in glob.glob(os.path.join(bundle, "dft_ts*", "dft_ts.json")):
        found = True
        r = json.load(open(f))
        rel = os.path.relpath(f, bundle).replace(os.sep, "/")
        ts = r.get("points", {}).get("ts", {})
        imag = ts.get("imaginary_cm1")
        n_imag = len(imag) if isinstance(imag, list) else (1 if imag else 0)
        if r.get("verified") and n_imag != 1:
            out["block"].append(f"{rel}: marked verified with {n_imag} imaginary frequencies")
        if r.get("verified") and r.get("one_imaginary_mode") is False:
            out["block"].append(f"{rel}: marked verified but one_imaginary_mode is false")
        if r.get("verified") and r.get("connection") not in (None, True, "reactants-products", "ok"):
            out["block"].append(f"{rel}: marked verified but IRC connection is {r.get('connection')!r}")
        for name, pt in r.get("points", {}).items():
            if pt.get("converged") is False:
                out["block"].append(f"{rel}: {name} not converged")
        sym = _symbols(bundle)
        if sym and ts.get("xyz") and len(ts["xyz"]) != len(sym):
            out["block"].append(f"{rel}: {len(ts['xyz'])} TS atoms, frames.xyz has {len(sym)}")
    if not found:
        out["block"].append("no dft_ts*/dft_ts.json in bundle")


def _symbols(bundle):
    f = os.path.join(bundle, "frames.xyz")
    if not os.path.exists(f):
        return None
    lines = open(f, encoding="utf-8", errors="replace").read().splitlines()
    n = int(lines[0].split()[0])
    return [ln.split()[0] for ln in lines[2:2 + n]]


def check_secrets(bundle, out):
    for p in glob.glob(os.path.join(bundle, "**", "*"), recursive=True):
        if not (os.path.isfile(p) and p.lower().endswith(TEXT_EXT)):
            continue
        text = open(p, encoding="utf-8", errors="replace").read()
        rel = os.path.relpath(p, bundle).replace(os.sep, "/")
        for what, rx in SECRET_PATTERNS:
            if rel == "provenance.json" and what == "e-mail address":
                continue          # a contact address in provenance is allowed
            m = rx.search(text)
            if m:
                out["block"].append(f"{rel}: {what} found (remove before contributing)")


def check_protected(changed, out):
    for path in changed:
        if any(path.startswith(p) or path == p.rstrip("/") for p in PROTECTED):
            out["block"].append(f"protected path changed: {path} (needs maintainer review, not a data PR)")


def check_store(bundle, store_path, out):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import store
    db = store.connect(store_path)
    rid = os.path.basename(os.path.abspath(bundle))
    for f in glob.glob(os.path.join(bundle, "dft_ts*", "optsens.json")):
        for level, val in json.load(open(f)).get("barrier_kj", {}).items():
            row = db.execute("SELECT barrier_kj, source_path FROM runs WHERE reaction_id=? AND level=? "
                             "AND verified=1", (rid, level)).fetchone()
            if row and row["barrier_kj"] is not None and abs(row["barrier_kj"] - val) > TOLERANCE_KJ:
                out["flag"].append(f"{level}: {val} vs {row['barrier_kj']} already in the store (review)")
    db.close()


def check_bundle(bundle, store_path=None, changed=()):
    out = {"bundle": os.path.basename(os.path.abspath(bundle)), "block": [], "flag": []}
    pf = os.path.join(bundle, "provenance.json")
    if not os.path.exists(pf):
        out["block"].append("provenance.json missing")
        return out
    try:
        prov = json.load(open(pf))
    except ValueError as exc:
        out["block"].append(f"provenance.json unreadable: {exc}")
        return out
    check_provenance(bundle, prov, out)
    if not os.path.exists(os.path.join(bundle, "result.json")):
        out["block"].append("result.json missing")
    check_physics(bundle, out)
    check_secrets(bundle, out)
    check_protected(changed, out)
    if store_path:
        check_store(bundle, store_path, out)
    return out


def spot_sample(bundles, rate=10):
    """Bundles picked for a DFT rerun: deterministic (hash of the bundle's
    provenance), about 1 in `rate`, at least one per pull request."""
    picked = [b for b in bundles
              if int(sha1(os.path.join(b, "provenance.json"))[:8], 16) % rate == 0]
    return picked or sorted(bundles)[:1]


def main(argv=None):
    ap = argparse.ArgumentParser(description="check contributed OSP result bundles")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("check"); p.add_argument("bundles", nargs="*")
    p.add_argument("--store"); p.add_argument("--changed"); p.add_argument("--json", action="store_true")
    p = sub.add_parser("spot-sample"); p.add_argument("bundles", nargs="+"); p.add_argument("--rate", type=int, default=10)
    a = ap.parse_args(argv)
    if a.cmd == "spot-sample":
        print("\n".join(spot_sample(a.bundles, a.rate)))
        return 0
    changed = [ln.strip() for ln in open(a.changed)] if a.changed else []
    results = [check_bundle(b, a.store, changed) for b in a.bundles]
    if not a.bundles:                 # no bundles changed: still guard protected paths
        r = {"bundle": "(pull request)", "block": [], "flag": []}
        check_protected(changed, r)
        results = [r]
    if a.json:
        print(json.dumps(results, indent=1))
    else:
        for r in results:
            state = "BLOCKED" if r["block"] else "ok"
            print(f"{r['bundle']}: {state}")
            for m in r["block"]:
                print(f"  block: {m}")
            for m in r["flag"]:
                print(f"  review: {m}")
    return 1 if any(r["block"] for r in results) else 0


if __name__ == "__main__":
    sys.exit(main())
