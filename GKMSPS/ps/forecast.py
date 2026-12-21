# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""the 日程 simulated from the produce the player is in, instead of from the schedules of earlier recorded produces.

    python -B -m GKMSPS.ps.forecast FRAMES.jsonl[.gz] [--at STEP] [--rollouts N] [--transitions T] [--jobs J]
"""
from __future__ import annotations

import copy
import hashlib
import json
import sys
import time

from GKMSPS.ps.data import ATTRS, data, name
from GKMSPS.ps.rng import Rng
from GKMSPS.ps.server_state import LiveServer, formation_of, import_state, main_sim
from GKMSPS.ps.sim import MAIN, SELECTION, Sim
from GKMSPS.ps import targets
from GakumasCLI.produce import produce_effects as pe

FORMAT = "gkms.ps.forecast.v1"
STRONG = "dance"
TRANSITIONS = None
SEARCH_TRANSITIONS = 120_000
FULL_MAIN = dict(zip(("mid1", "final"), pe.HIF_FULL_SCORES))
ROLLOUTS = 12
OBJECTIVE = "full"
LOW_STAMINA_PCT = 40
ROOT = b"GKMS-forecast"
SHORT = {"vocal": "Vo", "dance": "Da", "visual": "Vi"}


# -- taking the produce over ----------------------------------------------------------------------------------------
def at_home(produce):
    """The player is between two steps of an H.I.F produce: nothing pending, no shop or interval open, not ended."""
    if produce is None or getattr(produce, "ended", False):
        return False
    if (produce.progress or {}).get("produce_id") not in (SELECTION, MAIN):
        return False
    visit = getattr(produce, "visit", None)
    return not produce.effects and not (visit and visit not in getattr(produce, "visit_closed", ()))


def formation(sv):
    """The formation of the produce ``sv`` shows (the account's growth panels at their maximum: a produce followed
    from its middle has no Start to read them from)."""
    p = sv.p
    upd = {"user_produce_progress": p,
           "user_produce_progress_support_card_list": list(sv.lists["user_produce_progress_support_card_list"].values()),
           "user_produce_progress_memory_list": list(sv.lists["user_produce_progress_memory_list"].values())}
    f = formation_of(data(), upd, {})
    if len(f["supports"]) != 6:
        raise LookupError(f"面板只看到这局 {len(f['supports'])} 张支援卡（培育中途打开的面板读不到全部 6 张），模拟不了")
    f["account"].pop("growth_panel", None)
    f["idol"]["potential_rank"] = int(p.get("idol_card_potential_rank") or 0)
    f["idol"]["prima_stella"] = bool(p.get("is_prima_stella"))
    return f


def from_server(sv, scores=None, root=None):
    """A simulator at the next step's first decision of the produce ``sv`` shows at home."""
    root = root or hashlib.sha256(ROOT).digest()
    p = sv.p
    f = formation(sv)
    sim = main_sim(f, sv, root=root.hex()) if p.get("produce_id") == MAIN else Sim(f, root=root.hex())
    import_state(sim, sv)
    s = sim.s
    s["step"] = int(p.get("step_number") or 0)
    s["done"] = False
    s.pop("result", None)
    if p.get("produce_id") == MAIN and (scores or {}).get(7) is not None:
        s["auditions"]["mid1"] = {"score": int(scores[7]), "rank": 1, "threshold": 1, "npcs": [], "try": 1,
                                  "parts": [0, 0, 0], "star_before": s["star"], "seed": 0}
    s["queue"] = [{"t": "next_step"}]
    sim.exam = None
    sim._run()
    return sim


def from_produce(produce, root=None):
    return from_server(LiveServer(produce), getattr(produce, "scores", None), root)


# -- the policy -------------------------------------------------------------------------------------------------------
def first_attr(sim):
    """The idol's first attribute: the highest line of her final audition's 審査基準 (ProduceExamBattleConfig)."""
    s, d = sim.s, sim.d
    row = d.difficulty(s["idol"], s["produce_id"], "AUDITION_FINAL")
    cfg = d.battle.get(row.get("produceExamBattleConfigId")) or {}
    return max(ATTRS, key=lambda a: (int(cfg.get(a) or 0), -ATTRS.index(a)))


