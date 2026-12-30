"""Check MasterTrans exam tables against the compiled data and real mobile handlers."""
from collections import Counter, defaultdict
from html import escape
import json
import re

import yaml
import solver_chains
import solver_coverage
import solver_scenes

TABLES = {
    "effects": "ProduceExamEffect", "triggers": "ProduceExamTrigger",
    "enchants": "ProduceExamStatusEnchant", "searches": "ProduceCardSearch",
    "grows": "ProduceCardGrowEffect", "cards": "ProduceCard",
    "card_enchants": "ProduceCardStatusEnchant", "custs": "ProduceCardCustomize",
    "drinks": "ProduceDrink", "drinkEf": "ProduceDrinkEffect", "itemEf": "ProduceItemEffect",
    "items": "ProduceItem", "produce": "ProduceEffect", "gimmicks": "ProduceExamGimmickEffectGroup",
    "prodTr": "ProduceTrigger",
}
LEVEL = {"cards": "upgradeCount", "custs": "customizeCount"}
SOURCE_ROOTS = {"customItems": "ProduceCustomizeItem", "parks": "RefinePark",
                "skills": "ProduceSkill", "supports": "SupportCard"}
SUPPORT_LEVELS = {name: "SupportCardProduceSkillLevel" + name for name in ("Assist", "Dance", "Visual", "Vocal")}
SOURCE_TABLES = {**TABLES, **SOURCE_ROOTS, **SUPPORT_LEVELS,
                 **{name: name for name in solver_scenes.TABLES},
                 "itemRelations": "ProduceCustomizeItemRelationship",
                 "lessons": "ProduceStepLessonLevel",
                 "refine": "RefineProduceCardCustomizeGroup", "abilities": "MemoryAbility"}
ENTRIES = set(solver_chains.ROOTS)
LINK_ONLY = {"drinkEf", "itemEf", "items", "produce", "prodTr"}
CANDIDATES = {"fork": "合并候选（公开核心）", "upstream": "上游候选", "upstream_core": "上游核心"}


def read_table(path):
    return parse_table(path.read_text("utf-8-sig"))


def parse_table(text):
    # Exclude only localized display text. A quoted id there is not an edge.
    lines = []
    skip = False
    for line in text.lstrip("\ufeff").splitlines(True):
        if line.startswith("- ") or (line.startswith("  ") and line[2:3].isalpha()):
            skip = "descriptions" in line.partition(":")[0].lower()
        if not skip:
            lines.append(line)
    return yaml.load("".join(lines), Loader=getattr(yaml, "CSafeLoader", yaml.SafeLoader)) or []


PICK_MODES = {"Select": "手动", "All": "全部", "Random": "随机", "Unknown": "未指定选择方式"}


def selection_report(current, previous=None):
    """Summarize distinct effect IDs, even when an effect has two pick slots."""
    modes, ranges = Counter(), Counter()
    manual, fewer, optional, multiple, mandatory, flexible = [], set(), set(), set(), set(), set()
    for rid, spec in sorted(current.items()):
        modes.update({x["mode"] for x in spec["slots"]})
        slots = [x for x in spec["slots"] if x["mode"] == "Select"]
        if not slots:
            continue
        manual.append(dict(id=rid, effectType=spec["effect"]["effectType"], slots=slots))
        ranges.update({f"{x['minimum']}–{x['maximum']}" for x in slots})
        for slot in slots:
            lo, hi = slot["minimum"], slot["maximum"]
            if lo < hi:
                fewer.add(rid)
            if lo == 0:
                optional.add(rid)
            if hi > 1:
                multiple.add(rid)
                if lo < hi:
                    flexible.add(rid)
            if lo > 1:
                mandatory.add(rid)
    report = dict(effects=len(current), modes=dict(sorted(modes.items())), manual=manual,
                  ranges=dict(sorted(ranges.items())), fewer=len(fewer), optional=len(optional),
                  multiple=len(multiple), mandatoryMultiple=len(mandatory),
                  flexibleMultiple=len(flexible), changes=None)
    if previous is None:
        return report

    changes = report["changes"] = dict(added=[], removed=[], changed=[])
    for rid in sorted(current.keys() | previous.keys()):
        old, new = previous.get(rid), current.get(rid)
        if old == new:
            continue
        kind = "added" if not old else "removed" if not new else "changed"
        item = dict(id=rid, before=old["slots"] if old else [], after=new["slots"] if new else [])
        if old and new:
            fields = {}
            def compare(left, right, prefix):
                for key in sorted(left.keys() | right.keys()):
                    if left.get(key) != right.get(key):
                        fields[prefix + key] = [left.get(key), right.get(key)]
            compare(old["effect"], new["effect"], "")
            for sid in sorted(old["filters"].keys() & new["filters"].keys()):
                compare(old["filters"][sid] or {}, new["filters"][sid] or {}, sid + ".")
            item["fields"] = fields
        changes[kind].append(item)
    return report


PHASE_NAMES = {
    "Play": "主动出牌", "Drink": "使用饮料", "ExamStartTurn": "回合开始",
    "StartExamPlay": "开始行动", "ExamCardPlay": "出牌事件", "ExamCardPlayAfter": "出牌后",
    "ExamPlayCountInterval": "累计出牌次数", "ExamStanceChangeFullPower": "进入全力",
    "MoveHand": "移入手牌", "MoveHold": "移入保留区", "Gimmick": "机关",
    "ExamTurnTimer": "延迟到回合开始", "ExamEndTurnTimer": "延迟到回合结束",
}
POSITIONS = {"Hand": "手牌", "Deck": "牌堆", "DeckGrave": "牌堆和弃牌区", "Lost": "除外区",
             "DeckAll": "全牌组", "Grave": "弃牌区", "Hold": "保留区", "DeckFirst": "牌堆顶",
             "DeckLast": "牌堆底", "DeckRandom": "牌堆随机位置", "NotLost": "未除外的牌"}
# Display aliases only. All ownership, timing and history use the original IDs.
SELECTION_LABELS = {"pitem_01-2-170-refine": "TOPS计划表", "pdrink_01-3-015": "香草丝绒拿铁",
                    "p_card-01-ref-1_099": "适应力α"}


