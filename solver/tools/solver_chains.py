"""Typed attachment paths from MasterTrans orig. Search filters and replacement
targets describe a condition, not an instruction to play every referenced card.
"""
from collections import Counter, defaultdict
from html import escape
from types import SimpleNamespace


TITLES = {
    "generation": "卡牌生成与复制", "pool_force": "随机池生成并自动出牌",
    "encore": "再演附魔", "repeat": "检索牌效果次数增益", "interval": "间隔触发器",
    "timer": "延迟效果", "turn_timer": "指定回合触发器", "force": "自动出牌",
    "item_interval": "道具 fireInterval", "card_count": "卡牌附魔 triggerCount 大于 1",
    "once": "带 isOncePlayEffect 标记的卡牌等级",
    "growth": "全部卡牌成长附魔（含不限次数）", "customization": "卡牌定制等级",
    "custom_item": "自定义道具与附魔", "park_reward": "TOPS 突破奖励定制",
    "support": "支援卡归属与技能等级", "gimmick_search": "机关检索条件",
    "chain": "后续效果（含延迟效果）",
}
TYPES = {
    "ExamCardCreateId": "generation", "ExamCardCreateSearch": "generation", "ExamCardDuplicate": "generation",
    "ExamStatusEnchantEncore": "encore", "ExamCardSearchEffectPlayCountBuff": "repeat",
    "ExamEffectTimer": "timer", "ExamEffectTimerEndTurn": "timer",
    "ExamForcePlayCardSearch": "force", "ExamForcePlayCardSearchWithCost": "force",
}
ROOTS = {"cards": "卡牌", "items": "道具", "drinks": "饮料", "customItems": "自定义道具",
         "gimmicks": "机关", "skills": "培养技能", "parks": "突破奖励", "supports": "支援卡"}
LEVEL = {"cards": "upgradeCount", "custs": "customizeCount", "gimmicks": "priority", "skills": "level"}
PHASE_TABLES = ("effects", "triggers", "searches", "enchants", "card_enchants", "cards", "grows", "custs",
                "drinks", "drinkEf", "items", "itemEf", "produce", "gimmicks", "prodTr", "customItems",
                "skills", "parks", "refine")
LINKS = {
    "produceExamEffectId": "effects", "produceExamEffectIds": "effects",
    "chainProduceExamEffectId": "effects", "chainProduceExamEffectIds": "effects",
    "playProduceExamEffectId": "effects", "moveProduceExamEffectIds": "effects",
    "produceExamTriggerId": "triggers", "playProduceExamTriggerId": "triggers",
    "playEffectProduceExamTriggerId": "triggers", "moveProduceExamTriggerIds": "triggers",
    "produceExamStatusEnchantId": "enchants", "produceCardStatusEnchantId": "card_enchants",
    "produceCardGrowEffectIds": "grows", "produceCardCustomizeIds": "custs",
    "produceItemEffectIds": "itemEf", "produceDrinkEffectIds": "drinkEf",
    "produceEffectId": "produce", "produceEffectIds": "produce",
    "produceTriggerId": "prodTr", "produceTriggerIds": "prodTr",
    "produceCardSearchId": "searches", "fieldStatusProduceCardSearchIds": "searches",
    "fieldStatusProduceCardSearchId": "searches", "upgradeProduceCardSearchId": "searches",
    "pickCountReferenceProduceCardSearchId": "searches", "produceCardSearchId2": "searches",
    "pickCountReferenceProduceCardSearchId2": "searches",
    **{f"produceEffectId{i}": "produce" for i in range(1, 4)},
    **{f"produceTriggerId{i}": "prodTr" for i in range(1, 4)},
}
PARAMS = (
    "effectType", "produceEffectType", "effectValue1", "effectValue2", "effectTurn", "effectCount",
    "effectCountPerTurn", "phaseTypes", "phaseType", "phaseValues", "fieldStatusTypes", "fieldStatusValues",
    "fieldStatusCheckTypes", "fieldStatusProduceCardSearchIds", "effectTypes", "lessonType",
    "produceCardSearchId", "pickRangeType", "pickCountMin", "pickCountMax", "moveEffectTriggerType",
    "triggerCount", "fireLimit", "fireInterval", "produceEffectTriggerCount", "produceEffectTriggerInterval",
    "examEffectCount", "examEffectTurn", "startTurn", "fieldStatusType", "fieldStatusValue",
    "fieldStatusCheckType", "targetPlayEffectProduceExamTriggerIds", "targetPlayProduceExamEffectIds",
    "isUpgraded", "isChallenge", "isHighScoreRush", "isResearch", "isEasy", "isRefine", "libraryHidden",
    "activationCount", "activationRatePermil1", "activationRatePermil2", "activationRatePermil3",
    "effectValueMin", "effectValueMax", "targetProduceCardId", "targetUpgradeCount",
    "movePositionType", "pickCountType", "pickCountReferenceProduceCardSearchId",
    "isSelf", "cardPositionType", "produceCardIds", "upgradeCounts", "cardCategories",
    "cardRarities", "orderType", "limitCount", "produceCardRandomPoolId", "produceCardPoolId",
    "cardStatusType", "cardSearchTag", "lowerSearchCount", "upperSearchCount",
    "fieldStatusProduceCardSearchId", "originSupportCardId", "produceCardUpgradePermil",
    "produceCardUpgradeLessonParameterType", "upgradeProduceCardSearchId",
    "value", "costType", "playMovePositionType", "overwriteProduceCardGrowEffectType",
    "maxCustomizeCount", "customizeCount", "producePoint", "produceRewards",
    "isBase", "isTerminal", "planType", "produceCardSearchId2", "pickRangeType2",
    "pickCountType2", "pickCountMin2", "pickCountMax2", "pickCountReferenceProduceCardSearchId2",
)


