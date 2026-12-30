"""Verify a data pack against raw YAML and run the public native regression suite."""
import argparse
import json
from pathlib import Path
import tempfile

import solver_audit as audit
import solver_bench as bench


def verify(master, package, output):
    source = audit.Master(master)
    with tempfile.TemporaryDirectory() as temp:
        exe = bench.compile_probe(Path(temp))
        raw = bench.effects(exe, package, master, sources=source.sources)
        tests = source.analyze(raw)
        if not all(case["ok"] for case in bench.check_alpha(exe, package)):
            raise ValueError("Alpha removal/reshuffle differs from the expected rules")
        results = bench.replay(exe, package, list(bench.cases()))
    status = audit.classify(tests)
    issues = [item["error"] for item in results if "error" in item]
    if output:
        output.write_text(json.dumps(dict(core=status, tests=tests, replays=results),
                                     ensure_ascii=False), encoding="utf8")
    print(f"{tests['assertions']} checks, {len(tests['failures'])} failures, "
          f"{len(results)} replays, {len(issues)} replay errors, core={status}")
    if status != "ok" or issues:
        raise SystemExit(1)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--master", type=Path, required=True, help="Raw master YAML directory")
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    verify(args.master, args.pack, args.report)
