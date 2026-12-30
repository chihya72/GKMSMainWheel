"""Offline snapshot solver for the Python desktop API and table compiler."""
from __future__ import annotations

import os
from pathlib import Path
import sys
import time

HERE = Path(__file__).resolve().parent
HP_WEIGHT = 10 ** 10


def setup(core=None):
    WHEEL = Path(core).resolve() if core else HERE.parents[1]
    if not (WHEEL / "GakumasCLI").is_dir():
        raise FileNotFoundError(f"未找到求解核心 {WHEEL}")
    sys.path[:0] = [str(HERE), str(WHEEL)]
    for key in ("GKMS_NATIVE_LIB", "GKMS_NATIVE_STRINGS"):
        os.environ.pop(key, None)
    from GakumasCLI.paths import MASTER_DIR
    from GakumasCLI.native.native_session import _lib
    from GakumasCLI.native.native_search import NativeSearch
    from GakumasCLI.scenario.exam_session import Master
    from exam_solver_state import restore
    master = Master.load(MASTER_DIR)
    return master, NativeSearch(_lib()), restore


class Labels:
    def __init__(self, row):
        self.cards = {(c["id"], int(c.get("up") or 0)): c.get("name")
                      for c in row["cards"].values()}
        self.drinks = {item["id"]: item.get("name") for item in row.get("drinkList") or () if item}
        self.by_number = {int(n): c.get("name") or c["id"] for n, c in row["cards"].items()}

    def card(self, session, card):
        cid, up = card["produce_card_id"], int(card["current_upgrade_count"])
        return (self.cards.get((cid, up)) or session._name(cid, up)
                or (cid + ("+" * min(up, 5))))

    def hand(self, session):
        return "、".join(self.card(session, card) for card in session.deck.hand) or "空"

    def action(self, session, action, slots):
        if action[0] == "end":
            return "结束回合"
        i = action[1]
        if action[0] == "play":
            return f"出第 {i+1} 张「{self.card(session, session.deck.hand[i])}」"
        if action[0] == "drink":
            did = session.drinks[i]
            name = self.drinks.get(did) or session.master.drinks.get(did, {}).get("name") or did
            return f"喝第 {slots[i]+1} 瓶「{name}」" if i < len(slots) else f"喝「{name}」"
        raise ValueError(f"未知操作 {action!r}")

    def selections(self, sim, previous):
        picks = []
        for event in (sim._select_choices or [])[previous:]:
            candidates = event["candidate_numbers"]
            chosen = []
            for n in event["picked_numbers"]:
                index = f"第 {candidates.index(n)+1} 项" if n in candidates else ""
                chosen.append(index + self.by_number.get(n, ""))
            picks.append("选" + "、".join(chosen) if chosen else "不选")
        return picks


def branches(session, names, keep):
    lines = []
    for act in session.legal_actions():
        if keep and act[0] == "drink":
            continue
        sim = session.clone()
        label = names.action(sim, act, session.observer_drink_slots)
        try:
            before = len(sim._select_choices or [])
            sim.step(act, observe=False)
            for selected in names.selections(sim, before):
                label += "，" + selected
            if sim.finished:
                summary = f"结束，得分 {sim.state.score}"
            else:
                summary = f"第 {sim.turn} 回合手牌  {names.hand(sim)}"
                if sim.turn == session.turn and ("end",) in sim.legal_actions():
                    sim.step(("end",), observe=False)
                    if not sim.finished and sim.turn != session.turn:
                        summary += f"  ·  此时结束则下回合  {names.hand(sim)}"
            lines.append(f"{label}  →  {summary}")
        except Exception as exc:
            lines.append(f"{label}  ·  无法预演  {str(exc)[:100]}")
    return lines