def categories(table, row, pools=()):
    if table == "effects":
        if row.get("chainProduceExamEffectId") or any(row.get("chainProduceExamEffectIds", ())):
            yield "chain"
        category = TYPES.get(row.get("effectType", "").removeprefix("ProduceExamEffectType_"))
        if category:
            yield category
            if category == "force" and row.get("produceCardSearchId") in pools:
                yield "pool_force"
    if table == "triggers":
        phases = row.get("phaseTypes", [])
        if any("Interval" in p for p in phases):
            yield "interval"
        if "ProduceExamPhaseType_ExamTurnTimer" in phases:
            yield "turn_timer"
    if table == "items" and row.get("fireInterval", 0) > 0:
        yield "item_interval"
    if table == "card_enchants":
        yield "growth"
        if row.get("triggerCount", 0) > 1:
            yield "card_count"
    if table == "custs":
        yield "customization"
    if table == "customItems":
        yield "custom_item"
    if table == "supports":
        yield "support"
    if table == "gimmicks" and row.get("fieldStatusProduceCardSearchId"):
        yield "gimmick_search"
    if table == "cards" and any(e.get("isOncePlayEffect") for e in row.get("playEffects", [])):
        yield "once"


def links(row):
    for field, target in LINKS.items():
        value = row.get(field)
        if isinstance(value, list):
            for i, ref in enumerate(value):
                if ref:
                    yield f"{field}[{i}]", target, ref
        elif value:
            yield field, target, value
    for i, play in enumerate(row.get("playEffects", [])):
        for field, target, ref in links(play):
            yield f"playEffects[{i}].{field}", target, ref
    # Older records expose two views of the very same item slots.
    for i, skill in enumerate(row.get("skills", [])):
        ref = skill.get("produceItemEffectId")
        if ref and ref not in row.get("produceItemEffectIds", []):
            yield f"skills[{i}].produceItemEffectId", "itemEf", ref


def evidence(result):
    states = defaultdict(set)
    for run in result.get("runs", []):
        for table, rec in run.items():
            errors = {e[0] for e in rec["errors"]}
            blocked, hits, misses = (set(rec.get(field, [])) for field in ("blocked", "hits", "misses"))
            for i, rid in enumerate(rec["ids"]):
                if table == "gimmicks" and "priorities" in rec:
                    rid += "/" + str(rec["priorities"][i])
                state = ("执行异常" if i in errors else "无法执行" if i in blocked else "条件命中" if i in hits
                         else "条件未命中" if i in misses else "已调用")
                states[table, rid].add(state)
    for test in result.get("tests", []):
        if test.get("table") and test.get("id"):
            key = test["table"], test["id"]
            if not test["ok"]:
                states[key].add("专项失败")
            elif "actual" in test and "expected" in test and test["actual"] == test["expected"]:
                states[key].add("有专项断言")
    return states