def form_attr(sim, form, strong=STRONG):
    return first_attr(sim) if form == "normal" else strong


def full_score(sim, t):
    """(score, [Vo, Da, Vi]) of the exam task ``t`` played to its full scores (TRANSITIONS)."""
    from GKMSPS.ps.sim import SELECTION_STAR_LINE, STEP_TAIL
    s, d = sim.s, sim.d
    row = d.difficulty(s["idol"], s["produce_id"], STEP_TAIL[t["stage"]])
    cfg = d.battle.get(row.get("produceExamBattleConfigId")) or {}
    score = FULL_MAIN[t["stage"]] if s["produce_id"] == MAIN else SELECTION_STAR_LINE[t["stage"]]
    score = max(score, max([int(x) for x in t.get("npcs") or ()] + [0]) + 1)
    w = [max(1, int(cfg.get(a) or 0)) for a in ATTRS]
    parts = [score * x // sum(w) for x in w]
    parts[0] += score - sum(parts)
    return score, parts


def attr_order(sim):
    """The idol's attributes by her final audition's 審査基準, highest first."""
    s, d = sim.s, sim.d
    row = d.difficulty(s["idol"], s["produce_id"], "AUDITION_FINAL")
    cfg = d.battle.get(row.get("produceExamBattleConfigId")) or {}
    return sorted(ATTRS, key=lambda a: (-int(cfg.get(a) or 0), ATTRS.index(a)))


CAP_MARGIN = {SELECTION: 600, MAIN: 200}
RATING_CAP = 3200
FREE_ORDER = ("present", "shop", "customize", "activity")
GUARD_MARGIN = 40


def next_audition(sim):
    """(stage, step) of the first audition after the current step of the produce ``sim`` is in, or (None, None)."""
    days = sim._days()
    now = int(sim.s.get("step") or 0)
    head = (sim.s.get("queue") or [{}])[0]
    if head.get("t") in ("passed", "lost") or (now in days and str(days[now][0]).startswith("audition:")
                                               and days[now][0].split(":")[1] in sim.s["auditions"]):
        now += 1
    for n in sorted(days):
        if n >= now and str(days[n][0]).startswith("audition:"):
            return days[n][0].split(":", 1)[1], n
    return None, None


def guard_attr(sim):
    """the attribute to train before the nearest audition -- the furthest under its 審査基準 + GUARD_MARGIN, relative to the
    line -- or None when every parameter is clear of it."""
    stage, _step = next_audition(sim)
    if stage is None:
        return None
    crit = sim._criteria(stage)
    p = sim.s["params"]
    short = [(1.0 - p[a] / crit[a], -ATTRS.index(a), a) for a in ATTRS if crit.get(a) and p[a] < crit[a] + GUARD_MARGIN]
    return max(short)[2] if short else None


class Policy:
    def __init__(self, attr, transitions=TRANSITIONS):
        self.attr, self.transitions = attr, (int(transitions) if transitions else None)
        self._order = None

    def train(self, sim):
        """The attribute to train now: of the form's attribute and the next of the idol's order, the lower one not yet
        within CAP_MARGIN of the rating's 3,200; once both are, the third.
        """
        if self._order is None:
            self._order = [self.attr] + [a for a in attr_order(sim) if a != self.attr]
        s = sim.s
        line = RATING_CAP - CAP_MARGIN.get(s["produce_id"], 0)
        two = [a for a in self._order[:2] if s["params"][a] < line]
        if two:
            return min(two, key=lambda a: (s["params"][a], self._order.index(a)))
        return next((a for a in self._order if s["params"][a] < line), self.attr)

    def day(self, sim, opts, ok, pol):
        s = sim.s
        need = guard_attr(sim)
        attr = need or self.train(sim)
        rest = [j for j in ok if opts[j].get("do") == "refresh"]
        if need is not None:
            les = [j for j in ok if opts[j].get("do") in ("lesson", "school") and opts[j].get("attr") == need]
            if les:
                sp = [j for j in les if "（SP）" in str(opts[j].get("label") or "")]
                return (sp or les)[0]
        if any(o.get("do") == "lesson" for o in opts):
            sp = [j for j in ok if opts[j].get("do") == "lesson" and "（SP）" in opts[j]["label"]
                  and s["params"][opts[j]["attr"]] < RATING_CAP - CAP_MARGIN.get(s["produce_id"], 0)]
            if sp:
                if self._order is None:
                    self.train(sim)
                return min(sp, key=lambda j: self._order.index(opts[j]["attr"]))
            want = [j for j in ok if opts[j].get("do") == "lesson" and opts[j].get("attr") == attr]
            if want:
                return want[0]
            lessons = [j for j in ok if opts[j].get("do") == "lesson"]
            return (rest or lessons or ok)[0]
        schools = [j for j in ok if opts[j].get("do") == "school"]
        if schools:
            return next((j for j in schools if opts[j].get("attr") == attr), schools[0])
        if s["stamina"] * 100 < s["max_stamina"] * LOW_STAMINA_PCT:
            out = [j for j in ok if opts[j].get("do") == "activity"] or rest
            if out:
                return out[0]
        others = [j for j in ok if opts[j].get("do") != "refresh"] or ok
        for want in FREE_ORDER:
            hit = [j for j in others if opts[j].get("do") == want]
            if hit:
                return hit[0]
        return others[0]

    def other(self, sim, dec, opts, ok):
        """Every other decision, without a draw of its own (a choice drawn at random would differ between the choices
        compared, on the same root): offered cards by rarity (upgraded first); in a shop the cards by rarity, then its
        drinks (DRINKS_NOTE), then the shop's upgrade, then leave; anything else its first enabled option."""
        kind = dec["kind"]
        t = sim.s["queue"][0]
        if kind == "offer":
            picks = [j for j in ok if "pick" in opts[j]]
            if picks and t.get("what") == "card":
                return max(picks, key=lambda j: (_rarity(sim, *t["cands"][opts[j]["pick"]]), -j))
            return (picks or ok)[0]
        if kind in ("shop", "interval"):
            shelf = sim.s["shop"]["shelf"] or []
            slot = "buy" if kind == "shop" else "slot"
            cards = [j for j in ok if slot in opts[j] and shelf[opts[j][slot]]["what"] == "card"]
            drinks = [j for j in ok if slot in opts[j] and shelf[opts[j][slot]]["what"] == "drink"]
            if cards:
                return max(cards, key=lambda j: (_rarity(sim, shelf[opts[j][slot]]["id"], shelf[opts[j][slot]]["up"]), -j))
            if drinks:
                return drinks[0]
            ups = [j for j in ok if opts[j].get("service") == "upgrade"
                   or (slot in opts[j] and shelf[opts[j][slot]]["what"] == "upgrade")]
            leave = [j for j in ok if opts[j].get("leave")]
            return (ups or leave or ok)[0]
        if kind in ("customize", "customize_pick_card"):
            raise_up = kind == "customize_pick_card"
            for j in ok:
                if opts[j].get("n") is None:
                    continue
                c = sim._card_by_number(opts[j]["n"])
                if any(price <= sim.s["pp"] for _cz, _lv, price in sim._customize_choices(c, raise_up=raise_up)):
                    return j
            return next((j for j in ok if opts[j].get("leave") or ("n" in opts[j] and opts[j]["n"] is None)), ok[-1])
        return next((j for j in ok if not opts[j].get("back")), ok[0])


RARITY = {"N": 1, "R": 2, "SR": 3, "SSR": 4, "LEGEND": 5}


def _rarity(sim, cid, up):
    return RARITY.get(name(sim.d.card(cid, up).get("rarity"), "PRODUCE_CARD_RARITY_"), 0), int(up)


def _quiet(sim):
    sim._traced = lambda: None
    return sim


def fork(sim, root):
    st = copy.deepcopy(sim.s)
    st.update(root=root.hex(), rng={}, log=[], actions=[])
    return _quiet(Sim(None, _state=st))


def _choice(o):
    return o.get("do") + (":" + o["attr"] if o.get("attr") else "")


def play(sim, policy, pol, line=None, exams=None, opening=None):
    """``policy`` plays ``sim`` to its end (or to a decision it cannot take)."""
    n = 0
    while not sim.s["done"] and sim.s["queue"] and n < 5000:
        n += 1
        if sim.s["queue"][0]["t"] == "exam":
            t = sim.s["queue"][0]
            if exams is not None:
                exams.append({"produce_id": sim.s["produce_id"], "stage": t["stage"],
                              "params": dict(sim.s["params"]), "growth": dict(sim.s["growth"])})
            if policy.transitions:
                from GKMSPS.ps import autoplay as AP, exam as X
                skipped = opening is None and isinstance(policy, AP.RulePolicy) and AP.prepare_exam(sim, policy.st)[0]
                if not skipped:
                    start = len(sim.s["actions"])
                    try:
                        if opening is None:
                            sim.exam_auto(transitions=policy.transitions)
                        else:
                            sim.play_exam_line(opening)
                    except X.SearchError:
                        return "engine"
                    status = sim.s["ui"]["search_status"]
                    if status != "complete":
                        return status
                    if exams is not None and len(sim.s["actions"]) > start:
                        exams[-1]["first"] = sim.s["actions"][start].get("exam")
                opening = None
            else:
                sim.exam_assume(*full_score(sim, sim.s["queue"][0]))
            if exams is not None:
                rec = (sim.s.get("exam_pending") or sim.s["auditions"].get(t["stage"])
                       or sim.s["auditions"].get(t["stage"] + "_lost") or {})
                exams[-1]["parts"] = list(rec.get("parts") or [])
                exams[-1].update(score=rec.get("score"), stamina=rec.get("end_stamina", sim.s["stamina"]),
                                 drinks_left=rec.get("drinks_left", len(sim.s["drinks"])))
            continue
        dec = sim.decision()
        if dec is None:
            break
        kind, opts = dec["kind"], dec["options"]
        ok = [j for j, o in enumerate(opts) if not o.get("disabled")]
        if not ok:
            break
        if kind == "day":
            i = policy.day(sim, opts, ok, pol)
            if line is not None:
                line.append([sim.s["produce_id"], sim.s["step"], _choice(opts[i])])
        elif kind == "lost":
            i = 0 if not opts[0].get("disabled") else ok[0]
        elif kind == "passed":
            i = 0
        else:
            i = policy.other(sim, dec, opts, ok)
        sim.act(i)
    return None if sim.s["done"] else "unfinished"


def rollout_root(base, k):
    return hashlib.sha256(ROOT + b"|" + base + b"|" + str(int(k)).encode()).digest()


def rollout(sim, first, policy, k, attr_floor=0, auto_split=False, *, opening=None):
    """Choice ``first`` of the current decision (None: the state as it is), then ``policy`` to the produce's end (a 選抜 on
    into a 本戦): {rating, grade, outcome, line}; "next_level" (attr_control.next_level of the nearest audition after
    the decision, with GUARD_MARGIN) and "end" (the parameters at the end)"""
    from GakumasCLI.produce import attr_control as AC
    from GKMSPS.ps import autoplay as AP
    root = rollout_root(bytes.fromhex(sim.s["root"]), k)
    f = fork(sim, root)
    pol = Rng(root)("forecast/policy")
    stage0, _step0 = next_audition(f) if f.s["queue"] and f.s["queue"][0]["t"] != "exam" else (
        f.s["queue"][0]["stage"] if f.s["queue"] else None, None)
    pid0 = f.s["produce_id"]
    floors = AC.floors_of(attr_floor)
    if isinstance(policy, Policy) and (floors or (f.s.get("ui") or {}).get("auto")):
        st = f.auto_settings()
        st.update(attr_floor=AC.floors_doc(floors) or 0, auto_split=bool(auto_split))
        if policy.attr != first_attr(f):
            st["form"] = "strong"
        policy = AP.RulePolicy(f, st, policy.transitions, attr=policy.attr)
    if isinstance(policy, AP.RulePolicy):
        f.set_auto_settings(policy.st)
    crit0 = f._criteria(stage0) if stage0 else None
    exams = []
    if first is None:
        line = []
    else:
        line = [[f.s["produce_id"], f.s["step"], _choice(f.options()[first])]] if f.s["queue"][0]["t"] == "day" else []
        f.act(first)
    failure = play(f, policy, pol, line, exams, opening)
    if failure:
        return {"failure": failure}
    res = f.s.get("result") or {}
    end = f
    if res.get("outcome") == "selection_memory":
        end = _quiet(Sim.honsen(res["selection_memory"], root=hashlib.sha256(root + b"|honsen").hexdigest()))
        if isinstance(policy, AP.RulePolicy):
            end.set_auto_settings(policy.st)
        failure = play(end, policy, pol, line, exams)
        if failure:
            return {"failure": failure}
        res = end.s.get("result") or {}
    rating = res.get("rating") if res.get("outcome") == "memory" else None
    params = {a: float(end.s["params"][a]) for a in ATTRS}
    sel = []
    if floors and auto_split and not policy.transitions:
        for e in exams:
            if e["produce_id"] == SELECTION and AC.AUDITION_OF.get(e["stage"]) and sum(e.get("parts") or ()) > 0:
                tot = sum(e["parts"])
                r = AC.SELECTION_REWARD[AC.AUDITION_OF[e["stage"]]][1]
                sel.append((e["stage"], r, [x / tot for x in e["parts"]], [1 + e["growth"][a] / 1000 for a in ATTRS]))
        if sel:
            natural = dict(params)
            params = AC.allocate(params, sel, floors, limit=end.s.get("limit"))["end"]
    full = None
    if rating is not None:
        es = end.s
        star = (es["auditions"].get("final") or {}).get("star_before", es["star"])
        full = pe.hif_rating_full([params[a] for a in ATTRS], star, es["star_permil"])
    out = {"rating": rating, "full": full, "grade": res.get("grade") if rating is not None else None,
           "grade_full": _grade(full), "outcome": res.get("outcome") or "unfinished", "line": line,
           "end": {a: round(params[a]) for a in ATTRS}}
    if policy.transitions:
        a = end.s["auditions"]
        if rating is not None and (a.get("mid1") or {}).get("score") is None:
            return {"failure": "missing_round1"}
        rank = targets.standings(a.get("mid1"), a.get("final")) if end.s["produce_id"] == MAIN else None
        out["win"] = (rank["lead"] > 0 if rank and not rank["tied"] else None) if rating is not None else False
        out["mid1"] = (a.get("mid1") or {}).get("score") if end.s["produce_id"] == MAIN else None
        out["final"] = (a.get("final") or {}).get("score") if end.s["produce_id"] == MAIN else None
        if exams:
            out["opening"] = exams[0]
    if stage0 and crit0:
        hit = next((e for e in exams if e["produce_id"] == pid0 and e["stage"] == stage0), None)
        level, short, gap = AC.next_level(hit["params"], crit0, GUARD_MARGIN) if hit else (0, crit0, 3)
        out["next_level"] = level
        out["next_units"] = AC.next_units(level, short, gap)
    if floors:
        out["floor_ok"] = rating is not None and AC.floors_ok(params, floors)
        if sel:
            out["selection"] = [[n, r, [round(x, 4) for x in sh], [round(x, 4) for x in m]] for n, r, sh, m in sel]
            out["end_natural"] = {a: round(natural[a]) for a in ATTRS}
    return out


def _grade(rating):
    if rating is None:
        return None
    from GakumasCLI.produce import produce_effects as pe
    return pe.rank_of(rating)


# -- the forecast -----------------------------------------------------------------------------------------------------
def _quantile(xs, q):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, max(0, int(round(q * (len(xs) - 1)))))] if xs else None