def phase_summary(rows):
    counts = Counter(row["phase"] for row in rows)
    other = len(rows) - counts["Play"] - counts["Drink"]
    return (f"主表中 {len({r['effect'] for r in rows})} 种手选效果可追溯到 {len(rows)} 条挂载路径。"
            f"出牌时 {counts['Play']} 条，使用饮料时 {counts['Drink']} 条，其他触发阶段 {other} 条。")


def _phase_fields(before, after, fields):
    """Show the exact changed value even for nested trigger and search conditions."""
    def diff(old, new, key):
        if old == new:
            return
        if isinstance(old, dict) and isinstance(new, dict):
            for part in sorted(old.keys() | new.keys()):
                yield from diff(old.get(part), new.get(part), f"{key}.{part}")
        elif isinstance(old, list) and isinstance(new, list) and len(old) == len(new):
            for i, (left, right) in enumerate(zip(old, new)):
                yield from diff(left, right, f"{key}[{i}]")
        else:
            yield escape(f"{key} · {old} → {new}")

    return "<br>".join(text for k in fields for text in diff(before.get(k), after.get(k), k))


def phase_html(selection, audit):
    if "phaseSelections" not in selection:
        return ""
    rows = selection["phaseSelections"]
    changes = selection.get("phaseChanges")
    checks, failures, pools, dialogs = Counter(), Counter(), Counter(), Counter()
    paths = {row["key"]: row for row in rows}
    for label, counter in (("checks", checks), ("failures", failures)):
        for check in audit.get(label, ()):
            row = paths.get(check.get("sourceKey"))
            if (row and check.get("section") == "selector_phases"
                    and check.get("id", row["effect"]) == row["effect"]
                    and check.get("phase", row["phase"]) == row["phase"]):
                evidence = counter
                if label == "checks":
                    evidence = {"sourcePool": pools, "dialogBinding": dialogs}.get(check.get("evidence"), counter)
                evidence[row["key"]] += 1

    def owner(row):
        name = SELECTION_LABELS.get(row["id"], row["name"])
        grade = f" / {row['level']}" if row["table"] in solver_chains.LEVEL else ""
        caption = escape(f"{name} · {row['id']}{grade}")
        if row.get("customize"):
            caption += "<br>" + escape(f"定制 {row['customize']}/{row['customizeCount']}")
        if row.get("park"):
            caption += "<br>" + escape(row["park"])
        return caption

    def timing(row):
        phase = row["phase"]
        text = escape(PHASE_NAMES.get(phase, phase))
        if row.get("phaseValues"):
            text += " " + escape(str(row["phaseValues"]))
        return text + "<br><small>" + escape(phase) + "</small>"

    def picker(row):
        source, dest = row.get("position", ""), row.get("movePositionType", "")
        position = POSITIONS.get(source, source)
        if dest and dest != "Unknown":
            position += " → " + POSITIONS.get(dest, dest)
        targets = "、".join(SELECTION_LABELS.get(t, t) for t in row.get("targets", ()))
        return escape(f"槽 {row['slot']} · {row['minimum']}–{row['maximum']} 张 · {position} {targets}")

    output = ['<h3 id="phase-selections">手动选牌的触发时机</h3>',
              f"<p>{phase_summary(rows)}卡牌等级、定制、触发时机和选择槽分别统计。"
              "定制路径以已装配为前提。未找到来源的效果保留在手选明细中。</p>",
              "<p>来源检查核对字段与编入结果，再直接调用效果，在合成候选池上核对可选实例、数量与组合。"
              "时机专项按来源路径单独关联。候选池通过或相同效果的其他来源均不计为该路径已实际触发。"
              "客户端弹窗的出现时机、候选顺序、选取提示和取消后的行为仍需实机核对。</p>"]
    if changes is None:
        output.append("<p>没有可比较的上版挂载清单。</p>")
    else:
        output.append(f"<p>相比上版，新增 {len(changes['added'])} 条路径，"
                      f"修改 {len(changes['changed'])} 条，移除 {len(changes['removed'])} 条。</p>")
        if any(changes.values()):
            output.append("<div><table><tr><th>变动</th><th>来源</th><th>时机与选取</th><th>字段变化</th></tr>")
            for key, label in (("added", "新增"), ("changed", "修改"), ("removed", "移除")):
                for item in changes[key]:
                    row = item["after"] if key == "changed" else item
                    delta = (_phase_fields(item["before"], row, item["fields"]) if key == "changed"
                             else escape(row["effect"]))
                    output.append(f"<tr><td>{label}</td><td>{owner(row)}</td><td>{timing(row)}<br>{picker(row)}</td>"
                                  f"<td>{delta}</td></tr>")
            output.append("</table></div>")
    for direct in (False, True):
        group = [r for r in rows if (r["phase"] in ("Play", "Drink")) == direct]
        if not group:
            continue
        label = "主动出牌和饮料" if direct else "其他触发阶段"
        output.append(f"<details open><summary>{label} · {len(group)} 条路径</summary>"
                      "<div><table><tr><th>来源</th><th>时机</th><th>选取与字段路径</th><th>引擎专项</th></tr>")
        for row in sorted(group, key=lambda r: (r["id"] not in SELECTION_LABELS and not r.get("park"),
                                                 r["phase"], r["key"])):
            key = row["key"]
            evidence = f"时机专项通过 {checks[key]} 项断言" if checks[key] else "无该路径断言"
            if pools[key]:
                evidence = f"字段与候选池通过 {pools[key]} 项断言<br>" + (
                    evidence if checks[key] else "未单独验证触发流程")
            if dialogs[key]:
                evidence += "<br>模拟弹窗映射通过"
            if failures[key]:
                evidence = f"失败 {failures[key]} 项断言"
            trace = "<br>".join(escape(f"{SOURCE_TABLES[s['table']]} · {s['id']} {s['field']}") for s in row["path"])
            for step in row["path"]:
                for command in step.get("followingCommands", ()):
                    trace += "<br>" + escape(f"同一来源的后续效果 · {command['id']}")
            if row.get("trigger"):
                trace += "<br>" + escape(f"ProduceExamTrigger · {row['trigger']}")
            if row.get("search"):
                trace += "<br>" + escape(f"ProduceCardSearch · {row['search']}")
            output.append(f"<tr><td>{owner(row)}</td><td>{timing(row)}</td>"
                          f"<td><details><summary>{picker(row)}</summary>{trace}</details></td><td>{evidence}</td></tr>")
        output.append("</table></div></details>")
    return "".join(output)