def _attachments(tables, refine, abilities=(), support_levels=None, item_relations=()):
    """Preserve per-level/per-priority paths. Do not infer card execution from a
    search, card creation, translation, or a target of an effect replacement.
    """
    index, parents = defaultdict(list), defaultdict(list)
    entries, graph = {}, defaultdict(list)
    for table, rows in tables.items():
        for row in rows:
            rid = row["id"]
            variant = rid + "/" + str(row[LEVEL[table]]) if table in LEVEL and LEVEL[table] in row else rid
            node = table, variant
            entries[node] = row
            index[table, rid].append(node)

    missing = []

    def attach(node, field, target, ref, level=None):
        # A grant specifies one level. Ordinary card and refine menus offer
        # multiple possible levels, without implying any one is installed.
        children = index.get((target, ref), ())
        if level is not None:
            children = [child for child in children if entries[child].get(LEVEL[target]) == level]
        if not children:
            missing.append(dict(owner=":".join(node), field=field, table=target,
                                id=ref if level is None else f"{ref}/{level}"))
        for child in children:
            graph[node].append((field, child))
            parents[child].append((field, node))

    reward_sources = set()
    for node, row in entries.items():
        for field, target, ref in links(row):
            attach(node, field, target, ref)
        if node[0] == "produce":
            for i, reward in enumerate(row.get("produceRewards", ())):
                if reward.get("resourceType") != "ProduceResourceType_CardCustomize":
                    continue
                reward_sources.add(node)
                attach(node, f"produceRewards[{i}].resourceId", "custs", reward["resourceId"],
                       reward.get("resourceLevel", 0))
        if node[0] in ("cards", "items") and (support := row.get("originSupportCardId")):
            # Ownership is provenance, never an instruction to play this card.
            owner = "supports", support
            if owner in entries:
                graph[owner].append(("originSupportCardId", node))
            else:
                missing.append(dict(owner=":".join(node), field="originSupportCardId", table="supports", id=support))
    for rule in refine:
        cards = index.get(("cards", rule["produceCardId"]), ())
        if not cards:
            missing.append(dict(owner=rule["id"], field="produceCardId", table="cards", id=rule["produceCardId"]))
        for card in cards:
            for i, ref in enumerate(rule["produceCardCustomizeIds"]):
                attach(card, f"RefineProduceCardCustomizeGroup.{rule['id']}.produceCardCustomizeIds[{i}]", "custs", ref)
    by_skill = defaultdict(list)
    for row in abilities:
        by_skill[row["skillId"], row["level"]].append(row["id"])
    for source, rows in (support_levels or {}).items():
        for i, row in enumerate(rows):
            owner = "supports", row["supportCardId"]
            if owner not in entries:
                missing.append(dict(owner=f"{source}[{i}]", field="supportCardId", table="supports", id=owner[1]))
                continue
            field = f"{source}[{i}].produceSkillId (supportCardLevel={row['supportCardLevel']}, order={row['order']})"
            attach(owner, field, "skills", row["produceSkillId"], row["produceSkillLevel"])
    item_parents = defaultdict(list)
    for row in item_relations:
        # Parents are prior versions, not concurrent effects of the child.
        child, parent = row["childProduceCustomizeItemId"], row["parentProduceCustomizeItemId"]
        item_parents[child].append(parent)
        for field, rid in row.items():
            if field in ("childProduceCustomizeItemId", "parentProduceCustomizeItemId") and ("customItems", rid) not in entries:
                missing.append(dict(owner="ProduceCustomizeItemRelationship", field=field, table="customItems", id=rid))

    def paths(node, seen=()):
        if node in seen:
            return
        if node[0] in ROOTS or not parents[node]:
            yield [(node, "")]
            return
        for field, parent in parents[node]:
            for prefix in paths(parent, (*seen, node)):
                yield [*prefix, (node, field)]

    return SimpleNamespace(index=index, entries=entries, graph=graph, paths=paths, parents=parents,
                           rewards=reward_sources, by_skill=by_skill, item_parents=item_parents, missing=missing)


