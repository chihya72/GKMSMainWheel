# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shortlist visible H.I.F choices for paired simulation, using the current deck and visit only."""
from __future__ import annotations

from collections import Counter

from GakumasCLI.produce.produce_effects import fires
from GKMSPS.ps.data import name
from GKMSPS.ps.sim import CHEER_ITEM, MAIN, MAIN_LESSON_DAY, WAPPEN
from GKMSPS.ps.triggers import limits_met


ARCHETYPES = {
    "PARAMETER_BUFF": "好调", "LESSON_BUFF": "集中",
    "REVIEW": "好印象", "CARD_PLAY_AGGRESSIVE": "干劲",
    "CONCENTRATION": "强气", "FULL_POWER": "全力",
}
CORE = {
    "PARAMETER_BUFF": ("p_card-01-men-2_037", "p_card-01-act-2_001", "p_card-01-men-2_011", "p_card-01-act-3_184"),
    "REVIEW": ("p_card-02-act-3_052", "p_card-02-men-3_002"),
    "FULL_POWER": ("p_card-03-act-3_053", "p_card-03-act-3_189"),
}
ROLE = {
    "PARAMETER_BUFF": {"parameter_buff", "parameter_buff_multiple_per_turn"},
    "REVIEW": {"review", "lesson_depend_exam_review"},
    "FULL_POWER": {"full_power", "preservation"},
}
CYCLE = {"playable_value_add", "card_draw", "hand_grave_count_card_draw", "extra_turn"}
RARITY = {"N": 0, "R": 1, "SR": 2, "SSR": 3, "LEGEND": 4}
TROUBLE = "PRODUCE_CARD_CATEGORY_TROUBLE"
CHEER_DECK_SIZE = 22


def _effect_groups(row):
    prefix = "effect_group-visible-exam_"
    return {group.removeprefix(prefix).rsplit("-", 1)[0]
            for group in row.get("effectGroupIds") or () if group.startswith(prefix)}


def _live_abilities(sim):
    for key, skill, cap in sim._abilities():
        count_key = key if key.startswith(("item:", "citem:")) else f"{key}|{skill.effect_id}"
        if not skill.held and (not cap or sim.s["counts"].get(count_key, 0) < cap):
            yield key, skill


def _deck_gate(skill):
    cond = skill.cond
    return ("deck_min" in cond or "produce_card_count" in cond.get("limits", {})
            or "search_count" in cond)


def _wappen_left(sim, item_ids):
    if WAPPEN not in item_ids:
        return 0
    used = sim.s["counts"].get(f"item:{WAPPEN}", sim.s.get("wappen", 0))
    return max(0, (sim.d.items[WAPPEN].get("fireLimit") or 0) - used)