def selection_html(selection, audit=None):
    def render(slots):
        return "<br>".join(escape(f"#{x['slot']} {PICK_MODES.get(x['mode'], x['mode'])} "
                                  f"{x['minimum']}–{x['maximum']} · {x['position'] or '—'} · {x['search'] or '—'}"
                                  + (f" · {x['countType']} {x['reference']}" if x["reference"] else ""))
                          for x in slots) or "—"

    page = ["<h2>MasterTrans 选牌效果</h2><p>按效果 ID 去重，两个选牌字段均纳入检查。"
            "可少选和多选可重叠。数量取主表声明，实战还受候选牌和数量参照条件限制。</p>"]
    page.append("<p>" + " · ".join(escape(PICK_MODES.get(mode, mode)) + f" {count}"
                                    for mode, count in selection["modes"].items()) + "</p>")
    page.append(phase_html(selection, audit or {}))
    changes = selection["changes"]
    if changes is not None:
        page.append("<p>对照上一次主表版本，包含相关检索条件的变动。"
                    + escape(selection.get("previous", "")[:12]) + " → "
                    + escape(selection.get("current", "")[:12]) + "</p>")
        page.append("<div><table><tr><th>类型</th><th>效果 ID</th><th>原选取</th><th>现选取</th><th>参数变化</th></tr>")
        for key, label in (("added", "新增"), ("removed", "移除"), ("changed", "修改")):
            for row in changes[key]:
                diff = "<br>".join(escape(f"{name} · {a} → {b}") for name, (a, b) in row.get("fields", {}).items())
                page.append(f"<tr><td>{label}</td><td>{escape(row['id'])}</td><td>{render(row['before'])}</td>"
                            f"<td>{render(row['after'])}</td><td>{diff or '—'}</td></tr>")
        page.append("</table></div>")
    by_effect = Counter(r["effect"] for r in selection.get("phaseSelections", []))
    page.append("<details><summary>手动选牌明细与范围</summary><p>"
                + " · ".join(f"{k} 张 × {v}" for k, v in selection["ranges"].items())
                + "</p><div><table><tr><th>效果 ID</th><th>效果类型</th><th>主表数量和检索条件</th><th>来源路径</th></tr>")
    for row in selection["manual"]:
        paths = (by_effect[row["id"]] or "未找到") if "phaseSelections" in selection else "—"
        page.append(f"<tr><td>{escape(row['id'])}</td><td>{escape(row['effectType'])}</td>"
                    f"<td>{render(row['slots'])}</td><td>{paths}</td></tr>")
    page.append("</table></div></details>")
    return "".join(page)


def references(obj):
    if isinstance(obj, str):
        if obj:
            yield obj
    elif isinstance(obj, list):
        for val in obj:
            yield from references(val)
    elif isinstance(obj, dict):
        for key, val in obj.items():
            if key == "resourceId" and obj.get("resourceType") == "ProduceResourceType_CardCustomize":
                yield f"{val}/{obj.get('resourceLevel', 0)}"
            elif key != "id":
                yield from references(val)


