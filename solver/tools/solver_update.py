"""Offline solver comparisons. This module has no publication or plugin dependencies."""
import base64
import json
from pathlib import Path
import subprocess
import zlib

import solver_bench as bench
import solver_audit as audit
import solver_chains

HERE = Path(__file__).resolve().parent


def git(repo, *args, env=None):
    return subprocess.check_output(["git", "-C", repo, *args], env=env).decode().strip()


def contents(payload):
    doc = json.loads(payload)
    raw = zlib.decompress(base64.b64decode(doc["tables"], validate=True))
    if len(raw) != doc["rawSize"]:
        raise ValueError("Invalid table length")
    return (doc["format"], doc["rules"], doc["layout"], raw, doc["strategies"], doc["aliases"])


def quality(result):
    score, hp = result["score"], result["hp"]
    # Compare the same objective that chose the route. Old release exports
    # lacking the mission-aware key use their original ordering below.
    if "priorityKey" in result:
        return tuple(result["priorityKey"])
    goal = result.get("goalMode", 0)
    met = goal == 1 and result.get("targetMet", False)
    drinks = result.get("drinks", -result.get("drinkUsed", 0))
    tops = result.get("tops") or {}
    reward = tops.get("reward", 0)
    # Mirror TopsObjective::value. A non-final audition can trade surplus
    # points for carry-over resources only after reaching the target.
    if tops.get("carry") and met:
        return met, reward, drinks, hp, score
    if tops.get("last"):
        return met, score, hp, 0, 0
    if tops.get("section"):
        return met, score, reward, drinks, hp
    if goal == 2:
        return met, drinks, score, hp, reward
    return met, score, hp, drinks, reward


def compare(left, right):
    pairs = [(quality(a), quality(b)) for a, b in zip(left, right, strict=True)
             if "error" not in a and "error" not in b]
    return dict(wins=sum(a > b for a, b in pairs), ties=sum(a == b for a, b in pairs),
                losses=sum(a < b for a, b in pairs), incomparable=len(left)-len(pairs))


def choose(packs, results, audits):
    """Compare packages replayed on the same merged engine and workspace adapter."""
    old = packs["live"]
    old_cards = bench.card_names(old[3])
    eligible = []
    for name in ("fork", "upstream"):
        if name not in packs:
            continue
        pack = packs[name]
        if audit.classify(audits[name]) != "ok":
            continue
        if pack[:3] != old[:3] or not old_cards.keys() <= bench.card_names(pack[3]).keys():
            continue
        if not results[name] or any("error" in r for r in results[name]):
            continue
        delta = compare(results[name], results["live"])
        if not delta["losses"] and delta["incomparable"] < len(results[name]):
            eligible.append(name)
    if not eligible:
        raise ValueError("No compatible candidate without replay regressions")
    if len(eligible) == 2:
        delta = compare(results["upstream"], results["fork"])
        if delta["wins"] and delta["losses"]:
            raise ValueError("Mixed A/B results. Review the report before publishing.")
        if delta["wins"]:
            return "upstream"
    return eligible[0]


def phase_changes(current, previous):
    """A source can move within the YAML without changing how a choice is made."""
    new = {row["key"]: row for row in current}
    old = {row["key"]: row for row in previous}
    changes = dict(added=[new[k] for k in sorted(new.keys() - old.keys())],
                   removed=[old[k] for k in sorted(old.keys() - new.keys())], changed=[])
    for key in sorted(new.keys() & old.keys()):
        before, after = old[key], new[key]
        fields = sorted(k for k in (before.keys() | after.keys()) - {"index", "name"}
                        if before.get(k) != after.get(k))
        if fields:
            changes["changed"].append(dict(before=before, after=after, fields=fields))
    return changes


def selection_history(orig, tables):
    """Use the preceding MasterTrans version, not the last local audit or
    most recent unrelated translation commit. Never check out older files.
    """
    current = bench.selection_specs(tables["effects"], tables["searches"])
    phases = solver_chains.phase_selections(tables, tables.get("refine", ()))
    result = dict(audit.selection_report(current), phaseSelections=phases, phaseChanges=None)
    root = orig.parent.parent
    version = "gakumasu-diff/master-version.txt"
    try:
        commits = git(root, "log", "-2", "--format=%H", "--", version).splitlines()
        if len(commits) < 2:
            return result
        previous = commits[1]
        # Reuse unchanged tables from the clean local snapshot. A trigger or
        # an attachment can change while the effect and search IDs stay put.
        diff = git(root, "diff", "--no-renames", "--name-status", previous, "HEAD", "--", "gakumasu-diff/orig")
        changed = {path: status for status, path in (line.split("\t", 1) for line in diff.splitlines())}
        old = {}
        for key in solver_chains.PHASE_TABLES:
            path = f"gakumasu-diff/orig/{audit.SOURCE_TABLES[key]}.yaml"
            if path not in changed:
                old[key] = tables.get(key, ())
            elif changed[path] == "A":
                old[key] = []
            else:
                old[key] = audit.parse_table(git(root, "show", f"{previous}:{path}"))
        result.update(audit.selection_report(current, bench.selection_specs(old["effects"], old["searches"])))
        result["phaseChanges"] = phase_changes(phases, solver_chains.phase_selections(old, old["refine"]))
        result.update(previous=git(root, "show", f"{previous}:{version}"),
                      current=(orig.parent / "master-version.txt").read_text("utf-8-sig").strip())
    except (OSError, subprocess.SubprocessError, ValueError, KeyError, audit.yaml.YAMLError) as exc:
        # Unavailable history does not invalidate the current native audit.
        result["historyError"] = str(exc)
    return result


def local_inputs():
    files = [*HERE.glob("*.py"), *HERE.glob("solver_*.hpp"), *HERE.glob("solver_*.inl"),
             HERE / "solver_probe.cpp", HERE / "solver_policy.json", HERE / "prepare_exam_solver.ps1",
             *(HERE.parent / "engine").glob("*.*")]
    return {p.name: p.stat().st_mtime_ns for p in files if p.is_file()}