def replay(root, names, line, keep):
    sim = root.clone()
    slots = root.observer_drink_slots.copy()
    steps, choices = [], []
    for act in line:
        if sim.finished:
            raise ValueError("路线在结束后仍有操作")
        if act[0] == "select":
            choices.append("、".join(str(i+1) for i in act[1]))
            sim.step(act, observe=False)
            continue
        if tuple(act) not in sim.legal_actions() or (keep and act[0] == "drink"):
            raise ValueError(f"第 {sim.turn} 回合出现不可用操作 {act}")
        label = names.action(sim, act, slots)
        turn = int(sim.turn)
        before = len(sim._select_choices or [])
        sim.step(act, observe=False)
        if act[0] == "drink" and act[1] < len(slots):
            slots.pop(act[1])
        picked = names.selections(sim, before)
        if picked:
            label += "，随后" + " / ".join(picked)
        elif choices:
            label += "，随后选第 " + " / ".join(choices) + " 项"
        choices.clear()
        steps.append((turn, label, int(sim.state.score), int(sim.state.stamina)))
    if not steps or choices or not sim.finished:
        raise ValueError("未得到可重放至终局的完整路线")
    return {"next": steps[0][1], "score": int(sim.state.score), "hp": int(sim.state.stamina),
            "drinks": len(sim.drinks),
            "route": [f"第 {t} 回合   {what}   ·   {score} 分 / 体力 {hp}"
                      for t, what, score, hp in steps]}


def rules_for(target, keep, maximum, tower_first=False):
    from GakumasCLI.scenario.timeline import RuleSet, ALL_TURNS, goal_rules
    rules = []
    if target:
        rules += goal_rules(dict(mode="score" if tower_first else "stamina",
                                 target=target, max_stamina=maximum, clip_weight=0,
                                 stamina_weight=HP_WEIGHT))
    if keep:
        rules.append(dict(mode="forbid", target="drink", keys=[], abs=ALL_TURNS, left=0))
    return RuleSet(rules) if rules else None


def resume_winner(cache, key, session, names, keep, target):
    """Try the same decision or the suffix after one action, always on the NEW snapshot."""
    if not cache or cache.get("key") != key:
        return None
    line = cache["line"]
    consumed = next((i + 1 for i, action in enumerate(line) if action[0] != "select"), len(line))
    for candidate in (line[consumed:], line):
        if not candidate:
            continue
        try:
            trial = replay(session, names, candidate, keep)
        except (ValueError, RuntimeError, IndexError, KeyError):
            continue
        if trial["score"] >= target:
            cache["line"] = candidate
            return trial
    return None


