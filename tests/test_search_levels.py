# Copyright (C) 2026 matto49
# SPDX-License-Identifier: AGPL-3.0-or-later
import json

import pytest

from GakumasCLI.scenario.search_context import AUTO_LEVELS_MIN_TRANSITIONS


def _write_ab_rows(path, *rows):
    path.write_text("".join(json.dumps(row) + "\n" for row in rows), encoding="utf-8")


@pytest.fixture
def search_ab_resume(tmp_path):
    import hashlib
    exams, out = tmp_path / "exams.jsonl", tmp_path / "out.jsonl"
    first = {"group": "G", "key": "G#1", "seed": 1, "loadout": {"name": "試験", "cards": {"y": 2, "x": 1}}}
    second = {**first, "key": "G#2", "seed": 2, "loadout": {"cards": {"x": 1, "y": 2}, "name": "試験"}}
    _write_ab_rows(exams, first, second)
    defaults = {"seed": 182, "levels": 2, "iterations": 8, "variant": "gnrpa", "stabilization": 1,
                "repetition_limit": 0, "persist_policy": True}
    row = {"group": "G", "key": "G#1", "seed": 1, "scores": {"L2": 100}, "failed": {"L3": "search failure"},
           "loadout_sha256": hashlib.sha256('{"cards":{"x":1,"y":2},"name":"試験"}'.encode("utf-8")).hexdigest(),
           "arms": {"L2": defaults, "L3": {**defaults, "levels": 3, "seed": 17}}, "budget": {"transitions": 500}}
    args = ["--arm", "L2", "--arm", "L3:levels=3,seed=17", "--transitions", "500",
            "--loadouts", str(exams), "--out", str(out), "--workers", "1", "--lib", "unused"]
    return exams, out, row, args


@pytest.fixture(scope="module")
def searcher(master):
    from GakumasCLI import paths
    from GakumasCLI.native.diffrun import Native
    from GakumasCLI.native.native_search import NativeSearch
    nat = Native(str(paths.NATIVE_LIB))
    with open(paths.APP_ROOT / "data" / "strings.json", encoding="utf-8") as f:
        nat.load_master(master, json.load(f))
    return NativeSearch(nat)


def test_native_search_takes_its_depth_from_the_budget(master, loadouts, searcher):
    from GakumasCLI.scenario.hif import build_hif_loadout_session
    lo = next(iter(loadouts.values()))
    runs = {}
    for name, kw in (("small", dict(transitions=20_000, levels=None)),
                     ("large", dict(transitions=AUTO_LEVELS_MIN_TRANSITIONS, levels=None)),
                     ("given", dict(transitions=AUTO_LEVELS_MIN_TRANSITIONS, levels=2)),
                     ("default", dict(transitions=AUTO_LEVELS_MIN_TRANSITIONS))):
        session, _meta = build_hif_loadout_session(master, lo, seed=7)
        path, st = searcher.policy_search(session, seed=182, **kw)
        assert st["status"] == 0 and path, name
        runs[name] = st
    assert runs["small"]["levels"] == 2
    assert runs["large"]["levels"] == 3
    assert runs["given"]["levels"] == 2
    assert runs["default"]["levels"] == 2