def _selection_path(mounts, path):
    """Follow the firing edge. Playing a card that installs an enchant does
    not make the enchant's later selection part of the original play.
    """
    def lookup(table, rid):
        return mounts.entries.get((table, rid), {})

    steps = []
    phase = {"cards": "Play", "drinks": "Drink", "gimmicks": "Gimmick"}.get(path[0][0][0], "Other")
    trigger = enchant = ""
    for i, (node, _) in enumerate(path):
        table = node[0]
        row = mounts.entries[node]
        field = path[i + 1][1] if i + 1 < len(path) else ""
        step = dict(table=table, id=row["id"], level=row.get(LEVEL.get(table), 0), field=field)
        # Preserve conditions for history comparison without localized text
        # or the positions of unrelated rows in the YAML file.
        step["params"] = {k: row[k] for k in PARAMS if k in row and row[k] not in ("", [])
                          and not str(row[k]).endswith("_Unknown")}
        # Include the commands *following* a manual pick in comparison.
        # They can become queue[0] while the previous dialog is still open.
        # Do not fold a later enchant into the card which installed it.
        if field.startswith(("playEffects[", "produceDrinkEffectIds[", "produceExamEffectIds[",
                             "moveProduceExamEffectIds[")):
            key, offset = field.split("[", 1)
            index = int(offset.split("]", 1)[0])
            remaining = row[key][index + 1:]
            next_commands = []
            for other in remaining:
                if key == "playEffects":
                    rid = other.get("produceExamEffectId", "")
                elif key == "produceDrinkEffectIds":
                    rid = lookup("drinkEf", other).get("produceExamEffectId", "")
                else:
                    rid = other
                if not rid:
                    continue
                definition = lookup("effects", rid)
                if any(definition.get(k) == "ProducePickRangeType_Select"
                       for k in ("pickRangeType", "pickRangeType2")):
                    break
                command = dict(id=rid, type=definition.get("effectType", ""),
                               move=definition.get("movePositionType", ""))
                if key == "playEffects":
                    command.update(trigger=other.get("produceExamTriggerId", ""),
                                   once=other.get("isOncePlayEffect", False))
                next_commands.append(command)
            if next_commands:
                step["followingCommands"] = next_commands
        if field.startswith("playEffects["):
            link = row["playEffects"][int(field.split("[", 1)[1].split("]", 1)[0])]
            step["once"] = link.get("isOncePlayEffect", False)
            trigger = link.get("produceExamTriggerId", "")
        elif field.startswith("moveProduceExamEffectIds["):
            at = int(field.split("[", 1)[1].split("]", 1)[0])
            conditions = row.get("moveProduceExamTriggerIds", ())
            trigger = conditions[at] if at < len(conditions) else ""
            phase = "Move" + row.get("moveEffectTriggerType", "Unknown").removeprefix("ProduceCardMoveEffectTriggerType_")
        elif field == "playProduceExamEffectId":
            phase, trigger = "Play", row.get("playEffectProduceExamTriggerId", "")
        elif field.startswith("chainProduceExamEffectId"):
            delay = {"ProduceExamEffectType_ExamEffectTimer": "ExamTurnTimer",
                     "ProduceExamEffectType_ExamEffectTimerEndTurn": "ExamEndTurnTimer"}.get(row.get("effectType"))
            if delay:
                phase, trigger = delay, ""
        if table in ("enchants", "card_enchants", "customItems") and row.get("produceExamTriggerId"):
            phase, trigger = "", row["produceExamTriggerId"]
            if table != "customItems":
                enchant = row["id"]
        if trigger and (table in ("enchants", "card_enchants", "customItems")
                        or field.startswith(("playEffects[", "moveProduceExamEffectIds[", "playProduceExamEffectId"))):
            step["trigger"] = trigger
            step["conditions"] = lookup("triggers", trigger)
        if row.get("playProduceExamTriggerId"):
            step["playCondition"] = lookup("triggers", row["playProduceExamTriggerId"])
        if field.startswith("produceEffectId") and field[-1].isdigit():
            producer = row.get("produceTriggerId" + field[-1])
        else:
            producer = row.get("produceTriggerId")
        if producer:
            step["produceCondition"] = lookup("prodTr", producer)
        filters = {}
        for source in (row, step.get("conditions", {}), step.get("playCondition", {}), step.get("produceCondition", {})):
            for key, target in LINKS.items():
                if target != "searches" or not (refs := source.get(key)):
                    continue
                for ref in (refs if isinstance(refs, list) else [refs]):
                    if ref:
                        filters[ref] = lookup("searches", ref)
        if filters:
            step["filters"] = filters
        steps.append(step)
    rule = lookup("triggers", trigger)
    phase_types = [phase] if phase else rule.get("phaseTypes") or ["Unknown"]
    return steps, phase_types, rule.get("phaseValues", []), trigger, enchant


