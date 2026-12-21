# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""the simulator's auto play with the 老师周 (本戦) rules the player sets -- the card a change gives up, the card a 差し入れ
takes, the 相談 deleting what this run's changes and 差し入れ gave, the cards the 幕間 / 特別指導 customize, the 幕間's stamina line
and spending order, the 三属 floor, the Round 2 skip and the pacing of the auto loop.
"""
from __future__ import annotations

import copy

from GKMSPS.ps.targets import OBJECTIVES

DEFAULTS = {"objective": "full", "target_rating": 30000,
            "change_pick": [], "present_pick": [], "delete_gained": False,
            "customize": {"mode": "off", "picks": []}, "safe_stamina": 0, "interval_order": "today",
            "attr_floor": 0, "skip_round2": False, "form": "normal", "step_ms": 0, "run_ms": 0, "auto_split": False}
AUTO_ROLLOUTS = 4
CUSTOMIZE_MODES = {"off": "不管（照模拟器的策略）", "memory": "按回忆牌组补齐（同名卡照着已定制的那张）",
                   "pick": "按我指定的卡和定制项"}
INTERVAL_ORDER = {"today": "照旧（买卡 / 饮料 / 强化，然后离开）",
                  "spend": "先补体力到血线，再定制、补饮料，剩下的钱强化 / 买卡 / 刷新花光再走"}
FORMS = {"normal": "正常", "strong": "主练蓝"}
LIMITS = {"attr_floor": 5000, "step_ms": 10000, "run_ms": 600000, "list": 20, "picks": 20}
NOTES_KEPT = 30


class AutoError(ValueError):
    pass


def _card_ok(x):
    return isinstance(x, str) and x.startswith("p_card-") and len(x) <= 80


def _int(v, lo, hi):
    return isinstance(v, int) and not isinstance(v, bool) and lo <= v <= hi


def check(doc, max_stamina=None):
    """DOC (None: the defaults) as the run's settings; every problem at once (AutoError, Chinese)."""
    st = copy.deepcopy(DEFAULTS)
    errors = []
    for k, v in (doc or {}).items():
        if k not in DEFAULTS:
            errors.append(f"没有这个设置：{k}")
        else:
            st[k] = copy.deepcopy(v)
    for k in ("change_pick", "present_pick"):
        if not isinstance(st[k], list) or len(st[k]) > LIMITS["list"] or not all(_card_ok(x) for x in st[k]):
            errors.append(f"{k}：卡 id 的列表（p_card-…，最多 {LIMITS['list']} 张）")
    for k in ("delete_gained", "skip_round2", "auto_split"):
        if not isinstance(st[k], bool):
            errors.append(f"{k}：true / false")
    cz = st["customize"]
    if not isinstance(cz, dict) or cz.get("mode", "off") not in CUSTOMIZE_MODES:
        errors.append(f"customize.mode：{' / '.join(CUSTOMIZE_MODES)}")
    else:
        cz = st["customize"] = {"mode": cz.get("mode", "off"), "picks": cz.get("picks") or []}
        picks = cz["picks"]
        if not isinstance(picks, list) or len(picks) > LIMITS["picks"] or not all(
                isinstance(p, dict) and _card_ok(p.get("card")) and isinstance(p.get("item"), str) and p["item"]
                and _int(p.get("level", 1), 1, 9) for p in picks):
            errors.append("customize.picks：[{card: 卡 id, item: 定制项 id, level: 1–9}]")
        else:
            cz["picks"] = [{"card": p["card"], "item": p["item"], "level": int(p.get("level", 1))} for p in picks]
    if not _int(st["safe_stamina"], 0, 999):
        errors.append("safe_stamina：0（不管）或体力值")
    elif max_stamina is not None and st["safe_stamina"] > int(max_stamina):
        st["safe_stamina"] = int(max_stamina)
    if st["interval_order"] not in INTERVAL_ORDER:
        errors.append(f"interval_order：{' / '.join(INTERVAL_ORDER)}")
    from GakumasCLI.produce import attr_control as AC
    floors, errs = AC.floors_check(st["attr_floor"], LIMITS["attr_floor"])
    errors.extend(f"attr_floor（控属性）：{x}" for x in errs)
    if not errs:
        st["attr_floor"] = AC.floors_doc(floors) or 0
    if st["form"] not in FORMS:
        errors.append("form：normal / strong")
    if not isinstance(st["objective"], str) or st["objective"] not in OBJECTIVES:
        errors.append("请选择有效的培养目标")
    if not _int(st["target_rating"], 1, 99999):
        errors.append("目标评价应为 1–99999 的整数")
    for k in ("step_ms", "run_ms"):
        if not _int(st[k], 0, LIMITS[k]):
            errors.append(f"{k}：0–{LIMITS[k]} 毫秒")
    if errors:
        raise AutoError("；".join(errors))
    return st


