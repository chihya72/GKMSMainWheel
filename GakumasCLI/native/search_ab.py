# Copyright (C) 2026 matto49
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Paired A/B of native search settings on the same exams, at the same budget.

    python -B GakumasCLI/gkms.py search-ab --arm L2:levels=2 --arm L3:levels=3 --seeds 50 --transitions 480000
    python -B GakumasCLI/gkms.py search-ab --arm L2:levels=2 --arm L3:levels=3 --deadline 0.5 --workers 8
    python -B GakumasCLI/gkms.py search-ab ... --loadouts EXAMS.jsonl --out GAMES.jsonl
    python -B GakumasCLI/gkms.py search-ab --summary GAMES.jsonl [--ref L2]
    python -B GakumasCLI/gkms.py search-ab --summary A.jsonl@500k B.jsonl@650k --ref L2@650k
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import random
import re
import statistics
import sys
from inspect import signature
from multiprocessing import Pool
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
BASELINES = REPO / "GakumasCLI" / "produce" / "coverage_baselines.json"
_KEYS = {"levels": int, "iterations": int, "stabilization": int, "repetition_limit": int, "seed": int,
         "persist_policy": lambda v: v.lower() in ("1", "true", "yes"), "variant": str}
_RESULT_PARTS = ("scores", "transitions", "seconds", "failed")
_W = {}


def parse_arm(text):
    """NAME:key=value,..."""
    name, _, spec = text.partition(":")
    if not name:
        raise ValueError(f"arm {text!r}: NAME:key=value,...")
    kw = {}
    for item in filter(None, spec.split(",")):
        key, _, value = item.partition("=")
        if key not in _KEYS:
            raise ValueError(f"arm {name}: unknown keyword {key!r} (one of {', '.join(_KEYS)})")
        kw[key] = _KEYS[key](value)
    return name, kw


def baseline_exams(n_seeds):
    """(group, key, exam seed, loadout) for every coverage baseline x n_seeds exam seeds."""
    doc = json.loads(BASELINES.read_text(encoding="utf-8"))
    out = []
    for kind, b in doc["baselines"].items():
        rng = random.Random(f"search-ab|{kind}")
        for _ in range(n_seeds):
            seed = rng.randrange(1, 2 ** 31 - 1)
            out.append((kind, f"{kind}#{seed}", seed, b["loadout"]))
    return out


