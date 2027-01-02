"""Deterministic, offline comparison using the actual mobile data loader."""
import json
import os
from pathlib import Path
import struct
import subprocess
import solver_scenes

HERE = Path(__file__).resolve().parent
CORE = HERE.parents[1]
SECTIONS = {
    "redirect": "强制出牌候选与除外事件",
    "costs": "恐慌、零费与贯穿费用",
    "debuffs": "负面状态计数、净化与 TOPS 任务 052",
    "copy_progress": "复制牌的成长进度",
    "focus": "集中转换、好印象与倍率恢复",
    "once": "首次出牌限定效果",
    "transitions": "跨回合的分项得分与状态重置",
    "selection_budget": "选牌搜索的尝试次数与预算",
    "trigger_coverage": "触发器条件与边界",
    "enchant_coverage": "附魔的触发、叠加与移除",
    "gimmick_coverage": "机关条件与执行顺序",
    "pick_coverage": "手动选牌效果",
    "restore_coverage": "局面恢复与连续推演",
    "search_coverage": "卡牌检索与随机池",
    "lesson_coverage": "普通课程等级、成功线与上限",
    "goal_gap": "任务信息缺失时的达标判断与选牌续搜",
    "pool_filters": "随机池与卡牌筛选条件",
    "competition": "分段竞赛与回合切换",
    "manual_scenes": "各手动模式与审查场景",
    "state_evidence": "实战逐实例状态核对",
}


def compile_probe(folder, *, exported=None, core=CORE, integration=None):
    src = Path(exported) if exported else core / "solver" / "engine"
    native = src / "MainWheel" if exported else core / "GakumasCLI" / "native"
    extra = []
    # Instrument only this temporary translation unit. Time limits otherwise
    # give different search budgets even when the two inputs are identical.
    if exported:
        code = (src / "MobileEngine.cpp").read_text("utf8")
        if '#include "Engine.inl"' in code:
            code = code.replace('#include "Engine.inl"', (src / "Engine.inl").read_text("utf8"))
    else:
        code = (src / "Engine.inl").read_text("utf8")
        if integration is not None:
            extra = [integration.ROOT / "solver", integration.ROOT / "tools"]
            adapter = (extra[0] / "MobileEngine.cpp").read_text("utf8")
            if adapter.count('#include "Engine.inl"') != 1:
                raise ValueError("The integration needs to include this solver exactly once")
            code = '#define GKMS_PLUGIN_CHECKS 1\n' + adapter.replace('#include "Engine.inl"', code)
    if exported:
        # Use the original build's own headers, including its native core.
        code = "#define SOLVER_RELEASE_REPLAY 1\n" + code
        if "goalMode.load()" not in code:
            code = "#define SOLVER_LEGACY_REPLAY 1\n" + code
    changes = {"options.deadline>=1?3:2": "run?3:2"}
    if '#include "HybridSearch.inl"' in code:
        # Keep the two 5,000-transition root passes. Measure the new pick
        # and suffix slices in the same units, without depending on machine
        # speed. This clock is local to the probe's Solve, never the plugin.
        changes.update({
            "const double started=nowSec();":
                "double probeTime=0; auto nowSec=[&]{return probeTime;}; const double started=nowSec();",
            "for(int run=0;current()&&nowSec()<end;++run)":
                "for(int run=0;run<2&&current()&&nowSec()<end;++run)",
            "options.transitions=-1;options.deadline=std::min(slice,remaining);":
                "options.transitions=5000;options.deadline=-1;",
            "opts.deadline=std::max(0.,until-nowSec());":
                "opts.transitions=std::max(1,int(10000*(until-nowSec())));opts.deadline=-1;",
            "policy_search_native(s.get());":
                "policy_search_native(s.get());"
                "if(subtree)probeTime+=std::max<int64_t>(1,trial->result.expansions)/10000.;",
        })
    else:
        # Archived exports still use the single search loop.
        changes.update({
            "current()&&nowSec()<end": "current()&&run<2",
            "options.transitions=-1;options.deadline=std::min(slice,std::max(0.,end-nowSec()));":
                "options.transitions=5000;options.deadline=-1;",
        })
        if not exported or "nowSec()>=until" in code:
            changes["nowSec()>=until"] = "false"  # endgame bounded by nodes

    if "skip_failed_greedy" not in (native / "core_search.h").read_text("utf8"):
        changes["options.skip_failed_greedy=skipGreedy;"] = ""
    for before, after in changes.items():
        if code.count(before) != 1:
            raise ValueError("MobileEngine search changed. Review the offline probe.")
        code = code.replace(before, after)
    (folder / "probe_engine.inc").write_text(code, encoding="utf8")
    return compile_native(folder, src, "solver_probe.cpp", "probe.exe", extra)