def solve(runtime, request, send, current=lambda: True, cache=None):
    master, solver, restore = runtime
    row = request["row"]
    if row.get("captureError"):
        raise ValueError("采集不完整  " + str(row["captureError"]))
    if row.get("forecast") or row.get("replay") or row.get("phase") != 6:
        raise ValueError("请等待当前对局进入出牌阶段")
    if any(row.get(key) is None for key in ("random", "judgeParameter", "stamina", "limitTurn",
                                               "deck", "hand", "lost", "grave", "hold", "drinkList")):
        raise ValueError("局面缺少必要字段，请使用新版插件在出牌阶段采集")
    budget = min(30., max(.1, float(request.get("budget", 3))))
    target = max(0, int(request.get("target", 0)))
    tower_first = row["mode"] == "Tower" and bool(request.get("towerFirst"))
    keep = bool(request.get("keepDrinks"))
    names = Labels(row)
    session, warnings = restore(master, row)
    if session.finished:
        raise ValueError("考试已经结束")
    if int(session.deck.rng.state) != row["random"]:
        raise ValueError("当前随机状态恢复不一致")
    for zone in ("hand", "deck", "grave", "hold", "lost"):
        if [x["produce_card_id"] for x in getattr(session.deck, zone)] != [
                row["cards"][str(i)]["id"] for i in row[zone]]:
            raise ValueError(f"{zone} 牌序恢复不一致")
    if row["mode"] in ("Contest", "Competition", "TourAuto"):
        warnings.append("自动模式仅模拟当前角色自由出牌，实际 AI 的操作和分数可能不同。")
    if row["mode"].endswith("Refine"):
        warnings.append("TOPS 按分数或指定目标求解，未自动优化排名和任务奖励。")
    if row.get("solverErrors"):
        warnings.append("未读到部分字段  " + "、".join(list(row["solverErrors"])[:6]))
    result = {"state": "search", "warnings": list(dict.fromkeys(warnings)),
              "branches": branches(session, names, keep)}
    send(result)
    if not result["branches"]:
        raise ValueError("当前无可用动作")
    rules = rules_for(target, keep, row.get("maxStamina"), tower_first)
    # Bound cancellation latency. A better verified result replaces the
    # incumbent. No partial or unverified route is ever offered as a move.
    start = time.monotonic()
    best, best_key, attempt, expansions, problem = {}, None, 0, 0, ""
    # Keep at most one winning action sequence per worker. Never carry over
    # predictions or scores. A failed replay simply starts a fresh search.
    remember = (cache is not None and tower_first and target > 0
                and row.get("game") is not None and row.get("seed") is not None)
    if remember:
        identity = (row["game"], row["seed"], target, keep)
        previous = resume_winner(cache, identity, session, names, keep, target)
        if previous:
            best = previous
            best_key = (0, best["score"], best["hp"], best["drinks"])
            send({**result, **best, "seconds": 0.0})
        else:
            cache.clear()
    elif cache is not None:
        cache.clear()
    while current():
        remaining = budget - (time.monotonic() - start)
        if attempt and remaining < .06:
            break
        allowance = min(.35 if not attempt else 1.2, max(.1, remaining))
        attempt += 1
        line, stats = solver.policy_search(session.clone(), seed=182 + 104729 * attempt,
            deadline=allowance, levels=3 if allowance >= 1 else 2, rules=rules, pick_variants=4,
            variant="nrpa" if row["mode"].endswith("Refine") else "gnrpa")
        if not current():
            return
        expansions += stats["expansions"]
        if stats["status"] or not line:
            problem = f"搜索状态 {stats['status']}，规则位置 {stats['unsup_line']}，编号 {stats['unsup_info']}"
            if stats["status"]:
                break
            continue
        try:
            trial = replay(session, names, line, keep)
            score = trial["score"]
            # NativeSearch encodes the goal shortfall and the end-HP penalty
            # into best_score. Recompute both independently from the replay.
            checked = score
            if target:
                checked -= max(0, target - score) * (1 << 64)
                if not tower_first:
                    checked -= max(0, int(row.get("maxStamina") or 100) - trial["hp"]) * HP_WEIGHT
            if checked != stats["best_score"]:
                raise ValueError(f"路线重放得分 {score}，与搜索目标值不一致")
            key = ((1, trial["hp"], score, trial["drinks"]) if not tower_first and target and score >= target
                   else (0, score, trial["hp"], trial["drinks"]))
            if best_key is None or key > best_key:
                best, best_key = trial, key
                if remember and score >= target:
                    cache.update(key=identity, line=line)
        except (ValueError, RuntimeError) as exc:
            problem = str(exc)
        if stats["expansions"] <= 1 or (best and len(best["route"]) == 1 and len(result["branches"]) == 1):
            break
        if best:
            send({**result, **best, "seconds": round(time.monotonic() - start, 2)})
    if not current():
        return
    if not best:
        send({**result, "state": "error", "note": problem or "未找到可验证的完整路线"})
        return
    note = f"已重放到终局  ·  {expansions:,} 次状态转移"
    if tower_first and target:
        note += "  ·  预计第一" if best["score"] >= target else "  ·  本次搜索未达第一名"
    elif target:
        note += "  ·  已达标" if best["score"] >= target else "  ·  尚未达标"
    send({**result, **best, "state": "done", "seconds": round(time.monotonic()-start, 2), "note": note})
