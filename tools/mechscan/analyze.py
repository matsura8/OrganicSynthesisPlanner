# Organic Synthesis Planner - mechanism analysis of an approach profile
# (OSP-MECH-01). See docs/MECHANISM-SCAN.md.
# SPDX-License-Identifier: Apache-2.0
"""Turn a list of analysed frames into a mechanism: which bonds form and
break, where the transition-state guesses and intermediates are, and the
barrier of each elementary step. Pure Python, no xtb needed (unit-tested)."""

BOND = 0.5             # Wiberg order counted as a bond
PARTIAL = (0.15, 0.85)  # Wiberg order counted as a partial bond
PROMINENCE_KJ = 4.0    # minima shallower than this are not intermediates


def bonds(wbo, threshold=BOND):
    return frozenset(k for k, v in wbo.items() if v >= threshold)


CHANGE = 0.3           # a bond "takes part" if its order changes this much


def partial_bonds(wbo, sym, lo=PARTIAL[0], hi=PARTIAL[1], ref=None):
    """Partial bonds; with `ref` (bond orders before the step), only those
    whose order differs from ref by CHANGE or more (bystanders such as the
    N-O bonds of a nitro group are left out)."""
    return [(f"{sym[i]}{i + 1}-{sym[j]}{j + 1}", round(v, 3))
            for (i, j), v in sorted(wbo.items())
            if lo <= v <= hi and (ref is None or abs(v - ref.get((i, j), 0.0)) >= CHANGE / 2)]


def changing_bonds(first, last):
    return {k for k in set(first) | set(last)
            if abs(first.get(k, 0.0) - last.get(k, 0.0)) >= CHANGE}


def local_minima(e, prominence=PROMINENCE_KJ):
    """Interior minima that sit at least `prominence` below the highest point
    on each side before a lower point (so noise is not an intermediate)."""
    out = []
    for i in range(1, len(e) - 1):
        if not (e[i] < e[i - 1] and e[i] <= e[i + 1]):
            continue
        left = right = e[i]
        for v in reversed(e[:i]):
            if v < e[i]:
                break
            left = max(left, v)
        for v in e[i + 1:]:
            if v < e[i]:
                break
            right = max(right, v)
        if min(left, right) - e[i] >= prominence:
            out.append(i)
    return out


def persistent_bonds(frames, active):
    """Confirm a bond change in two consecutive sampled frames."""
    states = [set() for _ in frames]
    for pair in active:
        present = frames[0]["wbo"].get(pair, 0.0) >= BOND
        pending = False
        for i, frame in enumerate(frames):
            observed = frame["wbo"].get(pair, 0.0) >= BOND
            if observed == present:
                pending = False
            elif pending:
                present, pending = observed, False
                if present:
                    states[i - 1].add(pair)
                else:
                    states[i - 1].discard(pair)
            else:
                pending = True
            if present:
                states[i].add(pair)
    return states


def pathway_tracking(frames, sym, formed=(), broken=()):
    """Track expected edits and flag persistent unexpected formation during a stall."""
    expected = dict.fromkeys(formed, 1) | dict.fromkeys(broken, -1)
    pairs = set(expected)
    drift = []
    for i in range(1, len(frames)):
        previous, current = frames[i - 1:i + 1]
        surprise = current["bonds"] - previous["bonds"] - pairs
        if not expected or not surprise:
            continue
        before = frames[max(0, i - 2)]["wbo"]
        progressed = any(direction * (current["wbo"].get(p, 0.0) - before.get(p, 0.0))
                         >= CHANGE / 2 for p, direction in expected.items())
        if not progressed:
            drift.append({"frame": i, "unexpected_formed": [bond_name(p, sym) for p in sorted(surprise)]})

    trace = []
    for i, frame in enumerate(frames):
        observations = {}
        for p in sorted(pairs):
            order = frame["wbo"].get(p, 0.0)
            item = {"bond_order": round(order, 3),
                    "state": "partial" if PARTIAL[0] <= order <= PARTIAL[1]
                    else "bonded" if p in frame["bonds"] else "unbonded"}
            if "xyz" in frame:
                a, b = p
                dist = sum((u - v) ** 2 for u, v in zip(frame["xyz"][a], frame["xyz"][b])) ** 0.5
                item["distance_angstrom"] = round(float(dist), 3)
            observations[bond_name(p, sym)] = item
        trace.append({"frame": i, "bonds": observations})
    return {"frames": trace, "possible_drift": drift}


def bond_name(pair, sym):
    return "-".join(f"{sym[i]}{i + 1}" for i in pair)


