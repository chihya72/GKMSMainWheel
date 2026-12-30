"""Per-record evidence from targeted native probes, independent of the snapshot scan."""
from collections import Counter, defaultdict
from html import escape
import json


STATUS = {"verified": "已验证", "executed": "仅执行或部分验证", "unmatched": "未命中",
          "unsupported": "尚不支持", "failed": "断言失败"}
STAGES = {"install": "安装", "trigger": "触发", "stack": "叠加", "expire": "到期",
          "cleanse": "净化", "reinstall": "重新安装", "sourceInstall": "原表效果施加",
          "cleansePreserves": "净化保留附魔"}
PROBES = {
    "trigger_coverage": ("triggers", "触发器判定与计数", "按主表触发器 ID，核对条件与计数分发。"),
    "enchant_coverage": ("enchants", "状态附魔", "按附魔 ID，分别核对适用的生命周期阶段。"),
    "gimmick_coverage": ("gimmicks", "机关分发", "按机关组 ID 和优先级，区分条件匹配与实际分发。"),
    "pick_coverage": ("effects", "手动选牌", "任一选择槽为 Select 的效果，按效果 ID 去重。"),
    "restore_coverage": ("restore", "读回对比", "按模式和对比项目统计，每项可含多组离线样例。"),
    "lesson_coverage": ("lessons", "普通课程", "按课程等级 ID，参数相同的等级可复用手动目标求解结果。"),
    "search_coverage": ("searches", "卡牌检索", "按检索条件 ID，命中候选不代表相关卡牌已打出。"),
}
FIELDS = {
    "triggers": ("phaseTypes", "phaseValues", "fieldStatusTypes", "fieldStatusValues", "produceCardSearchId"),
    "enchants": ("produceExamTriggerId", "produceExamEffectIds"),
    "card_enchants": ("produceExamTriggerId", "produceCardGrowEffectIds", "triggerCount"),
    "gimmicks": ("startTurn", "fieldStatusType", "fieldStatusValue", "fieldStatusProduceCardSearchId",
                 "produceExamEffectId"),
    "effects": ("effectType", "produceCardSearchId", "produceCardSearchId2"),
    "lessons": ("limitTurn", "successThreshold", "resultTargetValueLimit"),
    "searches": ("cardPositionType", "cardCategories", "produceCardIds", "produceCardPoolId"),
}


def identity(table, row):
    return row["id"], row.get("priority") if table == "gimmicks" else None


def describe(table, row):
    def label(value):
        return ", ".join(map(str, value)) if isinstance(value, list) else str(value)

    return " · ".join(f"{key}={label(row[key])}" for key in FIELDS.get(table, ())
                      if row.get(key) not in (None, "", []) and not str(row[key]).endswith("_Unknown"))


def _classify(section, item):
    status = item["status"]
    if status not in STATUS:
        raise ValueError(f"Unknown coverage status {status} for {section} {item['id']}")
    if status != "verified":
        return status
    # Only the probe can certify the actual dispatch or comparison. Neither
    # snapshot hits nor equality of a few input fields promote a record.
    if item.get("positive") is not True:
        return "executed"
    if item.get("negative") is not True or (section != "trigger_coverage" and item.get("boundary") is not True):
        return "executed"
    if section == "enchant_coverage":
        stages = item.get("stages", {})
        required = {"install", "trigger", "stack", "expire", "cleanse", "reinstall"}
        if (stages.get("trigger") is not True or not required.issubset(stages)
                or any(value is False for value in stages.values())):
            return "executed"
    return status


def _lifecycle(records):
    result = {}
    for stage in STAGES:
        counts = Counter(row.get("stages", {}).get(stage, "unknown") for row in records)
        result[stage] = dict(tested=counts[True], pending=counts[False],
                             na=counts[None], unknown=counts["unknown"])
    return result


def _enchant_sources(tables):
    origins = defaultdict(list)
    for table in ("effects", "itemEf", "produce"):
        for row in tables.get(table, ()):
            if target := row.get("produceExamStatusEnchantId"):
                origins[target].append(row["id"])
    for table in ("cards", "grows"):
        for row in tables.get(table, ()):
            if target := row.get("produceCardStatusEnchantId"):
                origins[target].append(f"{row['id']}/{row['upgradeCount']}" if table == "cards" else row["id"])
    return origins