class _Deck:
    def __init__(self, sim):
        self.sim = sim
        self.s, self.d = sim.s, sim.d
        self.effect = sim.d.exam_effect_type(self.s["idol"]).removeprefix("PRODUCE_EXAM_EFFECT_TYPE_EXAM_")
        self.core = CORE.get(self.effect, ())
        self.roles = ROLE.get(self.effect, {self.effect.lower()})
        self.cards = sim._deck()
        self.by_number = {card["n"]: card for card in self.cards}
        self.present = Counter(card["id"] for card in self.cards)
        items = {item["id"] for item in self.s["items"]}
        self.wappen = _wappen_left(sim, items)
        self.cheer_fill = (max(0, CHEER_DECK_SIZE - len(self.cards))
                           if items.intersection(CHEER_ITEM.values()) else 0)
        self.abilities = list(_live_abilities(sim))
        self.gates = [(key, skill) for key, skill in self.abilities if _deck_gate(skill)
                      and ("LESSON" not in skill.phase or self.s["produce_id"] != MAIN
                           or self.s["step"] < max(MAIN_LESSON_DAY))]
        self.drinks = Counter(self.s["drinks"])

    def _trigger(self, skill, deck, price=0, card=None):
        cond = skill.cond
        event = {"deck": [(c["id"], c["up"]) for c in deck],
                 "attr": cond.get("lesson_attr"), "kind": cond.get("lesson_kind")}
        if card is not None:
            event.update(card=card["id"], upgrade=card["up"])
        state = {**self.s, "pp": self.s["pp"] - price} if price else self.s
        return (limits_met(cond, state, len(deck))
                and fires(skill, skill.phase, event, self.d.cs))

    def support_delta(self, deck, *, price=0, events=()):
        fired = {(key, skill.phase) for key, skill in self.abilities if key != f"item:{WAPPEN}"
                 for phase, card in events if skill.phase == phase and self._trigger(skill, deck, price, card)}
        event_phases = {phase for phase, _card in events}
        gates = {(key, skill.phase): (self._trigger(skill, deck), self._trigger(skill, self.cards))
                 for key, skill in self.gates if skill.phase not in event_phases and "card_search" not in skill.cond}
        return len(fired) + sum(after - before for after, before in gates.values())

    def value(self, card, *, acquiring=False):
        cid, up = card["id"], card["up"]
        row = self.d.card(cid, up)
        category = name(row.get("category"))
        groups = _effect_groups(row)
        unique = self.present[cid] <= (0 if acquiring else 1)
        core = (cid in self.core) and unique
        trouble = category == TROUBLE
        if trouble:
            finish = self.effect == "REVIEW" and self.present[CORE["REVIEW"][0]]
            count = sum(name(self.d.card(c["id"], c["up"]).get("category")) == TROUBLE for c in self.cards)
            core = bool(finish and count <= (1 if acquiring else 2))
        rarity = RARITY.get(name(row.get("rarity"), "PRODUCE_CARD_RARITY_"), 0)
        return (int(core), int(not trouble or core),
                len(groups & self.roles), len(groups & CYCLE), rarity, up, bool(card.get("cz")))

    def add(self, card, price=0, shop=False):
        events = [("GET_PRODUCE_CARD", card)]
        if shop:
            events.append(("BUY_SHOP_ITEM_PRODUCE_CARD", card))
        value = self.value(card, acquiring=True)
        return (self.support_delta([*self.cards, card], price=price, events=events),
                value[:4], -price, value[4:])

    def change(self, old, cid, price=0):
        new = {"id": cid, "up": min(old["up"], int((cid, 1) in self.d.cards))}
        deck = [new if c is old else c for c in self.cards]
        delta = self.support_delta(deck, price=price, events=[("CHANGE_PRODUCE_CARD", old)])
        before, after = self.value(old), self.value(new, acquiring=True)
        return delta, tuple(a - b for a, b in zip(after, before)), -price

    def delete(self, card, price):
        deck = [c for c in self.cards if c is not card]
        delta = self.support_delta(deck, price=price, events=[("DELETE_PRODUCE_CARD", card)])
        return delta, tuple(-x for x in self.value(card))

    def upgrade(self, card, price):
        new = dict(card, up=1)
        deck = [new if c is card else c for c in self.cards]
        return (self.support_delta(deck, price=price, events=[("UPGRADE_PRODUCE_CARD", new)]),
                self.value(new), -price)

    def drink(self, did, *, acquiring=False):
        row = self.d.drinks.get(did, {})
        groups = _effect_groups(row)
        recover = (self.s["stamina"] < self.s["max_stamina"]
                   and "effect_group-visible-stamina_recover_fix-000" in (row.get("effectGroupIds") or ()))
        access = ((did == "pdrink_01-3-012" and self.effect == "PARAMETER_BUFF")
                  or (did == "pdrink_03-2-007" and self.effect == "FULL_POWER")
                  or (did == "pdrink_02-3-010" and self.effect == "REVIEW" and self.present[CORE["REVIEW"][0]]))
        rarity = RARITY.get(name(row.get("rarity"), "PRODUCE_DRINK_RARITY_"), 0)
        duplicates = self.drinks[did] - int(not acquiring)
        return (bool(groups & (self.roles | CYCLE)) or access, len(groups & self.roles),
                bool(groups & CYCLE) or access, recover, -max(0, duplicates), rarity)

    def customize(self, card, item, level, price, interval=False):
        row = self.d.customize_levels.get(item, {}).get(level, {})
        effects = row.get("produceCardGrowEffectIds") or ()
        full_power_loop = (self.effect == "FULL_POWER" and card["id"] in self.core
                           and any("stance_change_full_power" in effect or "cost_full_power_point_reduce" in effect
                                   for effect in effects))
        replayable = (card["id"] in self.core and "g_effect-play_move_position_type_change-grave" in effects)
        new = dict(card, up=1) if interval and self.sim._upgradable(card) else card
        deck = [new if c is card else c for c in self.cards]
        delta = self.support_delta(deck, price=price, events=[("CUSTOMIZE_PRODUCE_CARD", new)])
        return delta, full_power_loop, replayable, self.value(new), -price

    def customize_options(self, card, interval):
        return [self.customize(card, item, level, price, interval)
                for item, level, price in self.sim._customize_choices(card, raise_up=interval) if price <= self.s["pp"]]