def _selection_owners(mounts, path):
    # A TOPS park can grant a specific customization to a filtered card.
    # Never treat every card in the selection effect's candidate set as an owner.
    root = path[0][0]
    if root[0] == "parks":
        for i, (node, via) in enumerate(path):
            if node[0] == "custs" and via.startswith("produceRewards["):
                grant = mounts.entries[path[i - 1][0]]
                search = mounts.entries.get(("searches", grant.get("produceCardSearchId")), {})
                if search.get("produceCardIds"):
                    levels = search.get("upgradeCounts", ())
                    for rid in dict.fromkeys(search["produceCardIds"]):
                        for card in mounts.index.get(("cards", rid), ()):
                            if not levels or mounts.entries[card]["upgradeCount"] in levels:
                                yield card
                    return
    yield root


def phase_selections(tables, refine=()):
    """One row per mounted manual slot, event and path. The key uses field
    positions within the owner, never the owner's absolute input row number.
    """
    sources = {k: tables.get(k, ()) for k in PHASE_TABLES if k != "refine"}
    mounts = _attachments(sources, refine or tables.get("refine", ()))
    positions = {id(row): i for rows in sources.values() for i, row in enumerate(rows)}
    results = []
    for effect in sources["effects"]:
        for slot, suffix in ((1, ""), (2, "2")):
            if effect.get("pickRangeType" + suffix) != "ProducePickRangeType_Select":
                continue
            search = effect.get("produceCardSearchId" + suffix, "")
            spec = mounts.entries.get(("searches", search), {})
            for path in mounts.paths(("effects", effect["id"])):
                if path[0][0][0] not in ROOTS:
                    continue
                steps, phases, values, trigger, enchant = _selection_path(mounts, path)
                custom = next((s for s in steps if s["table"] == "custs"), {})
                park = steps[0]["id"] if steps[0]["table"] == "parks" else ""
                route = "|".join(f"{s['table']}/{s['level']}/{s['field']}" for s in steps[:-1])
                for owner in _selection_owners(mounts, path):
                    row = mounts.entries[owner]
                    for phase_index, phase in enumerate(phases):
                        key = f"{owner[0]}:{owner[1]}|{park}|{route}|{phase_index}|{slot}"
                        results.append(dict(
                            table=owner[0], id=row["id"], level=row.get(LEVEL.get(owner[0]), 0),
                            name=row.get("name", ""), index=positions[id(row)], key=key, path=steps,
                            phase=phase.removeprefix("ProduceExamPhaseType_"), phaseIndex=phase_index,
                            phaseValues=values, trigger=trigger, enchant=enchant, effect=effect["id"],
                            search=search, position=spec.get("cardPositionType", "").removeprefix("ProduceCardPositionType_"),
                            targets=spec.get("produceCardIds", []), slot=slot, park=park,
                            customize=custom.get("id", ""), customizeCount=custom.get("level", 0),
                            minimum=effect.get("pickCountMin" + suffix, 0), maximum=effect.get("pickCountMax" + suffix, 0),
                            movePositionType=effect.get("movePositionType", "").removeprefix("ProduceCardMovePositionType_")))
    return sorted(results, key=lambda row: row["key"])


