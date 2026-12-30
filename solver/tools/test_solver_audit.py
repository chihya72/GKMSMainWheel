"""Offline fault cases. No games, Git writes, or network calls."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import solver_audit as audit
import solver_bench as bench
import solver_chains as chains
import solver_coverage as coverage
import solver_scenes as scenes
import solver_update as update


class AuditTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        records = {
            "ProduceExamEffect": [{"id": "e_effect-X"}, {"id": "e_effect-template"}],
            "ProduceExamStatusEnchant": [{"id": "enchant-X", "effects": ["e_effect-X"]}],
            "ProduceItemEffect": [{"id": "p_item_effect-X", "enchant": "enchant-X"}],
            "ProduceItem": [{"id": "item-X", "effects": ["p_item_effect-X"]}],
            "ProduceCard": [{"id": "card-X", "upgradeCount": i} for i in (0, 1)],
            "ProduceExamGimmickEffectGroup": [{"id": "stage-X"}] * 2,
        }
        with patch.object(audit, "read_table", side_effect=lambda path: records.get(path.stem, [])):
            self.master = audit.Master(self.folder)
        self.run_data = {key: dict(ids=list(keys.elements()), errors=[], blocked=[])
                         for key, keys in self.master.keys.items() if key not in audit.LINK_ONLY}

    def check_result(self, *runs, passed=True):
        return self.master.analyze(dict(runs=runs or [self.run_data], tests=[dict(ok=passed)]))

    def test_dormant_does_not_hide_regression(self):
        self.run_data["effects"]["errors"] = [[1, 1, 123, 0]]
        self.assertEqual(audit.classify(self.check_result()), "ok")
        result = self.check_result(passed=False)
        self.assertEqual(audit.classify(result), "needs_core")
        self.assertEqual(result["unsupported"], 1)

    def test_conditional_failure_through_item_chain_with_unchanged_data(self):
        clean = self.run_data
        failed = dict(clean, effects=dict(clean["effects"], errors=[[0, 1, 118, 0]]))
        result = self.check_result(clean, failed)
        self.assertEqual(result["issues"][0]["owners"], ["item-X"])
        self.assertEqual(result["tables"]["effects"]["partial"], 1)
        report = dict(core=audit.classify(result), data="unchanged", current=2, audits=dict(fork=result))
        lines = "\n".join(audit.summary(report))
        self.assertIn("数据无需更新", lines)
        self.assertIn("需要升级插件核心", lines)
        self.assertIn("未支持效果", lines)

    def test_missing_level_and_repeated_stage(self):
        self.run_data["cards"]["ids"].pop()
        self.run_data["gimmicks"]["ids"].pop()
        result = self.check_result()
        self.assertEqual(audit.classify(result), "review")
        self.assertEqual({i["id"] for i in result["issues"]}, {"card-X/1", "stage-X"})

    def test_blocked_is_separate_from_success(self):
        self.run_data["cards"]["blocked"] = [0]
        result = self.check_result()
        self.assertEqual(result["tables"]["cards"]["passed"], 1)
        self.assertEqual(result["tables"]["cards"]["blocked"], 1)
        self.assertEqual(audit.classify(result), "review")

    def test_dangling_reference(self):
        self.master.refs["e_effect-missing"].add("enchant-X")
        self.master.refs["p_card_custom-missing"].add("card-X")
        self.assertEqual({x["table"] for x in self.check_result()["issues"]}, {"effects", "custs"})
        self.assertEqual(audit.classify(self.check_result()), "review")

    def test_template_payloads_are_diagnostic_not_live_paths(self):
        rows = {
            "ProduceExamEffect": [{"id": "e_effect-idle", "chainProduceExamEffectId": "e_effect-bad"},
                                  {"id": "e_effect-bad"}],
            "ProduceCardStatusEnchant": [{"id": "card_enchant-orphan", "triggerCount": 0}],
        }
        with patch.object(audit, "read_table", side_effect=lambda path: rows.get(path.stem, [])):
            self.master = audit.Master(self.folder)
        actual = {k: dict(ids=list(v.elements()), errors=[], blocked=[])
                  for k, v in self.master.keys.items() if k not in audit.LINK_ONLY}
        actual["card_enchants"]["ids"].clear()
        actual["effects"]["errors"] = [[1, 1185, 122, 0]]
        result = self.check_result(actual)
        self.assertEqual(audit.classify(result), "ok")
        self.assertEqual(result["linked"], 0)
        self.assertEqual({i["kind"] for i in result["issues"]}, {"omitted", "unsupported"})
        bad = next(i for i in result["issues"] if i["kind"] == "unsupported")
        self.assertEqual(bad["paths"], [[["effects:e_effect-idle", ""],
                                         ["effects:e_effect-bad", "chainProduceExamEffectId"]]])

    def test_park_reward_tracks_only_granted_level_through_growth(self):
        rows = {
            "RefinePark": [dict(id="park", produceEffectIds=["P"])],
            "ProduceEffect": [dict(id="P", produceRewards=[dict(resourceType="ProduceResourceType_CardCustomize",
                                                                resourceId="p_card_custom-x", resourceLevel=2)])],
            "ProduceCardCustomize": [dict(id="p_card_custom-x", customizeCount=n,
                                          produceCardGrowEffectIds=[f"g_effect-{n}"]) for n in (1, 2)],
            "ProduceCardGrowEffect": [dict(id=f"g_effect-{n}", playProduceExamEffectId=f"e_effect-{n}")
                                      for n in (1, 2)],
            "ProduceExamEffect": [dict(id=f"e_effect-{n}") for n in (1, 2)],
        }
        with patch.object(audit, "read_table", side_effect=lambda path: rows.get(path.stem, [])):
            self.master = audit.Master(self.folder)
        actual = {k: dict(ids=list(v.elements()), errors=[], blocked=[])
                  for k, v in self.master.keys.items() if k not in audit.LINK_ONLY}
        actual["effects"]["errors"] = [[0, 1, 1, 0], [1, 1, 2, 0]]
        result = self.check_result(actual)
        self.assertEqual([i["owners"] for i in result["issues"]], [[], ["park"]])
        self.assertEqual(audit.classify(result), "needs_core")
        graph = result["chains"]
        self.assertEqual(graph["summary"]["park_reward"]["owners"], {"parks": 1})
        self.assertEqual(graph["nodes"]["produce:P"]["links"], [["produceRewards[0].resourceId", "custs:p_card_custom-x/2"]])
        self.assertEqual(graph["inputs"]["RefinePark"], 1)
        rows["ProduceEffect"][0]["produceRewards"][0]["resourceLevel"] = 3
        with patch.object(audit, "read_table", side_effect=lambda path: rows.get(path.stem, [])):
            self.master = audit.Master(self.folder)
        result = self.check_result(actual)
        self.assertEqual(audit.classify(result), "review")
        invalid = [i for i in result["issues"] if i["kind"] == "dangling"]
        self.assertEqual([i["id"] for i in invalid], ["p_card_custom-x/3"])
        self.assertEqual(invalid[0]["references"], ["produce:P.produceRewards[0].resourceId"])

    def test_section_failures_are_listed_and_escaped(self):
        sections = {"redirect": dict(title="重定向<测试>", scenarios=3, assertions=2, failures=1)}
        result = self.master.analyze(dict(runs=[self.run_data], sections=sections,
                                          tests=[dict(section="redirect", case="A<B", ok=False),
                                                 dict(section="redirect", case="C", ok=True)]))
        report = dict(audits={"fork": result}, core=audit.classify(result))
        self.assertEqual(result["sections"], sections)
        self.assertIn("失败样例 A<B", audit.summary(report))
        audit.write_report(self.folder, report)
        html = (self.folder / "index.html").read_text("utf8")
        self.assertIn("重定向&lt;测试&gt;</td><td>3</td><td>2</td><td>1</td><td>A&lt;B", html)
        self.assertIn("orig\\ProduceCustomizeItem.yaml", html)

    def test_scan_and_specialized_verdicts_are_independent(self):
        self.run_data["enchants"].update(hits=[0], misses=[])
        stages = dict(install=True, stack=True, trigger=False, expire=True,
                      reinstall=True, cleanse=None, cleansePreserves=True, sourceInstall=None)
        row = dict(id="enchant-X", status="verified", positive=True, negative=True, boundary=True,
                   stages=stages, detail="</script><img src=x onerror=fail()>")
        section = dict(title="附魔", scenarios=1, assertions=1, failures=0, records=[row])
        result = self.master.analyze(dict(runs=[self.run_data] * 5, sections={"enchant_coverage": section},
                                          tests=[dict(ok=True, case="installed", actual=1, expected=1)]))
        self.assertEqual(result["coverage"]["enchants"][0]["hits"], [0, 1, 2, 3, 4])
        summary = result["validation"]["enchant_coverage/enchants"]
        self.assertEqual(summary["counts"]["verified"], 0)
        self.assertEqual(summary["counts"]["executed"], 1)
        self.assertEqual(summary["stages"]["trigger"]["pending"], 1)
        self.assertEqual(summary["stages"]["cleanse"]["na"], 1)
        self.assertEqual(summary["stages"]["cleansePreserves"]["tested"], 1)
        self.assertEqual(section["records"][0]["status"], "verified")
        page = coverage.html(result)
        payload = json.loads(page.split('data-rows>', 1)[1].split("</script>", 1)[0])
        self.assertEqual(payload["rows"][0]["detail"], row["detail"])
        self.assertEqual(payload["rows"][0]["scan"], 5)
        self.assertNotIn("<img src=x", page)
        for word in ("data-query", "data-status", "data-stage", "data-scope", "净化保留附魔"):
            self.assertIn(word, page)
        del result["validation"]
        self.assertEqual(coverage.html(result), "")

    def test_failed_record_without_failed_assertion_affects_classification(self):
        section = dict(title="读回", scenarios=0, assertions=0, failures=0,
                       records=[dict(id="Tower/restore", status="failed", detail="恢复异常")])
        result = self.master.analyze(dict(runs=[self.run_data], sections=dict(restore_coverage=section), tests=[]))
        self.assertEqual(result["failures"], [])
        self.assertEqual(audit.classify(result), "needs_core")
        group = result["validation"]["restore_coverage/restore"]
        self.assertEqual((group["total"], group["master"], group["counts"]["failed"]), (1, None, 1))
        self.assertIn("专项记录失败 Tower/restore · 恢复异常", audit.summary({"audits": {"fork": result}}))

    def test_invocation_is_not_a_hit_or_a_value_check(self):
        first = self.run_data
        first["gimmicks"].update(priorities=[1, 2], hits=[], misses=[0, 1])
        second = dict(first, gimmicks=dict(first["gimmicks"], hits=[1], misses=[0]))
        result = self.master.analyze(dict(runs=[first, second], tests=[
            dict(case="block", actual=33, expected=33, ok=True), dict(case="smoke", ok=True)]))
        record = result["tables"]["gimmicks"]
        self.assertEqual((record["called"], record["matched"], record["unmatched"]), (2, 1, 1))
        self.assertEqual((record["passed"], record["blocked"], record["failed"]), (1, 0, 0))
        self.assertEqual(result["coverage"]["gimmicks"][1],
                         dict(index=1, id="stage-X", priority=2, hits=[1], misses=[0]))
        self.assertEqual(result["verified"], 1)
        self.assertEqual(audit.classify(result), "ok")
        audit.write_report(self.folder, dict(audits={"fork": result}, core="ok", samples=1,
                           reference=dict(state="unverified"), data="unchanged", current=2,
                           merged={"fork": [{"goalMode": 1}]}, vs_live={}))
        html = (self.folder / "index.html").read_text("utf8")
        for phrase in ("调用无异常 2 条", "始终未命中 1 条", "已核实的断言结果（1 项）", "达标 1", "尚未核实线上版本"):
            self.assertIn(phrase, html)
        self.assertNotIn("数据无需更新", html)
        failed = dict(status="failed", data="unchanged", current=2, reference=dict(state="matched"))
        self.assertNotIn("无需更新", "".join(audit.summary(failed)))

    def test_partial_error_overrides_predicate_hit(self):
        first = self.run_data
        first["enchants"].update(hits=[0], misses=[])
        bad = dict(first, enchants=dict(first["enchants"], errors=[[0, 123, 3, 0]], hits=[]))
        result = self.check_result(first, bad)
        self.assertEqual(result["tables"]["enchants"]["matched"], 0)
        self.assertEqual(result["tables"]["enchants"]["partial"], 1)
        self.assertEqual(audit.classify(result), "needs_core")
        bad["enchants"]["hits"] = [0]
        with self.assertRaisesRegex(ValueError, "Conflicting"):
            self.check_result(first, bad)

    def test_three_objectives_on_same_positions(self):
        rows = list(bench.cases())
        self.assertEqual(len(rows), 3 * len(list(bench.positions())))
        self.assertTrue(any(row["drinkList"] for row in rows))
        self.assertTrue(any(row.get("refineMissions") and row["goalMode"] == 1 for row in rows))
        for ordinary, reserve, goal in zip(rows[::3], rows[1::3], rows[2::3], strict=True):
            self.assertEqual(ordinary["goalMode"], 0)
            self.assertEqual(ordinary["target"], 0)
            self.assertEqual(reserve, dict(ordinary, goalMode=2))
            self.assertEqual(goal, dict(ordinary, goalMode=1, target=goal["target"]))
            self.assertGreater(goal["target"], 0)
            if goal["mode"] == "LessonRefine":
                self.assertEqual(goal["target"], 18)
            if goal["mode"] == "Lesson":
                self.assertEqual(goal["target"], goal["limitBorder"])
            if goal["mode"] == "AuditionRefine":
                self.assertEqual(goal["target"], 79845)

    def test_manual_modes_and_plan_enum(self):
        positions = list(bench.positions())
        self.assertEqual({p["mode"] for p in positions}, set(scenes.MODES))
        self.assertEqual([row["planType"] for row in positions[:16]], [2]*4+[3]*4+[4]*4+[2]*4)
        for row in positions:
            for card in row["cards"].values():
                family = int(card["id"].split("-")[1])
                if family:
                    self.assertEqual(row["planType"], family + 1)
            if row["mode"] == "Competition":
                self.assertEqual(row["competitionSectionByTurn"], [0] * row["limitTurn"])
                self.assertEqual(row["competitionIdolCount"], 1)
                self.assertEqual(row["competitionSectionIndex"], 0)
        for mode in ("Seminar", "SeminarAudition", "TourManual", "Competition"):
            self.assertEqual({row["planType"] for row in positions if row["mode"] == mode}, {2, 3, 4})
        self.assertEqual(list(bench.positions(["new/1"], {"new": 4}))[-1]["planType"], 4)

    def test_first_place_includes_ties_and_estimates_use_upper_limit(self):
        row = dict(limitTurn=3, turn=2, auditionNpcDataList=[dict(currentScore=3, scoreList=[3, 4, 5]),
                                                           dict(currentScore=1, scoreMin=10, scoreMax=20)])
        self.assertEqual(bench.opponent_target(row), 20)
        self.assertEqual(bench.opponent_target(dict(row, mode="Audition", clearBorder=2)), 12)
        self.assertEqual(bench.opponent_target(dict(row, mode="AuditionRefine", clearBorder=2)), 20)
        self.assertEqual(bench.opponent_target(dict(row, mode="Audition", clearBorder=3)), 0)
        row["auditionNpcDataList"][1].update(scoreList=[1, 2, 3])
        self.assertEqual(bench.opponent_target(row), 12)
        self.assertEqual(bench.opponent_target(dict(row, isStaticNpcScore=True)), 3)
        final = next(p for p in bench.positions() if p.get("refineMissions"))
        self.assertEqual(final["judgeParameter"], bench.opponent_target(final) - 1)
        self.assertEqual(sum(final["judgeParameter" + stat] for stat in ("Vocal", "Dance", "Visual")),
                         final["judgeParameter"])

    def test_tops_failure_visible_in_report(self):
        tops = dict(sections=10, missions=99, split=27, cardPlays=40, customizations=400, assertions=1)
        result = self.master.analyze(dict(runs=[self.run_data], tops=tops,
                                          tests=[{"case": "TOPS alpha draw", "ok": False}]))
        self.assertEqual(audit.classify(result), "needs_core")
        audit.write_report(self.folder, dict(audits={"fork": result}, core="needs_core"))
        html = (self.folder / "index.html").read_text("utf8")
        self.assertIn("TOPS 专项共 1 项，失败 1 项", html)
        self.assertIn("TOPS alpha draw", html)

    def test_regressive_candidate_is_ineligible_even_when_scores_improve(self):
        good = self.check_result()
        bad = self.check_result(passed=False)
        packs = dict.fromkeys(("live", "fork", "upstream"), (1, 91, 27, b""))
        scores = {key: [dict(score=i, hp=1)] for i, key in enumerate(packs)}
        with patch.object(update.bench, "card_names", return_value={}):
            self.assertEqual(update.choose(packs, scores, dict(fork=good, upstream=bad)), "fork")
            with self.assertRaises(ValueError):
                update.choose(packs, scores, dict(fork=bad, upstream=bad))

    def test_encore_summary_is_not_a_blanket_pass(self):
        report = self.master.analyze(dict(runs=[self.run_data],
            encore=dict(assertions=1, scenarios=2, automaticPlays=3, alphaPlays=1, missionChecks=2, checkpoints=4),
            tests=[dict(case="TOPS encore count", ok=False, table="effects", id="e_effect-X")]))
        lines = audit.summary(dict(audits={"fork": report}))
        self.assertTrue(any("再演专项覆盖 2 个局面" in x and "失败 1 项" in x and "3 次自动出牌" in x for x in lines))
        self.assertEqual(audit.classify(report), "needs_core")


class SelectionTests(unittest.TestCase):
    def setUp(self):
        self.effect = dict(id="a", effectType="ProduceExamEffectType_ExamCardMove",
                           pickRangeType="ProducePickRangeType_Select", pickCountMin=0,
                           pickCountMax=2, produceCardSearchId="search")
        self.search = dict(id="search", cardPositionType="ProduceCardPositionType_Hand")

    def test_multiple_slots_and_distinct_manual_modes(self):
        effects = [
            self.effect,
            dict(self.effect, id="b", pickCountMax=1, pickRangeType2="ProducePickRangeType_Select",
                 pickCountMin2=2, pickCountMax2=2, produceCardSearchId2="search"),
            dict(self.effect, id="c", pickCountMin=1, pickCountMax=3),
            dict(self.effect, id="d", pickRangeType="ProducePickRangeType_Random"),
            dict(self.effect, id="e", pickRangeType="ProducePickRangeType_All"),
            dict(self.effect, id="f", pickRangeType="ProducePickRangeType_Unknown"),
            dict(id="select-name-is-not-a-picker", effectType="ProduceExamEffectType_ExamBlock"),
        ]
        report = audit.selection_report(bench.selection_specs(effects, [self.search]))
        self.assertEqual(report["modes"], dict(Select=3, Random=1, All=1, Unknown=1))
        self.assertEqual(report["effects"], 6)
        self.assertEqual(report["fewer"], 3)
        self.assertEqual(report["optional"], 2)
        self.assertEqual(report["multiple"], 3)
        self.assertEqual(report["flexibleMultiple"], 2)
        self.assertEqual(report["mandatoryMultiple"], 1)
        self.assertEqual(report["ranges"], {"0–2": 1, "0–1": 1, "1–3": 1, "2–2": 1})
        self.assertIsNone(report["changes"])

    def test_pick_changes_include_filters_ignore_descriptions_and_escape_ids(self):
        yaml = "- id: search\n  cardPositionType: ProduceCardPositionType_Hand\n  produceDescriptions:\n  - text: "
        self.assertEqual(audit.parse_table(yaml + "A"), audit.parse_table(yaml + "B"))
        old = bench.selection_specs([self.effect, dict(self.effect, id="obsolete")], [self.search])
        new = bench.selection_specs([dict(self.effect, pickCountMax=3), dict(self.effect, id="<new>")],
                                    [dict(self.search, limitCount=2)])
        report = audit.selection_report(new, old)
        self.assertEqual(report["changes"]["added"][0]["id"], "<new>")
        self.assertEqual(report["changes"]["removed"][0]["id"], "obsolete")
        edits = report["changes"]["changed"][0]["fields"]
        self.assertEqual(edits["search.limitCount"], [None, 2])
        self.assertEqual(edits["pickCountMax"], [2, 3])
        html = audit.selection_html(report)
        self.assertIn("&lt;new&gt;", html)
        self.assertNotIn("<new>", html)
        self.assertIn("search.limitCount", html)
        self.assertIn("0–3", html)

    def test_no_local_previous_master_is_not_zero_changes(self):
        tables = dict(effects=[self.effect], searches=[self.search])
        with patch.object(update, "git", return_value="latest"):
            result = update.selection_history(Path("sample"), tables)
        self.assertIsNone(result["changes"])
        self.assertEqual(result["multiple"], 1)
        self.assertIn("未取得上一版主表", "".join(audit.summary(dict(selections=result))))

    def test_non_main_slots_and_indirect_effects_keep_the_actual_phase(self):
        effect = dict(self.effect, pickRangeType2="ProducePickRangeType_Select",
                      produceCardSearchId2="second", pickCountMin2=1, pickCountMax2=1)
        tables = dict(effects=[effect, dict(id="relay", chainProduceExamEffectIds=["a"])],
                      searches=[self.search, dict(id="second", limitCount=1)],
                      items=[dict(id="I", name="<board>", produceItemEffectIds=["IE"])],
                      itemEf=[dict(id="IE", produceExamStatusEnchantId="E")],
                      enchants=[dict(id="E", produceExamTriggerId="T", produceExamEffectIds=["relay"]),
                                dict(id="orphan", produceExamTriggerId="T", produceExamEffectIds=["a"])],
                      triggers=[dict(id="T", phaseTypes=["ProduceExamPhaseType_ExamStartTurn",
                                                        "ProduceExamPhaseType_ExamPlayCountInterval"],
                                     phaseValues=[5])],
                      cards=[dict(id="C", upgradeCount=0, moveEffectTriggerType="ProduceCardMoveEffectTriggerType_Hand",
                                  moveProduceExamEffectIds=["a"])])
        rows = chains.phase_selections(tables)
        self.assertEqual(len({r["key"] for r in rows}), 6)
        self.assertEqual({r["phase"] for r in rows}, {"ExamStartTurn", "ExamPlayCountInterval", "MoveHand"})
        self.assertEqual({r["id"] for r in rows}, {"C", "I"})
        sample = next(row for row in rows if row["phase"] == "ExamPlayCountInterval" and row["slot"] == 2)
        self.assertEqual((sample["trigger"], sample["enchant"], sample["phaseValues"]), ("T", "E", [5]))
        self.assertEqual((sample["search"], sample["minimum"], sample["maximum"]), ("second", 1, 1))
        self.assertEqual(sample["path"][-2]["field"], "chainProduceExamEffectIds[0]")
        tables["items"].insert(0, dict(id="unrelated"))
        moved = chains.phase_selections(tables)
        self.assertEqual({r["key"] for r in moved}, {r["key"] for r in rows})
        self.assertEqual(next(r["index"] for r in moved if r["id"] == "I"), 1)
        self.assertEqual(update.phase_changes(moved, rows), dict(added=[], removed=[], changed=[]))
        tables["searches"][1] = dict(id="second", limitCount=2)
        changed = chains.phase_selections(tables)
        changes = update.phase_changes(changed, moved)
        self.assertIn("path", changes["changed"][0]["fields"])
        page = audit.phase_html(dict(phaseSelections=changed, phaseChanges=changes), {})
        self.assertIn("filters.second.limitCount", page)
        self.assertIn("&lt;board&gt;", page)
        self.assertNotIn("<board>", page)

    def test_reward_filter_identifies_customized_owner_not_manual_target(self):
        tables = dict(cards=[dict(id="owner", name="完成度α", upgradeCount=up) for up in (0, 1)]
                             + [dict(id="candidate", upgradeCount=0)],
                      parks=[dict(id="P", produceEffectIds=["reward"])],
                      produce=[dict(id="reward", produceCardSearchId="scope", produceRewards=[
                          dict(resourceType="ProduceResourceType_CardCustomize", resourceId="U", resourceLevel=1)])],
                      searches=[dict(id="scope", produceCardIds=["owner"], upgradeCounts=[1]),
                                dict(self.search, produceCardIds=["candidate"])],
                      custs=[dict(id="U", customizeCount=n, produceCardGrowEffectIds=["G"]) for n in (1, 2)],
                      grows=[dict(id="G", playProduceExamEffectId="a")], effects=[self.effect])
        row, = chains.phase_selections(tables)
        self.assertEqual((row["table"], row["id"], row["level"], row["phase"]), ("cards", "owner", 1, "Play"))
        self.assertEqual((row["park"], row["customize"], row["customizeCount"]), ("P", "U", 1))
        self.assertEqual(row["targets"], ["candidate"])
        self.assertEqual(row["path"][1]["field"], "produceRewards[0].resourceId")
        tables["searches"][0] = dict(id="scope", produceCardIds=[])
        generic, = chains.phase_selections(tables)
        self.assertEqual((generic["table"], generic["id"]), ("parks", "P"))

    def test_phase_evidence_stays_on_one_owner_and_ui_is_explicit(self):
        tables = dict(drinks=[dict(id="pdrink_01-3-015", produceDrinkEffectIds=["D"]),
                              dict(id="other", produceDrinkEffectIds=["D"])],
                      drinkEf=[dict(id="D", produceExamEffectId="a")],
                      effects=[self.effect], searches=[self.search])
        rows = chains.phase_selections(tables)
        self.assertEqual(len(rows), 2)
        self.assertTrue(all(r["phase"] == "Drink" for r in rows))
        selections = dict(phaseSelections=rows, phaseChanges=None)
        checks = [dict(section="selector_phases", sourceKey=rows[0]["key"], phase="Drink", id="a"),
                  dict(section="pick_coverage", sourceKey=rows[1]["key"], phase="Drink", id="a")]
        page = audit.phase_html(selections, dict(checks=checks))
        self.assertEqual(page.count("通过 1 项断言"), 1)
        self.assertEqual(page.count("无该路径断言"), 1)
        self.assertIn("香草丝绒拿铁", page)
        self.assertIn("仍需实机核对", page)
        self.assertIn("没有可比较", page)
        checks.append(dict(section="selector_phases", sourceKey=rows[1]["key"], phase="Drink", id="a",
                           evidence="sourcePool"))
        pools = audit.phase_html(selections, dict(checks=checks))
        self.assertEqual(pools.count("时机专项通过 1 项断言"), 1)
        self.assertEqual(pools.count("字段与候选池通过 1 项断言"), 1)
        self.assertEqual(pools.count("未单独验证触发流程"), 1)

    def test_selector_tracks_following_commands_without_crossing_the_next_pick(self):
        tables = dict(drinks=[dict(id="drink", produceDrinkEffectIds=["one","two","three","four"])],
                      drinkEf=[dict(id=k, produceExamEffectId=v) for k, v in
                               zip(("one","two","three","four"), ("a","cost","b","bonus"))],
                      searches=[self.search], effects=[self.effect,dict(self.effect,id="b"),
                               dict(id="cost",effectType="Cost"),dict(id="bonus",effectType="Bonus")])
        before = chains.phase_selections(tables)
        self.assertEqual(len(before), 2)
        by_effect = {row["effect"]:[c["id"] for c in row["path"][0]["followingCommands"]] for row in before}
        self.assertEqual(by_effect, {"a":["cost"],"b":["bonus"]})
        tables["effects"][2]["effectType"] = "ChangedCost"
        after = chains.phase_selections(tables)
        changes = update.phase_changes(after, before)
        self.assertEqual([r["after"]["effect"] for r in changes["changed"]], ["a"])
        self.assertIn("同一来源的后续效果", audit.phase_html(dict(phaseSelections=after),{}))

    def test_turn_timers_and_gimmicks_are_not_source_card_plays(self):
        tables = dict(effects=[self.effect,
                               dict(id="D", effectType="ProduceExamEffectType_ExamEffectTimerEndTurn",
                                    chainProduceExamEffectId="a")],
                      cards=[dict(id="C", upgradeCount=0, playEffects=[dict(produceExamEffectId="D")])],
                      gimmicks=[dict(id="G", priority=i, produceExamEffectId="a") for i in (1, 2)])
        rows = chains.phase_selections(tables)
        self.assertEqual({r["phase"] for r in rows}, {"ExamEndTurnTimer", "Gimmick"})
        self.assertEqual(len({r["key"] for r in rows}), 3)
        self.assertEqual(chains.phase_selections(dict(effects=[], searches=[])), [])

    def test_selection_headers_are_tracked_and_latte_search_is_reported(self):
        self.assertTrue({"SelectionMatch.hpp", "SelectionSearch.inl", "solver_latte_probe.hpp"} <= update.local_inputs().keys())
        latte = dict(scenarios=2, assertions=9, generatedCards=0, enrichedCards=0, replays=2, rejections=0,
                     selectionPairs=49, selectionSearches=1, selectionLimits=2, selectionTrials=54)
        item = dict(tables={}, rows=0, scenarios=2, assertions=9, issues=[], unsupported=0, latte=latte,
                    failures=[{"case": "TOPS latte selection test"}])
        lines = audit.summary(dict(audits={"fork": item}))
        self.assertTrue(any("49 个合法组合" in x and "54 次选牌" in x and "失败 1 项" in x for x in lines))


class SceneTests(unittest.TestCase):
    def setUp(self):
        shared = dict(rankThreshold=3, produceExamBattleConfigId="cfg", produceExamBattleNpcGroupId="npc")
        row = dict(shared, id="x", produceId="P", stepType="ProduceStepType_AuditionMid1",
                   forceEndScore=900, produceExamGimmickEffectGroupId="g")
        self.data = dict(
            Produce=[dict(id="P", produceSplitType="ProduceSplitType_Unknown", splitPairProduceId="")],
            ProduceStepAuditionDifficulty=[row, dict(row, stepType="ProduceStepType_AuditionFinal", forceEndScore=0)],
            RefineStepAudition=[dict(shared, id="ref", rankThreshold=1)],
            TutorialProduce=[dict(tutorialType="start", idolCardId="idol")],
            TutorialProduceStep=[dict(tutorialType="start", idolCardId="idol", stepType="ProduceStepType_Refresh"),
                                 dict(shared, tutorialType="start", idolCardId="idol",
                                      stepType="ProduceStepType_AuditionFinal", forceEndScore=0)],
            IdolCard=[dict(id="idol")],
            ProduceExamBattleConfig=[dict(id="cfg", turn=9, produceExamBattleScoreConfigId="score")],
            ProduceExamBattleScoreConfig=[dict(id="score", parameter=0), dict(id="score", parameter=100)],
            ProduceExamBattleNpcGroup=[dict(id="npc", scoreMin=700, scoreMax=900),
                                       dict(id="npc", scoreMin=680, scoreMax=920)],
            ProduceExamGimmickEffectGroup=[dict(id="g")])

    def table(self, name):
        return self.data.get(name, [])

    def test_keeps_source_rows_and_does_not_invent_refine_or_tutorial_fields(self):
        rows = scenes.manual_scenes(self.table)
        self.assertEqual(len(rows), 4)
        self.assertEqual([r["sourceIndex"] for r in rows], [0, 1, 0, 1])
        self.assertEqual([r["turn"] for r in rows], [9]*4)
        self.assertEqual((rows[0]["scoreMin"], rows[0]["scoreMax"], rows[0]["npcCount"]), (700, 920, 2))
        self.assertEqual(rows[2]["absent"], ["produceId", "stepType", "forceEndScore"])
        self.assertEqual(rows[3]["absent"], ["produceId"])
        self.assertNotIn("forceEndScore", self.data["RefineStepAudition"][0])
        audit_row = scenes.audit(self.table)
        self.assertEqual(audit_row["issues"], [])
        self.assertEqual(audit_row["forceEndScores"], {900: 1})
        self.assertEqual(audit_row["bySource"]["ProduceStepAuditionDifficulty"], 2)
        self.assertIn("提前结束分数元数据", scenes.html(audit_row))

    def test_reports_broken_refs_even_with_shared_ids(self):
        self.data["ProduceStepAuditionDifficulty"][1]["produceExamGimmickEffectGroupId"] = "bad<g>"
        self.data["ProduceExamBattleScoreConfig"].clear()
        self.data["Tour"] = [dict(id="tour", tourStageTimelineId="timeline",
                                  examSettingId="setting", tourMotionId="motion")]
        result = scenes.audit(self.table)
        self.assertEqual({r["target"] for r in result["issues"]},
                         {"ProduceExamGimmickEffectGroup", "ProduceExamBattleScoreConfig",
                          "TourMotion", "TourStageTimeline", "ExamSetting"})
        self.assertIn("bad&lt;g&gt;", scenes.html(result))
        self.assertEqual(next(r["index"] for r in result["issues"] if r["id"] == "bad<g>"), 1)


class CoverageTests(unittest.TestCase):
    @staticmethod
    def row(name, status="verified", **kwargs):
        return dict(id=name, status=status, positive=True, negative=True, boundary=True, **kwargs)

    def test_priority_and_duplicate_status_are_not_merged_by_id(self):
        tables = {"gimmicks": [dict(id="A", priority=i) for i in (1, 2, 3)]}
        section = {"records": [self.row("A", priority=2), self.row("A", "failed", priority=1),
                               self.row("A", priority=1), self.row("A", priority=91)]}
        results, report = coverage.collect(dict(gimmick_coverage=section), tables, {}, audit.TABLES)
        group = report["gimmick_coverage/gimmicks"]
        self.assertEqual((group["total"], group["reported"], group["extras"], group["repeats"]), (3, 2, 1, 1))
        self.assertEqual(group["missing"][0]["priority"], 3)
        self.assertEqual((group["counts"]["verified"], group["counts"]["failed"]), (1, 1))
        self.assertTrue(results["gimmick_coverage"]["records"][2]["repeat"])

    def test_mixed_lifecycle_counts_only_compiled_card_enchants(self):
        tables = {"enchants": [dict(id="E")], "card_enchants": [dict(id="C"), dict(id="unused")],
                  "cards": [dict(id="X", upgradeCount=1, produceCardStatusEnchantId="C")],
                  "effects": [dict(id="F", effectType="ProduceExamEffectType_ExamStatusEnchant",
                                   produceExamStatusEnchantId="E")]}
        stages = dict(install=True, trigger=True, stack=True, expire=True, cleanse=None, reinstall=True)
        raw = dict(enchant_coverage=dict(records=[self.row("E", stages=stages),
                                                self.row("C", table="card_enchants", stages=dict(stages, stack=None))]))
        sections, report = coverage.collect(raw, tables, {"card_enchants": {"ids": ["C"]}}, audit.TABLES)
        group = report["enchant_coverage/card_enchants"]
        self.assertEqual((group["master"], group["total"], group["counts"]["verified"]), (2, 1, 1))
        self.assertEqual(group["stages"]["stack"]["na"], 1)
        self.assertEqual(group["stages"]["sourceInstall"]["unknown"], 1)
        self.assertEqual([r["sourceIds"] for r in sections["enchant_coverage"]["records"]], [["F"], ["X/1"]])

    def test_manual_secondary_slot_and_missing_results_have_explicit_denominators(self):
        select = "ProducePickRangeType_Select"
        tables = dict(effects=[dict(id="A", pickRangeType=select, pickRangeType2=select),
                               dict(id="B", pickRangeType2=select), dict(id="X", produceCardSearchId="S")],
                      searches=[dict(id="S")], triggers=[dict(id="T")], lessons=[dict(id="L")])
        raw = dict(pick_coverage=dict(records=[self.row("A", "executed"), self.row("B", "unmatched")]),
                   search_coverage=dict(records=[self.row("S", "unsupported")]),
                   trigger_coverage=dict(records=[self.row("T", "verified")]),
                   lesson_coverage=dict(scenarios=0, assertions=1))
        raw["trigger_coverage"]["records"][0]["positive"] = False
        _, report = coverage.collect(raw, tables, {}, audit.SOURCE_TABLES)
        self.assertEqual(report["pick_coverage/effects"]["total"], 2)
        self.assertEqual(report["pick_coverage/effects"]["counts"]["unmatched"], 1)
        self.assertEqual(report["search_coverage/searches"]["counts"]["unsupported"], 1)
        self.assertEqual(report["trigger_coverage/triggers"]["counts"]["executed"], 1)
        self.assertEqual(report["lesson_coverage/lessons"]["missing"][0]["id"], "L")
        self.assertEqual(report["lesson_coverage/lessons"]["reported"], 0)


class ChainTests(unittest.TestCase):
    def setUp(self):
        self.tables = dict(
            cards=[dict(id="C", name="A<B", upgradeCount=0, playEffects=[]),
                   dict(id="C", name="A<B", upgradeCount=1, playEffects=[
                       dict(produceExamEffectId="enc", isOncePlayEffect=True)])],
            effects=[dict(id="enc", effectType="ProduceExamEffectType_ExamStatusEnchantEncore",
                          effectTurn=-1, effectCount=2, produceExamStatusEnchantId="E"),
                     dict(id="delay", effectType="ProduceExamEffectType_ExamEffectTimerEndTurn",
                          effectValue1=0, chainProduceExamEffectIds=["force", "enc"]),
                     dict(id="force", effectType="ProduceExamEffectType_ExamForcePlayCardSearchWithCost",
                          produceCardSearchId="S"),
                     dict(id="fake-Encore", effectType="ProduceExamEffectType_ExamBlock")],
            enchants=[dict(id="E", produceExamTriggerId="T", produceExamEffectIds=["force"])],
            triggers=[dict(id="T", phaseTypes=["ProduceExamPhaseType_ExamTurnInterval"], phaseValues=[2])],
            items=[dict(id="I", produceItemEffectIds=["IE"], skills=[dict(produceItemEffectId="IE")])],
            itemEf=[dict(id="IE", produceEffectId="P", effectCount=2, effectCountPerTurn=1)],
            produce=[dict(id="P", produceExamStatusEnchantId="E")],
            drinks=[dict(id="D", produceDrinkEffectIds=["DE"])],
            drinkEf=[dict(id="DE", produceExamEffectId="delay")],
            searches=[dict(id="S", isSelf=True, produceCardIds=["C"])],
            grows=[dict(id="replace", targetPlayProduceExamEffectIds=["enc"])]
        )

    def test_distinct_levels_nested_effects_and_search_exclusion(self):
        result = dict(runs=[dict(triggers=dict(ids=["T"], hits=[0], errors=[], blocked=[]),
                                effects=dict(ids=["enc", "delay", "force"], errors=[], blocked=[]))],
                      tests=[dict(case="one variant", ok=True, expected=1, actual=1, table="cards", id="C/1")])
        inv = chains.inventory(self.tables, result)
        s = inv["summary"]
        self.assertEqual(s["encore"]["records"], 1)
        self.assertEqual(s["encore"]["owners"], {"cards": 1, "drinks": 1})
        self.assertEqual(s["encore"]["tested"], 0)
        self.assertEqual(s["once"]["tested"], 1)
        self.assertEqual(s["force"]["owners"], {"cards": 1, "drinks": 1, "items": 1})
        self.assertEqual(s["force"]["indirect"], 4)
        self.assertEqual(s["interval"]["hits"], 1)
        self.assertEqual(inv["nodes"]["items:I"]["evidence"], ["仅引用"])
        self.assertNotIn("cards:C/0", inv["nodes"])
        self.assertNotIn("grows:replace", inv["nodes"])
        page = chains.html(inv)
        for v in ("A&lt;B", "effectTurn=-1", "phaseValues=[2]", "chainProduceExamEffectIds[1]",
                  "effectCountPerTurn=1", "effectValue1=0", "有专项断言", "条件命中", "isSelf=True"):
            self.assertIn(v, page)

    def test_skill_memory_and_customization_attachments(self):
        self.tables.update(skills=[dict(id="K", level=3, produceEffectId2="P")],
                           custs=[dict(id="U", customizeCount=2, produceCardGrowEffectIds=["G"])],
                           grows=[dict(id="G", playProduceExamEffectId="delay")])
        inv = chains.inventory(self.tables, {}, [dict(id="refine", produceCardId="C", produceCardCustomizeIds=["U"])],
                               [dict(id="MA", skillId="K", level=3), dict(id="wrong", skillId="K", level=2)])
        self.assertEqual(inv["summary"]["timer"]["owners"], {"drinks": 1, "cards": 2})
        self.assertEqual(inv["nodes"]["skills:K/3"]["params"]["memoryAbilities"], ["MA"])
        self.assertEqual(inv["nodes"]["custs:U/2"]["evidence"], ["仅引用"])

    def test_custom_item_and_zero_count_growth_have_full_paths(self):
        self.tables.update(customItems=[dict(id="prior"), dict(id="next", produceEffectIds=["P"])],
                           custs=[dict(id="U", customizeCount=1, produceCardGrowEffectIds=["G"])],
                           grows=[dict(id="G", produceCardStatusEnchantId="Z"), dict(id="R", value=2)],
                           card_enchants=[dict(id="Z", triggerCount=0, produceExamTriggerId="T",
                                               produceCardGrowEffectIds=["R"])])
        self.tables["cards"][1]["produceCardCustomizeIds"] = ["U"]
        inv = chains.inventory(self.tables, {}, item_relations=[
            dict(parentProduceCustomizeItemId="prior", childProduceCustomizeItemId="next")])
        self.assertEqual(inv["summary"]["card_count"]["records"], 0)
        self.assertEqual(inv["summary"]["growth"]["owners"], {"cards": 1})
        self.assertEqual(inv["nodes"]["customItems:prior"]["links"], [])
        self.assertEqual(inv["nodes"]["customItems:next"]["params"]["parentProduceCustomizeItemIds"], ["prior"])
        self.assertEqual(inv["nodes"]["card_enchants:Z"]["links"],
                         [["produceExamTriggerId", "triggers:T"], ["produceCardGrowEffectIds[0]", "grows:R"]])
        self.assertEqual(inv["groups"]["growth"][0]["paths"][0][0], ["cards:C/1", ""])
        self.assertEqual(inv["nodes"]["customItems:next"]["evidence"], ["仅引用"])
        self.assertEqual(inv["summary"]["custom_item"]["tested"], 0)
        page = chains.html(inv)
        for phrase in ("triggerCount=0", "value=2", "parentProduceCustomizeItemIds", "produceEffectIds[0]"):
            self.assertIn(phrase, page)

    def test_support_owner_and_skill_level_are_distinct_from_playing_card(self):
        self.tables.update(supports=[dict(id="SC", name="S<&", upgradeProduceCardSearchId="S")],
                           skills=[dict(id="K", level=i, produceEffectId1="P") for i in (1, 2)])
        self.tables["items"][0]["originSupportCardId"] = "SC"
        self.tables["cards"][1]["originSupportCardId"] = "SC"
        levels = {"SupportCardProduceSkillLevelVisual": [
            dict(supportCardId="SC", produceSkillId="K", produceSkillLevel=2, supportCardLevel=41, order=3)]}
        inv = chains.inventory(self.tables, {}, support_levels=levels)
        self.assertEqual(inv["dangling"], [])
        self.assertNotIn("supports", inv["summary"]["force"]["owners"])
        self.assertEqual({link[1] for link in inv["nodes"]["supports:SC"]["links"]},
                         {"searches:S", "cards:C/1", "items:I", "skills:K/2"})
        self.assertNotIn("cards:C/0", inv["nodes"])
        page = chains.html(inv)
        for phrase in ("S&lt;&amp;", "supportCardLevel=41", "originSupportCardId=SC", "K/2"):
            self.assertIn(phrase, page)
        self.assertNotIn("S<&", page)

    def test_gimmick_search_and_missing_source_are_not_silently_dropped(self):
        self.tables.update(gimmicks=[dict(id="S1", priority=12, fieldStatusProduceCardSearchId="S")],
                           customItems=[dict(id="CI", produceEffectIds=["missing"])])
        inv = chains.inventory(self.tables, {})
        self.assertEqual(inv["nodes"]["gimmicks:S1/12"]["links"], [["fieldStatusProduceCardSearchId", "searches:S"]])
        self.assertEqual(inv["dangling"], [dict(owner="customItems:CI", field="produceEffectIds[0]",
                                               table="produce", id="missing")])
        self.assertEqual(inv["summary"]["gimmick_search"]["owners"], {"gimmicks": 1})

    def test_orphan_template_and_cycle(self):
        self.tables["drinks"] = []
        self.tables["effects"][1]["chainProduceExamEffectIds"].append("delay")
        inv = chains.inventory(self.tables, {})
        timer = inv["groups"]["timer"][0]
        self.assertEqual(timer["paths"], [])
        self.assertEqual(timer["templates"][0][0][0], "drinkEf:DE")
        self.assertIn("循环引用", chains.html(inv))

    def test_generator_attachments_keep_timers_and_customizations_separate(self):
        self.tables["effects"].append(dict(id="created", effectType="ProduceExamEffectType_ExamCardCreateId",
                                            targetProduceCardId="C", targetUpgradeCount=0,
                                            movePositionType="ProduceCardMovePositionType_DeckRandom",
                                            pickCountMax=3))
        self.tables["effects"][1]["chainProduceExamEffectIds"].append("created")
        self.tables["enchants"][0]["produceExamEffectIds"].append("created")
        self.tables["grows"].append(dict(id="G", playProduceExamEffectId="created"))
        self.tables["custs"] = [dict(id="U", customizeCount=1, produceCardGrowEffectIds=["G"])]
        self.tables["cards"][0]["produceCardCustomizeIds"] = ["U"]
        inv = chains.inventory(self.tables, {})
        stats = inv["summary"]["generation"]
        self.assertEqual(stats["owners"], {"cards": 2, "items": 1, "drinks": 1})
        self.assertEqual(stats["direct"], 0)
        # The drink has two paths, via the timer payload and via its
        # secondary enchant. Count the owner only once.
        self.assertEqual(stats["indirect"], 5)
        self.assertEqual(sum(p[0][0] == "drinks:D" for p in inv["groups"]["generation"][0]["paths"]), 2)
        self.assertEqual(inv["nodes"]["effects:created"]["evidence"], ["仅引用"])
        self.assertIn("targetUpgradeCount=0", chains.html(inv))

    def test_pool_generation_requires_random_pool_position_and_uses_weights(self):
        effects = [dict(id=key, effectType="ProduceExamEffectType_" + kind, produceCardSearchId=search,
                        movePositionType="ProduceCardMovePositionType_Hand", pickCountType="ProducePickCountType_Unknown",
                        pickCountMin=1, pickCountMax=1)
                   for key, kind, search in (("arbitrary", "ExamCardCreateSearch", "pool"),
                                             ("different", "ExamForcePlayCardSearch", "pool"),
                                             ("force existing", "ExamForcePlayCardSearch", "hand"),
                                             ("ExamCardCreateId", "ExamBlock", "hand"))]
        searches = [dict(id="pool", cardPositionType="ProduceCardPositionType_RandomPool", produceCardPoolId="P"),
                    dict(id="hand", cardPositionType="ProduceCardPositionType_Hand")]
        raw = [dict(id="C", upgradeCount=1, ratio=50)]
        config = bench.generation_cases(effects, searches, [dict(id="P", produceCardRatios=raw)])
        self.assertEqual([e["id"] for e in config], ["arbitrary", "different"])
        self.assertEqual(config[1]["ratios"], raw)
        inv = chains.inventory(dict(effects=effects, searches=searches), {})
        self.assertEqual(inv["summary"]["pool_force"]["records"], 1)
        self.assertEqual(inv["summary"]["force"]["records"], 2)


if __name__ == "__main__":
    unittest.main()
