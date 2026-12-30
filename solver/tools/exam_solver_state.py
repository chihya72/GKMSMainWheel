"""Restore an observed decision point into a detached MainWheel 1.2 session."""

from ctypes import c_float
from dataclasses import replace

from GakumasCLI.engine.card_data import greedy_select_policy, load_master_rows
from GakumasCLI.native import layout, native_session, portable
from GakumasCLI.scenario.exam_session import ExamLoading, ProduceState, SegmentConfig


def _int(row, key, default=0):
    value = row.get(key)
    return default if value is None else int(value)


def _setting(master, row, warnings):
    refine = "Refine" in row["mode"]
    key = row.get("settingId") or ("p_exam_setting-refine_global" if refine else None)
    if not key or (master.exam_setting.get("id") == key and not refine):
        return master
    # NativeSession caches compiled master tables by identity. Keep settings isolated.
    variants = vars(master).setdefault("_observer_settings", {})
    if key not in variants:
        table = load_master_rows(master.master_dir / "ExamSetting.jsonl")
        if key not in table:
            warnings.append(f"未知考试设置 {key}，暂用默认设置")
            return master
        setting = table[key]
        if refine:
            setting = {"examTurnEndRecoveryStamina": 0, **setting}
        variants[key] = replace(master, exam_setting=setting)
    return variants[key]


def _card_spec(master, number, card, warnings):
    cid = card["id"]
    if (cid, 0) not in master.cards:
        raise ValueError(f"主数据缺少技能卡 {cid}")
    custom = []
    for names, counts in (("produceCardCustomizeIdList", "customizeCountList"),
                          ("customizeOtherSideIdList", "customizeOtherSideCountList")):
        ids = card.get(names) or []
        levels = card.get(counts) or []
        if any(levels[len(ids):]):
            warnings.append(f"{cid} 部分定制缺少编号")
        for key, count in zip(ids, levels):
            if not count:
                continue
            if (key, int(count)) in master.customizes:
                custom.append({"id": key, "customize_count": int(count)})
            else:
                warnings.append(f"{cid} 未识别定制 {key} ×{count}")
    initial = card.get("isInitial")
    if initial is None and not custom:
        initial = card.get("isInitialRaw")
    return dict(number=number, produce_card_id=cid, current_upgrade_count=_int(card, "up"),
                customizes=custom, is_initial=bool(initial))


def _restore_piles(loading, row, zones, cards, strings, warnings):
    deck = loading.deck
    by_number = {card["number"]: card for card in deck.deck}
    for n, card in by_number.items():
        item = cards[n]
        sup = [x for x in item.get("supportUpgradeIdList") or () if x and x in strings]
        temp = _int(item, "tmpUpgradeCount")
        total = _int(item, "up")
        base = _int(item, "baseUpgradeCount", total - temp - len(sup))
        if base < 0 or base + temp + len(sup) != total:
            warnings.append(f"{item['id']} 强化来源不全，按当前等级计算")
            base, temp, sup = total, 0, []
        card.update(base_upgrade_count=base, temporary_upgrade_count=temp, support_upgrade_ids=sup,
                    is_end_turn_lost=bool(item.get("isEndTurnLost")))
        deck.refresh_card(card)
        # ExamCardData.AddGrowEffect appends the applied ID to AffectGrowEffectIdList.
        # It is separate from CustomizeGrowEffectIdList even when the IDs coincide.
        grows = []
        for gid in item.get("affectGrowEffectIdList") or item.get("growEffectIdList") or ():
            if gid in loading.master.grow_effects:
                grows.append(gid)
            else:
                warnings.append(f"未识别技能卡成长 {gid}")
        if grows:
            card["dynamic_grow_effect_ids"] = grows
        status = item.get("cardStatus") or {}
        if status.get("id") in loading.master.card_status_enchants:
            card["produceCardStatusEnchantId"] = status["id"]
            card["card_enchant_fired"] = max(0, _int(status, "spendCount"))
        elif status.get("id"):
            warnings.append(f"未还原卡牌持有效果 {status['id']}")
        if item.get("solverErrors"):
            warnings.append("部分卡牌属性读取失败")
    for name in layout.ZONES:
        setattr(deck, name, [by_number[n] for n in zones[name]])
    # The portable format only has five piles. Keep the extra slots addressable
    # until _native_zones moves them, before any game action or observation.
    deck.deck.extend(by_number[n] for n in zones["remove"] + zones["fused"])
    starts = row.get("currentTurnHandCardList")
    available = list(by_number.values())
    numbers = []
    for old in filter(None, starts or ()):
        match = next((c for c in available if c["produce_card_id"] == old.get("id")
                      and c["current_upgrade_count"] == _int(old, "upgradeCount")), None)
        if match:
            numbers.append(match["number"])
            available.remove(match)
    loading.state.turn_start_hand_numbers = numbers if starts and len(numbers) == len(starts) else zones["hand"]
    if loading.state.turn_play_count and (not starts or len(numbers) != len(starts)):
        warnings.append("回合初始手牌不完整，暂用当前手牌")
    return by_number