def collect(sections, tables, native, names):
    """Leave probe payloads available in sections. Count a source record only
    once, even if a probe sent two attempts or a package contains an extra ID.
    """
    sections, validation = dict(sections), {}
    aliases = {name: key for key, name in names.items()}
    origins = _enchant_sources(tables) if "enchant_coverage" in sections else {}
    for section, (default, title, note) in PROBES.items():
        if section not in sections:
            continue
        probe = sections[section] = dict(sections[section])
        rows = probe["records"] = [dict(row) for row in probe.get("records", ())]
        grouped = defaultdict(list)
        for row in rows:
            table = row.get("table") or default
            row["table"] = aliases.get(table, table)
            status = _classify(section, row)
            if status != row["status"]:
                row["reportedStatus"], row["status"] = row["status"], status
            grouped[row["table"]].append(row)
        if section != "restore_coverage" or not grouped:
            grouped.setdefault(default, [])
        if section == "enchant_coverage":
            grouped.setdefault("card_enchants", [])
        for table, samples in grouped.items():
            by_case = section == "restore_coverage"
            source = names.get(table, table) if not by_case else f"{section} · {table}"
            raw = tables.get(table, ())
            if section == "pick_coverage":
                raw = [r for r in raw if any(r.get("pickRangeType" + i) == "ProducePickRangeType_Select"
                                             for i in ("", "2"))]
            expected = {identity(table, r): r for r in raw}
            master = len(expected)
            caption, basis = title, note
            if table == "card_enchants":
                caption, basis = "卡牌附魔", "只统计编入的附魔。未编入项另见收录差异。"
                compiled = set(native.get(table, {}).get("ids", ()))
                expected = {key: value for key, value in expected.items() if key[0] in compiled}
            if by_case:
                expected = {identity(table, r): {} for r in samples}
                master = None
            unique = {}
            repeats = extras = 0
            for row in samples:
                key = identity(table, row)
                if key not in expected:
                    row["outside"] = True
                    extras += 1
                    continue
                if meta := describe(table, expected[key]):
                    row["masterFields"] = meta
                if section == "enchant_coverage" and row["id"] in origins:
                    row["sourceIds"] = origins[row["id"]]
                if key in unique:
                    repeats += 1
                    # Keep the weaker outcome. A passing repeat cannot hide a failed assertion.
                    if list(STATUS).index(row["status"]) <= list(STATUS).index(unique[key]["status"]):
                        row["repeat"] = True
                        continue
                    unique[key]["repeat"] = True
                unique[key] = row
            missing = [dict(id=rid, priority=priority, masterFields=describe(table, row))
                       for (rid, priority), row in expected.items() if (rid, priority) not in unique]
            counts = Counter(r["status"] for r in unique.values())
            validation[section + "/" + table] = dict(
                section=section, table=table, source=source, title=caption, note=basis, master=master,
                total=len(expected), reported=len(unique), missing=missing, extras=extras, repeats=repeats,
                counts={key: counts[key] for key in STATUS},
                evidence={key: sum(row.get(key) is True for row in unique.values())
                          for key in ("positive", "negative", "boundary")},
                stages=_lifecycle(unique.values()) if section == "enchant_coverage" else {})
    return sections, validation


def has_failure(audit):
    return any(record.get("status") == "failed" for section in audit.get("sections", {}).values()
               for record in section.get("records", ()))


def summary(audit):
    for group in audit.get("validation", {}).values():
        statuses = "、".join(f"{label} {group['counts'][key]}" for key, label in STATUS.items())
        tail = f"，缺少专项记录 {len(group['missing'])}" if group["missing"] else ""
        yield f"{group['title']}专项基数 {group['total']}，{statuses}{tail}。"