def file_exams(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.strip():
                d = json.loads(line)
                out.append((str(d.get("group", "")), str(d["key"]), int(d["seed"]), d["loadout"]))
    return out


def _loadout_sha256(loadout):
    data = json.dumps(loadout, sort_keys=True, separators=(",", ":"), ensure_ascii=False, allow_nan=False)
    return hashlib.sha256(data.encode("utf-8")).hexdigest()


def _init(lib):
    from GakumasCLI.produce import produce_value as PV
    PV._init(lib)
    _W.update(PV._W)


def _play(job):
    group, key, seed, loadout, digest, arms, budget = job
    scores, used, seconds, failed = {}, {}, {}, {}
    for name, kw in arms.items():
        s, _ = _W["build"](_W["master"], json.loads(json.dumps(loadout)), seed=seed)
        try:
            path, st = _W["ns"].policy_search(s, **budget, **kw)
            if st["status"] != 0 or not path:
                raise RuntimeError(f"status {st['status']}")
            score = int(_W["sv"].replay_session(s, path).state.score)
            expansions = int(st.get("expansions") or 0)
            elapsed = round(float(st.get("elapsed_seconds") or 0.0), 4)
            scores[name], used[name], seconds[name] = score, expansions, elapsed
        except Exception as exc:  # noqa: BLE001
            failed[name] = str(exc)[:200]
    return {"group": group, "key": key, "seed": seed, "loadout_sha256": digest, "arms": arms, "budget": budget,
            "scores": scores, "transitions": used, "seconds": seconds, "failed": failed}


def sign_p(wins, losses):
    """Two-sided exact sign test over the games that differ."""
    n = wins + losses
    if n == 0:
        return 1.0
    k = min(wins, losses)
    return min(1.0, 2 * sum(math.comb(n, i) for i in range(k + 1)) / 2 ** n)


def _median_ci(xs, n=2000, seed=0):
    rng = random.Random(seed)
    meds = sorted(statistics.median(rng.choices(xs, k=len(xs))) for _ in range(n))
    return statistics.median(xs), meds[int(0.025 * n)], meds[int(0.975 * n) - 1]


def _result_arms(row):
    successful = set().union(*(row.get(part) or {} for part in _RESULT_PARTS[:-1]))
    failed = (row.get("failed") or {}).keys()
    if successful & failed:
        raise ValueError(f"exam {row['key']!r}: arm both successful and failed: {sorted(successful & failed)}")
    return successful | failed


def joined(specs):
    """The rows of one or more OUT files; FILE@TAG renames that file's arms to ARM@TAG, rows meet by exam key."""
    rows = {}
    for spec in specs:
        path, tag = (spec.rsplit("@", 1) + [None])[:2] if "@" in spec else (spec, None)
        seen = set()
        ren = (lambda arm: f"{arm}@{tag}") if tag else (lambda arm: arm)
        with open(path, encoding="utf-8") as f:
            for line in f:
                if not line.strip():
                    continue
                r = json.loads(line)
                key = r["key"]
                if key in seen:
                    raise ValueError(f"{path}: duplicate exam key {key!r}")
                seen.add(key)
                identity = {field: r[field] for field in ("group", "key", "seed")}
                if "loadout_sha256" in r:
                    digest = r["loadout_sha256"]
                    if not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest):
                        raise ValueError(f"{path}: exam {key!r} has an invalid loadout_sha256")
                    identity["loadout_sha256"] = digest
                row = rows.setdefault(key, {**identity, **{part: {} for part in _RESULT_PARTS}})
                for field in ("group", "seed", "loadout_sha256"):
                    if row.get(field) != identity.get(field):
                        raise ValueError(f"{path}: exam {key!r} has incompatible {field}")
                duplicate = {ren(arm) for arm in _result_arms(r)} & _result_arms(row)
                if duplicate:
                    raise ValueError(f"{path}: exam {key!r} has duplicate arms {sorted(duplicate)}")
                for part in _RESULT_PARTS:
                    row[part].update({ren(arm): v for arm, v in (r.get(part) or {}).items()})
    return list(rows.values())