def _native_zones(view, zones, parents, cards, meta):
    g = view.g
    slots = {int(g.cards[i].number.n): i for i in range(g.n_cards)}
    view.deck.deck = view.deck.deck[:len(zones["deck"])]
    for index, name in ((5, "remove"), (6, "fused")):
        g.zone_n[index] = len(zones[name])
        for j, number in enumerate(zones[name]):
            slot = slots[number]
            g.zone[index][j] = slot
            if index == 6:
                g.cards[slot].fusion_top1 = slots[parents[number]] + 1
    for n, slot in slots.items():
        item = cards[n]
        if item.get("isMoveProduceExamEffectUseInTurn"):
            g.d_move_fired[slot // 64] |= 1 << (slot % 64)
        if _int(item, "plan4GroupType") in range(1, 5):
            g.cards[slot].p4_group = int(item["plan4GroupType"])
    if meta:
        g.st.meta_before_turns, g.st.meta_stage = meta


def _supports(master, row, strings, warnings):
    supports = []
    for entry in filter(None, row.get("supportCardList") or ()):
        sid = entry.get("supportCardId")
        pm = _int(entry, "produceCardUpgradePermil")
        search = master.searches.get(entry.get("cardSearchId"), {})
        position = (search.get("cardPositionType") or {}).get("number")
        if not sid or sid not in strings or not position:
            if pm:
                warnings.append(f"支援卡 {sid} 强化判定缺失，后续随机可能偏移")
            continue
        supports.append(dict(support_row_id=sid, permil=pm, parameter_type=_int(entry, "filterParameterType"),
                             card_search_position_type=int(position)))
    return supports


def _turns(row, lesson, warnings):
    turn = _int(row, "turn", _int(row, "currentTurn"))
    extra = _int(row, "extraTurn")
    limit = _int(row, "limitTurn")
    if not limit:
        limit = turn + max(1, _int(row, "remainTurn")) - 1 - extra
        warnings.append("总回合数按剩余回合推算")
    if turn < 1 or limit < 1 or turn > limit + extra:
        raise ValueError("快照不在有效出牌回合内")
    colours = [int(x or 0) for x in row.get("turnTargetStatusParameterTypeList") or ()]
    current = _int(row, "currentParameterType")
    if current not in (1, 2, 3):
        current = colours[min(turn, len(colours)) - 1] if colours else None
    if current not in (1, 2, 3):
        current = 1
        warnings.append("当前属性未知，暂用 Vo")
    if not lesson and len(colours) < limit:
        warnings.append("缺少部分回合属性，沿用最后已知属性")
    if any(x not in (1, 2, 3) for x in colours):
        warnings.append("无效回合属性按当前属性补齐")
        colours = [x if x in (1, 2, 3) else current for x in colours]
    if not colours:
        colours = [current]
    if turn <= len(colours):
        colours[turn - 1] = current
    return turn, limit, extra, current, colours


def _counters(st, row):
    for source, target in (
        ("judgeParameter", "score"), ("judgeParameterVocal", "score_vocal"),
        ("judgeParameterDance", "score_dance"), ("judgeParameterVisual", "score_visual"),
        ("block", "block"), ("currentTurnTotalBlock", "addition_block"),
        ("totalConsumeStamina", "consumed_stamina"), ("currentTurnTotalConsumeStamina", "turn_consumed_stamina"),
        ("currentTurnTotalAddParameter", "current_turn_total_add_parameter"),
        ("turnCardPlayCount", "turn_play_count"), ("examCardPlayCount", "play_count"),
        ("blockConsumptionSumCount", "block_consumption_sum"), ("fullPowerPointGetSumCount", "full_power_point_sum"),
        ("reviewConsumptionSumCount", "review_consumption_sum"), ("stanceChangeCount", "stance_change_count"),
        ("stanceConcentrationChangeCount", "concentration_change_count"),
        ("stancePreservationChangeCount", "preservation_change_count"),
        ("stanceFullPowerChangeCount", "full_power_change_count"), ("idolStatusStep", "idol_status_step_count"),
    ):
        setattr(st, target, _int(row, source))
    st.direct_stance_change_count = st.stance_change_count
    st.idol_status_type = layout._CODE_TO_STATUS.get(_int(row, "idolStatusType"))
    st.turn_playable_base = int(not row.get("isTurnCardPlayEnd"))
    st.playable_add_stock = max(0, _int(row, "playableValueAddCount"))
    st.playable = st.turn_playable_base + st.playable_add_stock
    st.turn_playable_start = st.playable + st.turn_play_count
    st.turn_playable_adds = max(0, st.turn_playable_start - 1)
    st.playable_add_passing = bool(st.playable_add_stock and not st.turn_play_count)


def _items(master, row, warnings):
    # Existing TriggerEffect instances, including exhausted item effects, take precedence.
    found = {}
    for item in filter(None, row.get("itemList") or ()):
        iid = item.get("id")
        if iid not in master.items:
            warnings.append(f"主数据缺少 P 道具 {iid}")
            continue
        for key in master.items[iid].get("produceItemEffectIds") or ():
            effect = master.item_effects.get(key, {})
            eid = effect.get("produceExamStatusEnchantId")
            if eid in master.enchants:
                found[eid] = (item, effect)
    return found


def _trigger(loading, status, items, instances, warnings):
    st, master = loading.state, loading.master
    eid = status.get("statusEnchantId")
    enchant = master.enchants.get(eid, {})
    trigger = master.triggers.get(status.get("triggerId") or enchant.get("produceExamTriggerId"))
    effects = status.get("effectIdList") or enchant.get("produceExamEffectIds") or []
    # Timer executors construct a transient trigger in the client. Its ID can
    # be empty even though the effect IDs and next activation are fully known.
    phases = status.get("triggerPhaseTypes") or []
    values = status.get("triggerPhaseValues") or []
    if phases in ([21], [42]):
        if status.get("isCountLimited") and status.get("count") == 0:
            return
        if not values or not effects or any(e not in master.effects for e in effects):
            warnings.append("延迟触发信息缺失，后续抽牌或得分可能偏离")
            return
        start = phases == [21]
        due = st.turn + int(values[0]) - _int(status, "turnCount")
        if due < st.turn + int(start):
            return
        queue = st.effect_timer_queue if start else st.end_turn_timer_queue
        indirect = any(status.get(key) for key in ("isFromEnchantEffect", "triggerItemId", "triggerGimmickId"))
        queue.setdefault(due, []).extend(("~" if indirect else "") + e for e in effects)
        return
    if not trigger or not effects or any(e not in master.effects for e in effects):
        warnings.append(f"未还原触发效果 {eid or status.get('triggerId')}")
        return
    item, effect = items.get(eid, ({}, {}))
    limit = _int(effect, "effectCount", _int(item, "fireLimit", -1)) or -1
    spent = max(0, _int(item, "fireCount"))
    if status.get("isCountLimited") and "count" in status:
        remaining = max(0, _int(status, "count"))
        spent = max(0, limit - remaining) if limit > 0 else 0
        limit = spent + remaining
    per_turn = _int(status, "limitCountInTurn", _int(effect, "effectCountPerTurn", -1)) or -1
    fired = max(0, per_turn - _int(status, "limitCountInTurnRemain", per_turn))
    if eid in items:
        st.trigger_effect_spent_totals[eid] = spent
    phases = {p["number"] for p in trigger.get("phaseTypes") or ()}
    count = st.turn_play_count if 25 in phases else st.play_count if 23 in phases else 0
    counters = status.get("phaseCounts") or {}
    phase = next((p for p in (23, 25, 59) if p in phases and str(p) in counters), None)
    if phase is not None:
        count = int(counters[str(phase)])
    elif isinstance(status.get("phaseCount"), int):
        count = status["phaseCount"]
    elif not counters and phases.intersection((23, 25, 44, 52, 53, 59)):
        warnings.append("部分触发间隔按已出牌次数估算")
    origin = "drink" if status.get("triggerDrinkId") else None
    if eid and "hif_memory" in eid:
        origin = "memory"
    record = dict(enchant_id=eid if eid in master.enchants else None, trigger=trigger, effect_ids=effects,
                  origin=origin,
                  installed_play_count=_int(status, "installedPlayCount"), limit_count=limit,
                  limit_count_in_turn=per_turn, spent_total=spent, spent_in_turn=fired, phase_count=count,
                  remaining_turns=_int(status, "turn") if status.get("isTurnLimited") else None,
                  passing_turn_start=bool(status.get("isPassingTurnStart", True)),
                  skip_play_count_once=False, skip_card_played_once=False)
    for phase in (44, 52, 53):
        if str(phase) in counters:
            record[f"interval{phase}_count"] = int(counters[str(phase)])
    if "22" in counters:
        record["interval22_origin"] = max(0, st.turn - int(counters["22"]))
    owner = status.get("triggerCardId")
    number = _int(status, "triggerCardNumber")
    if number in instances:
        record["owner_card"] = instances[number]
    elif owner:
        matches = [c for c in instances.values() if c["produce_card_id"] == owner]
        if len(matches) == 1:
            record["owner_card"] = matches[0]
        elif len(matches) > 1:
            warnings.append("同名技能卡触发来源无法唯一确定")
    if eid in master.enchants:
        st.active_enchants.append(eid)
    st.trigger_effect_states.append(record)


_VALUES = {
    "LessonBuff": "lesson_buff", "Review": "review", "Aggressive": "aggressive",
    "FullPowerPoint": "full_power_point", "AntiDebuff": "anti_debuff",
    "Enthusiastic": "enthusiastic_buff", "BlockAddDownFix": "block_add_down_fix",
    "StaminaConsumptionDownFix": "stamina_consumption_down_fix",
    "StaminaRecoverAdd": "stamina_recover_add",
}
_FLAGS = {
    "StaminaConsumptionDown": "stamina_consumption_down", "StaminaConsumptionAdd": "stamina_consumption_add",
    "StaminaConsumptionDownAdd": "stamina_consumption_down_add", "StaminaConsumptionAddDown": "stamina_consumption_add_down",
    "StaminaRecoverRestriction": "stamina_recover_restriction", "BuffConsumptionAdd": "buff_consumption_add",
    "BlockRestriction": "block_restriction", "BlockAddDown": "block_add_down",
    "BlockAddDownRestriction": "block_add_down_restriction", "Slump": "slump", "ParameterDebuff": "gimmick_parameter_debuff",
}
_LAYERS = {
    "LessonBuffMultiple": "lesson_buff_multiple", "ReviewMultiple": "review_multiple",
    "LessonParameterMultiple": "lesson_parameter_multiple", "LessonParameterMultipleDown": "lesson_parameter_multiple_down",
    "FullPowerLessonMultipleAdditive": "full_power_lesson_multiple_additive",
    "ConcentrationLessonMultipleAdditive": "concentration_lesson_multiple_additive",
}
_GAINS = {"LessonBuff": "lesson_buff", "ParameterBuff": "parameter_buff", "Review": "review", "Aggressive": "aggressive"}


def _statuses(loading, row, items, instances, warnings):
    st = loading.state
    meta = None
    statuses = list(row.get("statusList") or ())
    if row.get("statusList") is None:
        warnings.append("缺少当前状态列表，仅依据道具表估算触发效果")
        statuses.extend({"class": "TriggerEffectStatusEffect", "statusEnchantId": k} for k in items)
    for status in filter(None, statuses):
        kind = status.get("class", "").rsplit(".", 1)[-1].removesuffix("StatusEffect")
        if status.get("solverErrors"):
            warnings.append("部分效果属性读取失败")
        turns = _int(status, "turn")
        passing = bool(status.get("isPassingTurnStart", True))
        fresh = 0 if passing else st.turn
        limited = status.get("isTurnLimited", turns > 0)
        expiry = st.turn + turns - int(passing) if limited else 2**31 - 1
        val = _int(status, "value", _int(status, "count", _int(status, "iconValue")))
        source = loading.master.effects.get(status.get("fromExamEffectId"), {})
        search = status.get("searchId") or source.get("produceCardSearchId")
        if kind == "TriggerEffect":
            _trigger(loading, status, items, instances, warnings)
        elif kind == "TriggerMission":
            tid = status.get("triggerId")
            if tid in loading.master.triggers and len(getattr(st, "tops_missions", [])) < 3:
                st.tops_missions = getattr(st, "tops_missions", []) + [[tid, _int(status, "achieveCount")]]
            else:
                warnings.append("TOPS 任务触发条件不完整")
        elif kind in _VALUES:
            name = _VALUES[kind]
            setattr(st, name, getattr(st, name) + val)
            if hasattr(st, name + "_until_turn"):
                setattr(st, name + "_until_turn", expiry)
            if kind == "Enthusiastic" and turns > 1:
                st.enthusiastic_kept.append([turns - 1, val])
        elif kind == "EnthusiasticAdditive":
            st.enthusiastic_additive_layers.append(dict(value=val, until_turn=expiry if limited else None, fresh=fresh))
        elif kind == "EnthusiasticMultiple":
            st.enthusiastic_multiple_permil += val
            st._timed_gain_layers.setdefault("enthusiastic_multiple_permil", []).append(
                dict(value=val, expire=expiry if limited else None, fresh=fresh))
        elif kind in _FLAGS:
            name = _FLAGS[kind]
            setattr(st, name, True)
            if hasattr(st, name + "_until_turn"):
                setattr(st, name + "_until_turn", expiry)
            if hasattr(st, name + "_active_from_turn"):
                setattr(st, name + "_active_from_turn", st.turn)
        elif kind == "ParameterBuff":
            st.parameter_buff_remaining = max(0, turns)
            st.parameter_buff_until_turn = expiry
            st.parameter_buff_passing_turn_start = passing
        elif kind == "ParameterBuffMultiplePerTurn":
            st.parameter_buff_multiple_per_turn = True
            st.parameter_buff_multiple_until_turn = expiry
            st.parameter_buff_multiple_fresh_turn = fresh or None
        elif kind == "PlayableValueAdd":
            if row.get("playableValueAddCount") is None:
                st.playable_add_stock = max(0, val)
                st.playable = st.turn_playable_base + st.playable_add_stock
                st.turn_playable_start = st.playable + st.turn_play_count
                st.turn_playable_adds = max(0, st.turn_playable_start - 1)
            st.playable_add_passing = passing
        elif kind == "StanceLock":
            st.stance_lock_turns, st.stance_lock_passing_turn_start = turns, passing
        elif kind == "GetCardUpgrade":
            loading.deck.get_card_upgrade_count = val
        elif kind == "HandHold":
            loading.deck.is_hand_hold = True
        elif kind == "SearchPlayCardLimit" and search in loading.master.searches:
            st.play_card_limits.append([search, expiry if limited else -1])
        elif kind == "SearchPlayCardStaminaConsumptionChange" and search in loading.master.searches:
            st.play_card_cost_changes.append(dict(search=search, remaining=_int(status, "count"),
                                                 value=_int(status, "value", _int(source, "effectValue1"))))
        elif kind == "PlayCountBuff" and search in loading.master.searches:
            repeat = _int(status, "playCount", _int(source, "effectValue1"))
            if repeat > 0:
                st.effect_play_count_buffs.append(dict(search_id=search, repeat_count=repeat,
                                                       remaining_uses=_int(status, "count", 1),
                                                       until_turn=expiry if limited else -1))
            else:
                warnings.append("未能确定技能卡重复次数")
        elif kind == "StaminaReduceChange":
            st.stamina_reduce_change = not status.get("isDisable")
            st.stamina_reduce_change_threshold = val
        elif kind == "LessonParameterMultipleDependReviewOrAggressive":
            st.lesson_parameter_multiple_depend_review_or_aggressive = True
            st.lesson_parameter_multiple_depend_until_turn = expiry
        elif kind == "ReviewTurnEndReduceLock":
            st.review_turn_end_reduce_lock_turn = turns
        elif kind == "FullPowerPointAdditive":
            st.full_power_point_additive_permil += val
            st.full_power_point_additive_layers.append(dict(turns=turns if limited else -1, permil=val, passing=passing))
        elif kind in _LAYERS:
            name = _LAYERS[kind]
            # The client and the native engine round these per-thousand
            # modifiers to single precision at each layer.
            amount = c_float(val / 1000.0).value
            layer = [amount, expiry, fresh or None]
            if kind == "LessonParameterMultiple":
                st._lpm_status_seq = getattr(st, "_lpm_status_seq", 0) + 1
                layer.extend([st._lpm_status_seq, val])
                st.lesson_parameter_multiple_until_turn = max(st.lesson_parameter_multiple_until_turn or 0, expiry)
            getattr(st, name + "_layers").append(layer)
            setattr(st, name, c_float(getattr(st, name) + amount).value)
        elif kind in ("StartTurnCardDrawDown", "LessonDebuff", "StaminaConsumptionAddFix", "ReviewCountAdd"):
            name = {"StartTurnCardDrawDown": "card_draw_down", "LessonDebuff": "lesson_debuff",
                    "StaminaConsumptionAddFix": "stamina_consumption_add_fix", "ReviewCountAdd": "review_count_add"}[kind]
            if name != "card_draw_down":
                setattr(st, name, getattr(st, name) + val)
            if name == "review_count_add":
                st.review_count_add_until_turn = max(st.review_count_add_until_turn or 0, expiry)
                st.review_count_add_layers.append([val, expiry, fresh])
            else:
                getattr(st, name + "_layers").append([val, expiry if limited else -1])
        elif kind == "ReviewAdditiveFix":
            st.review_additive_fix += val
            if limited:
                warnings.append("引擎未支持好印象固定加成的限时失效")
        elif kind.removesuffix("Fix").removesuffix("Additive") in _GAINS and "Additive" in kind:
            prefix = _GAINS[kind.split("Additive")[0]]
            fix = kind.endswith("Fix")
            name = prefix + ("_additive_fix" if fix else "_additive_multiple")
            amount = val if fix else val / 1000.0
            setattr(st, name, getattr(st, name) + amount)
            st._timed_gain_layers.setdefault(name, []).append(
                dict(value=amount, expire=expiry if limited else None, fresh=fresh))
        elif kind == "Metamorphose":
            ratio = _int(loading.master.exam_setting, "examMetamorphoseBeforeTurnPermil")
            before = _int(status, "beforeTurnCount", ((st.limit_turn + st.extra_turns) * ratio + 500) // 1000)
            meta = before, 2 if status.get("isAfter", st.turn > before) else 1
        elif kind == "Panic":
            st.panic_until_turn = expiry
            warnings.append("未还原混乱造成的单卡体力修正")
        else:
            warnings.append(f"未还原状态 {kind or status.get('type')}")
    st.review_turn_start = st.review
    return meta


def restore(master, row):
    """Return (native session, fidelity warnings) for a stable in-game snapshot."""
    warnings = []
    master = _setting(master, row, warnings)
    mode = row["mode"]
    lesson = "Lesson" in mode
    turn, limit, extra, current, colours = _turns(row, lesson, warnings)
    cards = {int(key): value for key, value in row["cards"].items()}
    zones = {z: [int(n) for n in row.get(z) or ()] for z in (*layout.ZONES, "remove")}
    parents = {}
    for n in zones["hand"]:
        children = [int(c) for c in cards[n].get("fusionChildren") or () if int(c) != n]
        if _int(cards[n], "fusion", 1) > len(children) + 1:
            warnings.append("融合子卡信息不完整")
        parents.update(dict.fromkeys(children, n))
    zones["fused"] = list(parents)
    numbers = [n for zone in zones.values() for n in zone]
    if len(numbers) != len(set(numbers)) or any(n not in cards for n in numbers):
        raise ValueError("快照牌区有重复或缺失的实例号")
    if not numbers or len(numbers) > layout.MAX_CARDS or len(zones["hand"]) > layout.MAX_SMALL:
        raise ValueError("牌组大小超出引擎支持范围")
    specs = [_card_spec(master, n, cards[n], warnings) for n in numbers]
    strings = set(native_session._lib().strings)
    items = _items(master, row, warnings)
    slots = [i for i, d in enumerate(row.get("drinkList") or ()) if d]
    drinks = [row["drinkList"][i].get("id") for i in slots]
    if len(slots) != len(row.get("drinkList") or ()):
        warnings.append("已略过空饮料槽，请按饮料名称核对")
    if any(d not in master.drinks for d in drinks):
        raise ValueError("饮料编号不在主数据内，无法安全对应饮料槽位")
    seed = _int(row, "seed") & 0xffffffff
    rng = row.get("random", row.get("randomState"))
    if rng is None:
        warnings.append("缺少当前随机状态，涉及随机或洗牌的推演仅供参考")
        rng = seed
    if any(row.get(k) is None for k in ("stamina", "judgeParameter", "statusList")):
        warnings.append("快照基础状态不完整，评分仅供参考")
    stamina = _int(row, "stamina", _int(row, "maxStamina"))
    maximum = _int(row, "maxStamina", stamina)
    plan = _int(row, "planType") or next((x for n in numbers
        if (x := master.cards[(cards[n]["id"], 0)].get("planType", {}).get("number", 0)) > 1), 1)
    produce = ProduceState(stamina, maximum, specs, list(items), plan_type=plan,
                           item_enchant_limits=master.item_enchant_limits([x[0]["id"] for x in items.values()]))
    cap = _int(row, "limitBorder") if row.get("hasLimit", lesson) else 0
    permils = None
    if not lesson:
        permils = {i: _int(row, key + "BonusPermil") for i, key in enumerate(("vocal", "dance", "visual"), 1)}
        if not all(permils.values()):
            warnings.append("部分审查倍率缺失，暂按 1 倍估算")
            permils = {i: v or 1000 for i, v in permils.items()}
    gimmick = row.get("gimmickGroupId") or row.get("produceExamGimmickEffectGroupId")
    if gimmick not in master.gimmicks:
        gimmick = next((g.get("id") for g in row.get("gimmickList") or ()
                        if g and g.get("id") in master.gimmicks), gimmick)
    if (gimmick and gimmick not in master.gimmicks) or (not gimmick and row.get("gimmickList")):
        warnings.append("未能匹配考试机关，后续回合可能偏离")
    elif not gimmick and row.get("gimmickList") is None:
        warnings.append("快照未提供后续考试机关")
    config = SegmentConfig(f"{mode}-{row.get('game', 0)}", mode, limit, cap if cap > 0 else None,
                           current if lesson and len(colours) == 1 else None, seed,
                           gimmick_group_id=gimmick, audition_permils=permils,
                           eligible_supports=_supports(master, row, strings, warnings),
                           upgrade_tiers=set(master.cards), drink_ids=drinks)
    if len(colours) > layout.MAX_TURN_TYPES:
        config.turn_parameter_types = dict(enumerate(colours, 1))
    loading = ExamLoading(master, produce, config)
    st, deck = loading.state, loading.deck
    loading.turn = st.turn = deck.current_turn = turn
    st.extra_turns = extra
    st._exam_start_dispatched = deck.initialized = True
    st.current_parameter_type = deck.current_parameter_type = current
    deck.turn_parameter_types = colours[:layout.MAX_TURN_TYPES]
    deck.hold_limit = _int(master.exam_setting, "holdLimit", deck.hold_limit)
    deck.turn_used_support_ids = set(row.get("turnUseSupportCardIdList") or ()) & strings
    deck.rng.state = int(rng) & 0xffffffff
    deck.select_policy = greedy_select_policy(master.cards)
    deck.select_choices = []
    _counters(st, row)
    instances = _restore_piles(loading, row, zones, cards, strings, warnings)
    meta = _statuses(loading, row, items, instances, warnings)
    # Import the observed state without running the opening shuffle/turn-start effects.
    refs = portable.session_refmap(loading, native_session.master_refmap(master))
    session = native_session.NativeExamSession.from_portable(loading, portable.encode_session(loading, refs))
    session.edit(_native_zones, zones, parents, cards, meta)
    session.observer_drink_slots = slots
    if st.unresolved_effects:
        warnings.append("牌组含引擎未支持的移动效果")
    return session, list(dict.fromkeys(warnings))