def compile_native(folder, src, source, name, extra=()):
    import winreg
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    vs = subprocess.check_output([vswhere, "-latest", "-products", "*", "-requires",
                                  "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                  "-property", "installationPath", "-utf8"], encoding="utf8").strip()
    vc = max((Path(vs) / "VC/Tools/MSVC").glob("*"), key=lambda p: tuple(map(int, p.name.split("."))))
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows Kits\Installed Roots") as key:
        kits = Path(winreg.QueryValueEx(key, "KitsRoot10")[0])
    sdk = max((p for p in (kits / "Lib").glob("10.*") if (p / "um/x64/kernel32.lib").exists()),
              key=lambda p: tuple(map(int, p.name.split(".")))).name
    lib_path = os.environ.get("GKMS_ZLIB_LIB")
    zlib = Path(lib_path) if lib_path else next((Path.home() / ".conan2/p").glob("zlib*/p/lib/zlib.lib"), None)
    if not zlib or not zlib.is_file():
        raise FileNotFoundError("Set GKMS_ZLIB_LIB to the x64 zlib.lib file")
    json_dir = Path(os.environ.get("GKMS_JSON_INCLUDE", ""))
    if not (json_dir / "nlohmann/json.hpp").is_file():
        raise FileNotFoundError("Set GKMS_JSON_INCLUDE to the directory containing nlohmann/json.hpp")
    include = [folder, src, HERE, json_dir, zlib.parent.parent / "include", *extra,
               vc / "include", *(kits / "Include" / sdk / d for d in ("ucrt", "shared", "um"))]
    libs = [vc / "lib/x64", *(kits / "Lib" / sdk / d / "x64" for d in ("ucrt", "um"))]
    exe = folder / name
    subprocess.run([vc / "bin/Hostx64/x64/cl.exe", "/nologo", "/std:c++20", "/O2", "/MD", "/EHsc",
                    "/utf-8", "/DNDEBUG", "/bigobj", *("/I" + str(p) for p in include),
                    HERE / source, "/Fe:" + str(exe), "/link", "/STACK:16777216", zlib,
                    *("/LIBPATH:" + str(p) for p in libs)], check=True, cwd=folder)
    return exe


def card_names(raw):
    offset = 0
    for _ in range(19):
        n, = struct.unpack_from("<Q", raw, offset)
        start = offset + 8
        offset = start + (n + 7) // 8 * 8
    return json.loads(raw[start:start+n])[2]


def positions(extra=(), card_plans=None):
    decks = {1: (5, 6, 7, 8), 2: (9, 10, 11, 12), 3: (14, 20, 13, 15)}
    for plan, cards in decks.items():
        ids = [f"p_card-0{plan}-{'act' if i < 2 else 'men'}-0_{n:03d}" for i, n in enumerate(cards)]
        ids += ["p_card-00-act-0_001", "p_card-00-men-0_003", "p_card-00-act-0_002", "p_card-00-act-2_009"]
        for i, mode in enumerate(("Tower", "Lesson", "Audition", "Tower")):
            order = ids[i:] + ids[:i]
            # The first plan is enum 2. Enum 1 denotes a common card.
            row = snapshot(plan + 1, mode, 2026 + i, [(cid, i % 2) for cid in order])
            if mode == "Lesson":
                # Retain the original short deck test with the 25/50 lines from
                # ProduceStepLessonLevel p_step_lesson_level-001-plan1-normal-001.
                row.update(hasLimit=True, clearBorder=25, limitBorder=50)
            yield row
    lesson, exam = tops_cases()
    yield lesson
    yield exam
    # Synthetic final turn of a non-final audition, one point below the
    # objective. Mission 028 checks two card plays. The chosen reward is a
    # fixture, not inferred from display text or from a player's account.
    trigger = "e_trigger-refine_plan1-exam_mission-028"
    npc = exam["auditionNpcDataList"][0]
    yield dict(exam, turn=12, currentParameterType=3, judgeParameter=79844,
               judgeParameterVocal=26615, judgeParameterDance=26615, judgeParameterVisual=26614,
               auditionNpcDataList=[dict(npc, currentScore=sum(npc["scoreList"][:-1]))],
               statusList=[{"class": "TriggerMissionStatusEffect", "triggerId": trigger, "achieveCount": 0}],
               refineMissions=[dict(produceExamTriggerId=trigger, number=1, quantity=8, thresholdTriggerCount=1)])
    # A common, immediately scoring drink from ProduceDrink.yaml. Keep the
    # original empty-inventory cases too, so a reserve run is observable.
    drink = snapshot(2, "Tower", 3801, [("p_card-00-act-0_001", 0), ("p_card-00-men-0_003", 0),
                                        ("p_card-00-act-0_002", 0), ("p_card-00-act-2_009", 0)])
    drink.update(turn=4, drinkList=[dict(id="pdrink_00-1-001")], target=10)
    yield drink
    # Keep the original 16 positions in order for the five-snapshot scan.
    # These short, synthetic turns exercise mode handling, not a reproduction
    # of a particular seminar, tour or competition season.
    for plan, cards in decks.items():
        ids = [f"p_card-0{plan}-{'act' if i < 2 else 'men'}-0_{n:03d}" for i, n in enumerate(cards)]
        for i, mode in enumerate(("Seminar", "SeminarAudition", "TourManual", "Competition")):
            row = snapshot(plan + 1, mode, 4200 + 10 * plan + i,
                           [(cid, 0) for cid in ids + ["p_card-00-act-0_001", "p_card-00-men-0_003"]])
            if mode == "Seminar":
                row.update(clearBorder=25, limitBorder=50, hasLimit=True)
            if mode == "SeminarAudition":
                row.update(clearBorder=1, auditionNpcDataList=[dict(currentScore=0, scoreMin=40, scoreMax=60)])
            if mode == "Competition":
                row.update(competitionSectionIndex=0, competitionIdolCount=1,
                           competitionSectionByTurn=[0] * row["limitTurn"])
            yield row
    for key in sorted(extra):
        cid, up = key.rsplit("/", 1)
        plan = (card_plans or {}).get(cid) or next((p + 1 for p in decks if cid.startswith(f"p_card-0{p}-")), 2)
        yield snapshot(plan, "Tower", 2026, [(cid, int(up)), ("p_card-00-act-0_001", 0),
                       ("p_card-00-men-0_003", 0), ("p_card-00-act-0_002", 0)])


def opponent_target(row):
    """Ties qualify. TOPS aims at first place, ordinary exams use the qualifying rank."""
    scores = []
    for npc in row["auditionNpcDataList"]:
        current = npc.get("currentScore", -1)
        parts = npc.get("scoreList", ())
        if row.get("isStaticNpcScore") and (current > 0 or (row.get("mode") == "Tower" and current == 0)):
            scores.append(current)
        elif (len(parts) == row["limitTurn"] and all(v >= 0 for v in parts)
              and sum(parts) > 0 and sum(parts[:row["turn"] - 1]) == current):
            scores.append(sum(parts))
        elif 0 <= npc.get("scoreMin", -1) <= npc.get("scoreMax", -1) and npc["scoreMax"] >= current:
            scores.append(npc["scoreMax"])
        else:
            raise ValueError("Missing opponent score in offline fixture")
    rank = row.get("clearBorder", 1) if row.get("mode") in ("Audition", "SeminarAudition") else 1
    return sorted(scores, reverse=True)[rank - 1] if 0 < rank <= len(scores) else 0


def cases(extra=(), card_plans=None):
    for row in positions(extra, card_plans):
        # Solver chooses the automatic TOPS line from the observed course or NPC.
        target = row["target"] or 50
        if row["mode"] in ("Lesson", "LessonRefine", "Seminar"):
            target = row["limitBorder"]
        elif row.get("auditionNpcDataList"):
            target = opponent_target(row)
        for goal in (0, 2, 1):
            yield dict(row, goalMode=goal, target=target if goal == 1 else 0)


def snapshot(plan, mode, seed, cards):
    return dict(mode=mode, limitTurn=4, turn=1, planType=plan, currentParameterType=1,
                seed=seed, random=seed, turnTargetStatusParameterTypeList=[1, 2, 3, 1],
                stamina=30, maxStamina=30, judgeParameter=0, hand=[1, 2, 3],
                isTurnCardPlayEnd=False, playableValueAddCount=0, examCardPlayCount=0, turnCardPlayCount=0,
                deck=list(range(4, len(cards)+1)), grave=[], hold=[], lost=[], remove=[], statusList=[], drinkList=[], gimmickList=[],
                currentTurnStartStatusList=[], currentTurnHandCardList=[dict(id=cid, upgradeCount=up) for cid, up in cards[:3]],
                cards={str(i): dict(id=cid, up=up) for i, (cid, up) in enumerate(cards, 1)},
                vocalBonusPermil=1000, danceBonusPermil=1100, visualBonusPermil=1200,
                target=50 if mode == "Tower" and seed % 2 else 0)


def tops_cases():
    # Public card IDs only. The four-card example is a synthetic position.
    cards = [("p_card-01-men-1_026", 0), ("p_card-01-act-3_032", 1),
             ("p_card-01-men-3_035", 0), ("p_card-01-ref-1_099", 0),
             ("p_card-00-act-0_001", 0), ("p_card-00-sup-3_152", 1),
             ("p_card-01-men-3_034", 1), ("p_card-01-ref-1_099", 1),
             ("p_card-00-act-0_002", 0), ("p_card-00-act-2_009", 0)]
    lesson = snapshot(2, "LessonRefine", 516, [cards[i] for i in (4, 8, 9, 0, 1, 2, 3, 5, 6, 7)])
    lesson.update(refineMissions=[], judgeParameter=17, turn=4, hasLimit=True, limitBorder=18, clearBorder=8,
                  settingId="p_exam_setting-refine_global")
    yield lesson
    cards[1] = ("p_card-01-act-3_032", 2)
    cards[4] = ("p_card-01-men-2_098", 0)
    exam = snapshot(2, "AuditionRefine", 517, cards)
    exam.update(refineMissions=[], turn=2, limitTurn=12, stamina=32, maxStamina=38, block=4, hand=[1, 2, 3, 4],
                deck=list(range(5, 11)), currentParameterType=1, vocalBonusPermil=4250,
                turnTargetStatusParameterTypeList=[2, 1, 3] * 4, refineSectionNumber=6,
                auditionNpcDataList=[dict(currentScore=2845, scoreList=[2845] + [7000] * 11)],
                settingId="p_exam_setting-refine_global")
    exam["currentTurnHandCardList"].append(dict(id=cards[3][0], upgradeCount=0))
    yield exam


def replay(exe, package, rows):
    data = "".join(json.dumps(row) + "\n" for row in rows)
    output = subprocess.check_output([exe, package], input=data, encoding="utf8", timeout=300)
    results = [json.loads(line) for line in output.splitlines()]
    if not rows or len(results) != len(rows):
        raise ValueError("Missing replay results")
    return results


def mission_edges(trigger):
    """Prepare both sides of the condition from master fields, independent of the compiled rules."""
    fields = [k.removeprefix("ProduceExamFieldStatusType_") for k in trigger["fieldStatusTypes"]]
    values = trigger["fieldStatusValues"]
    checks = trigger["fieldStatusCheckTypes"]
    interval = trigger["phaseTypes"] == ["ProduceExamPhaseType_ExamPlayCountInterval"]
    if not interval and trigger["phaseTypes"] != ["ProduceExamPhaseType_ExamEndTurn"]:
        return []
    cases = []
    for hit in (0, 1):
        row = {"statusList": []}
        count = trigger["phaseValues"][0] - 1 + hit if interval else 0
        for i, field in enumerate(fields):
            negate = i < len(checks) and checks[i] == "ProduceExamTriggerCheckType_Not"
            # Fail one condition while keeping all the others true.
            truth = bool(hit or i) != negate
            value = values[i] if truth else values[i] - 1
            if field in ("VocalParameterUp", "DanceParameterUp", "VisualParameterUp"):
                row["judgeParameter" + field.removesuffix("ParameterUp")] = row["judgeParameter"] = value
            elif field == "TurnPlayCardCountUp":
                row["turnCardPlayCount"] = row["examCardPlayCount"] = value
            elif field == "TurnStaminaReduceSumUp":
                row["currentTurnTotalConsumeStamina"] = value
            elif field == "TurnProgressUp":
                # ExamExtensions.IsFieldStatusTriggerStatusEffect compares currentTurn > threshold.
                row["turn"] = value + 1
            elif field == "EnchantCountUp":
                row["statusList"].extend([{"class": "TriggerEffectStatusEffect",
                                         "statusEnchantId": "enchant-p_item_effect_01-0-017-refine-enc01"}] * value)
            elif field == "LessonBuffUp":
                row["statusList"].append({"class": "LessonBuffStatusEffect", "value": value})
            elif field == "ParameterBuffUp":
                row["statusList"].append({"class": "ParameterBuffStatusEffect", "turn": value})
            elif field == "CardSearchCountUp" and trigger["fieldStatusProduceCardSearchIds"] == [
                    "p_card_search-lost-p_card-01-ref-1_099"]:
                row["lost"] = list(range(11, 11 + value))
            else:
                return []
        cases.append(dict(row=row, phase=23 if interval else 5, count=count, hit=hit))
    return cases


def generation_cases(effects, searches, pools):
    """Follow the same typed references as mcompile. The older flat random
    pool table has different membership and weights, even for identical IDs.
    """
    import solver_chains
    by_search = {row["id"]: row for row in searches}
    by_pool = {row["id"]: row["produceCardRatios"] for row in pools}
    pool_searches = {sid for sid, row in by_search.items()
                     if row["cardPositionType"] == "ProduceCardPositionType_RandomPool"}
    rows = []
    for row in effects:
        if not {"generation", "pool_force"}.intersection(solver_chains.categories("effects", row, pool_searches)):
            continue
        search = row.get("produceCardSearchId")
        pool = by_search[search]["produceCardPoolId"] if search in pool_searches else ""
        rows.append(dict(id=row["id"], kind=row["effectType"].removeprefix("ProduceExamEffectType_"),
                         target=row.get("targetProduceCardId", ""), up=row.get("targetUpgradeCount", 0),
                         zone=row["movePositionType"].removeprefix("ProduceCardMovePositionType_"),
                         count=row["pickCountType"].removeprefix("ProducePickCountType_"),
                         minimum=row["pickCountMin"], maximum=row["pickCountMax"],
                         ref=row.get("pickCountReferenceProduceCardSearchId", ""), search=search or "",
                         pool=pool, ratios=by_pool[pool] if pool else []))
    return rows


def selection_specs(effects, searches):
    """Read both pick slots, including indirect changes to the candidate set.
    A search alone can be a predicate. Only Select asks for a manual choice.
    """
    filters = {r["id"]: r for r in searches}
    specs = {}
    for effect in effects:
        slots, references = [], {}
        for suffix in ("", "2"):
            mode = effect.get("pickRangeType" + suffix, "").removeprefix("ProducePickRangeType_")
            search = effect.get("produceCardSearchId" + suffix, "")
            ref = effect.get("pickCountReferenceProduceCardSearchId" + suffix, "")
            if mode in ("", "Unknown") and not search and not ref:
                continue
            for key in (search, ref):
                if key:
                    references[key] = filters.get(key)
            slots.append(dict(slot=2 if suffix else 1, mode=mode or "Unknown", search=search, reference=ref,
                              minimum=effect.get("pickCountMin" + suffix, 0),
                              maximum=effect.get("pickCountMax" + suffix, 0),
                              countType=effect.get("pickCountType" + suffix, "").removeprefix("ProducePickCountType_"),
                              position=filters.get(search, {}).get("cardPositionType", "").removeprefix(
                                  "ProduceCardPositionType_")))
        if slots:
            specs[effect["id"]] = dict(slots=slots, effect=effect, filters=references)
    return specs


def section_counts(result, integration=None):
    """Count actual assertions by probe, independent of the human-readable case name."""
    sections_to_check = SECTIONS if integration is None else {**SECTIONS, **integration.SECTIONS}
    tests = {key: [] for key in sections_to_check}
    for check in result["tests"]:
        if key := check.get("section"):
            tests[key].append(check)
    sections = {}
    for key, title in sections_to_check.items():
        item = result.get("sections", {}).get(key, {})
        checks = tests[key]
        failures = sum(not check["ok"] for check in checks)
        # An inventory can contain only unmatched records. A throwing probe
        # emits a failing test even when no scenario completed.
        records = item.get("records") if key.endswith("_coverage") else None
        if (not (checks or records) or item.get("assertions") != len(checks)
                or item.get("scenarios", -1) < (0 if failures or records else 1)):
            raise ValueError(f"Incomplete solver audit: {key} ({title})")
        sections[key] = dict(item, title=title, failures=failures)
    return sections


def effects(exe, package, orig, *, sources=None, phase_selections=None, integration=None):
    from solver_audit import SOURCE_TABLES, read_table
    import solver_chains
    # Use the same records as the reference audit, including repeated IDs
    # whose order and priority distinguish entries within one gimmick.
    cached = {SOURCE_TABLES[key]: rows for key, rows in (sources or {}).items() if key in SOURCE_TABLES}

    def table(name):
        if name not in cached:
            cached[name] = read_table(orig / (name + ".yaml"))
        return cached[name]

    # Lesson lacks separate vocal/dance/visual scores. Use a refine exam for
    # the split-score mission triggers. Lesson remains in the route comparison.
    base = list(positions())
    rows = [base[i] for i in (0, 4, 8, 3, 11)]
    for i, row in enumerate(rows):
        row["lost"] = [row["deck"].pop()]
        if i:
            row.update(turn=4 if i == 3 else 3, fullPowerPointGetSumCount=30, stanceChangeCount=6,
                       stancePreservationChangeCount=2, stanceFullPowerChangeCount=2,
                       stanceConcentrationChangeCount=2)
    rows[-1]["settingId"] = "p_exam_setting-refine_global"
    config = {name: table(name) for name in
              ("RefineSetting", "RefineStepAudition", "ExamSetting", "RefineProduceCardCustomizeGroup")}
    for name in ("ProduceExamBattleConfig", "ProduceExamBattleNpcGroup"):
        config[name] = [row for row in table(name) if "refine" in row["id"]]
    cards = table("ProduceCard")
    config["cards"] = [[r["id"], r["upgradeCount"]] for r in cards if "-ref-" in r["id"]]
    # Bind through references, not card names, localized descriptions or
    # a fixed list of the currently available idols.
    effects_table = table("ProduceExamEffect")
    searches = table("ProduceCardSearch")
    pools = table("ProduceCardPool")
    config["generation"] = generation_cases(effects_table, searches, pools)
    encore = {e["id"]: e for e in effects_table
              if e["effectType"] == "ProduceExamEffectType_ExamStatusEnchantEncore"}
    enchants = {e["id"]: e for e in table("ProduceExamStatusEnchant")}
    config["encoreLevels"] = [
        dict(card=c["id"], up=c["upgradeCount"], effect=link["produceExamEffectId"],
             once=link.get("isOncePlayEffect", False), enchant=e["produceExamStatusEnchantId"],
             count=e["effectCount"], perTurn=e["effectValue1"],
             trigger=enchants[e["produceExamStatusEnchantId"]]["produceExamTriggerId"])
        for c in cards for link in c.get("playEffects", ())
        if (e := encore.get(link["produceExamEffectId"])) is not None
    ]
    config["endLost"] = [[r["id"], r["upgradeCount"]] for r in cards if r.get("isEndTurnLost")]
    config["lessonLevels"] = table("ProduceStepLessonLevel")
    config["lessonLevel"] = next(r for r in config["lessonLevels"]
                                 if r["id"] == "p_step_lesson_level-001-plan1-hard-001")
    config["clockEffects"] = [
        dict(id=e["id"], kind=e["effectType"].removeprefix("ProduceExamEffectType_"),
             value=e["effectValue1"], uses=e["effectCount"], duration=e["effectTurn"],
             search=e["produceCardSearchId"],
             chain=[x for x in [e["chainProduceExamEffectId"], *e["chainProduceExamEffectIds"]] if x])
        for e in effects_table if e["effectType"].removeprefix("ProduceExamEffectType_") in {
            "ExamEffectTimer", "ExamEffectTimerEndTurn", "ExamCardSearchEffectPlayCountBuff",
            "ExamForcePlayCardSearch", "ExamForcePlayCardSearchWithCost"}]
    triggers_table = table("ProduceExamTrigger")
    # ProduceExamPhaseType numbers verified against the Campus client schema.
    phases = {"ExamTurnTimer": 21, "ExamTurnInterval": 22, "ExamPlayCountInterval": 23,
              "ExamPlayTurnCountInterval": 25, "ExamStanceChangeCountInterval": 35,
              "ExamEndTurnTimer": 42, "ExamEndTurnInterval": 43, "ExamPlayCountIntervalAfter": 44,
              "ExamReviewUpInterval": 52, "ExamAggressiveUpInterval": 53, "ExamCardDrawInterval": 59}
    config["clockTriggers"] = [dict(id=t["id"], phase=phases.get(name, -1), values=t["phaseValues"])
                               for t in triggers_table for p in t["phaseTypes"]
                               if (name := p.removeprefix("ProduceExamPhaseType_")).endswith(("Interval", "Timer", "IntervalAfter"))]
    config["missionEdges"] = {r["id"]: mission_edges(r) for r in triggers_table
                              if r["id"].startswith("e_trigger-refine_plan1-exam_mission-")}
    config["missions"] = list(config["missionEdges"])
    manual = [e for e in effects_table if any(e.get(field) == "ProducePickRangeType_Select"
              for field in ("pickRangeType", "pickRangeType2"))]
    pre_draw = [e["id"] for e in effects_table if e["effectType"] == "ProduceExamEffectType_ExamCardMove"
                and "hand" not in e["produceCardSearchId"]]
    if phase_selections is None:
        phase_tables = {key: table(SOURCE_TABLES[key]) for key in solver_chains.PHASE_TABLES}
        phase_selections = solver_chains.phase_selections(phase_tables, phase_tables["refine"])
    # Supply original indices and attachment rows independently of the
    # derived paths. Cards and searches are already sent in their own arrays.
    phase_sources = {key: table(SOURCE_TABLES[key]) for key in (
        "items", "itemEf", "drinks", "drinkEf", "parks", "produce",
        "custs", "grows", "enchants", "effects", "triggers")}
    data = dict(rows=rows, tops=list(tops_cases()), config=config,
                gimmickMaster=table("ProduceExamGimmickEffectGroup"), gimmickPreDraw=pre_draw,
                manualEffects=manual, searchMaster=searches, cardMaster=cards, poolMaster=pools,
                phaseSelections=phase_selections, phaseSources=phase_sources,
                supportMaster=table("SupportCard"), manualScenes=solver_scenes.manual_scenes(table),
                **(integration.fixtures() if integration is not None else {}))
    out = subprocess.check_output([exe, package, "--effects"], input=json.dumps(data, ensure_ascii=False),
                                  encoding="utf8", timeout=300)
    result = json.loads(out)
    if (len(result["runs"]) != len(rows) or not result["tests"] or not result.get("tops")
            or any(not result.get(key, {}).get("assertions") for key in
                   ("encore", "special", "timers", "forced", "generation", "latte", "equivalent"))):
        raise ValueError("Incomplete solver audit")
    result["sections"] = section_counts(result, integration)
    return result

def alpha_cases():
    # The Refine-only cards are generated, not present in the initial hand.
    cards = [("p_card-00-act-0_001", 0), ("p_card-00-men-0_003", 0), ("p_card-00-act-0_002", 0)]
    for mode in ("Lesson", "Audition", "Tower", "LessonRefine", "AuditionRefine"):
        for tier in (0, 1):
            row = snapshot(2, mode, 2026, cards)
            if mode.endswith("Refine"):
                row.update(settingId="p_exam_setting-refine_global", refineMissions=[])
            yield dict(row, alphaTier=tier, alphaProbe=True)


def check_alpha(exe, package):
    rows = list(alpha_cases())
    items = replay(exe, package, rows)
    for row, value in zip(rows, items, strict=True):
        if "error" in value:
            raise ValueError(f"Cannot evaluate {row['mode']} / {row['alphaTier']}: {value['error']}")
        expected = row["mode"].endswith("Refine")
        value.update(mode=row["mode"], tier=row["alphaTier"], expectedLost=expected,
                     ok=value["lost"] == expected and value["redrawn"] != expected)
    return items

if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Build the standalone snapshot solver with MSVC x64.")
    parser.add_argument("--build-cli", type=Path, required=True, metavar="DIR")
    output = parser.parse_args().build_cli.resolve()
    output.mkdir(parents=True, exist_ok=True)
    print(compile_native(output, CORE / "solver" / "engine", "solve.cpp", "solve.exe"))
