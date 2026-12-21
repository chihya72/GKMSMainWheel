# GKMSMainWheel

学園アイドルマスター 的考试引擎与原生核心、培育模拟器、出牌网络。

Ver1.2 Aufbruch

| 目录 | 内容 |
|---|---|
| `GakumasCLI/` | 考试引擎、C++ 原生核心 |
| `GKMSPS/` | 培育模拟器 |
| `GKMSUINet/` | 出牌网络 |
| `GKMSCode/` | 统一分享码与它的字典（[简介](GKMSCode/README.md)） |

## 本次更新（Ver1.2）

- **考试规则从 77 版升到 91 版**，以下几处现在和游戏一致：
  - 开局放不进手牌的初期手札，按游戏的顺序留在牌堆顶，第 2 回合先抽到；以前全部放进手牌。
  - 好印象为 0 时，依赖好印象的レッスン效果什么都不做；以前算出 0 之后还会加上集中。
  - 「一途な従者」「柔らかな光の中で」的「次のターン」效果在对的回合结束时生效。
  - 一回合只触发一次的出牌次数间隔触发（如 TOPS辞典（紫）），触发之后本回合的出牌不再计数；以前继续计数，会提前触发。
  - 带「レッスン回数+1」成长的卡，次数也加到 effect 23。
  - 随机补到 N 张的移动按差额移动，候选不够时既不移动也不抽牌；饮料的效果读执行那一刻的手牌，不再是回合开始时的手牌；几张卡放进牌堆随机位置时一张接一张放，随机位置也可以是牌堆末尾。
  - 一张卡最多带 12 个定制（以前 4 个），按卡自身的顺序生效。
  - 追加的回合沿用上一回合的颜色；メタモルフォーゼ 改变前的分数乘以 (1 − DownPermil)，絶好調的回合数和集中、好調一样只变一。
  - 「トラブルカードを引いた時」计入回合开始的抽牌；被效果或自己的出牌移到除外的卡，在移动的那一刻触发；卡的パラメータ成长也提高 effect 147。
- **TOPS（初星プロデューサー等級試験）：**
  - 游戏 12-11 版加入的效果：卡牌除外（effect 239，除外区在シンクロ以外也能用）、按比例削减各类增益（246–250）、强制结束回合（252），以及场地条件 60–63（本回合消耗的体力、三属性各自的得分）。effect 251 仍不支持，含它的回合在开局时被拒绝。
  - 开局：进度牌组、考试设置、直接触发的卡、P 道具的次数上限，开局时的选卡（`scenario/tops_opening.py`）；没接上时的再挑战，由保存的随机状态推出开局（`scenario/tops_restart.py`）。
  - 任务在原生状态里计数，结算时比较各奖励槽；生成的卡在回合结束时按游戏的规则消失。
  - 审查过了名次线以后，按完成的任务、留下的体力、分数依次比较，最后一节只看分数；课程先保体力，体力相同再比更早结束（以前只比体力，大多打满十回合）。
  - 审查可以用从排行榜统计的先验来搜索（`hif_route_search.loadout_policy`）。
  - 新增 `scenario/refine_history.py`：读取排行榜里的 TOPS 履历（最终牌组、P 道具、突破加成、每场审查的种子与操作）。
- **原生核心：** 一回合最多 256 张卡（以前 64），搜索路线最长 480 步（以前 160），开局状态最多 64 个（以前 32），卡超过 80 张以后的卡牌搜索不再被拒绝。状态布局从 22 版升到 27 版，时间线从 3 版升到 4 版。
- **培育：**
  - 新增 `produce/attr_control.py`：推荐路线先让最近一场审查的三属性都到審査基準（没有 △ / ×），再看控属性，最后才看评分；以前只看评分。选拔审查可以自动控分。
  - 老师周（本戦）的规则进入共用的培育计划和模拟器的自动打（`GKMSPS/ps/autoplay.py`）：差し入れ、变化时放弃哪张卡、相談删掉这一轮得到的卡、幕間的体力线和花费顺序、三属性下限。
  - 培育计划新增 `choices`（事件、差し入れ、卡、饮料、P 道具各选第几项）；相談删卡后若还有没用的刷新，先刷新。
  - GKMSPS 的日程预测可以选目标：满分培育、冲 S4+、最高分 S5；新增 H.I.F 的成对预览和候选比较（`advisor.py`、`candidates.py`），以及由两场审查记录推出的本戦评分目标（`targets.py`）。
- **出牌网络：** 环境加入 N.I.A 的审查、初 的审查和课程，画面格式 `uiobs.v2` 也覆盖 N.I.A 和初。
- **种子求解**（`tools/hif_seed_solve.py`）：读出审查对手每回合的分数，按随机数状态的区间扫描；本戦从第一屏显示的对手最终分就能求解。
- **去掉了：** 会话的后端开关（只用原生核心，`native_session.backend()` 已删除）、空的 Python 专用卡表（`diffrun.PYTHON_ONLY_CARDS`）、路线规划里没用到的机会值；没有审查数据的偶像不再借用别的偶像的审查表。
- **支持 2026-12-15 的游戏数据**（master `48c0314c`）。

## 准备

Python 3.11 以上。仓库不含游戏数据，master 由 [vertesan/gakumasu-diff](https://github.com/vertesan/gakumasu-diff) 在本地生成。

```
pip install -r requirements.txt
git clone --depth 1 https://github.com/vertesan/gakumasu-diff ../gakumasu-diff
python -B GakumasCLI/gkms.py master-bootstrap build --mirror ../gakumasu-diff
```

原生核心：

- Linux：`sh GakumasCLI/native/build.sh`
- Windows：在仓库根目录的 `gkms.local.cmd` 写入 `set "GKMS_VCVARS=<vcvars64.bat 的路径>"`，再运行 `GakumasCLI\native\build.cmd GakumasCLI\native\build`

GKMSUINet 的训练与导出另需 `torch`、`onnxruntime`。

## 使用

```
python -B -m GKMSPS.ps.cli play GKMSPS/examples/formation.json
python -B -m GKMSPS.ps.cli auto GKMSPS/examples/formation.json --engine
python -B -m GKMSCode.gkmscode decode GkmscodeABomcTdkUS
pip install pytest
python -m pytest -q tests
```

## 联系 / 連絡 / Contact

- 假如任何朋友有技术上的问题，或者想和我讨论，欢迎给我发邮件：yuzeis0913@163.com
- 技術的なご質問がある方や、私と議論したい方は、お気軽に yuzeis0913@163.com までメールをお送りください。
- If you have any technical questions or would like to discuss anything with me, you are welcome to email me at yuzeis0913@163.com.

## 许可证

[AGPL-3.0-or-later](LICENSE)