class Master:
    def __init__(self, orig):
        self.orig = orig
        self.sources = {k: read_table(orig / (name + ".yaml")) for k, name in SOURCE_TABLES.items()}
        self.tables = {key: self.sources[key] for key in TABLES}
        by_name = {name: self.sources[key] for key, name in SOURCE_TABLES.items()}
        self.scenes = solver_scenes.audit(by_name.__getitem__)
        self.refs = defaultdict(set)
        self.entries = set()
        self.types = {}
        self.keys = {}
        for key, rows in self.tables.items():
            keys = []
            for row in rows:
                rid = row["id"]
                keys.append(rid + "/" + str(row[LEVEL[key]]) if key in LEVEL else rid)
                if key in ENTRIES:
                    self.entries.add(rid)
                self.types[rid] = row.get("effectType", "")
                owner = rid
                if key == "custs":
                    # Card menus reference the ID; park awards point only to
                    # one variant. Keep them distinct through all descendants.
                    owner = keys[-1]
                    self.types[owner] = self.types[rid]
                    self.refs[owner].add(rid)
                for ref in references(row):
                    self.refs[ref].add(owner)
            self.keys[key] = Counter(keys)
        for key in SOURCE_ROOTS:
            for row in self.sources[key]:
                self.entries.add(row["id"])
                for _, _, ref in solver_chains.links(row):
                    self.refs[ref].add(row["id"])
        for rule in self.sources["refine"]:
            for ref in rule["produceCardCustomizeIds"]:
                self.refs[ref].add(rule["produceCardId"])

    def ancestors(self, rid):
        pending = [rid]
        seen = set()
        while pending:
            cur = pending.pop()
            if cur not in seen:
                seen.add(cur)
                pending.extend(self.refs.get(cur, ()))
        return seen

    def outside(self, targets):
        # Only use residual tables for hints. Typed sources above have their
        # own field and level rules, including description exclusions.
        found = defaultdict(set)
        if targets:
            regex = re.compile(rb'(?m)^[ \t]*(?:- (?:\w+: )?|\w+: )["\x27]?(' +
                               b'|'.join(re.escape(x.encode()) for x in sorted(targets)) +
                               rb')["\x27]?\s*$')
            for path in self.orig.glob("*.yaml"):
                # Scene tables have typed battle checks, but their unrelated
                # effect references still belong in the residual scan.
                if path.stem not in SOURCE_TABLES.values() or path.stem in solver_scenes.TABLES:
                    for name in regex.findall(path.read_bytes()):
                        found[name.decode()].add(path.stem)
        return found

    def analyze(self, result):
        runs = result["runs"]
        tables = {k: {"rows": len(rows), "check": "references" if k in LINK_ONLY else "native"}
                  for k, rows in self.tables.items()}
        issues = []
        coverage = {}
        for key in sorted(TABLES.keys() - LINK_ONLY):
            ids = runs[0][key]["ids"]
            priorities = runs[0][key].get("priorities")
            compiled = Counter(ids)
            failed, passed, blocked = defaultdict(list), Counter(), Counter()
            hits, misses = defaultdict(list), defaultdict(list)
            for scenario, run in enumerate(runs):
                rec = run[key]
                if rec["ids"] != ids or rec.get("priorities") != priorities:
                    raise ValueError("Inconsistent compiled records in " + key)
                errors = {index: data for index, *data in rec["errors"]}
                idle = set(rec["blocked"])
                yes, no = set(rec.get("hits", ())), set(rec.get("misses", ()))
                if yes & no or (yes | no) & (idle | errors.keys()):
                    raise ValueError("Conflicting condition results in " + key)
                for i in range(len(ids)):
                    if i in errors:
                        failed[i].append([scenario, *errors[i]])
                    elif i in idle:
                        blocked[i] += 1
                    else:
                        passed[i] += 1
                        if i in yes:
                            hits[i].append(scenario)
                        elif i in no:
                            misses[i].append(scenario)
            missing, extra = self.keys[key] - compiled, compiled - self.keys[key]
            clean = passed.keys() - failed.keys()
            measured = hits.keys() | misses.keys()
            # Keep diagnostic failures separate from handlers that ran only in
            # isolation. A miss never creates an unsupported or blocked issue.
            tables[key].update(compiled=len(ids), called=len(clean), passed=len(clean - (measured - hits.keys())),
                               partial=sum(i in passed for i in failed), failed=len(failed),
                               blocked=sum(v == len(runs) for v in blocked.values()),
                               omitted=missing.total(), extra=extra.total())
            if measured:
                tables[key].update(matched=len(clean & hits.keys()),
                                   unmatched=len((clean & misses.keys()) - hits.keys()))
                coverage[key] = [dict(id=ids[i], index=i, hits=hits[i], misses=misses[i],
                                      **({"priority": priorities[i]} if priorities is not None else {}))
                                 for i in sorted(measured)]
            if key in ("effects", "grows"):
                tables[key]["types"] = len({self.types[x["id"]] for x in self.tables[key]})
            for i, details in failed.items():
                issues.append(dict(table=key, id=ids[i], kind="partial" if i in passed else "unsupported",
                                   errors=details))
            for i, count in blocked.items():
                if count == len(runs):
                    issues.append(dict(table=key, id=ids[i], kind="blocked"))
            for kind, diff in (("omitted", missing), ("extra", extra)):
                for rid in sorted(diff):
                    issues.append(dict(table=key, id=rid, kind=kind, count=diff[rid]))
        # Missing references have no native row to exercise.
        prefixes = {"e_effect-": "effects", "e_trigger-": "triggers", "enchant-": "enchants",
                    "g_effect-": "grows", "p_card_search-": "searches", "card_enchant-": "card_enchants",
                    "p_item_effect": "itemEf", "p_effect-": "produce", "p_drink_effect": "drinkEf",
                    "p_trigger-": "prodTr", "p_card_custom-": "custs"}
        for ref in sorted(self.refs.keys() - self.types.keys()):
            for prefix, key in prefixes.items():
                if ref.startswith(prefix):
                    issues.append(dict(table=key, id=ref, kind="dangling"))
                    break
        chains = solver_chains.inventory(
            {**self.tables, **{key: self.sources[key] for key in SOURCE_ROOTS}}, result,
            self.sources["refine"], self.sources["abilities"], issues=issues,
            support_levels={name: self.sources[key] for key, name in SUPPORT_LEVELS.items()},
            item_relations=self.sources["itemRelations"])
        chains["inputs"] = {name: len(self.sources[key]) for key, name in SOURCE_TABLES.items()}
        dangling = {(issue["table"], issue["id"]): issue for issue in issues if issue["kind"] == "dangling"}
        for edge in chains["dangling"]:
            key = edge["table"], edge["id"]
            if key not in dangling:
                dangling[key] = dict(table=key[0], id=key[1], kind="dangling")
                issues.append(dangling[key])
            dangling[key].setdefault("references", []).append(edge["owner"] + "." + edge["field"])
        paths = {}
        for issue in issues:
            rid = issue["id"].rsplit("/", 1)[0] if issue["table"] == "cards" else issue["id"]
            if rid not in paths:
                paths[rid] = self.ancestors(rid)
            owners = sorted(paths[rid] & self.entries)
            issue.update(source=rid, effect=self.types.get(rid, ""), owners=owners)
        # A template may also be reached through a ProduceEffect outside the exam tables.
        other = self.outside({x for chain in paths.values() if not chain & self.entries for x in chain})
        for issue in issues:
            issue["external"] = sorted({name for x in paths[issue["source"]] for name in other.get(x, ())})
            issue["linked"] = bool(issue["owners"] or issue["external"] or issue.get("references"))
        for edge in self.scenes["issues"]:
            ref = f"{edge['source']}[{edge['index']}].{edge['field']}"
            issues.append(dict(table=edge["target"], id=edge["id"], kind="dangling", source=ref,
                               linked=True, effect="", external=[], owners=[ref]))
        tests = result["tests"]
        verified = [x for x in tests if x["ok"] and "actual" in x and "expected" in x and x["actual"] == x["expected"]]
        sections, validation = solver_coverage.collect(result.get("sections", {}), self.sources, runs[0], SOURCE_TABLES)
        return dict(tables=tables, rows=sum(x["rows"] for x in tables.values()), scenarios=len(runs),
                    sections=sections, validation=validation,
                    tops=result.get("tops", {}), coverage=coverage, verified=len(verified), checks=verified,
                    encore=result.get("encore", {}), chains=chains,
                    generation=result.get("generation", {}), latte=result.get("latte", {}),
                    equivalent=result.get("equivalent", {}),
                    special=result.get("special", {}), forced=result.get("forced", {}), timers=result.get("timers", {}),
                    assertions=len(tests), failures=[x for x in tests if not x["ok"]], issues=issues,
                    unsupported=sum(x["kind"] in ("unsupported", "partial") for x in issues),
                    linked=sum(x["linked"] for x in issues))


