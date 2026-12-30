"""Relations available in MasterTrans for playable modes. Never invent a season or NPC."""
from collections import Counter, defaultdict
from html import escape


TABLES = (
    "Produce", "ProduceGroup", "ProduceSetting", "ExamSetting", "ProduceStepAuditionDifficulty",
    "RefineStepAudition", "RefineSetting", "TutorialProduce", "TutorialProduceStep",
    "ProduceStepLesson", "ProduceExamBattleConfig", "ProduceExamBattleScoreConfig",
    "ProduceExamBattleNpcGroup", "ProduceExamBattleNpcMob", "SeminarExamTransition",
    "Tour", "TourMotion", "TourStageTimeline", "CompetitionStageSectionLock", "CompetitionSeason",
    "Tower", "TowerLayer", "TowerLayerExam", "TowerLayerRank", "ExamContestEmbedProduceCard", "IdolCard",
)
AUDITIONS = ("ProduceStepAuditionDifficulty", "RefineStepAudition", "TutorialProduceStep")
PLANS = {"ProducePlanType_Plan1": 2, "ProducePlanType_Plan2": 3, "ProducePlanType_Plan3": 4}
MODES = ("Lesson", "Audition", "Seminar", "SeminarAudition", "Tower",
         "TourManual", "Competition", "LessonRefine", "AuditionRefine")


def manual_scenes(table):
    configs = {r["id"]: r for r in table("ProduceExamBattleConfig")}
    opponents = defaultdict(list)
    for row in table("ProduceExamBattleNpcGroup"):
        opponents[row["id"]].append(row)
    scenes = []
    for name in AUDITIONS:
        for index, row in enumerate(table(name)):
            if name == "TutorialProduceStep" and not row["stepType"].startswith("ProduceStepType_Audition"):
                continue
            config = configs.get(row.get("produceExamBattleConfigId"), {})
            npcs = opponents.get(row.get("produceExamBattleNpcGroupId"), ())
            scene = dict(row, sourceTable=name, sourceIndex=index,
                         mode="AuditionRefine" if name == "RefineStepAudition" else "Audition",
                         turn=config.get("turn", 0), npcCount=len(npcs),
                         scoreMin=max((npc["scoreMin"] for npc in npcs), default=0),
                         scoreMax=max((npc["scoreMax"] for npc in npcs), default=0),
                         produceExamBattleScoreConfigId=config.get("produceExamBattleScoreConfigId", ""))
            # The native reader has a common scalar interface. Retain the
            # distinction between absent fields and explicit zeroes in YAML.
            defaults = dict(produceId="", stepType="", rankThreshold=0, forceEndScore=0)
            scene["absent"] = [key for key in defaults if key not in row]
            scenes.append({**defaults, **scene})
    return scenes