def meta():
    return {"defaults": copy.deepcopy(DEFAULTS), "customize_modes": CUSTOMIZE_MODES, "interval_order": INTERVAL_ORDER,
            "forms": FORMS, "objectives": OBJECTIVES, "limits": dict(LIMITS)}


# -- what the run remembers ----------------------------------------------------------------------------------------
def _ui(sim):
    return sim.s.get("ui") or {}


def gained(sim, how=None):
    """The deck cards (dicts) this run's changes / 差し入れ gave, still in the deck: the changes' first, then the
    差し入れ's, each in the order they came (HOW: only "change" / "present")."""
    rows = _ui(sim).get("gained") or []
    deck = {c["n"]: c for c in sim._deck()}
    out = []
    for kind in ("change", "present"):
        if how in (None, kind):
            out += [deck[n] for n, k in rows if k == kind and n in deck]
    return out


def changes_made(sim):
    return sum(1 for _n, k in _ui(sim).get("gained") or () if k == "change")


def note(sim, text):
    ui = sim.s.setdefault("ui", {})
    notes = ui.setdefault("auto_notes", [])
    if not notes or notes[-1]["text"] != text:
        notes.append({"step": sim.s.get("step"), "produce": sim.s.get("produce_id"), "text": text})
    del notes[:-NOTES_KEPT]


def _match(c, want):
    return c["id"] == want.split("+")[0] and ("+" not in want or str(c["up"]) == want.split("+")[1])


def next_change_card(sim, st):
    """The deck card change_pick names for the run's next change, or None (not in the deck, the list used up)."""
    lst = st["change_pick"]
    n = changes_made(sim)
    if n >= len(lst):
        return None
    return next((c for c in sorted(sim._deck(), key=lambda c: c["n"]) if _match(c, lst[n])), None)


def customize_targets(sim, st):
    """[(deck card, item, level)] still to do: the targets (customize.mode memory: the selection memory's deck
    customizes; pick: customize.picks) whose card is in the deck below the level."""
    mode = st["customize"]["mode"]
    if mode == "memory":
        want = [(c["id"], cz, int(lv)) for c in (sim.s.get("selection_memory") or {}).get("deck") or ()
                for cz, lv in c.get("cz") or ()]
    elif mode == "pick":
        want = [(p["card"], p["item"], p["level"]) for p in st["customize"]["picks"]]
    else:
        return []
    out = []
    for cid, item, level in want:
        for c in sorted(sim._deck(), key=lambda c: c["n"]):
            if not _match(c, cid):
                continue
            have = {x[0]: int(x[1]) for x in c.get("cz") or ()}
            if have.get(item, 0) < level:
                out.append((c, item, level))
                break
    return out


def _payable(sim, c, item, raise_up):
    """(price, None) of the target's next level, or (None, the reason it cannot be done now)."""
    for cz, _lv, price in sim._customize_choices(c, raise_up=raise_up):
        if cz == item:
            return (price, None) if price <= sim.s["pp"] else (None, f"P 点不够（要 {price}，有 {sim.s['pp']}）")
    return None, "这张卡现在不能再定制这一项（定制次数用完，或卡上没有这个定制项）"