def valid(result):
    return result is not None and not result.get("failure")


def summary(results, key="full"):
    gkey = "grade_full" if key == "full" else "grade"
    results = [r for r in results if valid(r)]
    vals = [r[key] or 0 for r in results]
    rated = [r[key] for r in results if r[key] is not None]
    grades = {}
    for r in results:
        if r[gkey]:
            grades[r[gkey]] = grades.get(r[gkey], 0) + 1
    n = len(results)
    mean = sum(vals) / n if n else 0
    sd = (sum((v - mean) ** 2 for v in vals) / (n - 1)) ** 0.5 if n > 1 else 0
    return {"n": n, "mean": round(mean), "se": round(sd / n ** 0.5) if n > 1 else None,
            "p10": _quantile(vals, 0.1), "p50": _quantile(vals, 0.5), "p90": _quantile(vals, 0.9),
            "finished": len(rated), "grades": dict(sorted(grades.items(), key=lambda kv: -kv[1]))}


def paired(results, base, key="full"):
    """The mean and standard error of the rating difference to ``base``, rollout by rollout (same roots)."""
    d = [(a[key] or 0) - (b[key] or 0) for a, b in zip(results, base) if valid(a) and valid(b)]
    n = len(d)
    if n < 2:
        return {"diff": round(sum(d) / n) if n else 0, "se": None}
    m = sum(d) / n
    return {"diff": round(m), "se": round((sum((x - m) ** 2 for x in d) / (n - 1) / n) ** 0.5)}


