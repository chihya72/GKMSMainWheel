# Copyright (C) 2026 花吹雪また一年P
# SPDX-License-Identifier: AGPL-3.0-or-later
"""GKMSCode: every kind comes back as its razor, with or without a note; a changed character, a wrong key and a kind
not asked for are refused; old codes are read."""
import base64
import json
import zlib

import pytest

from GKMSCode import gkmscode as GC
from GKMSCode.gkmscode import dictionary

PRESET = {"stages": {"sel1": {"goal": {"mode": "stamina", "margin": 50}},
                     "sel3": {"split": {"vocal": [0, 30], "dance": [55, 75], "visual": [0, 30]}},
                     "honsen1": {"goal": {"mode": "custom", "margin": 0, "custom": 1200000}},
                     "honsen2": {"same_as": "honsen1"}}}
LOADOUT = {"idol_card_id": "i_card-hmsz-3-018", "produce_id": "produce-007", "round": "mid2",
           "parameters": {"1": 1200, "2": 400, "3": 1000}, "score_bonus_permils": {"1": 20000, "2": 10000, "3": 18000},
           "starting_stamina": 34, "max_stamina": 36, "seed": 123456789,
           "deck_cards": [{"produce_card_id": "p_card-02-ido-3_208", "current_upgrade_count": 1},
                          {"produce_card_id": "p_card-02-men-0_035", "current_upgrade_count": 0},
                          {"produce_card_id": "p_card-00-men-3_005", "current_upgrade_count": 1}],
           "produce_item_ids": ["pitem_02-3-336-1"], "drink_ids": ["pdrink_02-3-010", "pdrink_00-2-010"],
           "support_cards": [], "lesson_start_enchant_ids": [], "main_item_enchant_ids": []}
CONTEST = {"v": 1, "season": "pvp_rate_config-55", "stage": 1, "mode": "#", "support": 0, "params": [1500, 1800, 1200],
           "stamina": 40, "idol": "i_card-kcna-3-019", "items": ["pitem_00-3-023-0", None, None, None],
           "main": [["p_card-01-act-1_002", 1, {}], None, None, None, None, None], "sub": [None] * 6}
PLAYS = [["play", 1], ["select", [0]], ["end"]]


@pytest.fixture()
def keys(tmp_path):
    path = tmp_path / "key"
    GC.new_key_file(path)
    return GC.load_keys(path)


def test_the_codes_come_back():
    assert dictionary.versions()[0] == 1
    preset = {"stages": {"sel1": {"goal": {"mode": "stamina", "margin": 50}}}}
    assert GC.encode("sp", preset, version=1) == "GkmscodeABomcTdkUS"
    assert GC.decode("GkmscodeABomcTdkUS")["doc"] == preset
    for kind, doc in (("sp", PRESET), ("cs", CONTEST), ("gu", {"d": LOADOUT}), ("gr", {"d": LOADOUT, "x": PLAYS}),
                      ("as", {"loadout": LOADOUT, "prefix": "p1 e", "objective": {}})):
        code = GC.encode(kind, doc)
        assert code.startswith("Gkmscode" + "ABCDEFG"[GC.KINDS.index(kind)]) and code.isascii()
        got = GC.decode(code)
        assert (got["kind"], got["doc"], got["version"], got["note"]) == (kind, GC.razor(kind, doc), 1, None)


def test_a_note_and_a_changed_character():
    code = GC.encode("cs", CONTEST, note="S55 第一阶段")
    assert ".S55 第一阶段." in code and GC.decode(code)["note"] == "S55 第一阶段"
    plain = GC.encode("sp", PRESET)
    for i in (len("Gkmscode") + 3, len(plain) - 1):
        bent = plain[:i] + ("B" if plain[i] == "A" else "A") + plain[i + 1:]
        with pytest.raises(GC.CodeError):
            GC.decode(bent)
    with pytest.raises(GC.CodeError):
        GC.read(plain, kinds=("gu",))


def test_seed_and_route_codes_need_their_key(keys, tmp_path):
    seed = GC.encode("gs", {"d": LOADOUT, "s": {"goal": {"mode": "stamina", "margin": 0}}, "x": PLAYS,
                            "e": {"rules": 1}}, keys=keys)
    route = GC.encode("gp", {"r": [["play", 0], ["end"]], "chk": 4242}, keys=keys)
    assert GC.decode(seed, keys=keys)["doc"]["x"] == PLAYS
    assert GC.decode(route, keys=keys)["doc"] == {"r": [["play", 0], ["end"]], "chk": 4242}
    other = tmp_path / "other"
    GC.new_key_file(other)
    with pytest.raises(GC.CodeError):
        GC.decode(seed, keys=GC.load_keys(other))


def test_old_codes_are_read():
    raw = json.dumps({"format": "gkms.split_preset.v1", "name": "x", "stages": PRESET["stages"]}).encode("utf-8")
    old = "GKSP1:" + base64.urlsafe_b64encode(zlib.compress(raw)).decode("ascii").rstrip("=")
    got = GC.read(old)
    assert (got["kind"], got["doc"], got["old"]) == ("sp", PRESET, True)
    assert GC.convert(old) == GC.encode("sp", PRESET)
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    body = c.compress(json.dumps({"n": "x", "d": LOADOUT, "x": PLAYS}).encode("utf-8")) + c.flush()
    gr = "GR1" + base64.urlsafe_b64encode(body).decode("ascii").rstrip("=")
    assert GC.read("https://example.org/#c=" + gr)["doc"] == {"d": LOADOUT, "x": PLAYS}
