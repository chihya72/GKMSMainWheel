"""Offline update decisions. All repository, network and publish operations are fakes."""
import io
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import solver_update as update


class AlphaTests(unittest.TestCase):
    def test_scope_keeps_hidden_drinks_and_unresolved_owners_separate(self):
        card = "p_card-01-ref-1_099"
        effects = [dict(id="gen", targetProduceCardId=card, effectType="ProduceExamEffectType_ExamCardCreateId")]
        data = dict(cards=[dict(id=card, isRefine=True, isEndTurnLost=True, upgradeCount=t) for t in (0, 1)],
                    items=[], drinks=[dict(id="d", libraryHidden=True)], effects=effects)
        owners = [[["drinks:d", ""]], [["cards:basic/0", ""]], [["cards:basic/0", ""],
                   ["custs:c", "RefineProduceCardCustomizeGroup.x"]]]
        chains = dict(groups=dict(generation=[dict(key="effects:gen", paths=owners)]))
        scope = update.audit.alpha_scope(data, chains)
        self.assertEqual(scope["lostTiers"], [0, 1])
        self.assertEqual(scope["otherSources"], ["cards:basic/0"])
        self.assertEqual(scope["hiddenDrinks"], ["d"])
        self.assertEqual(scope["paths"]["refineCustomize"], 1)

    def test_removal_must_also_exclude_from_next_shuffle(self):
        values = [dict(lost=row["mode"].endswith("Refine"), redrawn=True) for row in update.bench.alpha_cases()]
        with patch.object(update.bench, "replay", return_value=values):
            tested = update.bench.check_alpha(None, None)
        self.assertEqual(sum(not row["ok"] for row in tested), 4)


