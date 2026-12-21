# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Refine openings. Only server progress at or before Start and the current model's observations are inputs."""
from __future__ import annotations

import json
from dataclasses import replace
from functools import lru_cache
from pathlib import Path

from GakumasCLI.scenario.exam_loadout import ExamInputError
from GakumasCLI.scenario.exam_session import ExamLoading, ProduceState, SegmentConfig, open_exam
from GakumasCLI.scenario.plan_support import idol_plan

SCHEMA = "gkms.refine_loadout.v1"
OBJECTIVES = {"score": "分数最高", "stamina": "过名次线后做任务、保体力"}
NO_LINE = "缺少完整的对手分数或区间，无法估算名次线"
RANGE_NOTICE = "按区间估算，实际分数可能更高"
SEED_NOTICE = "对手按开局种子推算"
DRINK_NOTE = "TOPS 的饮料会带到后面，默认不用；可随时选这场要用哪几瓶"
ITEM_COUNT_NOTE = "P 道具触发计数按每场重新计算"
MISSION_NOTE = "本场任务不计数"
GAP = "课程牌组缺号，请从 TOPS 开始时采集"
GAP_MISMATCH = "课程牌组缺号，考试里的牌组也对不上"


def rival_draws(rivals, colours, seed):
    """each rival's score of each turn under ``seed`` and its total, drawn as the client's CalculateAuditionNpc draws
    them for H.I.F: rival-major, one call a turn, the turn's least score plus a draw of width + 1, least score
    and width spread by GetScoreList (``npc_score_list``).
    """
    from GakumasCLI.engine.rng import ExamRandom
    from GakumasCLI.tools.hif_seed_solve import npc_score_list
    rng = ExamRandom(int(seed) & 0xffffffff)
    out = []
    try:
        for index, npc in enumerate(rivals, 1):
            low, high = int(npc["scoreMin"]), int(npc["scoreMax"])
            if not 0 <= low <= high:
                return None
            least = npc_score_list(low, npc, colours)
            width = npc_score_list(high - low, npc, colours)
            turns = [a + rng.range(0, w + 1) for a, w in zip(least, width, strict=True)]
            out.append(dict(number=npc.get("number", index), turns=turns, total=sum(turns)))
    except (KeyError, TypeError, ValueError):
        return None
    return out


def rank_target(rivals, rank, npcs, drawn=None):
    """(line, estimated, rows, source)."""
    rows = [dict(number=r.get("number", i), mob=r.get("produceExamBattleNpcMobId"),
                 score_min=r.get("scoreMin"), score_max=r.get("scoreMax")) for i, r in enumerate(rivals, 1)]
    if not 0 < rank <= len(rows):
        return None, False, rows, None
    exact = {r.get("number", i): r.get("score") for i, r in enumerate(npcs, 1)}
    seeded = {d["number"]: d["total"] for d in drawn or ()}
    numbers = {r["number"] for r in rows}
    if (len(exact) == len(npcs) == len(rows) and set(exact) == numbers
            and all(type(v) is int and v >= 0 for v in exact.values())):
        for row in rows:
            row["actual"] = exact[row["number"]]
        scores, estimated, source = exact.values(), False, "observed"
    elif drawn and len(seeded) == len(drawn) == len(rows) and set(seeded) == numbers:
        for row in rows:
            row["drawn"] = seeded[row["number"]]
        scores, estimated, source = seeded.values(), False, "seed"
    else:
        if not all(type(r["score_min"]) is int and type(r["score_max"]) is int
                   and 0 <= r["score_min"] <= r["score_max"] for r in rows):
            return None, False, rows, None
        scores = [r["score_max"] for r in rows]
        estimated, source = any(r["score_min"] != r["score_max"] for r in rows), "range"
    return sorted(scores, reverse=True)[rank - 1] + 1, estimated, rows, source