def inventory(tables, result, refine=(), abilities=(), *, support_levels=None, item_relations=(), issues=()):
    mounts = _attachments(tables, refine, abilities, support_levels, item_relations)
    entries, graph, paths = mounts.entries, mounts.graph, mounts.paths
    states = evidence(result)
    native_tables = set(result["runs"][0]) if result.get("runs") else set()
    nodes = {}

    def describe(node):
        table, rid = node
        key = table + ":" + rid
        if key in nodes:
            return key
        row = entries[node]
        params = {k: row[k] for k in PARAMS if k in row and (k == "phaseValues" or row[k] not in ("", []))
                  and not str(row[k]).endswith("_Unknown")}
        if "playEffects" in row:
            params["onceSlots"] = [i for i, e in enumerate(row["playEffects"]) if e.get("isOncePlayEffect")]
        if row.get("skills"):
            params["skills"] = row["skills"]
        if table == "skills":
            params["memoryAbilities"] = mounts.by_skill[row["id"], row["level"]]
        if table == "customItems" and mounts.item_parents[rid]:
            params["parentProduceCustomizeItemIds"] = mounts.item_parents[rid]
        if support := row.get("originSupportCardId"):
            params["supportCardName"] = entries.get(("supports", support), {}).get("name", "")
        if table == "searches" and row.get("effectGroupIds"):
            params["effectGroupIds"] = row["effectGroupIds"]
        observed = states.get(node, set())
        fallback = "未编入" if table in native_tables else "仅引用"
        entry = nodes[key] = dict(table=table, id=rid, base=row["id"], name=row.get("name", ""),
                                  params=params, evidence=sorted(observed) or [fallback])
        entry["links"] = [[field, describe(child)] for field, child in graph[node]]
        return key

    pool_searches = {r["id"] for r in tables.get("searches", [])
                     if r.get("cardPositionType") == "ProduceCardPositionType_RandomPool"}
    groups = {k: [] for k in TITLES}
    for node, row in entries.items():
        kinds = list(categories(node[0], row, pool_searches))
        if node in mounts.rewards and any(parent[0] == "parks" for _, parent in mounts.parents[node]):
            kinds.append("park_reward")
        for group in kinds:
            record = dict(key=describe(node), paths=[], templates=[])
            for path in paths(node):
                if group == "park_reward" and path[0][0][0] != "parks":
                    continue
                kind = "paths" if path[0][0][0] in ROOTS else "templates"
                if kind == "paths" or len(path) > 1:
                    record[kind].append([[describe(n), field] for n, field in path])
            if node[0] == "triggers":
                record["mission"] = node[1].startswith("e_trigger-refine_plan1-exam_mission-")
            if group in ("timer", "chain"):
                record["payloads"] = int(bool(row.get("chainProduceExamEffectId"))) + len(row.get("chainProduceExamEffectIds", []))
            groups[group].append(record)
    for issue in issues:
        node = issue["table"], issue["id"]
        if node in entries:
            # An unmounted timer may point to a failing child. Preserve that
            # edge for diagnosis without classifying the timer as an owner.
            issue["paths"] = [[[describe(n), field] for n, field in path]
                              for path in paths(node) if len(path) > 1]
    summary = {}
    for group, records in groups.items():
        roots = {path[0][0] for r in records for path in r["paths"]}
        values = [nodes[r["key"]] for r in records]
        routes = [p for r in records for p in r["paths"]]
        kinds = Counter()
        for entry in values:
            params = entry["params"]
            if entry["table"] == "triggers":
                kinds.update(params["phaseTypes"])
            elif entry["table"] == "effects" and "effectType" in params:
                kinds[params["effectType"]] += 1
        summary[group] = dict(records=len(records), unmounted=sum(not r["paths"] for r in records),
                              kinds=dict(kinds),
                              direct=sum(len(p) <= 2 for p in routes), indirect=sum(len(p) > 2 for p in routes),
                              missions=sum(r.get("mission", False) for r in records),
                              owners=dict(Counter(nodes[key]["table"] for key in roots)),
                              unique=dict(Counter(table for table, _ in {(nodes[k]["table"], nodes[k]["base"]) for k in roots})),
                              hits=sum("条件命中" in v["evidence"] and "执行异常" not in v["evidence"] for v in values),
                              references=sum(v["evidence"] == ["仅引用"] for v in values),
                              tested=sum("有专项断言" in v["evidence"] and "专项失败" not in v["evidence"] for v in values))
    return dict(summary=summary, groups=groups, nodes=nodes, dangling=mounts.missing)