def deck_profile(sim) -> dict:
    """Current archetype, owned/missing core cards, and live deck-size mechanics."""
    deck = _Deck(sim)
    return {
        "archetype": ARCHETYPES.get(deck.effect, "其他流派"),
        "core": [sim.card_name(cid) for cid in deck.core if deck.present[cid]],
        "missing": [sim.card_name(cid) for cid in deck.core if not deck.present[cid]],
        "cards": len(deck.cards),
        "wappen_left": deck.wappen,
        "cheer_fill": deck.cheer_fill,
        "support_card_counts": [
            {"skill": skill.id, "phase": skill.phase, "min": lo, "max": hi}
            for _key, skill in deck.gates if skill.source.startswith("support")
            for lo, hi in [skill.cond.get("limits", {}).get("produce_card_count")
                           or (skill.cond.get("deck_min", 0), 0)]
            if lo or hi
        ],
    }


def _purchase_groups(deck, kind, opts, legal):
    """One ranked list per action type, in the order to preserve when the limit is small."""
    sim, s = deck.sim, deck.s
    shelf = s["shop"]["shelf"] or ()
    slot = "buy" if kind == "shop" else "slot"
    shop = kind == "shop"
    groups = {k: [] for k in ("leave", "card", "drink", "delete", "stamina", "change", "customize", "upgrade", "refresh")}
    upgradable = [c for c in deck.cards if sim._upgradable(c)]
    refresh = []
    for j in legal:
        option = opts[j]
        if option.get("leave"):
            groups["leave"].append(((), j))
        elif option.get("refresh"):
            refresh.append(((), j))
        elif slot in option or "service" in option:
            item = shelf[option[slot]] if slot in option else dict(option, what=option["service"])
            k, price = item["what"], item["price"]
            if k == "card":
                grade = deck.add(item, price, shop)
            elif k == "drink":
                phases = [("GET_PRODUCE_DRINK", None)]
                if shop:
                    phases.append(("BUY_SHOP_ITEM_PRODUCE_DRINK", None))
                delta = deck.support_delta(deck.cards, price=price, events=phases)
                value = deck.drink(item["id"], acquiring=True)
                if (len(s["drinks"]) >= s["drink_limit"] and not delta
                        and (not s["drinks"] or value <= min(deck.drink(did) for did in s["drinks"]))):
                    continue
                grade = delta, value, -price
            elif k == "delete":
                grade = max((deck.delete(c, price) for c in deck.cards), default=None)
            elif k == "change":
                grade = max((deck.change(c, item["id"], price) for c in deck.cards if c["id"] != item["id"]),
                            default=None)
            elif k == "upgrade":
                grade = max((deck.upgrade(c, price) for c in upgradable), default=None)
            elif k == "customize":
                grade = max((score for card in deck.cards for score in deck.customize_options(card, True)), default=None)
            else:
                grade = (s["max_stamina"] - s["stamina"],)
            if grade is not None:
                groups[k].append((grade, j))
    if shop and not any(groups[k] for k in groups if k != "leave"):
        groups["refresh"] = refresh
    order = ("leave", "card", "drink", "delete", "stamina")
    groups["card"].sort(key=lambda pair: (pair[0], -pair[1]), reverse=True)
    promote_card = []
    if (deck.wappen or deck.cheer_fill) and len(groups["card"]) > 1:
        promote_card.append(groups["card"].pop(1))
    services = ("change", "customize", "upgrade", "refresh")
    return [*(groups[k] for k in order), promote_card, *(groups[k] for k in services)]