def line_of(results, after):
    """At each later step, the choice most of ``results`` made there and its share."""
    steps = {}
    for r in results:
        for pid, step, ch in (r or {}).get("line") or ():
            if (pid, step) <= after:
                continue
            steps.setdefault((pid, step), {}).setdefault(ch, 0)
            steps[(pid, step)][ch] += 1
    out = []
    for (pid, step), cs in sorted(steps.items(), key=lambda kv: (kv[0][0] != SELECTION, kv[0][1])):
        ch, k = max(cs.items(), key=lambda kv: kv[1])
        out.append({"produce_id": pid, "step": step, "choice": ch, "share": round(k / sum(cs.values()), 2)})
    return out


def jobs_of(sim, forms, strong):
    """The options, the enabled ones, and {form: attribute} of the forms (one when both name the same attribute)."""
    opts = sim.options()
    cands = [j for j, o in enumerate(opts) if not o.get("disabled")]
    attrs = {}
    for form in forms:
        a = form_attr(sim, form, strong)
        if a not in attrs.values():
            attrs[form] = a
    return opts, cands, attrs


def _ends(results):
    """P10 / P50 / P90 of each attribute at the end over ``results``."""
    done = [r for r in results if valid(r) and r.get("end")]
    return {a: [_quantile([r["end"][a] for r in done], q) for q in (0.1, 0.5, 0.9)] for a in ATTRS} if done else None