# -- the policy ------------------------------------------------------------------------------------------------------
class RulePolicy:
    """forecast.Policy with the run's rules over it (module docstring)."""

    def __init__(self, sim, settings=None, transitions=None, *, attr=None):
        from GKMSPS.ps import forecast as F
        self.F = F
        self.st = check(settings) if settings is not None else check(sim.auto_settings())
        self.base = F.Policy(attr or F.form_attr(sim, self.st["form"]), transitions)
        self.transitions = transitions

    def day(self, sim, opts, ok, pol):
        from GakumasCLI.produce import attr_control as AC
        floors = AC.floors_of(self.st["attr_floor"])
        if floors and self.F.guard_attr(sim) is None and AC.floors_ok(sim.s["params"], floors):
            main = self.base.attr
            hit = [j for j in ok if opts[j].get("do") in ("lesson", "school") and opts[j].get("attr") == main]
            if hit:
                sp = [j for j in hit if "（SP）" in str(opts[j].get("label") or "")]
                return (sp or hit)[0]
        return self.base.day(sim, opts, ok, pol)

    def other(self, sim, dec, opts, ok):
        st, kind = self.st, dec["kind"]
        t = sim.s["queue"][0]
        if kind == "offer" and t.get("what") == "card" and t.get("kind") == "present" and t.get("change") is None:
            for want in st["present_pick"]:
                for j in ok:
                    if "pick" in opts[j]:
                        cid, up = t["cands"][opts[j]["pick"]]
                        if _match({"id": cid, "up": up}, want):
                            return j
        if kind in ("target", "interval_target") and t.get("purpose") == "change":
            c = next_change_card(sim, st)
            hit = [j for j in ok if c is not None and opts[j].get("n") == c["n"]]
            if hit:
                return hit[0]
        if kind == "target" and t.get("purpose") == "shop_delete" and st["delete_gained"]:
            g = gained(sim)
            hit = [j for j in ok if g and opts[j].get("n") == g[0]["n"]]
            if hit:
                return hit[0]
        if kind == "shop" and st["delete_gained"] and gained(sim):
            hit = [j for j in ok if opts[j].get("service") == "delete"]
            if hit:
                return hit[0]
        if kind == "interval":
            return self._interval(sim, opts, ok)
        if kind in ("customize", "customize_pick_card", "customize_pick") and st["customize"]["mode"] in ("memory", "pick"):
            return self._customize(sim, kind, t, opts, ok)
        return self.base.other(sim, dec, opts, ok)

    def _slots(self, sim, opts, ok, what):
        shelf = sim.s["shop"]["shelf"] or []
        return [j for j in ok if "slot" in opts[j] and shelf[opts[j]["slot"]]["what"] == what]

    def _interval(self, sim, opts, ok):
        st, s = self.st, sim.s
        shelf = s["shop"]["shelf"] or []
        rar = lambda j: self.F._rarity(sim, shelf[opts[j]["slot"]]["id"], shelf[opts[j]["slot"]].get("up", 0))  # noqa: E731
        targets = customize_targets(sim, st)
        cz = self._slots(sim, opts, ok, "customize")
        change = self._slots(sim, opts, ok, "change") if next_change_card(sim, st) is not None else []
        if st["interval_order"] != "spend":
            if change:
                return max(change, key=lambda j: (rar(j), -j))
            if targets and cz and _payable(sim, targets[0][0], targets[0][1], True)[0] is not None:
                return cz[0]
            return self.base.other(sim, {"kind": "interval"}, opts, ok)
        safe = min(st["safe_stamina"], s["max_stamina"])
        stamina = self._slots(sim, opts, ok, "stamina")
        if safe and s["stamina"] < safe:
            if stamina:
                return stamina[0]
            note(sim, f"幕间：体力 {s['stamina']} 低于血线 {safe}，P 点不够补")
        if targets:
            price, why = _payable(sim, targets[0][0], targets[0][1], True)
            if price is not None and cz:
                return cz[0]
            if why or not cz:
                note(sim, f"幕间：定制 {sim.card_name(targets[0][0]['id'], targets[0][0]['up'])} 跳过（"
                          f"{why or '本次的定制次数已用完'}）")
        drinks = self._slots(sim, opts, ok, "drink")
        if drinks and len(s["drinks"]) < s["drink_limit"]:
            return drinks[0]
        if change:
            return max(change, key=lambda j: (rar(j), -j))
        ups = self._slots(sim, opts, ok, "upgrade")
        if ups:
            return ups[0]
        cards = self._slots(sim, opts, ok, "card")
        if cards:
            return max(cards, key=lambda j: (rar(j), -j))
        refresh = [j for j in ok if opts[j].get("refresh")]
        if refresh:
            return refresh[0]
        return next(j for j in ok if opts[j].get("leave"))

    def _customize(self, sim, kind, t, opts, ok):
        targets = customize_targets(sim, self.st)
        back = [j for j in ok if opts[j].get("leave") or opts[j].get("back") or ("n" in opts[j] and opts[j]["n"] is None)]
        raise_up = kind == "customize_pick_card" or bool(t.get("interval"))
        if kind == "customize_pick":
            c = sim._card_by_number(t["n"])
            want = [x for x in targets if x[0]["n"] == c["n"]]
            for _c, item, _lv in want:
                hit = [j for j in ok if opts[j].get("cz") == item]
                if hit:
                    return hit[0]
                price, why = _payable(sim, c, item, raise_up)
                note(sim, f"定制 {sim.card_name(c['id'], c['up'])} 跳过：{why or '这一项现在选不了'}")
            return back[0] if back else ok[-1]
        for c, item, _lv in targets:
            hit = [j for j in ok if opts[j].get("n") == c["n"]]
            price, why = _payable(sim, c, item, raise_up)
            if hit and price is not None:
                return hit[0]
            note(sim, f"定制 {sim.card_name(c['id'], c['up'])} 跳过：{why or '本次的定制次数已用完'}")
        return back[0] if back else ok[-1]