def classify(audit):
    if audit["failures"] or solver_coverage.has_failure(audit):
        return "needs_core"
    if any(x["linked"] and x["kind"] in ("unsupported", "partial") for x in audit["issues"]):
        return "needs_core"
    if any(x["linked"] or x["kind"] in ("extra", "dangling", "blocked") for x in audit["issues"]):
        return "review"
    return "ok"


def alpha_scope(tables, chains):
    """Classify generator paths from raw keys. A hidden drink is not proof of a mode."""
    card = "p_card-01-ref-1_099"
    rows = [v for v in tables["cards"] if v["id"] == card]
    ids = {"effects:" + e["id"] for e in tables["effects"]
           if e.get("targetProduceCardId") == card and e.get("effectType", "").endswith("_ExamCardCreateId")}
    entries = {name: {r["id"]: r for r in tables[name]} for name in ("cards", "items", "drinks")}
    groups = Counter()
    unresolved, hidden = set(), set()
    for effect in chains["groups"]["generation"]:
        if effect["key"] not in ids:
            continue
        for path in effect["paths"]:
            root = path[0][0]
            kind, _, key = root.partition(":")
            src = entries.get(kind, {}).get(key.split("/")[0], {})
            if any(edge.startswith("RefineProduceCardCustomizeGroup.") for _, edge in path):
                groups["refineCustomize"] += 1
            elif src.get("isRefine") is True:
                groups["refineSource"] += 1
            elif kind == "drinks" and src.get("libraryHidden") is True:
                groups["hiddenDrink"] += 1
                hidden.add(key)
            else:
                unresolved.add(root)
    return dict(paths=dict(groups), hiddenDrinks=sorted(hidden), otherSources=sorted(unresolved),
                refineOnly=bool(rows) and all(r.get("isRefine") is True for r in rows),
                lostTiers=sorted(r["upgradeCount"] for r in rows if r.get("isEndTurnLost")))