class SectionTests(unittest.TestCase):
    def setUp(self):
        self.raw = dict(sections={key: dict(assertions=1, scenarios=1) for key in update.bench.SECTIONS},
                        runs=[{}] * 5, tops=dict(assertions=1),
                        tests=[dict(case="same label", section=key, ok=True, actual=5, expected=5)
                               for key in update.bench.SECTIONS])
        for key in ("encore", "special", "timers", "forced", "generation", "latte", "equivalent"):
            self.raw[key] = dict(assertions=1)

    def test_effects_keeps_native_failures_and_counts_each_section(self):
        self.raw["sections"]["redirect"].update(force=2, lost=3)
        self.raw["tests"].append(dict(case="same label", section="costs", ok=False, actual=11, expected=18))
        self.raw["sections"]["costs"]["assertions"] += 1
        def table(path):
            return [dict(id="p_step_lesson_level-001-plan1-hard-001")] if path.stem == "ProduceStepLessonLevel" else []
        with patch.object(update.audit, "read_table", side_effect=table), \
                patch.object(subprocess, "check_output", return_value=json.dumps(self.raw)) as run:
            result = update.bench.effects("probe", "candidate", Path("."))
        self.assertEqual(run.call_args.args[0], ["probe", "candidate", "--effects"])
        self.assertEqual(result["tests"], self.raw["tests"])
        sections = result["sections"]
        self.assertEqual(sections["redirect"]["force"], 2)
        self.assertEqual(sections["redirect"]["failures"], 0)
        self.assertEqual(sections["costs"]["failures"], 1)
        self.assertEqual(sections["costs"]["assertions"], 2)
        self.assertEqual({key: row["title"] for key, row in sections.items()}, update.bench.SECTIONS)

    def test_coverage_uses_original_rows_and_both_selection_slots(self):
        move = "ProduceExamEffectType_ExamCardMove"
        select = "ProducePickRangeType_Select"
        effects = [dict(id="first", effectType=move, produceCardSearchId="deck", pickRangeType=select),
                   dict(id="second", effectType=move, produceCardSearchId="hand", pickRangeType2=select),
                   dict(id="both", effectType=move, produceCardSearchId="hand", pickRangeType=select,
                        pickRangeType2=select),
                   dict(id="auto", effectType=move, produceCardSearchId="grave", pickRangeType="ProducePickRangeType_All")]
        sources = dict(effects=effects, cards=[dict(id="card", upgradeCount=2, name="カード")],
                       items=[dict(id="other"), dict(id="item", produceItemEffectIds=["install"])],
                       gimmicks=[dict(id="g", priority=2), dict(id="g", priority=1)],
                       searches=[dict(id="deck", cardPositionType="ProduceCardPositionType_DeckAll")])
        levels = [dict(id="another", limitTurn=10), dict(id="p_step_lesson_level-001-plan1-hard-001", limitTurn=9)]
        extra = dict(ProduceStepLessonLevel=levels, ProduceCardPool=[dict(id="pool", produceCardRatios=[])])
        phases = [dict(table="items", id="item", index=1, trigger="trigger", phase="ExamStartTurn",
                       effect="first", search="deck", slot=1, minimum=0, maximum=1)]
        with patch.object(update.audit, "read_table", side_effect=lambda path: extra.get(path.stem, [])), \
                patch.object(subprocess, "check_output", return_value=json.dumps(self.raw)) as run:
            update.bench.effects("probe", "candidate", Path("."), sources=sources, phase_selections=phases)
        data = json.loads(run.call_args.kwargs["input"])
        self.assertEqual(data["config"]["lessonLevels"], levels)
        self.assertEqual(data["config"]["lessonLevel"], levels[1])
        self.assertEqual(data["gimmickMaster"], sources["gimmicks"])
        self.assertEqual(data["gimmickPreDraw"], ["first", "auto"])
        self.assertEqual(data["manualEffects"], effects[:3])
        self.assertEqual(data["searchMaster"], sources["searches"])
        self.assertEqual(data["cardMaster"], sources["cards"])
        self.assertEqual(data["manualScenes"], [])
        self.assertIn("supportMaster", data)
        self.assertEqual(data["poolMaster"], extra["ProduceCardPool"])
        self.assertEqual(data["phaseSelections"], phases)
        self.assertEqual(data["phaseSources"]["items"][phases[0]["index"]]["id"], phases[0]["id"])
        self.assertEqual(data["phaseSources"]["effects"], effects)

    def test_coverage_records_preserve_unmatched_and_lifecycle_results(self):
        key = "enchant_coverage"
        records = [dict(id="idle", status="unmatched", positive=False, negative=False, boundary=False,
                        detail="no eligible owner", stages=dict(install=True, trigger=False, cleanse=None))]
        self.raw["tests"] = [t for t in self.raw["tests"] if t["section"] != key]
        self.raw["sections"][key] = dict(scenarios=0, assertions=0, records=records)
        result = update.bench.section_counts(self.raw)[key]
        self.assertEqual(result["assertions"], 0)
        self.assertEqual(result["records"], records)
        self.assertIsNone(result["records"][0]["stages"]["cleanse"])

    def test_failed_record_alone_excludes_an_otherwise_eligible_pack(self):
        key = "trigger_coverage"
        self.raw["sections"][key]["records"] = [dict(id="trigger", status="failed", detail="wrong count")]
        sections = update.bench.section_counts(self.raw)
        self.assertEqual(sections[key]["failures"], 0)  # No duplicate failed assertion.
        audit = dict(failures=[], issues=[], sections=sections)
        self.assertEqual(update.audit.classify(audit), "needs_core")
        sections[key]["records"][0]["status"] = "unmatched"
        self.assertEqual(update.audit.classify(audit), "ok")

    def test_exception_before_first_scenario_is_still_a_failure(self):
        self.raw["sections"]["focus"]["scenarios"] = 0
        check = next(t for t in self.raw["tests"] if t["section"] == "focus")
        check.update(ok=False, error="missing fixture")
        self.assertEqual(update.bench.section_counts(self.raw)["focus"]["failures"], 1)

    def test_missing_section_and_missing_assertion_identify_the_probe(self):
        del self.raw["sections"]["once"]
        with self.assertRaisesRegex(ValueError, "once"):
            update.bench.section_counts(self.raw)
        self.raw["sections"]["once"] = dict(assertions=2, scenarios=1)
        with self.assertRaisesRegex(ValueError, "once"):
            update.bench.section_counts(self.raw)

    def test_new_or_changed_probe_header_invalidates_cached_audit(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(update, "HERE", Path(tmp)):
            for name in ("solver_copy_progress_probe.hpp", "solver_trigger_coverage.hpp",
                         "solver_predicate_cases.hpp", "solver_coverage.py", "solver_selection_helpers.inl"):
                with self.subTest(name=name):
                    before = update.local_inputs()
                    header = Path(tmp) / name
                    header.touch()
                    added = update.local_inputs()
                    self.assertNotEqual(before, added)
                    stamp = added[name] + 5_000_000_000
                    os.utime(header, ns=(stamp, stamp))
                    self.assertNotEqual(added, update.local_inputs())


class PhaseHistoryTests(unittest.TestCase):
    def test_distinct_paths_and_offsets(self):
        keep = dict(key="card/0", index=2, phase="Play", slot=1, effect="pick")
        old = [keep, dict(keep, key="card/1", slot=2), dict(keep, key="gone")]
        new = [dict(keep, index=9), dict(old[1], maximum=2), dict(keep, key="new")]
        result = update.phase_changes(new, old)
        self.assertEqual(result["added"], new[-1:])
        self.assertEqual(result["removed"], old[-1:])
        self.assertEqual(result["changed"], [dict(before=old[1], after=new[1], fields=["maximum"])])

    def test_trigger_change_alone_compares_against_previous_master(self):
        tables = dict(
            items=[dict(id="item", produceItemEffectIds=["install"])],
            itemEf=[dict(id="install", produceExamStatusEnchantId="enchant")],
            enchants=[dict(id="enchant", produceExamTriggerId="tr", produceExamEffectIds=["choose"])],
            triggers=[dict(id="tr", phaseTypes=["ProduceExamPhaseType_ExamStartTurn"])],
            effects=[dict(id="choose", effectType="ProduceExamEffectType_ExamCardMove",
                          pickRangeType="ProducePickRangeType_Select", produceCardSearchId="deck")],
            searches=[dict(id="deck", cardPositionType="ProduceCardPositionType_DeckAll")])

        def history(repo, action, *args):
            if action == "log":
                return "current\nprevious"
            if action == "diff":
                self.assertIn("previous", args)
                return "M\tgakumasu-diff/orig/ProduceExamTrigger.yaml"
            if args == ("previous:gakumasu-diff/orig/ProduceExamTrigger.yaml",):
                return "- id: tr\n  phaseTypes: [ProduceExamPhaseType_ExamEndTurn]\n"
            if args == ("previous:gakumasu-diff/master-version.txt",):
                return "old"
            raise AssertionError((action, args))

        with patch.object(update, "git", side_effect=history), \
                patch.object(Path, "read_text", return_value="new"):
            result = update.selection_history(Path("master") / "gakumasu-diff" / "orig", tables)
        self.assertEqual(result["changes"], dict(added=[], removed=[], changed=[]))
        self.assertEqual(result["phaseSelections"][0]["phase"], "ExamStartTurn")
        change, = result["phaseChanges"]["changed"]
        self.assertEqual(change["before"]["phase"], "ExamEndTurn")
        self.assertEqual(change["after"]["enchant"], "enchant")
        self.assertIn("phase", change["fields"])



if __name__ == "__main__":
    unittest.main()