def _details(audit):
    validation = audit["validation"]
    scans = {(table, identity(table, row)): len(row["hits"])
             for table, records in audit["coverage"].items() for row in records}
    for key, group in validation.items():
        section, table = group["section"], group["table"]
        for record in audit["sections"][section]["records"]:
            if record["table"] != table:
                continue
            scan = scans.get((table, identity(table, record))) if section != "restore_coverage" else None
            data = dict(record, group=key, scan=scan)
            if group["stages"]:
                data.setdefault("stages", {})
            yield data
        for row in group["missing"]:
            yield dict(row, group=key, scan=scans.get((table, identity(table, row))),
                       status="missing", detail="主表范围内未收到专项结果，不计入五种状态。")


def html(audit):
    groups = audit.get("validation")
    if not groups:
        return ""
    out = ['<div class="validation"><h3>逐项验证结果</h3>',
           '<p>每项只统计本专项的独立记录。已验证限于列出的行为和测试条件，部分验证包括仅核对参数或单个阶段。'
           '正例、反例和边界可重叠。不同专项的单位不同，不能相加计算总覆盖率。</p>',
           '<table><thead><tr><th>专项与来源</th><th>基数</th>']
    out.extend(f'<th>{label}</th>' for label in STATUS.values())
    out.append('<th>缺记录</th><th>正例 / 反例 / 边界</th></tr></thead><tbody>')
    for key, group in groups.items():
        title, source = escape(group["title"]), escape(group["source"])
        if group["master"] is not None and group["master"] != group["total"]:
            source += f' 主表共 {group["master"]} 条'
        note = escape(group["note"])
        if group["repeats"] or group["extras"]:
            note += f' 基数外 {group["extras"]} 条，重复 {group["repeats"]} 条，重复记录取较弱结果。'
        out.append(f'<tr><td><button type="button" data-group="{escape(key)}">{title}</button><br>'
                   f'<small>{source} · {note}</small></td><td>{group["total"]}</td>')
        out.extend(f'<td>{group["counts"][status]}</td>' for status in STATUS)
        flags = " / ".join(str(group["evidence"][k]) for k in ("positive", "negative", "boundary"))
        out.append(f'<td>{len(group["missing"])}</td><td>{flags}</td></tr>')
    out.append('</tbody></table>')
    if any(g["stages"] for g in groups.values()):
        out.append('<h4>附魔生命周期</h4><p>每格依次列出已测、未测、不适用、未提供的记录数。'
                   '已测表示探针确认该阶段，断言结果见逐项状态。合成边界仅适用于明细所列条件。'
                   '主表来源列出直接引用该附魔的记录。“原表效果施加”只统计实际执行过的施加效果。'
                   '“净化保留附魔”检查移除负面状态时附魔是否保留，与附魔本身可否净化分别统计。</p>'
                   '<table><tr><th>来源</th>' + "".join(f"<th>{name}</th>" for name in STAGES.values()) + "</tr>")
        for group in groups.values():
            if group["stages"]:
                out.append(f'<tr><td>{escape(group["title"])}</td>')
                for key in STAGES:
                    info = group["stages"][key]
                    out.append(f'<td>{info["tested"]} / {info["pending"]} / {info["na"]} / {info["unknown"]}</td>')
                out.append('</tr>')
        out.append('</table>')
    out.append(f"""<h4>查询专项明细</h4><p>常规扫描列为原有 {audit["scenarios"]} 组合成局面的命中次数。
        它不参与专项评级。横线表示没有对应的条件扫描。机关按组 ID 和优先级匹配。</p>
        <div class="filters">
        <label>专项 <select data-scope><option value="">全部专项</option></select></label>
        <label>状态 <select data-status><option value="">全部状态</option></select></label>
        <label>阶段 <select data-stage><option value="">全部阶段</option></select></label>
        <label>搜索 <input type="search" placeholder="ID、主表、触发条件或说明" data-query></label>
        <button type="button" data-reset>重置</button></div>
        <p><button type="button" data-prev>上一页</button> <span data-count role="status"></span>
        <button type="button" data-next>下一页</button></p>
        <noscript>逐项筛选需要 JavaScript。也可直接查看 report.json 中的 sections 和 validation。</noscript>
        <table><thead><tr><th>专项与 ID</th><th>状态</th><th>正例 / 反例 / 边界</th><th>常规扫描</th>
        <th>专项说明、生命周期与主表字段</th></tr></thead><tbody data-results></tbody></table>""")
    data = dict(groups={key: [g["title"], g["source"]] for key, g in groups.items()},
                status={**STATUS, "missing": "缺记录"}, stages=STAGES, rows=list(_details(audit)))
    # A master description or error can contain arbitrary markup. Never pass
    # it through innerHTML or allow it to close the embedded JSON element.
    payload = json.dumps(data, ensure_ascii=False, separators=(",", ":")).replace("<", r"\u003c")
    out.append(f'<script type="application/json" data-rows>{payload}</script>')
    out.append(FILTERS)
    out.append("</div>")
    return "".join(out)


