# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Read-only, paired H.I.F. previews. All choices are applied to new simulator branches."""
from __future__ import annotations

import statistics
import time

from GakumasCLI.produce import produce_effects as pe
from GakumasCLI.scenario import timeline as TL
from GKMSPS.ps import autoplay as AP, candidates as C, exam as X, forecast as F, targets
from GKMSPS.ps.sim import ATTRS, MAIN, SELECTION, STAGE, STEP_TAIL, Sim, SimError

TRANSITIONS = 20_000
FIRST = 3
MAX_SAMPLES = 6


def _meta(sim, stage):
    s = sim.s
    difficulty = sim.d.difficulty(s["idol"], s["produce_id"], STEP_TAIL[stage])
    return {"produce_id": s["produce_id"], "step_type": STEP_TAIL[stage],
            "rank_threshold": int(difficulty.get("rankThreshold") or 1)}


def goals(sim):
    s, st = sim.s, sim.auto_settings()
    obj = st["objective"]
    target = targets.threshold(obj, st["target_rating"])
    t = (s.get("queue") or [{}])[0]
    status = {"complete": "搜索路线完整", "incomplete": "搜索未完，已用合法动作补完",
              "illegal": "搜索动作不可用，已用合法动作补完"}
    out = dict(objective=obj, target=target, profile=C.deck_profile(sim), provisional=not s["done"],
               rating=None, standings=None, next=None, search_status=status.get(s.get("ui", {}).get("search_status")))
    stage = F.next_audition(sim)[0] if not s["done"] else None
    if stage:
        crit = sim._criteria(stage)
        key = STAGE[s["produce_id"], stage]
        rivals = sorted(t.get("npcs") or [], reverse=True) if t.get("t") == "exam" else []
        n = _meta(sim, stage)["rank_threshold"]
        out["next"] = dict(stage=stage, criteria=crit,
                           short={a: max(0, crit[a] - s["params"][a]) for a in ATTRS},
                           star_line=pe.STAR_BONUS_LINE[key][0], star_bonus=pe.star_bonus(key, s["star"]),
                           score_line=(pe.SELECTION_STAR_LINE if s["produce_id"] == SELECTION else F.FULL_MAIN)[stage],
                           pass_line=rivals[n-1] + 1 if len(rivals) >= n else None)
    if s["produce_id"] != MAIN:
        return out
    records = dict(s["auditions"])
    if t.get("t") in ("passed", "lost"):
        records[t["stage"]] = s.get("exam_pending") or records.get(t["stage"] + "_lost")
    elif t.get("t") == "exam" and sim.exam is not None:
        records[t["stage"]] = dict(t, score=int(sim.exam.observe()["score"]))
    a, b = records.get("mid1") or {}, records.get("final") or {}
    out["standings"] = targets.standings(a, b)
    if a.get("score") is None and s["step"] > 7:
        return out
    out["rating"] = targets.rating_target([s["params"][k] for k in ATTRS], b.get("star_before", s["star"]),
                                         s["star_permil"], a.get("score", F.FULL_MAIN["mid1"]),
                                         b.get("score", F.FULL_MAIN["final"]), target)
    out["rating"]["basis"] = "两轮按封顶分" if not a else ("R2 按封顶分" if not b else "按当前得分")
    return out


def _rule(target, keys, mode="prefer", late=False):
    return {"track": target + "s", "from": "PS", "index": 0, "mode": mode, "target": target,
            "keys": [[k, -1] for k in keys], "abs": 0 if late else TL.ALL_TURNS,
            "left": 6 if late else 0, "weight": 2.0}