def assess(results, objective, target, has_next, floors, searched=True):
    """Display statistics and an unrounded ordering key."""
    from collections import Counter
    key = "full" if objective == "full" or not searched else "rating"
    done = [r for r in results if valid(r)]
    n = len(done)
    row = summary(done, key)
    row.update(failures=len(results) - n,
               errors=dict(Counter((r or {}).get("failure", "worker") for r in results if not valid(r))),
               simulated=summary(done, "rating" if key == "full" else "full"), ends=_ends(done))
    clear = sum((r.get("next_level") or 0) >= 1 for r in done) if has_next else 0
    floor = sum(bool(r.get("floor_ok")) for r in done) if floors else 0
    if has_next:
        row.update(clear_count=clear, clear_share=round(clear / n, 2) if n else None)
    if floors:
        row.update(floor_count=floor, floor_share=round(floor / n, 2) if n else None)
    if objective == "clear":
        hits = [r["win"] for r in done if r.get("win") is not None]
    elif objective in ("full", "rating"):
        hits = None
    else:
        hits = [(r[key] or 0) >= target for r in done]
    row.update(hit=sum(hits) if hits is not None else None, known=len(hits) if hits is not None else 0)
    if not n or hits == []:
        return row, None
    short = sum(r.get("next_units", 0) for r in done) / n if has_next and not clear else 0
    rank = (clear / n, short, floor / n)
    if hits is not None:
        rank += (sum(hits) / len(hits), row["p10"])
    return row, rank + (sum(r[key] or 0 for r in done) / n,)