def summary(report):
    lines = []
    if scope := report.get("alpha_scope"):
        lines.append(f"适应力α：回合结束除外等级 {scope['lostTiers']}，指定生成路径 {sum(scope['paths'].values())} 条，"
                     f"隐藏饮料 {scope['hiddenDrinks']}，其他来源 {scope['otherSources']}。")
    if cases := report.get("release_alpha"):
        for name, values in cases.items():
            tops = [v for v in values if v["expectedLost"]]
            other = [v for v in values if not v["expectedLost"]]
            lines.append(f"旧发行版 {name} · TOPS 除外及重洗 {sum(v['ok'] for v in tops)}/{len(tops)}，"
                         f"在非 TOPS 强制造牌的合成对照 {sum(v['ok'] for v in other)}/{len(other)}。")
    if scene := report.get("manualScenes"):
        lines.extend(solver_scenes.summary(scene))
    if ref := report.get("reference"):
        state = {"matched": "本地、远端与线上版本已核对", "mismatch": "本地、远端或线上版本不一致"}.get(
            ref.get("state"), "尚未核实线上版本")
        lines.append(f"本地订阅包 v{ref.get('local_revision') or '未知'}，线上标签 {ref.get('public_tag') or '未知'}。"
                     f"{state}。{ref.get('error') or ''}")
    if engines := report.get("engines"):
        probe = {"replayed": "已回放", "failed": "回放失败", "pending": "待回放"}.get(
            engines.get("release_probe"), "无可用回放")
        lines.append(f"工作区 {str(engines.get('workspace') or '未知')[:12]}，"
                     f"合并树 {str(engines.get('merged_tree') or '未知')[:12]}，"
                     f"标签 {engines.get('tag') or '未知'}。"
                     f"本地制包记录 {engines.get('release') or '未找到'}，{probe}。"
                     f"仅核对本地构建记录，未验证公开发行的二进制。{engines.get('release_error') or ''}")
    for name, error in report.get("candidate_errors", {}).items():
        lines.append(f"{CANDIDATES.get(name, name)}检查未完成。{error}")
    verdict = report.get("core")
    if picks := report.get("selections"):
        lines.append(f"手动选牌效果 {len(picks['manual'])} 条，可少选 {picks['fewer']} 条（可不选 {picks['optional']} 条），"
                     f"多选 {picks['multiple']} 条，其中 {picks['flexibleMultiple']} 条允许少选。")
        if (changes := picks["changes"]) is not None:
            lines.append(f"与上一版主表相比，选取及检索效果新增 {len(changes['added'])} 条，"
                         f"修改 {len(changes['changed'])} 条，移除 {len(changes['removed'])} 条。")
            manual_changes = sum(any(x["mode"] == "Select" for x in row["before"] + row["after"])
                                 for rows in changes.values() for row in rows)
            lines.append(f"其中涉及手动选牌的变化有 {manual_changes} 条。")
        else:
            lines.append("未取得上一版主表，选牌效果仅列当前数据。")
        if "phaseSelections" in picks:
            lines.append(phase_summary(picks["phaseSelections"]) + "客户端选牌弹窗仍需实机核对。")
            if (changes := picks.get("phaseChanges")) is not None:
                lines.append(f"与上一版主表相比，手选来源及触发条件新增 {len(changes['added'])} 条，"
                             f"修改 {len(changes['changed'])} 条，移除 {len(changes['removed'])} 条。")
            else:
                lines.append("未取得上一版手选来源与触发条件，无法比较挂载变化。")
    if verdict == "needs_core":
        lines.append("需要升级插件核心或修正规则，JSON 不能补齐执行逻辑，已暂停自动发布。")
    elif verdict == "review":
        lines.append("主表引用、收录范围或执行条件需要复核，已暂停自动发布。")
    audit = report.get("audits", {}).get(report.get("selected", "fork"))
    if audit:
        lines.append(f"全表检查共 {len(audit['tables'])} 表 {audit['rows']} 条，"
                     f"{audit['scenarios']} 组局面，{audit['assertions']} 项断言，失败 {len(audit['failures'])} 项。")
        if "verified" in audit:
            lines.append(f"专项断言有 {audit['verified']} 项结果与预期值一致，按断言计数，不能换算成整条记录的验证率。")
        for key in audit.get("coverage", {}):
            record = audit["tables"][key]
            lines.append(f"常规 {audit['scenarios']} 局扫描 · {TABLES[key]} 调用无异常 {record['called']} 条，"
                         f"至少一次命中 {record['matched']} 条，始终未命中 {record['unmatched']} 条。")
        lines.extend(solver_coverage.summary(audit))
        for key, group in audit.get("sections", {}).items():
            lines.append(f"{group['title']}共 {group['scenarios']} 个局面、{group['assertions']} 项断言，"
                         f"断言失败 {group['failures']} 项。")
            if key == "capture_evidence" and "boundDecisions" in group:
                lines.append(f"按 7 次自动再演前后的手牌顺序重建 {group['boundDecisions']} 个决策，"
                             "并检查资料不全时的达标显示。融合使用合成组合，未计作真实玩法验证。")
            if key == "hif" and "transitions" in group:
                lines.append(f"核对 {group['supports']} 张支援卡，连续推演 {group['transitions']} 次局面变化，"
                             f"{group['finished']}/2 局终局与末次预估一致。旧日志缺支援表，测试用模拟加成，实机采集另验。")
            if key == "selector_phases" and "poolScenarios" in group:
                lines.append(f"来源字段检查涉及 {group['sources']} 条路径。合成候选池通过 {group['checkedPools']}"
                             f"/{group['poolScenarios']} 组，另有 {group['openingScenarios']} 个开局决策局面。"
                             "候选池结果只适用于直接调用的效果。")
                if "verifiedDialogs" in group:
                    lines.append(f"模拟弹窗通过 {group['verifiedDialogs']}/{group['sources']} 条，"
                                 f"核对 {group['followingCommands']} 次后续命令。实际显示仍需客户端确认。")
            lines.extend(f"失败样例 {test['case']}" for test in audit["failures"] if test.get("section") == key)
            lines.extend(f"专项记录失败 {row['id']} · {row.get('detail', '')}"
                         for row in group.get("records", ()) if row["status"] == "failed")
        if chains := audit.get("chains"):
            counts = chains["summary"]
            if inputs := chains.get("inputs"):
                lines.append(f"主表审计读取 {len(inputs)} 张表，包含课程、奖励、支援卡技能等级与定制关系等来源表。")
            lines.append("原始表挂载清单共收录" + "、".join(
                f"{solver_chains.TITLES[k]} {s['records']} 条" for k, s in counts.items()) + "。"
                "仅有引用或单独调用的记录尚未验证整条触发路径。")
            if generation := counts.get("generation"):
                owners = generation["owners"]
                lines.append(f"生成与复制涉及 {generation['unique'].get('cards', 0)} 种卡牌、"
                             f"{owners.get('cards', 0)} 个卡牌等级、{owners.get('items', 0)} 件 P 道具、"
                             f"{owners.get('drinks', 0)} 种饮料和 {owners.get('gimmicks', 0)} 条机关。"
                             f"另有 {generation['unmounted']} 条效果未定位到上述入口。")
        if gen := audit.get("generation"):
            failed = sum(x["case"].startswith("Generation ") for x in audit["failures"])
            lines.append(f"生成专项核对 {gen['effects']} 条效果，含 {gen['pools']} 条随机池路径。"
                         f"{gen['scenarios']} 个局面共 {gen['assertions']} 项断言，失败 {failed} 项。"
                         f"实际生成 {gen['generatedCards']} 张，其中多张生成 {gen['batches']} 批，"
                         f"含同 ID 同等级的有 {gen['duplicates']} 批，重新编号匹配成功 {gen['remaps']} 批。"
                         f"另核对 {gen['selections']} 种复制选择。")
        if latte := audit.get("latte"):
            failed = sum(x["case"].startswith("TOPS latte ") for x in audit["failures"])
            lines.append(f"拿铁专项有 {latte['scenarios']} 个局面，{latte['assertions']} 项断言，失败 {failed} 项。"
                         f"生成 {latte['generatedCards']} 张，验证海盐强化 {latte['enrichedCards']} 张，"
                         f"回放 {latte['replays']} 次，拒绝 {latte['rejections']} 次。")
            if "selectionSearches" in latte:
                failed = sum(x["case"].startswith("TOPS latte selection ") for x in audit["failures"])
                lines.append(f"其中多选搜索核对 {latte['selectionPairs']} 个合法组合、"
                             f"{latte['selectionSearches']} 次完整搜索和 {latte['selectionLimits']} 项边界测试，"
                             f"失败 {failed} 项。2 秒求解配置实际尝试 {latte['selectionTrials']} 次选牌。")
            else:
                lines.append("未收到多选搜索的专项结果。")
        if copies := audit.get("equivalent"):
            failed = sum(x["case"].startswith("Copy equivalence ") for x in audit["failures"])
            lines.append(f"同名手牌替换验证共 {copies['scenarios']} 个局面，{copies['assertions']} 项断言，"
                         f"失败 {failed} 项。检查互换、不同费用与成长、附魔绑定、完整续算和误报。")
        if special := audit.get("special"):
            lines.append(f"专项任务和再演卡验证共 {special['assertions']} 项。"
                         f"按主表核对 {special['levels']} 个卡牌等级的装载、触发条件与再演次数，"
                         "并检查塔星级、任务优先开关与达标判定。")
        for key, name in (("forced", "强制出牌与费用"), ("timers", "间隔与延迟效果")):
            if record := audit.get(key):
                lines.append(f"{name}专项共 {record['assertions']} 项断言。")
                if key == "timers" and "clockTriggers" in record:
                    lines.append(f"逐条核对 {record['clockEffects']} 条效果的延迟队列、复读或付费选牌参数，"
                                 f"并在隔离其他条件后验证 {record['clockTriggers']} 条触发器的时机。")
        if encore := audit.get("encore"):
            failed = sum(x["case"].startswith("TOPS encore ") for x in audit["failures"])
            lines.append(f"再演专项覆盖 {encore['scenarios']} 个局面，{encore['assertions']} 项断言，"
                         f"失败 {failed} 项。{encore['checkpoints']} 个检查点，{encore['automaticPlays']} 次自动出牌，"
                         f"{encore['alphaPlays']} 次适应力α出牌，{encore['missionChecks']} 项任务核验。")
        if tops := audit.get("tops"):
            failed = sum(x["case"].startswith("TOPS ") and not x["case"].startswith(("TOPS encore ", "TOPS latte "))
                         for x in audit["failures"])
            lines.append(f"TOPS 专项共 {tops['assertions']} 项，失败 {failed} 项。覆盖 {tops['sections']} 节审查、"
                         f"{tops['missions']} 个任务触发条件、{tops['cardPlays']} 次专属卡出牌和 "
                         f"{tops['customizations']} 个卡牌定制关联。")
            if "missionEdges" in tops:
                lines.append(f"按客户端比较规则实测 {tops['missionEdges']} 个任务边界样本，"
                             f"其中 {tops['missions'] - tops['missionEdges'] // 2} 个条件尚缺成对验证。")
        if audit["unsupported"]:
            linked = sum(x["linked"] and x["kind"] in ("unsupported", "partial") for x in audit["issues"])
            lines.append(f"存在未支持效果或执行异常 {audit['unsupported']} 条，其中 {linked} 条查到使用来源。")
        omitted = sum(x.get("count", 1) for x in audit["issues"] if x["kind"] == "omitted")
        if omitted:
            lines.append(f"主表中有 {omitted} 条未编入求解数据，单独列出引用情况。")
    if report.get("data") == "unchanged" and (report.get("status") == "failed" or
                                              report.get("reference", {}).get("state", "matched") != "matched"):
        lines.append(f"候选与本地基准 v{report['current']} 相同，未确认线上同步。")
    elif report.get("data") == "unchanged":
        lines.append(f"数据无需更新，保留 v{report['current']}。")
    elif report.get("data") == "candidate_changes":
        lines.append("候选数据与当前包存在差异，还未选定更新包。")
    elif report.get("data") == "changed":
        lines.append("检测到求解数据变化。")
    if verdict == "ok":
        lines.append("工作区核心的已引用效果检查未发现阻塞项。未命中的条件仍需另行验证。")
    if report.get("error"):
        lines.append("检查未完成或发布已暂停。" + report["error"])
    return lines