def _strategies(sim):
    t, s = sim.exam_task(), sim.s
    stage = t["stage"]
    plans = [("当前设置", {})]
    if s["produce_id"] == MAIN and stage == "final" and sim.auto_settings()["skip_round2"]:
        return [("已配置跳过第二轮", {})]
    if s["produce_id"] == SELECTION and not sim.exam_settings().get("split"):
        a = min(ATTRS, key=lambda a: s["params"][a] / max(1, sim._criteria(stage)[a]))
        plans.append(("保星和过关线，补" + {"vocal": "Vo", "dance": "Da", "visual": "Vi"}[a],
                      {"split": {a: [50, 100]}}))
    deck = C._Deck(sim)
    drinks = [d for d in getattr(sim.exam, "drinks", []) if d]
    if s["produce_id"] == MAIN and stage == "mid1":
        goal, why = TL.goal_resolve({"mode": "stamina"}, _meta(sim, stage), t["npcs"], s["max_stamina"])
        if goal:
            plans.append((f"尝试省体力（目标 {goal['target']:,} 分）", {"goal": goal}))
        if drinks:
            key = max(drinks, key=deck.drink)
            label = (sim.d.drinks.get(key) or {}).get("name") or key
            plans.append(("保留" + label + "到幕间", {"extra": [_rule("drink", [key], "forbid")]}))
            plans.append(("本轮优先用" + label, {"extra": [_rule("drink", [key])]}))
    core = [cid for cid in deck.core if deck.present[cid]]
    if core:
        plans.append(("末两回合优先核心牌", {"extra": [_rule("play", core, late=True)]}))
    if len(plans) == 1 and drinks:
        plans.append(("优先用饮料", {"extra": [_rule("drink", [])]}))
    if len(plans) == 1:
        plans.append(("另一条搜索路线", {"search_seed": 183}))
    return plans


def _choices(sim, dec, st):
    if dec["kind"] == "exam":
        return {i: (label, None, plan) for i, (label, plan) in enumerate(_strategies(sim))}
    opts = dec["options"]
    ok = [i for i, opt in enumerate(opts) if not opt.get("disabled")]
    if not ok:
        raise ValueError("没有可用选项")
    pol = AP.RulePolicy(sim, st)
    if dec["kind"] == "day":
        base = pol.day(sim, opts, ok, None)
    elif dec["kind"] in ("passed", "lost"):
        base = ok[0]
    else:
        base = pol.other(sim, dec, opts, ok)
    limit = 7 if st["objective"] != "full" else 5
    return {i: (opts[i]["label"], i, None) for i in C.shortlist(sim, dec, base, limit)}


def _close(xs, ys, obj, target):
    """Paired screening heuristic, not a confidence interval."""
    pairs = [(x, y) for x, y in zip(xs, ys) if F.valid(x) and F.valid(y)]
    if len(pairs) < FIRST:
        return True
    fields = [lambda r: int(r.get("next_level", 0) >= 1)]
    if not any(r.get("next_level", 0) >= 1 for p in pairs for r in p):
        fields.append(lambda r: r.get("next_units", 0))
    fields.append(lambda r: int(r.get("floor_ok", False)))
    if obj == "clear":
        if any(r.get("win") is None for p in pairs for r in p):
            return True
        fields.append(lambda r: int(r["win"]))
    elif obj != "full":
        fields.append(lambda r: int((r["rating"] or 0) >= target))
    fields.append(lambda r: r["full" if obj == "full" else "rating"] or 0)
    for read in fields:
        diffs = [read(x) - read(y) for x, y in pairs]
        if any(diffs):
            return statistics.mean(diffs) <= 2 * statistics.stdev(diffs) / len(pairs) ** 0.5
    return True


