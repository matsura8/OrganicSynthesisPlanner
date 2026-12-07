# Organic Synthesis Planner - read the conditions the condition cap needs from
# the ORD snapshot (OSP-LEARN-P2). See docs/RESULTS-STORE.md.
# SPDX-License-Identifier: Apache-2.0
"""Temperature, reaction time and starting concentration of the limiting
reactant, from ORD Reaction records.

  ~/ord-venv/bin/python ord_conditions.py --snapshot DIR --ids ids.txt --out conditions.jsonl

Each record is turned into a plain dict (protobuf MessageToDict, enum names
as text), so the parsing below needs no ord-schema and is tested offline.
A value that is missing stays missing; nothing is assumed."""
import argparse
import json
import os

TIME_S = {"SECOND": 1.0, "MINUTE": 60.0, "HOUR": 3600.0, "DAY": 86400.0}
MOLES = {"MOLE": 1.0, "MILLIMOLE": 1e-3, "MICROMOLE": 1e-6, "NANOMOLE": 1e-9}
LITRES = {"LITER": 1.0, "MILLILITER": 1e-3, "MICROLITER": 1e-6, "NANOLITER": 1e-9}


def temperature_k(rx):
    sp = rx.get("conditions", {}).get("temperature", {}).get("setpoint")
    if not sp or "value" not in sp:
        return None
    v, u = float(sp["value"]), sp.get("units", "CELSIUS")
    return {"CELSIUS": v + 273.15, "KELVIN": v, "FAHRENHEIT": (v - 32.0) * 5.0 / 9.0 + 273.15}.get(u)


def reaction_time_s(rx):
    for out in rx.get("outcomes", []):
        t = out.get("reactionTime")
        if t and "value" in t and t.get("units") in TIME_S:
            return float(t["value"]) * TIME_S[t["units"]]
    return None


def _amount(comp, kind, table):
    a = comp.get("amount", {}).get(kind)
    if a and "value" in a and a.get("units") in table:
        return float(a["value"]) * table[a["units"]]
    return None


def start_concentration_m(rx):
    """Limiting reactant moles over the total liquid volume, or None."""
    moles, volume = [], 0.0
    for inp in rx.get("inputs", {}).values():
        for comp in inp.get("components", []):
            role = comp.get("reactionRole", "UNSPECIFIED")
            if role == "REACTANT":
                m = _amount(comp, "moles", MOLES)
                if m:
                    moles.append(m)
            v = _amount(comp, "volume", LITRES)
            if v:
                volume += v
    if not moles or volume <= 0:
        return None
    return min(moles) / volume


def conditions(rx):
    return {"ord_id": rx.get("reactionId"), "t_k": temperature_k(rx),
            "time_s": reaction_time_s(rx), "c0_m": start_concentration_m(rx)}


def main():
    ap = argparse.ArgumentParser(description="ORD conditions for the barrier cap")
    ap.add_argument("--snapshot", required=True)
    ap.add_argument("--ids", required=True, help="file with one ORD reaction id per line")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    import glob
    import pyarrow.parquet as pq
    from google.protobuf.json_format import MessageToDict
    from ord_schema.proto import reaction_pb2
    want = {ln.strip() for ln in open(a.ids) if ln.strip()}
    n = 0
    with open(a.out, "w", encoding="ascii") as out:
        for path in sorted(glob.glob(os.path.join(a.snapshot, "snapshot", "**", "*.parquet"), recursive=True)):
            f = pq.ParquetFile(path)
            for rg in range(f.num_row_groups):
                for blob in f.read_row_group(rg, columns=["reaction"]).column("reaction").to_pylist():
                    rx = reaction_pb2.Reaction()
                    rx.ParseFromString(blob)
                    if rx.reaction_id in want:
                        out.write(json.dumps(conditions(MessageToDict(rx))) + "\n")
                        n += 1
    print(f"{n} of {len(want)} records found")


if __name__ == "__main__":
    main()