def write_report(dest, report):
    # Large per-record sweeps can produce tens of thousands of assertions.
    # Stream them instead of retaining a second copy of the formatted report.
    with (dest / "report.json").open("w", encoding="utf8", newline="\n") as fh:
        json.dump(report, fh, ensure_ascii=False, indent=2)
    title = "MasterTrans 求解器检查"
    page = [f"""<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>{title}</title>
<style>
body{{font:16px/1.6 system-ui,sans-serif;color:#152f41;background:#f3f6f9;margin:4% auto;padding:0 4%;max-width:1180px}}
h1,h2{{line-height:1.3}}h2{{margin-top:2em}}section{{padding:16px 24px;border-left:5px solid #14776d;background:white}}
table{{width:100%;border-collapse:collapse;background:white}}td,th{{padding:8px 12px;text-align:left;border-bottom:1px solid #d8e1e8}}
th{{background:#244156;color:white}}div{{overflow:auto}}td{{overflow-wrap:anywhere}}small{{color:#537083}}
input{{font:inherit;padding:6px;min-width:45%}}.warn{{color:#9c3709}}details{{padding:8px 0;overflow-wrap:anywhere}}
summary{{cursor:pointer}}details details{{padding-left:1em;border-left:2px solid #d8e1e8}}
.validation{{margin:16px 0}}.validation table{{min-width:860px}}.validation th{{font-size:.92em}}
.validation td:first-child{{width:26%}}.validation td:last-child{{min-width:124px}}
.validation button,.validation select{{font:inherit;padding:5px 9px;color:#193847;background:white;border:1px solid #8da7ae;border-radius:5px}}
.validation button:not(:disabled){{cursor:pointer;color:#0c6157}}.validation button:disabled{{opacity:.55}}
.validation button:hover:not(:disabled){{background:#e0f3f0}}
.validation .filters{{display:flex;gap:12px;align-items:center;flex-wrap:wrap;overflow:visible}}
.validation .verified{{color:#0c6452}}.validation .failed,.validation .unsupported{{color:#a03411;font-weight:bold}}
.validation .executed{{color:#254f91}}.validation .unmatched{{color:#735824}}
</style><h1>{title}</h1>"""]
    audits = report.get("audits", {})
    links = [f'<a href="#validation-{escape(name)}">筛选{escape(CANDIDATES.get(name, name))}逐项结果</a>'
             for name, item in audits.items() if item.get("validation")
             and not (name == "upstream" and item == audits.get("fork"))]
    if "phaseSelections" in report.get("selections", {}):
        links.insert(0, '<a href="#phase-selections">查看手动选牌的触发时机与变更</a>')
    if links:
        page.append("<p>" + " · ".join(links) + "</p>")
    page.append("<section>")
    page.extend("<p>" + escape(line) + "</p>" for line in summary(report))
    page.append("</section><p><small>调用无异常包含强制调用。命中按合成局面中的原生条件或选取结果计数，"
                "机关按当回合分抽牌前后各取组内首个符合条件的记录。未命中不计为执行异常，横线表示未测独立条件。"
                "专项断言只核实列出的输入与期望值，引用检查只追踪主表关系。</small></p>")
    if report.get("selections"):
        page.append(selection_html(report["selections"], audits.get(report.get("selected", "fork"))))
    if scene := report.get("manualScenes"):
        page.append(solver_scenes.html(scene))
    if "samples" in report:
        page.append(f"<h2>搜索对比 · {report['samples']} 个回放样本</h2>")
        if modes := report.get("replayModes"):
            page.append("<p>三种目标合计，按模式统计回放次数。</p><ul>")
            page.extend(f"<li>{escape(mode)} · {n}</li>" for mode, n in modes.items())
            page.append("</ul><p>跨模式回放使用合成局面。旧版对比只回放兼容的普通课程、审查和塔的普通目标。</p>")
        merged = report.get("merged", {})
        counts = Counter(r.get("goalMode") for r in merged.get("fork", []))
        if counts:
            page.append(f"<p>普通 {counts[0]}，保留饮料 {counts[2]}，达标 {counts[1]}。</p>")
        page.append("<div><table><tr><th>对比</th><th>更好</th><th>持平</th><th>退步</th><th>不可比较</th></tr>")
        live = report.get("vs_live", {})
        for label, ab in [("桌面原生核心对比（相同局面、相同转移预算）", report.get("core_ab")),
                          ("合并数据与上游数据", report.get("pack_ab")),
                          ("合并数据与本地基准", live.get("fork")),
                          ("上游数据与本地基准", live.get("upstream")),
                          ("已有制包候选数据与本地基准（普通模式）", report.get("release_ab"))]:
            if ab:
                page.append(f"<tr><td>{label}</td><td>{ab['wins']}</td><td>{ab['ties']}</td>"
                            f"<td>{ab['losses']}</td><td>{ab.get('incomparable', 0)}</td></tr>")
        page.append("</table></div>")
    for name, audit in report.get("audits", {}).items():
        if name == "upstream" and audit == report["audits"].get("fork"):
            page.append("<p>上游候选在合并核心上的效果检查结果与合并候选相同。</p>")
            continue
        page.append(f'<h2 id="validation-{escape(name)}">{escape(CANDIDATES.get(name, name))} · '
                    f"{audit['assertions']} 项断言，{len(audit['failures'])} 项失败</h2>")
        page.append(solver_coverage.html(audit))
        if sections := audit.get("sections"):
            page.append("<h3>组合专项</h3><div><table><tr><th>项目</th><th>局面</th><th>断言</th>"
                        "<th>断言失败</th><th>失败样例</th></tr>")
            for key, group in sections.items():
                cases = "<br>".join(escape(test["case"]) for test in audit["failures"] if test.get("section") == key)
                page.append(f"<tr><td>{escape(group['title'])}</td><td>{group['scenarios']}</td>"
                            f"<td>{group['assertions']}</td><td>{group['failures']}</td><td>{cases or '—'}</td></tr>")
            page.append("</table></div>")
        if hif := audit.get("sections", {}).get("hif"):
            if "transitions" in hif:
                page.append(f"<h3>HIF 正赛</h3><p>支援卡 {int(hif['supports'])} 张，连续核对 "
                            f"{int(hif['transitions'])} 次局面变化，{int(hif['finished'])}/2 局与末次预计终分一致。"
                            "旧日志缺支援卡列表，使用模拟的有效概率验证。实机读取和实际结算需另行确认。</p>")
        if tops := audit.get("tops"):
            page.append("<h3>TOPS 课程与审查</h3><p>检查课程封顶与同分体力、对手分数和估算回退、"
                        "适应力α补牌与同回合续出、定制引用、达标后的任务奖励和末节策略。</p>")
            page.append(f"<p>其中 {int(tops['split'])} 个条件依赖歌唱、舞蹈或视觉分项。"
                        "课程缺少分项时跳过对应任务并提示，保留可计算的路线。</p>")
        if audit["failures"]:
            page.append("<pre class='warn'>" + escape(json.dumps(audit["failures"], ensure_ascii=False, indent=2)) + "</pre>")
        page.append(f"<h3>常规扫描与主表收录 · {audit['scenarios']} 组局面</h3>"
                    "<div><table><tr><th>主表</th><th>记录</th><th>编入</th><th>调用无异常</th><th>命中</th>"
                    "<th>始终未命中</th><th>执行异常</th><th>无法执行</th><th>未编入</th></tr>")
        for k, row in audit["tables"].items():
            page.append(f"<tr><td>{TABLES[k]}</td><td>{row['rows']}</td>")
            if row["check"] == "references":
                page.append("<td colspan='7'>引用检查</td>")
            else:
                page.extend(f"<td>{row.get(key, '—')}</td>" for key in
                            ("compiled", "called", "matched", "unmatched", "failed", "blocked", "omitted"))
            page.append("</tr>")
        page.append("</table></div>")
        if audit.get("chains"):
            page.append(solver_chains.html(audit["chains"]))
        if audit.get("checks"):
            page.append(f"<details><summary>已核实的断言结果（{audit['verified']} 项）</summary><div><table>"
                        "<tr><th>样例</th><th>实际值</th><th>期望值</th></tr>")
            for test in audit["checks"]:
                page.append(f"<tr><td>{escape(test['case'])}</td><td>{escape(str(test['actual']))}</td>"
                            f"<td>{escape(str(test['expected']))}</td></tr>")
            page.append("</table></div></details>")
        labels = dict(unsupported="执行异常", partial="部分局面异常", omitted="未编入", blocked="无法执行",
                      extra="数据包独有", dangling="缺失引用")
        page.append("<details open><summary>异常及收录差异</summary><div><table><tr><th>记录</th><th>类型</th><th>使用来源</th></tr>")
        for x in sorted(audit["issues"], key=lambda x: not x["linked"]):
            owners = escape(" / ".join(x["owners"] + x["external"]) or "未查到入口")
            if x.get("references"):
                owners += "<br>" + "<br>".join(map(escape, x["references"]))
            if x.get("paths"):
                owners += "<details><summary>主表引用路径（含未挂载模板）</summary>"
                for path in x["paths"]:
                    owners += "<p>" + " → ".join(escape((field + " → " if field else "") + key)
                                                  for key, field in path) + "</p>"
                owners += "</details>"
            page.append(f"<tr><td>{escape(x['id'])}<br><small>{escape(x['effect'])}</small></td>"
                        f"<td>{labels[x['kind']]}</td><td>{owners}</td></tr>")
        page.append("</table></div></details>")
    page.append('<p><a href="report.json">查看逐项诊断与 A/B 结果</a></p></html>')
    with (dest / "index.html").open("w", encoding="utf8") as fh:
        for part in page:
            fh.write(part + "\n")
