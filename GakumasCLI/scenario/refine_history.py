# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""A TOPS attempt as the ranking's 履歴 gives it (``client.common.RefineHistory``): the final deck, P items and
breakthrough bonuses, and every audition with its seed, deck, P items, drinks and actions.
"""
from __future__ import annotations

import itertools

from GakumasCLI.scenario import tops

ACTION = {1: "play", 2: "drink", 3: "end", 4: "select"}
COLOURS = ("vocal", "dance", "visual")


# ----------------------------------------------------------------------------- the wire
def _varint(buf, i):
    value = shift = 0
    while True:
        b = buf[i]
        i += 1
        value |= (b & 0x7F) << shift
        shift += 7
        if not b & 0x80:
            return value, i


def _fields(buf):
    """{number: [int or bytes]} of one message."""
    out, i = {}, 0
    while i < len(buf):
        key, i = _varint(buf, i)
        wire = key & 7
        if wire == 0:
            value, i = _varint(buf, i)
        elif wire in (1, 5):
            size = 8 if wire == 1 else 4
            value, i = int.from_bytes(buf[i:i + size], "little"), i + size
        elif wire == 2:
            size, i = _varint(buf, i)
            value, i = bytes(buf[i:i + size]), i + size
        else:
            raise ValueError(f"wire type {wire}")
        out.setdefault(key >> 3, []).append(value)
    return out


def _int(msg, number, default=0):
    return int(msg.get(number, [default])[0])


def _str(msg, number):
    return msg[number][0].decode("utf-8") if number in msg else None


def _strs(msg, number):
    return [v.decode("utf-8") for v in msg.get(number) or ()]


def _ints(msg, number):
    """A repeated int, packed or not."""
    out = []
    for v in msg.get(number) or ():
        if isinstance(v, int):
            out.append(v)
            continue
        i = 0
        while i < len(v):
            n, i = _varint(v, i)
            out.append(n)
    return out


def _card(raw):
    msg = _fields(raw)
    pairs = lambda n: [{"id": _str(c, 1), "customizeCount": _int(c, 2)} for c in map(_fields, msg.get(n) or ())]      # noqa: E731
    return {"id": _str(msg, 1), "upgradeCount": _int(msg, 2), "customizes": pairs(3), "freeCustomizes": pairs(4)}


def _section(raw):
    msg = _fields(raw)
    sit = _fields(msg[99][0]) if msg.get(99) else {}
    stage = _fields(sit[14][0]) if sit.get(14) else {}
    own = _fields(stage[10][0]) if stage.get(10) else {}
    p = _fields(own[3][0]) if own.get(3) else {}
    return {"section": _int(msg, 1), "rank": _int(msg, 2), "score": _int(msg, 3), "pt": _int(msg, 4),
            "app": _str(sit, 1), "master": _str(sit, 3), "static": bool(_int(sit, 9)), "setting": _str(sit, 13),
            "npc_group": _str(stage, 4), "turns": _int(own, 1), "seed": _int(p, 1),
            "permils": [_int(p, n) for n in (53, 54, 55)], "max_stamina": _int(p, 56), "stamina": _int(p, 62),
            "cards": [_card(c) for c in p.get(57) or ()], "items": [_str(_fields(i), 1) for i in p.get(58) or ()],
            "drinks": _strs(p, 60),
            "enchants": [_str(_fields(e), 5) for e in stage.get(110) or ()],
            "permanent_enchants": [_str(_fields(e), 5) for e in stage.get(111) or ()],
            "actions": [[ACTION.get(_int(a, 1)), _ints(a, 2)] for a in map(_fields, p.get(100) or ())]}


def read(body):
    """The record of a Refine/History answer; None when it holds no attempt."""
    top = _fields(body).get(1)
    if not top:
        return None
    msg = _fields(top[0])
    return {"refine": _str(msg, 1), "idol": _str(msg, 20), "score": _int(msg, 12), "grade": _int(msg, 11),
            "cleared": _int(msg, 13), "level_limit": _int(msg, 22), "potential": _int(msg, 23),
            "cards": [_card(c) for c in msg.get(40) or ()], "items": _strs(msg, 41), "parks": _strs(msg, 42),
            "permils": [_int(msg, n) for n in (50, 51, 52)], "max_stamina": _int(msg, 60),
            "sections": [_section(s) for s in msg.get(100) or ()]}


def from_capture(h):
    """The same record from a captured frame (the capture decoder's decoded ``refineHistory``)."""
    card = lambda c: {"id": c["id"], "upgradeCount": int(c.get("upgradeCount") or 0),       # noqa: E731
                      "customizes": list(c.get("customizes") or ()), "freeCustomizes": list(c.get("freeCustomizes") or ())}
    out = []
    for s in h.get("sections") or ():
        sit = s.get("examContestSituation") or {}
        stage = (sit.get("stages") or [{}])[0]
        own = (stage.get("selfSections") or [{}])[0]
        p = own.get("player") or {}
        out.append({"section": int(s["sectionNumber"]), "rank": int(s.get("auditionRank") or 0),
                    "score": int(s.get("auditionScore") or 0), "pt": int(s.get("refineScore") or 0),
                    "app": sit.get("appVersion"), "master": sit.get("masterVersion"),
                    "static": bool(sit.get("isStaticTurnParameterType")), "setting": sit.get("examSettingId"),
                    "npc_group": stage.get("produceExamBattleNpcGroupId"), "turns": int(own.get("limitTurn") or 0),
                    "seed": int(p.get("seed") or 0), "permils": [int(p.get(k + "BonusPermil") or 0) for k in COLOURS],
                    "max_stamina": int(p.get("maxStamina") or 0), "stamina": int(p.get("stamina") or 0),
                    "cards": [card(c) for c in p.get("produceCards") or ()],
                    "items": [i["produceItemId"] for i in p.get("produceItems") or ()],
                    "drinks": list(p.get("produceDrinkIds") or ()),
                    "enchants": [e["id"] for e in stage.get("examStatusEnchants") or ()],
                    "permanent_enchants": [e["id"] for e in stage.get("examPermanentStatusEnchants") or ()],
                    "actions": [[ACTION.get(a.get("actionType")), [int(i) for i in a.get("indexes") or ()]]
                                for a in p.get("examActions") or ()]})
    return {"refine": h.get("refineId"), "idol": h.get("idolCardId"), "score": int(h.get("refineScore") or 0),
            "grade": int(h.get("gradeNumber") or 0), "cleared": int(h.get("clearedTime") or 0),
            "level_limit": int(h.get("levelLimitRank") or 0), "potential": int(h.get("potentialRank") or 0),
            "cards": [card(c) for c in h.get("produceCards") or ()], "items": list(h.get("produceItemIds") or ()),
            "parks": list(h.get("refineParkIds") or ()),
            "permils": [int(h.get(k + "Permil") or 0) for k in COLOURS], "max_stamina": int(h.get("maxStamina") or 0),
            "sections": out}


# ----------------------------------------------------------------------------- a round
def rounds(record, master, setting="refine_setting-refine_plan1"):
    """The record's auditions."""
    from GakumasCLI.scenario.hif import npc_count
    tables = tops.tables(master.master_dir)
    group = "refine_produce_card_customize_group-" + setting.rsplit("-", 1)[-1]
    by_group = {a["produceExamBattleNpcGroupId"]: a for a in tables["RefineStepAudition"].values()}
    out = []
    for s in record["sections"]:
        audition = by_group.get(s["npc_group"]) or {}
        count, _ = npc_count(master.master_dir, s["npc_group"])
        items = list(s["items"]) + [i for i in audition.get("produceItemIds") or () if i not in s["items"]]
        doc = dict(schema=tops.SCHEMA, scenario="tops", round="audition", section=s["section"], step=3, step_type=1,
                   step_id=f"tops_{s['section']}_3_audition", idol_card_id=record["idol"], seed=s["seed"] & 0xffffffff,
                   deck_cards=[tops.deck_card(c, n, tables["custom"], group) for n, c in enumerate(s["cards"], 1)],
                   produce_item_ids=items, drink_ids=list(s["drinks"]), starting_stamina=s["stamina"],
                   max_stamina=s["max_stamina"], limit_turn=s["turns"], score_cap=None, target=None, success_line=None,
                   rank_threshold=None, rank_line=None, rank_estimated=True, rank_source=None, opponents=[],
                   objective="score", advances=count * s["turns"], missions=[], item_counts={}, unverified=[],
                   score_bonus_permils={i + 1: -(-v // 10) * 10 for i, v in enumerate(s["permils"])},
                   colours=tops.colour_cycle(s["permils"], s["turns"]), exam_setting_id=s["setting"],
                   gimmick_group_id=audition.get("produceExamGimmickEffectGroupId"),
                   lesson_start_enchant_ids=list(s["enchants"]), main_item_enchant_ids=list(s["permanent_enchants"]),
                   **tops.AUDITION_RUN)
        actions = [("end",) if op == "end" else (op, list(ix)) if op == "select" else (op, ix[0] if ix else 0)
                   for op, ix in s["actions"]]
        lead = [a[1] for a in itertools.takewhile(lambda a: a[0] == "select", actions)]
        out.append({"section": s["section"], "doc": doc, "lead": lead, "route": actions[len(lead):], "score": s["score"]})
    return out


def opened(master, doc, lead=()):
    """The session of DOC with the picks LEAD made as the first turn opens (ミニホワイトボード)."""
    from GakumasCLI.native.native_session import loading_of, open_loading
    loading, _ = loading_of(master, doc)
    loading.state.select_index_queue = [list(p) for p in lead]
    session = open_loading(loading, doc)
    session.state.select_index_queue = []
    return session


def replay(master, rnd):
    """Plays the recorded route."""
    try:
        s = opened(master, rnd["doc"], rnd["lead"])
    except Exception as exc:  # noqa: BLE001
        return {"end": "build", "detail": f"{type(exc).__name__}: {str(exc)[:200]}"}
    route, i = rnd["route"], 0
    while i < len(route):
        j, picks = i + 1, []
        while j < len(route) and route[j][0] == "select":
            picks.append(list(route[j][1]))
            j += 1
        here = {"at": i, "turn": s.turn, "score": int(s.state.score), "action": list(route[i])}
        if s.finished:
            return {"end": "overrun", **here}
        if tuple(route[i]) not in s.legal_actions():
            return {"end": "illegal", **here, "hand": [c["produce_card_id"] for c in s._zone("hand")]}
        s.state.select_index_queue = picks
        try:
            s.step(tuple(route[i]), observe=False)
        except Exception as exc:  # noqa: BLE001
            return {"end": "raise", **here, "detail": f"{type(exc).__name__}: {str(exc)[:200]}"}
        s.state.select_index_queue = []
        i = j
    score = int(s.state.score)
    end = "unfinished" if not s.finished else "exact" if score == rnd["score"] else "score"
    return {"end": end, "at": i, "turn": s.turn, "score": score}


def drinks_used(rnd):
    """The drinks the player drank in the round, in order."""
    left, used = list(rnd["doc"]["drink_ids"]), []
    for op, *rest in rnd["route"]:
        if op == "drink" and rest[0] < len(left):
            used.append(left.pop(rest[0]))
    return used