def html(chains):
    nodes = chains["nodes"]

    def label(key):
        n = nodes[key]
        kind = ROOTS.get(n["table"])
        return escape((kind + " · " if kind else "") + (n["name"] + " " if n["name"] else "") + n["id"])

    def detail(key, via=None):
        n = nodes[key]
        args = " · ".join(f"{k}={v}" for k, v in n["params"].items()
                          if k != "skills" and (v or k in ("phaseValues", "effectCount", "effectTurn",
                                                           "effectValue1", "effectCountPerTurn", "triggerCount",
                                                           "pickCountMin", "pickCountMax", "isSelf", "targetUpgradeCount")))
        content = label(key) + " <small>" + escape("、".join(n["evidence"])) + "</small>"
        if args:
            content += "<br>" + escape(args)
        if via:
            for field, child in n["links"]:
                if nodes[child]["table"] not in ("triggers", "prodTr") or via == field:
                    continue
                if field.startswith("playEffects[") and field.split(".")[0] != via.split(".")[0]:
                    continue
                if field.startswith("produceTriggerId") and field[-1].isdigit() and field[-1] != via[-1]:
                    continue
                content += "<br><small>" + escape(field) + " → " + detail(child) + "</small>"
        return content

    def children(key, seen=()):
        if key in seen:
            return "（循环引用）"
        if nodes[key]["table"] == "supports":
            # A support card can have dozens of level changes. Show its
            # exact skill slots without duplicating their full trees.
            rows = []
            for field, child in nodes[key]["links"]:
                n = nodes[child]
                if n["table"] == "skills":
                    refs = "、".join(escape(f"{slot} → ") + label(target) for slot, target in n["links"])
                else:
                    refs = escape("、".join(n["evidence"]))
                rows.append(f"<tr><td>{escape(field)}</td><td>{label(child)}</td><td>{refs}</td></tr>")
            if rows:
                return ("<div><table><tr><th>归属或等级字段</th><th>对应记录</th><th>技能引用或单项状态</th></tr>"
                        + "".join(rows) + "</table></div>")
            return ""
        parts = [f"<li>{escape(field)} → {detail(child)}{children(child, (*seen, key))}</li>"
                 for field, child in nodes[key]["links"]]
        return "<ul>" + "".join(parts) + "</ul>" if parts else ""

    body = ["<h3>效果、定制与支援卡的主表引用路径</h3>",
            "<p>按原始枚举和引用字段追踪。ID 末尾的 /数字 表示卡牌、定制、技能等级或机关优先级。"
            "本体字段和直接引用计为直接挂载，经过其他记录计为间接挂载。搜索对象、生成牌和待替换项不计入出牌来源。"
            "各类分别去重。字段索引从 0 起。命中和专项断言只归属标注的记录，不能据此判定整条路径已验证。"
            "未找到挂载仅指下列入口，任务和独立模板也可能引用该记录。</p>"]
    if inputs := chains.get("inputs"):
        body.append(f"<details><summary>上游输入 · {len(inputs)} 张原始表</summary><ul>")
        body.extend(f"<li>orig\\{escape(name)}.yaml · {n} 条</li>" for name, n in inputs.items())
        body.append("</ul></details>")
    body.append("<div><table><tr><th>类型</th><th>记录</th><th>直接路径</th><th>间接路径</th><th>未找到挂载</th>"
                "<th>仅引用</th><th>条件命中</th><th>有专项断言</th></tr>")
    for group, title in TITLES.items():
        s = chains["summary"][group]
        hits = s["hits"] if group in ("interval", "turn_timer") else "—"
        body.append(f"<tr><td>{title}</td><td>{s['records']}</td><td>{s['direct']}</td><td>{s['indirect']}</td>"
                    f"<td>{s['unmounted']}</td><td>{s['references']}</td><td>{hits}</td><td>{s['tested']}</td></tr>")
    body.append("</table></div>")
    for group, title in TITLES.items():
        s = chains["summary"][group]
        counts = "，".join(f"{name} {s['unique'].get(table, 0)} 种 / {s['owners'].get(table, 0)} 条"
                           for table, name in ROOTS.items() if s["owners"].get(table))
        body.append(f"<details><summary>{title} · {s['records']} 条，未找到挂载 {s['unmounted']} 条，"
                    f"有专项断言 {s['tested']} 条</summary><p>{counts}</p>")
        if s["missions"]:
            body.append(f"<p>其中 {s['missions']} 个触发器来自 TOPS 任务编号序列，另见任务专项。</p>")
        if s["kinds"]:
            body.append("<p>" + escape(" · ".join(f"{k} × {v}" for k, v in s["kinds"].items())) + "</p>")
        if group == "support":
            body.append("<p>按卡牌与道具的 originSupportCardId 反查支援卡。培养技能按支援卡等级、槽位和技能等级关联，"
                        "仅说明获取来源和等级条件，未推断角色已经装备或发动。</p>")
        if group in ("customization", "park_reward"):
            body.append("<p>普通与 TOPS 菜单列出各可用等级。突破奖励按 produceRewards 中的 resourceId 和 "
                        "resourceLevel 精确关联定制，不假定已选中某张牌。</p>")
        if group == "custom_item":
            body.append("<p>父道具 ID 来自 ProduceCustomizeItemRelationship。各阶段效果分开列示，不叠加前一阶段的效果。</p>")
        if group in ("timer", "chain"):
            body.append("<p>延迟效果的入队、顺序和到期回合断言不代表到期时已执行子效果。请核对子效果的单项状态。</p>")
        if group in ("generation", "pool_force"):
            body.append("<p>数量与去向取自原始字段。随机池按 ProduceCardPool 的权重展开，"
                        "同一 ID 可能多次出现。定制路径表示可装配的卡牌等级，未假定实战一定装配。"
                        "生成断言直接执行效果，完整出牌与重读另见拿铁专项。</p>")
            body.append("<div><table><tr><th>效果</th><th>生成目标或检索</th><th>去向</th><th>数量规则</th>"
                        "<th>P 道具及饮料</th><th>验证状态</th></tr>")
            for rec in chains["groups"][group]:
                node = nodes[rec["key"]]
                p = node["params"]
                origin = sorted({label(path[0][0]) for path in rec["paths"]
                                 if nodes[path[0][0]]["table"] in ("items", "drinks")})
                target = (p["targetProduceCardId"] + "/" + str(p.get("targetUpgradeCount", 0))
                          if p.get("targetProduceCardId") else p.get("produceCardSearchId", ""))
                rule = p.get("pickCountType", "").removeprefix("ProducePickCountType_")
                rule += f" {p.get('pickCountMin', 0)}–{p.get('pickCountMax', 0)}"
                destination = p.get("movePositionType", "—").removeprefix("ProduceCardMovePositionType_")
                body.append(f"<tr><td>{escape(p['effectType'].removeprefix('ProduceExamEffectType_'))}</td>"
                            f"<td>{escape(target)}</td><td>{escape(destination)}</td><td>{escape(rule)}</td>"
                            f"<td>{'<br>'.join(origin) or '—'}</td><td>{escape('、'.join(node['evidence']))}</td></tr>")
            body.append("</table></div>")
        for rec in chains["groups"][group]:
            key = rec["key"]
            names = list(dict.fromkeys(nodes[p[0][0]]["name"] for p in rec["paths"] if nodes[p[0][0]]["name"]))
            heading = escape("、".join(names[:3]) + (" 等" if len(names) > 3 else ""))
            if rec.get("mission"):
                heading = "TOPS 任务"
            if heading:
                heading = "<strong>" + heading + "</strong><br>"
            body.append(f"<details><summary>{heading}{detail(key)} · {len(rec['paths'])} 条挂载路径</summary>")
            if rec.get("payloads") == 0:
                body.append("<p class='warn'>未配置后续效果</p>")
            body.append(children(key))
            for mode in ("paths", "templates"):
                if mode == "templates" and rec[mode]:
                    body.append("<h4>找到中间记录，未定位到挂载入口</h4>")
                for path in rec[mode]:
                    if len(path) == 1:
                        continue
                    items = []
                    for i, (child, field) in enumerate(path):
                        via = path[i + 1][1] if i + 1 < len(path) else None
                        prefix = f"<br>↳ {escape(field)} → " if i else ""
                        items.append(prefix + detail(child, via))
                    body.append("<p>" + "".join(items) + "</p>")
            body.append("</details>")
        body.append("</details>")
    return "".join(body)