def forecast(sim, forms=("normal", "strong"), rollouts=ROLLOUTS, transitions=TRANSITIONS, strong=STRONG, run=None,
             objective=OBJECTIVE, attr_floor=0, auto_split=False, target_rating=30000):
    """Every enabled choice of the current day decision under each form: {format, produce_id, step, options, forms:
    {form: {attr, rows: [{choice, label, mean, se, p10, p50, p90, finished, grades}], best, line}}, seconds}.
    """
    from GakumasCLI.produce import attr_control as AC
    target = targets.threshold(objective, target_rating)
    if (objective == "clear" or transitions is not None) and (type(transitions) is not int or transitions <= 0):
        raise ValueError("实战推演需要正整数搜索预算")
    if type(rollouts) is not int or rollouts < 1:
        raise ValueError("推演次数应为正整数")
    floors, errors = AC.floors_check(attr_floor)
    if errors:
        raise ValueError("，".join(errors))
    if type(auto_split) is not bool:
        raise ValueError("自动控分须为布尔值")
    t0 = time.time()
    dec = sim.decision()
    if dec is None or dec["kind"] != "day":
        return None
    opts, cands, attrs = jobs_of(sim, forms, strong)
    jobs = [(form, j, k) for form in attrs for j in cands for k in range(rollouts)]
    auto = bool(auto_split and floors)
    extra = ((AC.floors_doc(floors), auto) if floors else ())
    if run is None:
        results = [rollout(sim, j, Policy(attrs[form], transitions), k, floors or 0, auto) for form, j, k in jobs]
    else:
        results = run(sim.to_json(), [(attrs[form], j, k, transitions) + extra for form, j, k in jobs])
    s = sim.s
    stage, step = next_audition(sim)
    out = {"format": FORMAT, "produce_id": s["produce_id"], "step": s["step"], "strong": strong, "objective": objective,
           **({"attr_floor": AC.floors_doc(floors), "auto_split": auto} if floors else {}),
           **({"next": {"stage": stage, "step": step, "criteria": sim._criteria(stage)}} if stage else {}),
           "options": [o["label"] for o in opts], "rollouts": int(rollouts),
           "exams": "searched" if transitions else "full", "transitions": transitions, "forms": {}}
    out["target"] = target
    by = {}
    for (form, j, k), r in zip(jobs, results, strict=True):
        by.setdefault((form, j), []).append(r)
    for form, attr in attrs.items():
        rows, scores = [], {}
        for j in cands:
            row, score = assess(by[(form, j)], objective, target, stage, floors, searched=bool(transitions))
            row.update(choice=_choice(opts[j]), label=opts[j]["label"], index=j)
            if score is not None:
                scores[j] = score
            rows.append(row)
        ranking = sorted(scores, key=scores.get, reverse=True)
        best = ranking[0] if ranking else None
        top = by[(form, best)] if ranking else []
        for row in rows:
            row["vs_best"] = paired(by[(form, row["index"])], top,
                                    "full" if objective == "full" or not transitions else "rating")
        order = attr_order(sim)
        out["forms"][form] = {"attr": attr, "train": [attr] + [a for a in order if a != attr][:1],
                              "rows": rows, "best": best, "order": ranking,
                              "line": line_of([r for r in top if valid(r)], (s["produce_id"], s["step"]))}
    out["failed"] = sum(not valid(r) for r in results)
    out["seconds"] = round(time.time() - t0, 1)
    return out


