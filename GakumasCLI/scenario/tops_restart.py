# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""a TOPS exam tried again (再挑戦) while no capture was attached: its start worked out."""
from __future__ import annotations

import copy

from GakumasCLI.engine.rng import ExamRandom
from GakumasCLI.scenario import tops

MASK = 0xFFFFFFFF
STEPS = 5_000


def back(state):
    """The xorshift32 state before ``state``."""
    value = state & MASK
    for shift, left in ((5, True), (17, False), (13, True)):
        before = value
        for _ in range(32 // shift):
            before = value ^ (((before << shift) & MASK) if left else (before >> shift))
        value = before
    return value


def seed_of(master, doc, state):
    """(the seed whose opening of DOC ends on the random state ``state``, the opening's steps)."""
    session, _ = tops.build_session(master, doc)
    end, rng, steps = int(session.deck.rng.state) & MASK, ExamRandom(int(doc["seed"])), 0
    while rng.state != end:
        rng.next_u32()
        steps += 1
        if steps > STEPS:
            raise ValueError("开局用掉的随机数数不出来")
    seed = int(state) & MASK
    for _ in range(steps):
        seed = back(seed)
    return seed, steps


def with_seed(updated, kind, seed):
    """A copy of a start's ``updatedData`` with the exam's seed replaced."""
    out = copy.deepcopy(updated)
    progress = out["userRefineProgress"]
    here = (progress["sectionNumber"], progress["sectionStepNumber"])
    for row in out["userRefineProgressSectionStepList"]:
        if (row.get("sectionNumber"), row.get("sectionStepNumber")) == here:
            exam = (row["refineLesson"] if kind == "lesson" else
                    row["auditionExamContestSituation"]["stages"][0]["selfSections"][0]["player"])
            exam["seed"] = int(seed) & MASK
    return out


def setup_of(rows):
    """{colours, bonuses} of the last exam ROWS set up (the turn-0 rows on the model its anchor names)."""
    models, last = {}, {}
    for row in rows:
        kind, payload = row.get("kind"), row.get("payload") or {}
        if kind == "main_model_anchor":
            last = models.get((payload.get("main_model_anchor") or {}).get("parameter_model")) or {}
        elif row.get("turn") == 0 and kind == "turn_param":
            types = (payload.get("turn_param") or {}).get("parameter_types") or {}
            if types.get("available"):
                models.setdefault(row.get("parameter_model"), {})["colours"] = types.get("values")
        elif row.get("turn") == 0 and kind == "battle_bonus_permil_write":
            models.setdefault(row.get("parameter_model"), {})["bonuses"] = payload.get("requested_values")
    return dict(last)
