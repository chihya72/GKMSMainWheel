# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""H.I.F. 本戦 rating targets and projected standings from the two audition records."""

from GakumasCLI.produce import produce_effects

_STAT_CAP = 3200
OBJECTIVES = {"full": "满分培育", "clear": "首通 · 累计领先", "s4plus": "冲 S4+", "s5": "最高分", "custom": "自定义评价"}
_GRADES = dict(produce_effects.RANK_RATING)


def threshold(objective, custom=30000):
    if objective == "custom":
        if type(custom) is not int or not 1 <= custom <= 99999:
            raise ValueError("自定义评价应为 1–99999 的整数")
        return custom
    if objective not in (*OBJECTIVES, "rating"):
        raise ValueError("未知的培养目标")
    return _GRADES["S5" if objective == "s5" else "S4+"]


def _minimum(maximum, reaches_target):
    """Find the first nonnegative integer that reaches a monotone target."""
    if not reaches_target(maximum):
        return None
    low, high = 0, maximum
    while low < high:
        mid = (low + high) // 2
        if reaches_target(mid):
            high = mid
        else:
            low = mid + 1
    return low


def rating_target(params, pre_star, star_permil, r1, r2, target):
    """Compare the current rating to a numeric target, taking raw scores for both rounds."""
    round1_point = produce_effects.hif_point(r1)
    _, full_r2 = produce_effects.HIF_FULL_SCORES

    def rating_for(stats, round2):
        return produce_effects.hif_rating(stats, pre_star, round1_point, round2, star_permil)

    def reaches_with_stats(total):
        stats = tuple(min(_STAT_CAP, max(0, total - index * _STAT_CAP)) for index in range(3))
        return rating_for(stats, r2) >= target

    rating = rating_for(params, r2)
    return {
        "rating": rating,
        "target": target,
        "gap": max(0, target - rating),
        "stats": sum(min(_STAT_CAP, max(0, value)) for value in params),
        "needed_stats": _minimum(3 * _STAT_CAP, reaches_with_stats),
        "min_r2": _minimum(full_r2, lambda score: rating_for(params, score) >= target),
        "ceiling": rating_for(params, full_r2),
        "full": produce_effects.hif_rating_full(params, pre_star, star_permil),
    }


def _rivals(record):
    numbers, scores = record.get("npc_numbers"), record.get("npcs")
    if not numbers or scores is None or len(numbers) != len(scores):
        return None
    if None in numbers or None in scores or len(set(numbers)) != len(numbers):
        return None
    return dict(zip(numbers, scores))


def standings(mid1, final):
    """Project cumulative standings and the raw R2 score for a strict lead."""
    if not mid1 or not final or mid1.get("score") is None or final.get("score") is None:
        return None
    rivals1, rivals2 = _rivals(mid1), _rivals(final)
    if rivals1 is None or rivals2 is None or rivals1.keys() != rivals2.keys():
        return None

    player_total = produce_effects.hif_point(mid1["score"], final["score"])
    rivals = [produce_effects.hif_point(score, rivals2[number]) for number, score in rivals1.items()]
    rival_total = max(rivals)
    tied = player_total in rivals
    return {
        "total": player_total,
        "rival_total": rival_total,
        "lead": player_total - rival_total,
        "rank": None if tied else 1 + sum(score > player_total for score in rivals),
        "min_r2": max(0, rival_total - produce_effects.hif_point(mid1["score"]) + 1),
        "tied": tied,
    }