FILTERS = """<script>
(() => {
  const root = document.currentScript.parentElement
  const get = key => root.querySelector('[data-' + key + ']')
  const {groups, status, stages, rows} = JSON.parse(get('rows').textContent)
  const scope = get('scope'), state = get('status'), stage = get('stage'), query = get('query')
  const labels = {true:'已测', false:'未测', null:'不适用', undefined:'未提供'}
  for (const [key, [title]] of Object.entries(groups)) scope.add(new Option(title, key))
  for (const [key, title] of Object.entries(status)) state.add(new Option(title, key))
  for (const [key, title] of Object.entries(stages)) {
    for (const [value, flag] of Object.entries(labels)) stage.add(new Option(title+' · '+flag, key+'/'+value))
  }
  const pageSize = 50
  let page = 0, found = []
  function render() {
    const start = page * pageSize, last = Math.min(start + pageSize, found.length)
    const body = get('results')
    body.replaceChildren()
    for (const r of found.slice(start, last)) {
      const row = body.insertRow()
      const cell = text => {
        const td = row.insertCell()
        td.textContent = text
        return td
      }
      cell(groups[r.group][0]+' · '+r.id+(r.priority == null ? '' : ' / 优先级 '+r.priority))
      const outcome = cell(status[r.status]+(r.outside ? '（基数外）' : r.repeat ? '（重复）' : ''))
      outcome.className = r.status
      cell([r.positive,r.negative,r.boundary].map(x => x == null ? '—' : x ? '是' : '否').join(' / '))
      cell(r.scan == null ? '—' : r.scan)
      const life = r.stages && Object.entries(stages).map(([k,v]) => v+' '+labels[r.stages[k]]).join(' · ')
      const reason = r.reportedStatus ? '专项未提供完整的正反例、所需边界或适用阶段证据' : ''
      const origin = r.sourceIds && '主表来源 '+r.sourceIds.join('、')
      cell([r.detail, reason, life, groups[r.group][1], r.masterFields, origin].filter(Boolean).join(' · '))
    }
    get('count').textContent = found.length ? (start+1)+'–'+last+' / '+found.length+' 条' : '没有匹配记录'
    get('prev').disabled = !page
    get('next').disabled = last >= found.length
  }
  function filter() {
    const text = query.value.trim().toLowerCase()
    const [part, value] = stage.value.split('/')
    page = 0
    found = rows.filter(r => (!scope.value || r.group === scope.value) &&
        (!state.value || r.status === state.value) &&
        (!part || (r.stages && String(r.stages[part]) === value)) &&
        (!text || [r.id,r.priority,r.detail,r.masterFields,r.sourceIds,...groups[r.group]].join(' ').toLowerCase().includes(text)))
    render()
  }
  function reset(key) {
    scope.value = key
    state.value = stage.value = query.value = ''
    filter()
  }
  root.querySelectorAll('[data-group]').forEach(button => button.onclick = () => {
    reset(button.dataset.group)
    scope.focus()
    scope.scrollIntoView({block:'center'})
  })
  for (const el of [scope, state, stage]) el.onchange = filter
  query.oninput = filter
  get('reset').onclick = () => reset('')
  get('prev').onclick = () => { page--; render() }
  get('next').onclick = () => { page++; render() }
  filter()
})()
</script>"""
