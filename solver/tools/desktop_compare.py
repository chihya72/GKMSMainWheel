"""Compare two independently prepared desktop cores using the same JSONL input."""
import json
import sys

from snapshot_solver import Labels, replay, rules_for, setup


def compare_case(runtime, row):
    master, search, restore = runtime
    session, issues = restore(master, row)
    if issues:
        raise ValueError(str(issues[:2]))
    goal = row.get("goalMode", 0)
    keep = goal == 2
    target = row["target"] if goal == 1 else 0
    rules = rules_for(target, keep, row.get("maxStamina"), row["mode"] == "Tower")
    line, stats = search.policy_search(session.clone(), seed=182, levels=2, iterations=8,
                                       transitions=5000, rules=rules, pick_variants=4,
                                       variant="nrpa" if "Refine" in row["mode"] else "gnrpa")
    if stats["status"] or not line:
        raise ValueError(f"search status {stats['status']}")
    result = replay(session, Labels(row), line, keep)
    return {k: result[k] for k in ("score", "hp", "drinks")} | dict(
        targetMet=bool(target and result["score"] >= target), goalMode=goal)


if __name__ == "__main__":
    # Each process loads exactly one native library and its own string index.
    runtime = setup(sys.argv[1])
    for line in sys.stdin:
        try:
            result = compare_case(runtime, json.loads(line))
        except (ValueError, KeyError, IndexError, RuntimeError) as exc:
            result = {"error": str(exc)[:240]}
        print(json.dumps(result))