# -- one step of the page's auto loop ---------------------------------------------------------------------------------
def prepare_exam(sim, st):
    """Use the same per-exam settings during a searched projection and actual auto play."""
    from GKMSPS.ps import forecast as F
    from GakumasCLI.scenario import timeline as TL
    t = sim.exam_task()
    if st["skip_round2"] and sim.s["produce_id"] == "produce-008" and t["stage"] == "final":
        while sim.exam is not None and not sim.exam.finished:
            sim.act_exam(["end"])
        note(sim, "Round 2 跳过：每回合直接结束")
        return True, "Round 2 每回合直接结束"
    did = "引擎打完这场审查"
    if st["auto_split"] and st["attr_floor"] and sim.s["produce_id"] == "produce-007" and not sim.exam_settings().get("split"):
        est = F.estimate(sim, st["form"], st["attr_floor"], True)
        split = (est.get("auto_split") or {}).get(t["stage"])
        if split:
            sim.set_exam_auto_split(split)
            did += f"（自动控分 {TL.split_text(split)}）"
    return False, did


def step(sim, budget=2.0):
    """One decision of ``sim`` taken by its run's settings (an exam: the whole exam -- the engine's line, or every
    turn ended under skip_round2).
    """
    s = sim.s
    if s.get("done") or not s["queue"]:
        raise AutoError("这局已经结束了")
    st = check(sim.auto_settings(), s.get("max_stamina"))
    t = s["queue"][0]
    if t["t"] == "exam":
        if not s.get("engine") and not (st["skip_round2"] and s["produce_id"] == "produce-008" and t["stage"] == "final"):
            raise AutoError("这局没有开引擎：审查要你自己打（或开引擎重开一局）")
        skipped, did = prepare_exam(sim, st)
        if not skipped:
            sim.exam_auto(budget)
        return {"did": did}
    dec = sim.decision()
    opts = dec["options"]
    ok = [j for j, o in enumerate(opts) if not o.get("disabled")]
    if not ok:
        raise AutoError("这一步没有能选的选项")
    pol = RulePolicy(sim, st)
    if dec["kind"] == "day" and st["attr_floor"]:
        from GKMSPS.ps import forecast as F
        fc = F.forecast(sim, forms=(st["form"],), rollouts=AUTO_ROLLOUTS, attr_floor=st["attr_floor"],
                        auto_split=st["auto_split"])
        form = next(iter((fc or {}).get("forms") or {}), None)
        i = fc["forms"][form]["best"] if form else None
        if i is None:
            raise AutoError("没有有效推演结果，请手动选择")
    elif dec["kind"] == "day":
        i = pol.day(sim, opts, ok, None)
    elif dec["kind"] == "lost":
        i = 0 if not opts[0].get("disabled") else ok[0]
    elif dec["kind"] == "passed":
        i = 0
    else:
        i = pol.other(sim, dec, opts, ok)
    label = opts[i]["label"]
    sim.act(i)
    return {"did": label}