def advise(sim):
    """Compare the legal actions of a snapshot."""
    start = time.perf_counter()
    sim = Sim.from_json(sim.to_json())
    st, dec = sim.auto_settings(), sim.decision()
    if not dec:
        raise ValueError("这局已经结束了")
    obj = st["objective"]
    target = targets.threshold(obj, st["target_rating"])
    exam = dec["kind"] == "exam"
    retry = dec["kind"] in ("passed", "lost")
    if obj != "full" and not sim.s["engine"]:
        raise ValueError("实战建议需要本局开启引擎")
    if obj == "full" and (exam or retry):
        raise ValueError("比较审查打法或重试需要选择实战目标")
    budget = None if obj == "full" else TRANSITIONS
    choices = _choices(sim, dec, st)
    floors, auto = st["attr_floor"], st["auto_split"]
    stage = F.next_audition(sim)[0]
    final = exam and sim.s["produce_id"] == MAIN and stage == "final"
    quick = {}
    if budget and not (exam or retry):
        scores = {}
        for i in choices:
            rs = [F.rollout(sim, i, AP.RulePolicy(sim, st), k, floors, auto) for k in range(FIRST)]
            quick[i], scores[i] = F.assess(rs, "full", target, stage, floors)
        if len(choices) > 5 and dec["kind"] != "day":
            keep = set(list(choices)[:5])
            keep.add(max(choices, key=lambda i: scores[i] or ()))
            choices = {i: plan for i, plan in choices.items() if i in keep}
    samples = {i: [] for i in choices}
    openings = {}
    if exam and not (final and st["skip_round2"]):
        if sim.s["produce_id"] == SELECTION:
            AP.prepare_exam(sim, st)
        ex = sim.exam_settings()
        for i, (_, _, plan) in choices.items():
            rules = {"goal": ex.get("goal"), "split": ex.get("split"), **plan}
            if plan.get("split"):
                rules["goal"], _ = TL.goal_resolve(None, _meta(sim, stage), sim.exam_task()["npcs"], sim.s["max_stamina"])
            try:
                openings[i] = X.plan(sim.exam.clone(), transitions=budget, **rules)
            except X.SearchError:
                samples[i].append({"failure": "engine"})

    def sample(indices, count):
        for i in indices:
            _, action, _ = choices[i]
            if exam and not (final and st["skip_round2"]) and i not in openings:
                continue
            for k in range(len(samples[i]), count):
                policy = AP.RulePolicy(sim, st, budget)
                samples[i].append(F.rollout(sim, action, policy, k, floors, auto, opening=openings.get(i)))

    def order():
        data = {i: F.assess(rs, obj, target, stage, floors) for i, rs in samples.items()}
        seq = sorted((i for i in data if data[i][1] is not None), key=lambda i: data[i][1], reverse=True)
        return data, seq

    fixed = final and (not sim.s["continues"] or _meta(sim, stage)["rank_threshold"] > len(sim.exam_task()["npcs"]))
    sample(choices, 1 if fixed else FIRST)
    data, seq = order()
    if not fixed and len(seq) > 1:
        close = [i for i in seq[1:] if _close(samples[seq[0]], samples[i], obj, target)]
        if close:
            sample([seq[0], *close], MAX_SAMPLES)
            data, seq = order()
    best = seq[0] if seq else None
    tied = set()
    if seq:
        tied = {i for i in seq[1:] if data[i][1] == data[best][1] or
                (not fixed and _close(samples[best], samples[i], obj, target))}
    if tied:
        tied.add(best)
        best = None
    rows = []
    for i in seq + [j for j in choices if j not in seq]:
        row = data[i][0]
        row.update(index=i, label=choices[i][0], clear=row.get("clear_count"),
                   full=row["mean"] if obj == "full" else row["simulated"]["mean"],
                   uncertain=i in tied or bool(row["failures"]) or i not in seq)
        if i in quick:
            row.update(quick_mean=quick[i]["mean"] if quick[i]["n"] else None, quick_n=quick[i]["n"])
        if exam:
            e = next((r["opening"] for r in samples[i] if F.valid(r) and r.get("opening")), {})
            row.update(exam_score=e.get("score"), stamina=e.get("stamina"), drinks_left=e.get("drinks_left"),
                       next=next((o["label"] for o in dec["options"] if "a" in o and o["a"] == e.get("first")), None))
        rows.append(row)
    if not seq:
        why = "没有可判定的有效样本。请查看搜索异常和两轮对手数据。"
    elif tied:
        why = "同一组随机局面下差异不明确，保留并列方案。"
    elif len(seq) == 1:
        why = "只有一项可判定，不能据此证明优于其他方案。"
    else:
        a, b = data[best][0], data[seq[1]][0]
        if stage and a["clear_count"] * b["n"] != b["clear_count"] * a["n"]:
            why = "优先保证下一场三围达线。"
        elif stage and not a["clear_count"] and not b["clear_count"]:
            why = "两项均未达线，先比较未达项数和相对缺口。"
        elif floors and a["floor_count"] * b["n"] != b["floor_count"] * a["n"]:
            why = "优先满足本局设置的三围下限。"
        elif obj == "full":
            why = "按两轮满分评价均值排序，未实测审查得分。"
        elif not any(row["hit"] for row in rows):
            why = "本组没有达标样本。排序依据是评价低十分位和均值。"
        elif a["hit"] * b["known"] != b["hit"] * a["known"]:
            why = f"同条件下，前两项达标次数分别为 {a['hit']}/{a['known']} 和 {b['hit']}/{b['known']}。"
        else:
            why = f"达标比例相同，前两项评价低十分位为 {a['p10']:,} 和 {b['p10']:,}，再比较均值。"
    if retry:
        why += "重试会消耗一次机会，并以新结果为准。"
    elif sim.s["produce_id"] == SELECTION and sim.s["step"] >= 12:
        why += "选拔结束时，未用的 P 点和饮料不会带进本战。"
    elif exam and sim.s["produce_id"] == MAIN and stage == "mid1":
        why += "已连同幕间和第二轮推演，第二轮前没有例行回复。"
    return dict(objective=obj, target=target, best=best, reason=why, rows=rows, transitions=budget,
                has_quick=bool(quick), fixed_deal=exam,
                seconds=round(time.perf_counter() - start, 3))