def intermediate_check(sym, xyz, bond_orders, charge, *, converged, minimum_verified):
    """Check a proposed stable graph with RDKit's charge-aware valence rules."""
    if not converged or not minimum_verified:
        return {"status": "candidate", "reason": "minimum-not-verified"}
    if not bond_orders:
        return {"status": "candidate", "reason": "bond-orders-unavailable"}
    # The graph reconstruction is for conventional organic species. Metals and
    # other unsupported bonding models remain candidates for manual review.
    if set(sym) - {"H", "B", "C", "N", "O", "F", "Si", "P", "S", "Cl", "Br", "I"}:
        return {"status": "candidate", "reason": "unsupported-valence-model"}
    ambiguous = [bond_name(p, sym) for p, v in sorted(bond_orders.items()) if 0.45 <= v <= 0.55]
    if ambiguous:
        return {"status": "candidate", "reason": "ambiguous-bond-orders", "bonds": ambiguous}
    try:
        from rdkit import Chem
        from rdkit.Chem import rdDetermineBonds
    except ImportError:
        return {"status": "candidate", "reason": "valence-check-unavailable"}
    graph = Chem.RWMol()
    conf = Chem.Conformer(len(sym))
    for i, (element, position) in enumerate(zip(sym, xyz)):
        atom = Chem.Atom(element)
        atom.SetNoImplicit(True)
        graph.AddAtom(atom)
        conf.SetAtomPosition(i, tuple(float(x) for x in position))
    graph.AddConformer(conf)
    for a, b in sorted(bonds(bond_orders)):
        graph.AddBond(a, b, Chem.BondType.SINGLE)
    try:
        # Use formal charges inferred for the complete graph and known total
        # charge. Fractional electronic populations are not formal charges.
        rdDetermineBonds.DetermineBondOrders(graph, charge=charge, embedChiral=False,
                                            maxIterations=1000)
        Chem.SanitizeMol(graph)
    except TypeError:
        return {"status": "candidate", "reason": "bounded-valence-check-unavailable"}
    except (RuntimeError, ValueError):
        return {"status": "candidate", "reason": "valence-or-charge-unresolved"}
    return {"status": "verified-minimum", "reason": "minimum-and-valence-checked",
            "bond_graph": [{"bond": bond_name(tuple(sorted((b.GetBeginAtomIdx(), b.GetEndAtomIdx()))), sym),
                            "order": b.GetBondTypeAsDouble()} for b in graph.GetBonds()],
            "formal_charges": [a.GetFormalCharge() for a in graph.GetAtoms()]}


def events(frames, sym):
    """Changes of the bond graph between consecutive frames."""
    ev = []
    for k in range(1, len(frames)):
        a, b = frames[k - 1]["bonds"], frames[k]["bonds"]
        if a != b:
            ev.append({"frame": k, "formed": sorted(bond_name(p, sym) for p in b - a),
                       "broken": sorted(bond_name(p, sym) for p in a - b)})
    return ev


def mechanism(frames, sym, intermediate_frames=(), *, formed=(), broken=()):
    """frames: dicts with e_kj (relative energy) and wbo. Returns steps,
    intermediates and a one-line verdict."""
    # Only bonds whose order swings by CHANGE or more along the path count,
    # so bystanders hovering near the threshold do not create fake steps.
    keys = set().union(*(f["wbo"] for f in frames))
    active = {k for k in keys if max(f["wbo"].get(k, 0.0) for f in frames)
              - min(f["wbo"].get(k, 0.0) for f in frames) >= CHANGE}
    for f, state in zip(frames, persistent_bonds(frames, active)):
        f["bonds"] = state
    e = [f["e_kj"] for f in frames]
    ev = events(frames, sym)
    minima = sorted(set(local_minima(e)) | set(intermediate_frames))
    start = min(range(len(e)), key=lambda i: e[i] if not ev or i < ev[0]["frame"] else 1e30)
    cuts = [start] + [m for m in minima if ev and ev[0]["frame"] <= m < ev[-1]["frame"]
                      and frames[m]["bonds"] != frames[start]["bonds"]
                      and frames[m]["bonds"] != frames[-1]["bonds"]]
    cuts = sorted(set(cuts))
    steps = []
    for n, c in enumerate(cuts):
        end = cuts[n + 1] if n + 1 < len(cuts) else len(e) - 1
        seg = range(c, end + 1)
        ts = max(seg, key=lambda i: e[i])
        sev = [x for x in ev if c < x["frame"] <= end]
        if not sev:
            continue
        steps.append({
            "ts_frame": ts, "from_frame": c,
            "barrier_kj": round(e[ts] - e[c], 1),
            "formed": sorted({b for x in sev for b in x["formed"]}),
            "broken": sorted({b for x in sev for b in x["broken"]}),
            "partial_bonds_at_ts": partial_bonds(frames[ts]["wbo"], sym, ref=frames[c]["wbo"]),
        })
    # Intermediates are the minima where one elementary step hands over to the next.
    inter = [s["from_frame"] for s in steps[1:]]
    if not steps:
        verdict = "no bond change along the scan"
    elif len(steps) == 1:
        verdict = "concerted, one step, no intermediate"
    else:
        verdict = f"stepwise, {len(steps)} steps, {len(inter)} intermediate candidate(s)"
    rate = max(steps, key=lambda s: e[s["ts_frame"]]) if steps else None
    return {
        "verdict": verdict, "n_steps": len(steps), "steps": steps,
        "intermediates": [{"frame": i, "e_kj": round(e[i], 1),
                           "status": "candidate", "reason": "scan-minimum-only"} for i in inter],
        "pathway_tracking": pathway_tracking(frames, sym, formed, broken),
        "encounter_frame": start,
        "highest_ts_frame": rate["ts_frame"] if rate else None,
        "overall_barrier_kj": round(e[rate["ts_frame"]] - e[start], 1) if rate else None,
        "reaction_energy_kj": round(e[-1] - e[start], 1),
    }