ESTIMATE_ROLLOUTS = 8


def estimate(sim, form="normal", attr_floor=0, auto_split=False, rollouts=ESTIMATE_ROLLOUTS, strong=STRONG):
    """``auto_split``: after 自动控分), short_p50, auto_split {stage: split} (the 選抜 auditions still ahead, on the median end"""
    from GakumasCLI.produce import attr_control as AC
    floors = AC.floors_of(attr_floor)
    auto = bool(auto_split and floors)
    pol = Policy(form_attr(sim, form, strong), None)
    res = [rollout(sim, None, pol, k, floors or 0, auto) for k in range(max(1, int(rollouts)))]
    res = [r for r in res if valid(r)]
    if not res:
        raise ValueError("没有完整的三围推演结果")
    head = sim.s["queue"][0] if sim.s["queue"] else {}
    stage, step = (head.get("stage"), sim.s.get("step")) if head.get("t") == "exam" else next_audition(sim)
    out = {"rollouts": len(res), "ends": _ends(res)}
    if stage:
        out["next"] = {"stage": stage, "step": step, "criteria": sim._criteria(stage),
                       "clear_share": round(sum(1 for r in res if (r.get("next_level") or 0) >= 1) / len(res), 2)}
    if floors:
        out.update(line=AC.floors_doc(floors), share=round(sum(1 for r in res if r.get("floor_ok")) / len(res), 2),
                   short_p50={a: max(0, floors[a] - out["ends"][a][1]) for a in ATTRS if floors.get(a)})
        sel = next((r["selection"] for r in res if r.get("selection")), None)
        if auto and sel:
            natural = [r for r in res if r.get("end_natural")]
            mid = {a: _quantile([r["end_natural"][a] for r in natural], 0.5) for a in ATTRS} if natural else None
            if mid:
                alloc = AC.allocate(mid, [tuple(x) for x in sel], floors)
                out["auto_split"] = {n: AC.split_of(n, alloc, [tuple(x) for x in sel], floors) for n in alloc["moved"]}
    return out