def compare(records, objective, rollouts=MAX_SAMPLES):
    """Common roots across selected memories, including the draws that create a new 本戦."""
    start = time.perf_counter()
    target = targets.threshold(objective)
    budget = None if objective == "full" else TRANSITIONS
    rows = []
    for rid, memory in records:
        results = []
        for k in range(rollouts):
            sim = Sim.honsen(memory, root=F.rollout_root(F.ROOT, k), engine=bool(budget))
            results.append(F.rollout(sim, None, AP.RulePolicy(sim, transitions=budget), k))
        row, _ = F.assess(results, objective, target, False, False)
        valid = [r for r in results if F.valid(r)]
        key = "rating" if budget else "full"
        def mean(field):
            values = [r[field] for r in valid if r.get(field) is not None]
            return round(statistics.mean(values)) if values else None
        wins = [r["win"] for r in valid if r.get("win") is not None]
        row.update(id=rid, profile=C.deck_profile(sim), stats=sum(min(3200, v) for v in memory["params"].values()),
                   star=memory["star"], wins=sum(wins) if budget else None, known=len(wins),
                   shortfall=F._quantile([max(0, target - (r[key] or 0)) for r in valid], .5),
                   mid1_mean=mean("mid1"), final_mean=mean("final"))
        for grade in ("s4plus", "s5"):
            row[grade] = sum((r[key] or 0) >= targets.threshold(grade) for r in valid)
        rows.append(row)
    return dict(objective=objective, transitions=budget, rows=rows, rollouts=rollouts,
                seconds=round(time.perf_counter() - start, 3))


