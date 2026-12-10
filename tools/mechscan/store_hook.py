# Organic Synthesis Planner - send finished mechanism results to the results
# store (OSP-LEARN-01). See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Optional: does nothing unless OSP_RESULTS_DB names the SQLite file. A
store failure is reported and never stops a calculation."""
import os
import sys


def ingest(case_dir):
    path = os.environ.get("OSP_RESULTS_DB")
    if not path:
        return 0
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "results"))
    try:
        import store
        db = store.connect(path)
        try:
            return store.ingest_case(db, case_dir)
        finally:
            db.close()
    except Exception as exc:  # noqa: BLE001 - the store must never stop a run
        print(f"results store: {type(exc).__name__}: {exc}"[:200], file=sys.stderr)
        return 0
