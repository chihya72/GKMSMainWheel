# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""控属性, the nearest audition's 審査基準, and 自动控分 -- shared by the route planner (hif_route), the panel session (the
audition's 控分 at its open), GKMSPS (forecast, 自动打) and the /offline 老师周 tab.
"""
from __future__ import annotations

import math

ATTRS = ("vocal", "dance", "visual")
KEYS = {"vo": "vocal", "da": "dance", "vi": "visual"}
SHORT = {"vocal": "Vo", "dance": "Da", "visual": "Vi"}
DOC_KEYS = {"vocal": "vo", "dance": "da", "visual": "vi"}
FLOOR_MAX = 5000
SPLIT_SAFETY = 1
SELECTION_REWARD = {"audition_mid1": (20, 80), "audition_mid2": (80, 200), "audition_final": (100, 220)}
STAGE_OF = {"audition_mid1": "mid1", "audition_mid2": "mid2", "audition_final": "final"}
AUDITION_OF = {v: k for k, v in STAGE_OF.items()}


class ControlError(ValueError):
    pass


# -- 控属性 ---------------------------------------------------------------------------------------------------------
def floors_check(value, limit=FLOOR_MAX):
    """(floors {vocal, dance, visual} or None when no line is set, errors)."""
    if value in (None, "", 0, {}):
        return None, []
    if isinstance(value, bool):
        return None, ["控属性要填数字"]
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        spec = {k: value for k in ATTRS}
    elif isinstance(value, dict):
        spec = {}
        for key, x in value.items():
            k = KEYS.get(key, key)
            if k not in ATTRS:
                return None, [f"控属性里不认识「{key}」（只有 vo / da / vi）"]
            spec[k] = x
    else:
        return None, ["控属性要是一个数，或 Vo / Da / Vi 各一个数"]
    out, errors = {}, []
    for k in ATTRS:
        x = spec.get(k, 0)
        if x in (None, ""):
            x = 0
        if isinstance(x, bool) or not isinstance(x, (int, float)) or int(x) != x or not 0 <= int(x) <= limit:
            errors.append(f"控属性 {SHORT[k]} 要是 0（不管）到 {limit} 的整数")
            continue
        out[k] = int(x)
    if errors:
        return None, errors
    return (out if any(out.values()) else None), []


def floors_of(value):
    """floors_check without the errors (a bad value: no line)."""
    floors, errors = floors_check(value)
    return None if errors else floors


def floors_doc(floors):
    """The document form, {vo, da, vi} without the zeros; None for no line."""
    if not floors:
        return None
    out = {DOC_KEYS[k]: int(floors[k]) for k in ATTRS if floors.get(k)}
    return out or None


def floors_text(floors):
    """「Vo≥1500 Da≥1500 Vi≥1200」 (the attributes without a line left out)."""
    return " ".join(f"{SHORT[k]}≥{int(floors[k])}" for k in ATTRS if (floors or {}).get(k))


def floors_short(params, floors, margin=0):
    """{attribute: how far it is under its line} (``margin`` points of safety on the line); {} when all are met."""
    out = {}
    for k in ATTRS:
        line = int((floors or {}).get(k) or 0)
        if line and float(params.get(k, 0)) < line + margin:
            out[k] = line + margin - float(params.get(k, 0))
    return out


def floors_ok(params, floors, margin=0):
    return not floors_short(params, floors, margin)


def estimate(end, floors):
    """The 控属性's estimate on an end state: {line, end, short, ok} (rounded for the card)."""
    short = floors_short(end, floors)
    return {"line": {k: int(floors.get(k) or 0) for k in ATTRS}, "end": {k: round(float(end.get(k, 0))) for k in ATTRS},
            "short": {k: math.ceil(v) for k, v in short.items()}, "ok": not short}


def estimate_text(est, auto=None):
    """「控属性 Vo≥1500 Vi≥1200：预计 Vo 1,620 / Da 1,540 / Vi 1,105，Vi 差 95」 (+ the auto splits)."""
    if not est:
        return ""
    floors = est.get("line") or {}
    end = est.get("end") or {}
    at = f"（{est['at']}）" if est.get("at") else ""
    text = (f"控属性 {floors_text(floors)}{at}：预计 " + " / ".join(f"{SHORT[k]} {end.get(k, 0):,}" for k in ATTRS)
            + ("，能达到" if est.get("ok") else "，" + "、".join(f"{SHORT[k]} 差 {v:,}" for k, v in (est.get("short") or {}).items())))
    parts = [f"{name} {text_}" for name, text_ in (auto or ()) if text_]
    if parts:
        text += "（自动控分：" + "；".join(parts) + "）"
    return text


