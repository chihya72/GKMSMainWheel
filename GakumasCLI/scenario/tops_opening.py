# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""the card picks a TOPS exam asks for while it opens, before the first play."""
from __future__ import annotations

import itertools

from GakumasCLI.scenario import tops

MOST = 64
SELECT = "-select"


def picker(master, doc):
    """{"index", "effect_id", "from", "to", "min", "max", "cards": [{"number", "id", "upgrade", "customizes"}]} in candidate order."""
    session, _ = tops.build_session(master, doc)
    choices = session.deck.select_choices
    if not choices:
        return None
    choice = choices[0]
    cards = {c["number"]: c for pile in ("hand", "deck", "grave", "hold", "lost") for c in session._zone(pile)}
    effect = str(choice["effect_id"])
    return {"index": len(doc.get("opening_picks") or ()), "effect_id": effect,
            "from": str(choice.get("produce_card_search_id") or "").replace("p_card_search-", "", 1),
            "to": effect.split(SELECT)[0].rsplit("-", 1)[-1],
            "min": int(choice.get("pick_min") or 0), "max": int(choice.get("pick_max") or 0),
            "cards": [{"number": n, "id": cards[n]["produce_card_id"], "upgrade": int(cards[n].get("current_upgrade_count") or 0),
                       "customizes": [(z["id"], int(z.get("customize_count") or 1)) for z in cards[n].get("customizes") or ()]}
                      for n in choice["candidate_numbers"]]}


def _same(card):
    return card["id"], card["upgrade"], tuple(card["customizes"])


def options(pick):
    out, seen = [], set()
    cards, most = pick["cards"], min(pick["max"] or 1, len(pick["cards"]))
    for size in range(min(pick["min"], most), most + 1):
        for chosen in itertools.combinations(range(len(cards)), size):
            key = tuple(sorted(_same(cards[i]) for i in chosen))
            if key in seen:
                continue
            seen.add(key)
            out.append(list(chosen))
            if len(out) >= MOST:
                return out
    return out


def with_pick(doc, chosen):
    return dict(doc, opening_picks=[list(p) for p in doc.get("opening_picks") or ()] + [list(chosen)])


# ----------------------------------------------------------------------------- what the client did
def _value(card, key):
    fields = card.get("fields", card) if isinstance(card, dict) else {}
    cell = fields.get(key)
    return cell.get("value") if isinstance(cell, dict) else cell


def note_move(row, moves):
    """``moves``: {the effect's call id: {"effect_id", "pile", "order": [(id, guid)], "cards": [{"id", "upgrade", "guid"}]}},
    in the order the picks were made; a pick of nothing is there without cards.
    """
    if row.get("forecast") is True:
        return False
    payload, kind = row.get("payload") or {}, row.get("kind")
    if kind == "effect_boundary":
        caller = payload.get("effect_boundary") or {}
    elif kind == "pool_mutation":
        caller = (payload.get("pool_mutation") or {}).get("caller_effect") or {}
    else:
        return False
    effect, call = str(caller.get("effect_id") or row.get("effect_id") or ""), caller.get("boundary_call_id")
    if SELECT not in effect or (call is None and kind == "pool_mutation"):
        return False
    if kind == "effect_boundary":
        if row.get("phase") != "after":
            return False
        move = moves.setdefault(call, {"effect_id": effect, "pile": None, "order": [], "cards": []})
        done, move["done"] = move.get("done"), True
        return not done
    move = moves.setdefault(call, {"effect_id": effect, "pile": None, "order": [], "cards": []})
    mutation = payload.get("pool_mutation") or {}
    method = (row.get("method") or {}).get("name") or mutation.get("method")
    if mutation.get("phase") not in (None, "before"):
        return False
    to = mutation.get("move_position_type") or {}
    name = str(to.get("name") or "").lower() if isinstance(to, dict) else ""
    if method == "RemoveCardImpl" and not move["order"]:
        pile = (((mutation.get("zones") or {}).get("zones") or {}).get(name) or {})
        if pile.get("cards") and not pile.get("truncated"):
            move["pile"], move["order"] = name, [(_value(c, "id"), _value(c, "guid")) for c in pile["cards"]]
            return True
    elif method == "AddCard" or (method == "AddCardImpl" and not move["cards"]):
        cards = [{"id": _value(c, "id"), "upgrade": int(_value(c, "base_upgrade_count") or 0), "guid": _value(c, "guid")}
                 for c in (mutation.get("argument") or {}).get("cards") or () if _value(c, "id")]
        fresh = list({c["guid"]: c for c in cards}.values())
        if fresh and not move["cards"]:
            move["cards"] = fresh
            return True
    return False


def places(move, pick):
    """The candidate places of MOVE's cards in PICK, in order; None when one of them is not there."""
    ids, out = [c["id"] for c in pick["cards"]], []
    guids = [guid for _, guid in move["order"]]
    shift = len(ids) - len(guids) if move["pile"] == "grave" else 0
    for card in move["cards"]:
        at = guids.index(card["guid"]) if card["guid"] in guids else None
        place = None if at is None else at + shift
        if place is None or not 0 <= place < len(ids) or ids[place] != card["id"] or place in out:
            rank = 0 if at is None else [i for i, _ in move["order"][:at]].count(card["id"])
            copies = [i for i, x in enumerate(ids) if x == card["id"] and i not in out]
            if not copies:
                return None
            place = copies[min(rank, len(copies) - 1)]
        out.append(place)
    return out