def _shop_action(sim, dec, default):
    """Experimental policy used in the ablation only."""
    opts = dec["options"]
    slot = "buy" if dec["kind"] == "shop" else "slot"
    shelf = sim.s["shop"]["shelf"]
    deck = C._Deck(sim)
    ranked = C.shortlist(sim, dec, None)
    for i in ranked:
        if slot not in opts[i]:
            continue
        item = shelf[opts[i][slot]]
        if item["what"] == "card" and deck.value(item, acquiring=True)[0]:
            return i
    for i in ranked:
        if slot in opts[i]:
            item = shelf[opts[i][slot]]
            if item["what"] == "drink" and len(sim.s["drinks"]) < sim.s["drink_limit"]:
                if deck.drink(item["id"], acquiring=True)[0]:
                    return i
    if slot in opts[default]:
        what = shelf[opts[default][slot]]["what"]
        if what in ("card", "drink"):
            return next((i for i in ranked if slot in opts[i] and shelf[opts[i][slot]]["what"] == what), default)
    return default


def _evaluate_exam(sim, transitions, objective, variant, result):
    """Split one exam's total work among strategies."""
    t = sim.exam_task()
    plans = _strategies(sim)[:transitions] if variant else [("", {})]
    quota, extra = divmod(transitions, len(plans))
    deck = C._Deck(sim)
    keys = set(deck.core).intersection(deck.present)
    contenders = []
    for i, (_, plan) in enumerate(plans):
        session = sim.exam.clone()
        try:
            line = X.plan(session, transitions=quota + int(i < extra), **plan)
        except X.SearchError:
            return "engine"
        playable = set()
        for action in line:
            if session.finished:
                break
            if action[0] != "select" and tuple(action) not in {tuple(a) for a in session.legal_actions()}:
                return "illegal"
            if keys:
                playable.update(h.get("produce_card_id") for h in session.observe()["hand"] if h.get("playable"))
            X.step(session, action)
        if not session.finished:
            return "incomplete"
        end = X.result(session)
        score = end["score"]
        if t["stage"] == "mid1" and objective != "clear":
            grade = (min(score, F.FULL_MAIN["mid1"]), len(end["drinks_left"]), end["stamina"], score)
        else:
            grade = (score,)
        contenders.append((grade, line, len(keys & playable)))
    grade, line, hit = max(contenders, key=lambda c: c[0])
    result["key_total"] += len(keys)
    result["key_playable"] += hit
    result[t["stage"]] = grade[-1]
    for action in line:
        if sim.exam is None:
            break
        try:
            sim.act_exam(action)
        except SimError:
            return "illegal"
    return "incomplete" if sim.exam is not None else None


def evaluate_memory(memory, k, transitions, *, shop=False, exam=False, objective="s4plus"):
    """One paired-policy evaluation."""
    start = time.perf_counter()
    sim = F._quiet(Sim.honsen(memory, root=F.rollout_root(F.ROOT, k), engine=True))
    policy = AP.RulePolicy(sim, transitions=transitions)
    result = dict(archetype=C.deck_profile(sim)["archetype"], rating=None, win=None, failure=None,
                  mid1=None, final=None, key_playable=0, key_total=0)
    for _ in range(5000):
        if sim.s["done"]:
            break
        dec = sim.decision()
        if not dec:
            break
        kind, opts = dec["kind"], dec["options"]
        ok = [i for i, o in enumerate(opts) if not o.get("disabled")]
        if kind == "exam":
            result["failure"] = _evaluate_exam(sim, transitions, objective, exam, result)
            if result["failure"]:
                break
            continue
        if kind == "day":
            action = policy.day(sim, opts, ok, None)
        elif kind in ("passed", "lost"):
            action = next(i for i in ok if not opts[i].get("retry"))
        else:
            action = policy.other(sim, dec, opts, ok)
            if shop and kind in ("shop", "interval"):
                action = _shop_action(sim, dec, action)
        if "first_seconds" not in result:
            result["first_seconds"] = time.perf_counter() - start
        sim.act(action)
    if not sim.s["done"]:
        result["failure"] = result["failure"] or "unfinished"
    else:
        end = sim.s["result"]
        result["rating"] = end.get("rating", 0)
        rank = end.get("standings")
        if end["outcome"] == "lost":
            result["win"] = False
        elif rank and not rank["tied"]:
            result["win"] = rank["lead"] > 0
    result["seconds"] = time.perf_counter() - start
    return result