def _target_groups(deck, kind, task, opts, legal):
    cards, stops, redraw = [], [], []
    purpose = task.get("purpose", "")
    if kind == "interval_target":
        item = deck.s["shop"]["shelf"][task["slot"]]
        replacements, price = [item.get("id")], item["price"]
    else:
        replacements = [cid for cid, _up in task.get("cands", ())]
        price = task.get("price") or 0

    for j in legal:
        o = opts[j]
        if o.get("reroll") or "exclude" in o:
            if o.get("reroll"):
                redraw.append(((), j))
            continue
        if o.get("n") is None:
            stops.append(((), j))
            continue
        c = deck.by_number[o["n"]]
        if kind in ("customize", "customize_pick_card") or purpose == "customize":
            grade = max(deck.customize_options(c, kind == "customize_pick_card"), default=None)
        elif purpose.endswith("delete"):
            grade = deck.delete(c, price)
        elif purpose.endswith("upgrade"):
            grade = deck.upgrade(c, price)
        elif purpose == "change":
            grade = max((deck.change(c, cid, price) for cid in replacements if cid != c["id"]), default=None)
            if not replacements:
                grade = tuple(-x for x in deck.value(c))
        else:
            grade = deck.add(c)
        if grade is not None:
            cards.append((grade, j))
    return stops, cards, redraw


def _offer_groups(deck, task, opts, legal):
    picks, stops, redraw, excludes = [], [], [], []
    card_offer = task["what"] == "card"
    for j in legal:
        o = opts[j]
        if "pick" in o:
            cid, up = task["cands"][o["pick"]]
            if not card_offer:
                grade = deck.drink(cid, acquiring=True)
            elif task.get("change") is not None:
                grade = deck.change(deck.by_number[task["change"]], cid)
            else:
                grade = deck.add({"id": cid, "up": up})
            picks.append((grade, j))
        elif o.get("back") or o.get("decline"):
            stops.append(((), j))
        elif o.get("reroll"):
            redraw.append(((), j))
        elif "exclude" in o:
            cid, up = task["cands"][o["exclude"]]
            value = deck.value({"id": cid, "up": up}, acquiring=True)
            excludes.append((tuple(-x for x in value), j))
    return stops, picks, redraw or excludes


def shortlist(sim, dec, baseline: int, limit: int = 5) -> list[int]:
    """Take enabled options from DEC, with BASELINE first when enabled."""
    opts = dec["options"]
    legal = [j for j, option in enumerate(opts) if not option.get("disabled")]
    out = [baseline] if type(baseline) is int and baseline in legal else []
    kind = dec["kind"]
    if kind == "day":
        return out + [j for j in legal if j not in out]
    if kind not in {"shop", "interval", "target", "interval_target", "customize", "customize_pick_card",
                    "customize_pick", "offer", "discard"}:
        return (out + [j for j in legal if j not in out])[:max(len(out), limit)]
    if len(out) >= limit or not legal:
        return out
    deck = _Deck(sim)
    task = sim.s["queue"][0]
    if kind in ("shop", "interval"):
        groups = _purchase_groups(deck, kind, opts, legal)
    elif kind in ("target", "interval_target", "customize", "customize_pick_card"):
        groups = _target_groups(deck, kind, task, opts, legal)
    elif kind == "offer":
        groups = _offer_groups(deck, task, opts, legal)
    elif kind == "discard":
        groups = (
            [((), j) for j in legal if opts[j].get("decline")],
            [(tuple(-v for v in deck.drink(deck.s["drinks"][opts[j]["i"]])), j)
             for j in legal if not opts[j].get("decline")],
        )
    else:
        c = deck.by_number[task["n"]]
        groups = (
            [((), j) for j in legal if opts[j].get("back")],
            [(deck.customize(c, opts[j]["cz"], opts[j]["lv"], opts[j]["price"], bool(task.get("interval"))), j)
             for j in legal if not opts[j].get("back")],
        )

    ranks = [sorted(group, key=lambda pair: (pair[0], -pair[1]), reverse=True) for group in groups if group]
    for i in range(max(map(len, ranks), default=0)):
        for group in ranks:
            if i < len(group) and group[i][1] not in out:
                out.append(group[i][1])
                if len(out) == limit:
                    return out
    return out