def rank_notice(doc):
    if not doc.get("rank_line"):
        return ""
    note = f"名次线 {doc['rank_line']}"
    if doc.get("rank_source") == "seed":
        return note + "（" + SEED_NOTICE + "）"
    return note + ("（" + RANGE_NOTICE + "）" if doc["rank_estimated"] else "")


TASK_WEIGHT = 10 ** 15
STAMINA_WEIGHT = 10 ** 12
LAST_SECTION_NOTE = "最后一节，体力和再抽選都用不上了，按分数最高打"


def goal_objective(doc, chosen):
    """The objective a TOPS audition plays under when the player chose ``chosen``: 'stamina' needs a rank line, and the
    last section is played for its score."""
    if chosen == "stamina" and (not doc.get("rank_line") or doc.get("last_section")):
        return "score"
    return chosen


def goal_label(doc, chosen):
    """The topbar's goal of a TOPS audition."""
    if chosen == "stamina" and doc.get("last_section"):
        return f"{OBJECTIVES['score']}（{LAST_SECTION_NOTE}）"
    return OBJECTIVES[goal_objective(doc, chosen)]


def audition_goal(doc):
    """past it, by the tasks met, then the stamina the whole audition ends with, then the score."""
    line = doc.get("rank_line")
    if not line:
        return None
    source = {"observed": "对手实际分 +1", "seed": "对手推算分 +1"}.get(doc.get("rank_source"), "对手区间上限 +1")
    goal = {"mode": "stamina", "margin": 0, "kind": "tops", "base": int(line), "source": source,
            "target": int(line), "pass_line": int(line), "max_stamina": int(doc.get("max_stamina") or 0) or None,
            "label": OBJECTIVES["stamina"], "clip_weight": 0.0, "stamina_weight": float(STAMINA_WEIGHT)}
    missions = [dict(number=int(m["number"]), threshold=int(m["threshold"]), rerolls=int(m["rerolls"]),
                     weight=float(TASK_WEIGHT * int(m["rerolls"]))) for m in doc.get("missions") or ()]
    if missions:
        goal["missions"] = missions
    return goal


def lesson_goal(doc):
    """The topbar's lesson goal: the perfect line, the stamina tie-break, and the success line beside it."""
    target, success = doc["target"], doc.get("success_line")
    if success and success < target:
        return f"打到完美线 {target} 分（成功线 {success}），同分先保体力，再早点打完"
    return f"打到 {target} 分，同分先保体力，再早点打完"
PT_NOTE = "pt 是每节试镜分÷100 进位后相加"