# -- the nearest audition ---------------------------------------------------------------------------------------------
def next_level(params, crit, margin=0):
    """(level, short {attribute: [parameter, line]}, shortfall Σ 1 - parameter / line): level 2 = every parameter at
    least ``margin`` above its line, 1 = at or above it, 0 = one or more under it.
    """
    short, gap, tight = {}, 0.0, False
    for k in ATTRS:
        c = (crit or {}).get(k)
        if not c:
            continue
        v = float(params.get(k, 0))
        if v < c:
            short[k] = [round(v), int(c)]
            gap += 1.0 - v / c
        elif v - margin < c:
            tight = True
    if short:
        return 0, short, gap
    return (1 if tight else 2), {}, 0.0


def next_units(level, short, gap):
    """One integer order: level 2 (2000) > level 1 (1000) > the fewer parameters under their lines > the smaller
    shortfall (hundredths) -- at most -1,500 with all three short."""
    if level >= 2:
        return 2000
    if level == 1:
        return 1000
    return -(400 * len(short) + min(399, int(round(gap * 100))))


# -- 自动控分 ---------------------------------------------------------------------------------------------------------
def allocate(end, rewards, floors, limit=None):
    """自动控分 over the 選抜 auditions still ahead."""
    end = {k: float(end.get(k, 0)) for k in ATTRS}
    shares = {name: [float(x) for x in s] for name, _r, s, _m in rewards}
    natural = {name: list(s) for name, s in shares.items()}
    lines = {k: float((floors or {}).get(k) or 0) for k in ATTRS}
    rows = {name: (float(r), [float(x) for x in m]) for name, r, _s, m in rewards}

    def total(k):
        i = ATTRS.index(k)
        return end[k] + sum(rows[n][0] * (shares[n][i] - natural[n][i]) * rows[n][1][i] for n in shares)

    moved = []
    for name, _r, _s, _m in reversed(rewards):
        r, mult = rows[name]
        if r <= 0:
            continue
        need = {k: lines[k] - total(k) for k in ATTRS if lines[k] and total(k) < lines[k]}
        if not need:
            break
        cur = shares[name]
        inc = {k: need[k] / (r * mult[ATTRS.index(k)]) for k in need}
        room = {}
        for k in ATTRS:
            if k in need:
                continue
            i = ATTRS.index(k)
            if not lines[k]:
                room[k] = cur[i]
            else:
                room[k] = max(0.0, min(cur[i], (total(k) - lines[k]) / (r * mult[i])))
        want, have = sum(inc.values()), sum(room.values())
        if want <= 0 or have <= 0:
            continue
        scale = min(1.0, have / want)
        take = want * scale
        for k, x in room.items():
            cur[ATTRS.index(k)] -= take * x / have
        for k, x in inc.items():
            cur[ATTRS.index(k)] += x * scale
        moved.append(name)
    out_end = {k: total(k) for k in ATTRS}
    if limit is not None:
        out_end = {k: min(float(limit), v) for k, v in out_end.items()}
    short = {k: lines[k] - out_end[k] for k in ATTRS if lines[k] and out_end[k] < lines[k]}
    return {"end": out_end, "shares": shares, "moved": list(reversed(moved)), "short": short}


def split_of(name, alloc, rewards, floors):
    """The 控分 (lower bounds, scenario.timeline.split_check's canonical form) that holds audition ``name`` to what
    ``allocate`` gave each attribute with a line: the least share of it that still meets its line with the other
    auditions as allocated, + SPLIT_SAFETY; None when no attribute needs one."""
    row = next(((r, s, m) for n, r, s, m in rewards if n == name), None)
    if row is None or name not in alloc.get("shares", {}):
        return None
    r, _nat, mult = row
    cur = alloc["shares"][name]
    end = alloc["end"]
    lows = {}
    for i, k in enumerate(ATTRS):
        line = float((floors or {}).get(k) or 0)
        if not line or r <= 0:
            continue
        slack = end[k] - line
        lb = cur[i] - max(0.0, slack) / (float(r) * float(mult[i]))
        if lb > 0:
            lows[k] = min(100, int(math.ceil(lb * 100)) + SPLIT_SAFETY)
    if not lows:
        return None
    over = sum(lows.values()) - 100
    while over > 0:
        k = max(lows, key=lambda x: lows[x])
        cut = min(over, lows[k])
        lows[k] -= cut
        over -= cut
    out = {k: [lows.get(k, 0), 100] for k in ATTRS}
    if all(v == [0, 100] for v in out.values()):
        return None
    return out


def split_text(split):
    """「Vi ≥55%」 (scenario.timeline.split_text without importing it)."""
    parts = []
    for k in ATTRS:
        lo, hi = (split or {}).get(k, [0, 100])
        if (lo, hi) != (0, 100):
            parts.append(f"{SHORT[k]} ≥{lo}%" if hi == 100 else f"{SHORT[k]} {lo}–{hi}%")
    return " · ".join(parts)