def run_job(state_json, job):
    """One rollout job of ``forecast``'s ``run`` (a worker process keeps the simulator data loaded)."""
    attr, j, k, transitions = job[:4]
    sim = Sim.from_json(state_json)
    return rollout(sim, j, Policy(attr, transitions), k, job[4] if len(job) > 4 else 0,
                   bool(job[5]) if len(job) > 5 else False)


# -- command line ---------------------------------------------------------------------------------------------------
def _frames(path):
    import gzip
    with open(path, "rb") as fh:
        opener = gzip.open if fh.read(2) == b"\x1f\x8b" else open
    with opener(path, "rt", encoding="utf-8") as fh:
        for line in fh:
            if line.strip():
                yield json.loads(line)


def _pool_job(args):
    state_json, job = args
    return run_job(state_json, job)


def main(argv):
    import argparse
    from GakumasCLI.produce import hif_advice as A
    ap = argparse.ArgumentParser(prog="GKMSPS.ps.forecast")
    ap.add_argument("frames")
    ap.add_argument("--at", type=int, help="only the home moment before this step")
    ap.add_argument("--produce", choices=("007", "008"))
    ap.add_argument("--rollouts", type=int, default=ROLLOUTS)
    ap.add_argument("--transitions", type=int, default=TRANSITIONS,
                    help="play the auditions on the native search (that many transitions each) instead of at full scores")
    ap.add_argument("--strong", default=STRONG)
    ap.add_argument("--objective", choices=(*targets.OBJECTIVES, "rating"), default=OBJECTIVE)
    ap.add_argument("--target-rating", type=int, default=30000)
    ap.add_argument("--jobs", type=int, default=1)
    a = ap.parse_args(argv[1:])
    pool = None
    if a.jobs > 1:
        import multiprocessing as mp
        pool = mp.get_context("spawn").Pool(a.jobs)

    def run(state_json, jobs):
        return pool.map(_pool_job, [(state_json, j) for j in jobs], chunksize=1)

    tr = A.Tracker()
    for frame in _frames(a.frames):
        if (frame.get("dir") == "out" and (frame.get("rpc") or "").endswith("/Next") and at_home(tr.current)):
            p = tr.current.progress
            step = int(p.get("step_number") or 0) + 1
            pid = p.get("produce_id")
            if (a.at is None or a.at == step) and (a.produce is None or pid.endswith(a.produce)):
                try:
                    sim = from_produce(tr.current)
                except LookupError as exc:
                    print(json.dumps({"produce_id": pid, "step": step, "error": str(exc)}, ensure_ascii=False), flush=True)
                    tr.feed(frame)
                    continue
                out = forecast(sim, rollouts=a.rollouts, transitions=a.transitions, strong=a.strong, run=run if pool else None,
                               objective=a.objective, target_rating=a.target_rating)
                if out is not None:
                    out["played"] = (frame.get("decoded") or {}).get("step_type")
                    print(json.dumps(out, ensure_ascii=False), flush=True)
        tr.feed(frame)
    if pool:
        pool.close()


if __name__ == "__main__":
    main(sys.argv)