def section_pt(score):
    """A section's pt from its audition score (unverified: see PT_NOTE)."""
    return -(-int(score) // 100)


def scores_of(updated):
    """{section: audition score} of a Refine response (its userRefineProgressSectionStepList rows that hold one)."""
    out = {}
    for row in updated.get("userRefineProgressSectionStepList") or ():
        score = row.get("auditionScore")
        if score is not None and row.get("sectionNumber") is not None:
            out[int(row["sectionNumber"])] = int(score)
    return out


COLOURS = ("vocal", "dance", "visual")


@lru_cache(maxsize=4)
def tables(folder):
    def rows(name):
        with (Path(folder) / (name + ".jsonl")).open(encoding="utf-8") as f:
            for line in f:
                if line.strip():
                    yield json.loads(line)["decoded"]
    return {name: {row["id"]: row for row in rows(name)}
            for name in ("RefineSetting", "RefineStepAudition", "ExamSetting", "ProduceExamBattleConfig")} | {
        "custom": {(r["id"], r["produceCardId"]): r["produceCardCustomizeIds"]
                   for r in rows("RefineProduceCardCustomizeGroup")},
    }


def colour_cycle(permils, turns):
    """The turn colours (1 Vo, 2 Da, 3 Vi) of an audition from its Vo / Da / Vi multipliers: lowest, middle, highest over
    and over.
    """
    shown = [-(-int(v) // 10) * 10 for v in permils]
    order = sorted(range(3), key=lambda i: (-shown[i], i))[::-1]
    return [order[k % 3] + 1 for k in range(turns)]


def turn_colours(colours):
    """{turn: colour} of an audition."""
    return {turn: colours[min(turn, len(colours)) - 1] for turn in range(1, 41)}


def update_cards(cards, updated):
    """Keep deleted numbers as tombstones."""
    for row in updated.get("userRefineProgressProduceCardList") or ():
        cards[int(row["number"])] = row


def fill_lesson_deck(cards, client, snapshot=None):
    """a lesson's deck where the capture missed numbers of it -- (deck [(number, row)], filled [(number, row, source)]).
    """
    gone = {n for n, c in cards.items() if c.get("deleted")}
    live = sorted((n, c) for n, c in cards.items() if not c.get("deleted"))
    client = [(str(cid), int(up)) for cid, up in client]
    at, start = {}, 0
    for n, c in live:
        cid = c.get("produceCardId") or c["id"]
        room = (n - 1) - sum(1 for g in gone if g < n)
        i = next((i for i in range(start, min(len(client), room + 1)) if client[i][0] == cid), None)
        if i is None:
            raise ExamInputError(GAP_MISMATCH)
        at[i], start = (n, c), i + 1
    lined = _line_up([cid for cid, _ in client], [c.get("produceCardId") or c["id"] for c in snapshot or ()])
    deck, filled, last = [], [], 0
    nexts = sorted(at)
    for i, (cid, up) in enumerate(client):
        if i in at:
            n, c = at[i]
            if int(c.get("upgradeCount", 0)) != up:
                c = dict(c, upgradeCount=up)
        else:
            bound = next((at[k][0] for k in nexts if k > i), None)
            n = next((m for m in range(last + 1, bound or 10 ** 6) if m not in cards), None)
            if n is None:
                raise ExamInputError(GAP_MISMATCH)
            shot = (snapshot or ())[lined[i]] if i in lined else None
            c = {"produceCardId": cid, "upgradeCount": up,
                 "customizes": list((shot or {}).get("customizes") or ()),
                 "freeCustomizes": list((shot or {}).get("freeCustomizes") or ())}
            filled.append((n, c, "audition" if shot is not None else None))
        deck.append((n, c))
        last = n
    return deck, filled


def audition_deck(updated):
    """the own deck (its player's produceCards) of the latest audition a Refine response carries -- a
    StepAuditionStart's, also a StepAuditionEnd's (seq 29) -- else None."""
    rows = [r for r in updated.get("userRefineProgressSectionStepList") or () if r.get("auditionExamContestSituation")]
    if not rows:
        return None
    row = max(rows, key=lambda r: (int(r.get("sectionNumber") or 0), int(r.get("sectionStepNumber") or 0)))
    try:
        return list(row["auditionExamContestSituation"]["stages"][0]["selfSections"][0]["player"]["produceCards"])
    except (KeyError, IndexError, TypeError):
        return None


def _line_up(a, b):
    """{index in a: index in b} of a longest common run (subsequence) of the two id lists."""
    m, k = len(a), len(b)
    best = [[0] * (k + 1) for _ in range(m + 1)]
    for i in range(m - 1, -1, -1):
        for j in range(k - 1, -1, -1):
            best[i][j] = best[i + 1][j + 1] + 1 if a[i] == b[j] else max(best[i + 1][j], best[i][j + 1])
    out, i, j = {}, 0, 0
    while i < m and j < k:
        if a[i] == b[j]:
            out[i], i, j = j, i + 1, j + 1
        elif best[i + 1][j] >= best[i][j + 1]:
            i += 1
        else:
            j += 1
    return out


def deck_card(row, number, custom, group):
    cid = row.get("produceCardId") or row["id"]
    choices = []
    for spec in (row.get("customizes") or []) + (row.get("freeCustomizes") or []):
        key = spec["id"]
        if key.startswith("p_card_custom-refine") and spec in (row.get("customizes") or []) and (
                key not in custom.get((group, cid), ())):
            raise ExamInputError(f"TOPS 自定义组不匹配 {cid} / {key}")
        choices.append({"id": key, "customize_count": int(spec["customizeCount"])})
    return {"number": number, "produce_card_id": cid, "base_upgrade_count": int(row.get("upgradeCount", 0)),
            "customizes": choices}


def exam_missions(master, rows):
    """Slots are numbered from 1."""
    missions = []
    for index, row in enumerate(rows, 1):
        number = int(row.get("number", index))
        key = row["produceExamTriggerId"]
        trigger = master.triggers.get(key) or {}
        phases = [p["number"] for p in trigger.get("phaseTypes", ())]
        fields = {v["number"] for v in trigger.get("fieldStatusTypes", ())}
        threshold, quantity = int(row["thresholdTriggerCount"]), int(row["quantity"])
        if (not key.startswith("e_trigger-refine") or phases not in ([5], [23])
                or not fields <= {22, 33, 38, 51, 55, 56, 60, 61, 62, 63}
                or (phases == [23] and (trigger.get("produceCardSearchId") or
                                         not (trigger.get("phaseValues") or [0])[0]))
                or row.get("resourceType") != 14 or min(threshold, quantity) < 1
                or row.get("resultTriggerCount")):
            raise ExamInputError(f"未核实的 TOPS 任务或续考计数 {key}")
        missions.append(dict(number=number, trigger=key, threshold=threshold, rerolls=quantity))
    missions.sort(key=lambda r: r["number"])
    if len(missions) > 3 or [m["number"] for m in missions] != list(range(1, len(missions)+1)):
        raise ExamInputError("TOPS 任务编号不完整")
    return missions


def mission_results(missions, state, observed):
    """Count each threshold reward once."""
    counts = {int(row["number"]): int(row.get("resultTriggerCount", 0)) for row in observed}
    return [dict(number=m["number"], trigger=key, engine=hits, client=counts.get(m["number"], 0),
                 equal=hits == counts.get(m["number"], 0),
                 reward_rerolls=m["rerolls"] if hits >= m["threshold"] else 0)
            for m, (key, hits) in zip(missions, state.tops_missions, strict=True)]


AUDITION_RUN = {"run_transitions": 4_000_000, "run_levels": 4, "run_variant": "nrpa",
                "run_tail_seconds": 3.5}
AUDITION_PRIORS = {
    "i_card-shro-3-018": "tops_all.json",
    "i_card-atbm-3-012": "tops_all.json",
    "i_card-hume-3-016": "tops_all.json",
    "i_card-ssmk-3-012": "tops_all.json",
    "i_card-ttmr-3-011": "tops_all.json",
    "i_card-amao-3-015": "tops_amao.json",
    "i_card-fktn-3-013": "tops_fktn.json",
    "i_card-hmsz-3-020": "tops_hmsz.json",
    "i_card-hrnm-3-017": "tops_hrnm.json",
    "i_card-hski-3-008": "tops_hski.json",
    "i_card-jsna-3-002": "tops_jsna.json",
    "i_card-kcna-3-014": "tops_kcna.json",
    "i_card-kllj-3-022": "tops_kllj.json",
}


@lru_cache(maxsize=None)
def _prior(name):
    from GakumasCLI.scenario.policy_search import load_prior
    return load_prior(Path(__file__).resolve().parents[1] / "priors" / name)


def audition_policy(doc, default=None):
    """Policy keywords for an explicitly configured TOPS audition, local to this job."""
    if doc.get("scenario") != "tops" or doc.get("round") != "audition" or not doc.get("run_variant"):
        return {}
    name = AUDITION_PRIORS.get(doc["idol_card_id"])
    prior = _prior(name) if name else default or _prior("prior_rev80_drink_turns.json")
    return {"variant": doc["run_variant"], "prior": prior}


OPEN_SECONDS = {"lesson": 20, "audition": 30}


def round_budget(doc):
    """(open_seconds, score_cap) of a TOPS exam (hif_live.hif_round_budget)."""
    return OPEN_SECONDS["lesson" if doc["round"] == "lesson" else "audition"], doc.get("target")


def loadout(master, updated, cards, kind, *, colours=None, bonuses=None, objective="score", client_deck=None,
            snapshot=None):
    t = tables(master.master_dir)
    p = updated["userRefineProgress"]
    section, step = int(p["sectionNumber"]), int(p["sectionStepNumber"])
    rows = [r for r in updated["userRefineProgressSectionStepList"]
            if (r.get("sectionNumber"), r.get("sectionStepNumber")) == (section, step)]
    if len(rows) != 1:
        raise ExamInputError("缺少本节当前步骤")
    row = rows[0]
    typ = int(row["selectedStepType"])
    setting = t["RefineSetting"][p["refineSettingId"]]
    lesson = kind == "lesson"
    player = p
    advances = 0
    filled = ()
    rank = line = source = None
    estimated, opponents = False, []
    turns = None
    if lesson:
        ex = row["refineLesson"]
        if typ not in (50, 51, 52) or ex["stepType"] != typ:
            raise ExamInputError("课程类型不一致")
        seed, limit = ex["seed"], int(ex["limitTurn"])
        success, cap = int(ex["successThreshold"]), int(ex.get("perfectThreshold") or ex["successThreshold"])
        if not 0 < success <= cap:
            raise ExamInputError("课程分数线无效")
        target = cap
        gimmick = ex.get("produceExamGimmickEffectGroupId")
        deck = [(n, c) for n, c in sorted((cards or {}).items()) if not c.get("deleted")]
        whole = bool(cards) and min(cards) == 1 and len(cards) == max(cards)
        if client_deck and (not whole or len(client_deck) != len(deck)):
            deck, filled = fill_lesson_deck(cards or {}, client_deck, snapshot)
        elif not whole:
            raise ExamInputError(GAP)
        exam_setting = setting["examSettingID"]
        objective = "lesson"
    else:
        if typ != 1:
            raise ExamInputError("试镜类型不一致")
        aud = t["RefineStepAudition"][row["refineStepAuditionId"]]
        head, _, tail = aud["id"].rpartition("_")
        last_section = tail.isdigit() and f"{head}_{int(tail) + 1:0{len(tail)}d}" not in t["RefineStepAudition"]
        battle = t["ProduceExamBattleConfig"][aud["produceExamBattleConfigId"]]
        situation = row["auditionExamContestSituation"]
        stage = situation["stages"][0]
        own = stage["selfSections"][0]
        player = own["player"]
        seed, limit = player["seed"], int(own["limitTurn"])
        if limit != battle["turn"] or stage.get("produceExamBattleNpcGroupId") != aud["produceExamBattleNpcGroupId"]:
            raise ExamInputError("试镜场次与主数据不一致")
        exam_setting = situation["examSettingId"]
        deck = list(enumerate(player["produceCards"], 1))
        rank, cap = int(aud["rankThreshold"]), None
        from GakumasCLI.scenario.hif import npc_count
        count, rivals = npc_count(master.master_dir, aud["produceExamBattleNpcGroupId"])
        if not situation.get("isStaticTurnParameterType"):
            raise ExamInputError("试镜非固定回合属性，开局随机数尚未核实")
        advances = count * limit
        gimmick = aud.get("produceExamGimmickEffectGroupId")
        if not colours or len(colours) != limit or any(x not in (1, 2, 3) for x in colours):
            raise ExamInputError("缺少本场试镜回合属性")
        line, estimated, opponents, source = rank_target(rivals, rank, row.get("auditionNpcs") or (),
                                                         rival_draws(rivals, list(colours), seed))
        if not bonuses or not all(bonuses.get(k) for k in COLOURS):
            raise ExamInputError("缺少本场试镜实际倍率")
        turns = list(colours)
        if objective == "stamina" and line is None:
            raise ExamInputError(NO_LINE)
        target = line if objective == "stamina" else None
    if not deck or not 0 < limit <= 40:
        raise ExamInputError("缺少牌组或考试回合数无效")
    missions = updated.get("userRefineProgressExamMissionList") or ()
    if not lesson and not missions:
        missions = stage.get("examMissions") or ()
    items = list(player.get("produceItems") or ())
    item_counts = {i["produceItemId"]: [int(i.get("fireCount") or 0), int(i.get("reactionCount") or 0)]
                   for i in items if i.get("fireCount") or i.get("reactionCount")}
    unverified = [ITEM_COUNT_NOTE] if item_counts else []
    if filled:
        unverified.append(filled_note(master, filled))
    item_ids = [i["produceItemId"] for i in items]
    if not lesson:
        for iid in aud.get("produceItemIds", ()):
            if iid not in item_ids:
                item_ids.append(iid)
    try:
        mission_rows = exam_missions(master, missions)
    except ExamInputError as exc:
        mission_rows = []
        unverified.append(f"{MISSION_NOTE}（{exc}）")
    permils = {i: int(bonuses[k] if not lesson else p[k+"Permil"]) for i, k in enumerate(COLOURS, 1)}
    permanent = "examPermanentLessonStatusEnchants" if lesson else "examPermanentAuditionStatusEnchants"
    return dict(schema=SCHEMA, scenario="tops", round=kind, section=section, step=step, step_type=typ,
                step_id=f"tops_{section}_{step}_{kind}", idol_card_id=p["idolCardId"], seed=int(seed) & 0xffffffff,
                deck_cards=[deck_card(c, n, t["custom"], p.get("refineProduceCardCustomizeGroupId")) for n,c in deck],
                produce_item_ids=item_ids, drink_ids=list(player.get("produceDrinkIds") or ()),
                starting_stamina=int(player["stamina"]), max_stamina=int(player["maxStamina"]),
                limit_turn=limit, score_cap=cap, target=target, success_line=success if lesson else None,
                rank_threshold=rank, rank_line=line, rank_estimated=estimated, rank_source=source,
                opponents=opponents,
                objective=objective, advances=advances, last_section=bool(not lesson and last_section),
                missions=mission_rows, item_counts=item_counts, unverified=unverified,
                score_bonus_permils=permils, colours=turns, exam_setting_id=exam_setting, gimmick_group_id=gimmick,
                lesson_start_enchant_ids=[x["id"] for x in p.get("examStatusEnchants", ())],
                main_item_enchant_ids=[x["id"] for x in p.get(permanent, ())],
                **({} if lesson else AUDITION_RUN))


def filled_note(master, filled):
    """the topbar's words for the cards fill_lesson_deck put in."""
    def name(c):
        row = master.cards.get((c["produceCardId"], int(c.get("upgradeCount", 0)))) or master.cards.get(
            (c["produceCardId"], 0)) or {}
        return row.get("name") or c["produceCardId"]
    from_audition = [name(c) for _, c, source in filled if source]
    unknown = [name(c) for _, c, source in filled if not source]
    return (f"牌组缺号，按考试里的牌组补了 {len(filled)} 张"
            + (f"，定制取自上一场试镜：{'、'.join(from_audition)}" if from_audition else "")
            + (f"，定制不明（按没有定制算）：{'、'.join(unknown)}" if unknown else ""))


def build_session(master, doc, seed=None):
    from GakumasCLI.engine.card_data import greedy_select_policy
    from GakumasCLI.scenario.hif import _fires_at_exam_start
    lesson = doc["round"] == "lesson"
    idol = idol_plan(master, doc["idol_card_id"])
    if not idol:
        raise ExamInputError("缺少 TOPS 偶像卡")
    plan, _ = idol
    for card in doc["deck_cards"]:
        if (card["produce_card_id"], 0) not in master.cards:
            raise ExamInputError(f"未知技能卡 {card['produce_card_id']}")
        for choice in card.get("customizes", ()):
            if (choice["id"], choice["customize_count"]) not in master.customizes:
                raise ExamInputError(f"未知自定义 {choice['id']}")
    setting = tables(master.master_dir)["ExamSetting"][doc["exam_setting_id"]]
    if setting["id"] != "p_exam_setting-refine_global":
        raise ExamInputError("未知 TOPS 考试设置")
    if not hasattr(master, "_tops_master"):
        master._tops_master = replace(master, exam_setting={"examTurnEndRecoveryStamina": 0, **setting})
    master = master._tops_master
    enchants, per_turn = list(doc["main_item_enchant_ids"]), []
    waiting = []
    for eid in doc["lesson_start_enchant_ids"]:
        (enchants if _fires_at_exam_start(master, eid) else waiting).append(eid)
    for iid in doc["produce_item_ids"]:
        for key in master.items[iid].get("produceItemEffectIds", ()):
            effect = master.item_effects[key]
            eid = effect.get("produceExamStatusEnchantId")
            if eid:
                if eid not in enchants:
                    enchants.append(eid)
                if effect.get("effectCountPerTurn"):
                    if effect["effectCountPerTurn"] != 1:
                        raise ExamInputError("不支持的 P 道具回合次数")
                    per_turn.append(eid)
    for eid in enchants + waiting:
        if eid not in master.enchants:
            raise ExamInputError(f"未知考试效果 {eid}")
    for did in doc["drink_ids"]:
        if did not in master.drinks:
            raise ExamInputError(f"未知饮料 {did}")
    if doc["gimmick_group_id"] and doc["gimmick_group_id"] not in master.gimmicks:
        raise ExamInputError("缺少课程机关")
    state = ProduceState(doc["starting_stamina"], doc["max_stamina"], doc["deck_cards"], enchants,
                         plan_type=plan, item_enchant_limits=master.item_enchant_limits(doc["produce_item_ids"]))
    seed = int(doc["seed"] if seed is None else seed) & 0xffffffff
    cfg = SegmentConfig(doc["step_id"], "Lesson TOPS" if lesson else "Audition TOPS", doc["limit_turn"],
                        doc["score_cap"], doc["step_type"]-49 if lesson else None, seed,
                        turn_parameter_types=turn_colours(doc["colours"]) if not lesson else None,
                        audition_permils=None if lesson else {int(k): v for k,v in doc["score_bonus_permils"].items()},
                        gimmick_group_id=doc["gimmick_group_id"], lesson_start_enchant_ids=waiting,
                        segment_start_rng_advances=doc["advances"], resolve_initial_cards=True, upgrade_tiers=set(master.cards), drink_ids=doc["drink_ids"])
    if doc.get("search_to_line"):
        cfg.segment_type = "Lesson TOPS target"
    cfg.once_per_turn = per_turn
    loading = ExamLoading(master, state, cfg)
    if doc.get("missions"):
        loading.state.tops_missions = [[m["trigger"], 0] for m in doc["missions"]]
    if loading.state.unresolved_effects:
        raise ExamInputError(str(loading.state.unresolved_effects[0]))
    loading.deck.select_policy = greedy_select_policy(master.cards)
    loading.deck.select_choices = []
    meta = dict(scenario="tops", mode_label="TOPS", round_label="课程" if lesson else "试镜",
                lesson=lesson, step_id=doc["step_id"], limit_turn=doc["limit_turn"], score_cap=doc["score_cap"],
                clear_score=doc["target"], plan_type=plan, rival_scores=[], open_runs=1, final_audition=False,
                rank_threshold=doc.get("rank_threshold"), drink_note=DRINK_NOTE)
    loading.state.select_index_queue = [list(p) for p in doc.get("opening_picks") or ()]
    session = open_exam(loading, doc, seed)
    if session is not loading:
        session.state.select_index_queue = []
    return session, meta