def audit(table):
    """Check explicit foreign keys. Seminar IDs, tour timeline IDs and
    section locks are not keys into the audition difficulty table.
    """
    names = (*TABLES, "ProduceStepLessonLevel", "ProduceCard", "ProduceItem", "ProduceExamGimmickEffectGroup")
    rows = {name: table(name) for name in names}
    ids = {name: {r["id"] for r in records if "id" in r} for name, records in rows.items()}
    scenes = manual_scenes(rows.__getitem__)
    issues, checks = [], Counter()

    def link(source, index, row, key, target, *, required=False):
        value = row.get(key)
        if not required and not value:
            return
        for ref in value if isinstance(value, list) else [value]:
            checks[target] += 1
            if not ref or ref not in ids[target]:
                issues.append(dict(source=source, index=index, field=key, target=target, id=ref or ""))

    def check_all(name, **fields):
        for i, row in enumerate(rows[name]):
            for key, target in fields.items():
                link(name, i, row, key, target)

    by_source, by_produce, thresholds, turns, caps = (Counter() for _ in range(5))
    by_step, groups, capped = defaultdict(Counter), defaultdict(Counter), []
    for scene in scenes:
        source, i = scene["sourceTable"], scene["sourceIndex"]
        by_source[source] += 1
        thresholds[scene["rankThreshold"]] += 1
        turns[scene["turn"]] += 1
        if source == AUDITIONS[0]:
            link(source, i, scene, "produceId", "Produce", required=True)
            by_produce[scene["produceId"]] += 1
            by_step[scene["produceId"]][scene["stepType"]] += 1
        link(source, i, scene, "produceExamBattleConfigId", "ProduceExamBattleConfig", required=True)
        link(source, i, scene, "produceExamBattleNpcGroupId", "ProduceExamBattleNpcGroup", required=True)
        link(source, i, scene, "produceExamGimmickEffectGroupId", "ProduceExamGimmickEffectGroup")
        link(source, i, scene, "produceItemIds", "ProduceItem")
        groups[source]["withGimmick"] += bool(scene.get("produceExamGimmickEffectGroupId"))
        groups[source]["staticNpc"] += bool(scene.get("isStaticNpcScore"))
        if scene["forceEndScore"] > 0:
            caps[scene["forceEndScore"]] += 1
            capped.append(dict(source=source, index=i, id=scene.get("id", ""), produceId=scene["produceId"],
                               stepType=scene["stepType"], forceEndScore=scene["forceEndScore"]))
    check_all("ProduceExamBattleConfig", produceExamBattleScoreConfigId="ProduceExamBattleScoreConfig")
    check_all("ProduceExamBattleNpcGroup", produceExamBattleNpcMobId="ProduceExamBattleNpcMob")
    check_all("Produce", examSettingId="ExamSetting", produceSettingId="ProduceSetting",
              splitPairProduceId="Produce", selectionMemoryEmbedProduceCardId="ExamContestEmbedProduceCard",
              easyProduceItemIds="ProduceItem")
    check_all("ProduceGroup", produceIds="Produce")
    check_all("RefineSetting", examSettingID="ExamSetting", examContestEmbedProduceCardID="ExamContestEmbedProduceCard")
    check_all("ProduceStepLesson", produceStepLessonLevelId="ProduceStepLessonLevel")
    check_all("TutorialProduce", idolCardId="IdolCard", examSettingId="ExamSetting",
              produceSettingId="ProduceSetting", produceCardIds="ProduceCard")
    check_all("TutorialProduceStep", produceStepLessonId="ProduceStepLesson")
    check_all("SeminarExamTransition", produceIds="Produce")
    check_all("Tour", examSettingId="ExamSetting", tourMotionId="TourMotion", tourStageTimelineId="TourStageTimeline")
    check_all("ExamContestEmbedProduceCard", produceCardIds="ProduceCard")
    tutorials = {(r["tutorialType"], r["idolCardId"]) for r in rows["TutorialProduce"]}
    for i, step in enumerate(rows["TutorialProduceStep"]):
        checks["TutorialProduce"] += 1
        if (step["tutorialType"], step["idolCardId"]) not in tutorials:
            issues.append(dict(source="TutorialProduceStep", index=i, field="idolCardId",
                               target="TutorialProduce", id=step["idolCardId"]))

    def subset(name, *keys):
        return [{k: row[k] for k in keys} for row in rows[name]]

    return dict(total=len(scenes), bySource=dict(by_source), byProduce=dict(by_produce),
                byStep={k: dict(v) for k, v in by_step.items()},
                groups={k: dict(v) for k, v in groups.items()}, thresholds=dict(thresholds), turns=dict(turns),
                forceEndScores=dict(caps), capped=capped, checked=dict(checks), issues=issues,
                inputs={name: len(records) for name, records in rows.items()},
                tutorialSteps=Counter(r["stepType"] for r in rows["TutorialProduceStep"]),
                seminar=subset("SeminarExamTransition", "seminarExamGroupId", "seminarExamId", "isLessonInt", "produceIds"),
                tours=subset("Tour", "id", "examSettingId", "tourMotionId", "tourStageTimelineId"),
                split=[r for r in subset("Produce", "id", "produceSplitType", "splitPairProduceId") if r["splitPairProduceId"]],
                sections=subset("CompetitionStageSectionLock", "grade", "stageType", "sectionTypes"))


def summary(scene):
    n = scene["bySource"]
    yield (f"审查原表共 {scene['total']} 行，普通难度 {n.get(AUDITIONS[0], 0)}、"
           f"TOPS {n.get(AUDITIONS[1], 0)}、教程 {n.get(AUDITIONS[2], 0)}。"
           f"引用核对 {sum(scene['checked'].values())} 次，缺失 {len(scene['issues'])} 处。")
    caps = "、".join(f"{value} 分 {count} 行" for value, count in scene["forceEndScores"].items())
    yield f"提前结束分数 forceEndScore 为正的记录有 {len(scene['capped'])} 行（{caps or '无'}）。仅统计主表元数据。"
    yield (f"另核对研修入口 {len(scene['seminar'])} 条、Tour {len(scene['tours'])} 条、"
           f"竞赛分段锁定规则 {len(scene['sections'])} 条和分段培养关联 {len(scene['split'])} 条。")


def html(scene):
    body = ["<h2>手动场景与主表引用</h2><p>按原表行统计，同一难度 ID 的不同角色、关卡和难度分别保留。"
            "引用通过仅表示查到了相应记录。离线样本和引擎断言另列，未据此推断实战回合或对手分数。</p>",
            "<table><tr><th>来源</th><th>行数</th><th>带机关</th><th>静态对手标记</th></tr>"]
    for name, count in scene["bySource"].items():
        g = scene["groups"][name]
        body.append(f"<tr><td>{escape(name)}</td><td>{count}</td><td>{g['withGimmick']}</td><td>{g['staticNpc']}</td></tr>")
    body.append("</table><p>塔的逐层配置、研修和巡演的完整对局、竞赛赛季与分段回合表仍依赖实际对局数据。"
                "竞赛锁定表只说明分段限制，不提供逐回合安排。</p>")
    for title, records in (("缺失引用", scene["issues"]), ("培养与审查阶段", scene["byStep"].items()),
                           ("教程步骤", scene["tutorialSteps"].items()), ("研修入口", scene["seminar"]),
                           ("巡演与时间轴", scene["tours"]), ("分段培养", scene["split"]),
                           ("竞赛分段限制", scene["sections"]), ("提前结束分数元数据", scene["capped"]),
                           ("输入表行数", scene["inputs"].items()), ("目标表引用次数", scene["checked"].items())):
        body.append(f"<details><summary>{title} · {len(records)}</summary><ul>")
        for row in records:
            pairs = row.items() if isinstance(row, dict) else [row]
            body.append("<li>" + escape(" · ".join(f"{key}={value}" for key, value in pairs)) + "</li>")
        body.append("</ul></details>")
    return "".join(body)