def summarize(rows, ref=None, out=sys.stdout):
    arms = list(dict.fromkeys(a for r in rows for a in r["scores"]))
    if ref is not None and ref not in arms:
        raise ValueError(f"reference arm {ref!r} has no scored games")
    if any("loadout_sha256" not in r for r in rows):
        print("legacy rows: loadouts cannot be verified (no loadout_sha256)", file=out)
    if not arms:
        print("no scored games", file=out)
        return
    ref = ref or arms[0]
    groups = sorted({r["group"] for r in rows})
    print(f"{len(rows)} exams, reference {ref}; ratio = arm / {ref} on the same exam", file=out)
    print(f"{'arm':<14}{'group':<22}{'n':>5}{'win':>6}{'loss':>6}{'tie':>6}{'p':>10}   median ratio (95% CI)", file=out)
    for arm in arms:
        if arm == ref:
            continue
        for group in groups + ["(all)"]:
            pairs = [(r["scores"][arm], r["scores"][ref]) for r in rows
                     if (group == "(all)" or r["group"] == group) and arm in r["scores"] and ref in r["scores"]]
            if not pairs:
                continue
            w = sum(a > b for a, b in pairs)
            lo = sum(a < b for a, b in pairs)
            med, c1, c2 = _median_ci([a / max(1, b) for a, b in pairs])
            print(f"{arm:<14}{group:<22}{len(pairs):>5}{w:>6}{lo:>6}{len(pairs) - w - lo:>6}{sign_p(w, lo):>10.3g}"
                  f"   {med:.3f} ({c1:.3f}-{c2:.3f})", file=out)
    for arm in arms:
        secs = [r["seconds"][arm] for r in rows if arm in r.get("seconds", {})]
        if secs:
            print(f"{arm:<14}median search {statistics.median(secs):.3f} s over {len(secs)} games", file=out)
    failed = {}
    for r in rows:
        for arm in r.get("failed", {}):
            failed[arm] = failed.get(arm, 0) + 1
    if failed:
        print("not scored (search failed):", failed, file=out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--arm", action="append", default=[], help="NAME:key=value,...")
    ap.add_argument("--seeds", type=int, default=50, help="exam seeds per coverage baseline")
    ap.add_argument("--loadouts", help="JSONL of {group, key, seed, loadout} instead of the coverage baselines")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--transitions", type=int)
    g.add_argument("--deadline", type=float)
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--lib")
    ap.add_argument("--out")
    ap.add_argument("--summary", nargs="+", help="summarize existing OUT files (FILE or FILE@TAG) and exit")
    ap.add_argument("--ref")
    a = ap.parse_args(argv)
    if a.summary:
        summarize(joined(a.summary), a.ref)
        return 0
    if len(a.arm) < 2:
        ap.error("at least two --arm")
    if a.transitions is None and a.deadline is None:
        ap.error("--transitions or --deadline")
    arms = dict(parse_arm(x) for x in a.arm)
    if len(arms) != len(a.arm):
        ap.error("duplicate arm names")
    if a.ref is not None and a.ref not in arms:
        ap.error(f"unknown reference arm {a.ref!r}")
    from GakumasCLI.native.native_search import NativeSearch
    parameters = signature(NativeSearch.policy_search).parameters
    defaults = {key: parameters[key].default for key in _KEYS}
    arms = {name: {**defaults, **kw} for name, kw in arms.items()}
    budget = {"transitions": a.transitions} if a.transitions is not None else {"deadline": a.deadline}
    exams = file_exams(a.loadouts) if a.loadouts else baseline_exams(a.seeds)
    by_key = {}
    for group, key, seed, loadout in exams:
        if key in by_key:
            raise ValueError(f"duplicate input exam key {key!r}")
        by_key[key] = (group, key, seed, loadout, _loadout_sha256(loadout))
    rows, done = [], set()
    needs_newline = False
    if a.out and os.path.exists(a.out):
        with open(a.out, encoding="utf-8") as f:
            for line in f:
                needs_newline = not line.endswith("\n")
                if not line.strip():
                    continue
                row = json.loads(line)
                key = row["key"]
                if key in done:
                    raise ValueError(f"{a.out}: duplicate exam key {key!r}")
                if key not in by_key:
                    raise ValueError(f"{a.out}: exam {key!r} is absent from the current inputs")
                group, _, seed, _, digest = by_key[key]
                expected = {"group": group, "seed": seed, "loadout_sha256": digest, "arms": arms, "budget": budget}
                for field, value in expected.items():
                    if field not in row:
                        raise ValueError(f"{a.out}: cannot resume exam {key!r} without recorded {field}")
                    if row[field] != value:
                        raise ValueError(f"{a.out}: cannot resume exam {key!r} with different {field}")
                outcomes = (row.get("scores") or {}).keys() | (row.get("failed") or {}).keys()
                if outcomes != arms.keys() or _result_arms(row) != outcomes:
                    raise ValueError(f"{a.out}: exam {key!r} has incompatible arm results")
                done.add(key)
                rows.append(row)
    jobs = [(*exam, arms, budget) for key, exam in by_key.items() if key not in done]
    print(f"{len(jobs)} exams to play ({len(done)} done), arms {list(arms)}, budget {budget}", flush=True)
    if not jobs:
        summarize(rows, a.ref)
        return 0
    from GakumasCLI import paths
    lib = a.lib or os.environ.get("GKMS_NATIVE_LIB") or str(paths.NATIVE_LIB)
    sink = open(a.out, "a", encoding="utf-8") if a.out else None
    try:
        with Pool(a.workers, initializer=_init, initargs=(lib,)) as pool:
            for k, r in enumerate(pool.imap_unordered(_play, jobs), 1):
                rows.append(r)
                if sink:
                    sink.write(("\n" if needs_newline else "") + json.dumps(r, ensure_ascii=False) + "\n")
                    needs_newline = False
                    sink.flush()
                if k % 50 == 0:
                    print(f"  {k}/{len(jobs)}", flush=True)
    finally:
        if sink:
            sink.close()
    summarize(rows, a.ref)
    return 0


if __name__ == "__main__":
    sys.exit(main())
