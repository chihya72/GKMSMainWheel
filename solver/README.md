# 快照求解与数据工具

`engine` 和 `GakumasCLI/native` 共同实现手动出牌、选牌、路线验证、任务判定和条件搜索。命令行和三端使用同一份引擎。这里不包含游戏原表、预编译数据、游戏进程接入、界面、账号或对局日志。请使用自己有权限使用的主表。许可证及署名见 [LICENSE](../LICENSE) 和 [NOTICE](../NOTICE)。

## 独立制包

在 64 位 Windows 使用 PowerShell 7、Python 3.11+、numpy、PyYAML、zstandard、Visual Studio C++ x64 和 Windows SDK。下面从仓库根目录执行。将 `GKMS_MASTER_ORIG` 指向原始 YAML 目录，目录上一级应有 `master-version.txt`。准备过程在临时副本中编译 DLL 和生成字符串表，避免修改源码目录里的字符串文件。

```powershell
$ErrorActionPreference = 'Stop'
$orig = (Resolve-Path -LiteralPath $env:GKMS_MASTER_ORIG).Path
$work = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString('N'))
$src = Join-Path $work 'core'
[void](New-Item -ItemType Directory -Path $src)
$prefix = $src.Replace('\','/') + '/'
[string[]]$export = @('-c','core.autocrlf=false','checkout-index','--all',"--prefix=$prefix")
& git.exe @export
if ($LASTEXITCODE -ne 0) { throw '导出失败' }
$tools = Join-Path $src 'solver\tools'
$prep = @{ MasterSource=$orig; CoreSource=$src }
& (Join-Path $tools 'prepare_exam_solver.ps1') @prep
$version = (Get-Content -LiteralPath (Join-Path (Split-Path -LiteralPath $orig) 'master-version.txt') -Raw).Trim()
[string[]]$pack = @('-B','-X','utf8',(Join-Path $tools 'build_solver_pack.py'),
    '--from-master','--master',$version,'--revision','1','--out',$work)
& python.exe @pack
if ($LASTEXITCODE -ne 0) { throw '制包失败' }
```

示例的修订号 1 仅供离线使用。文件名中的 v1 表示格式。外部数据只提供规则表，引擎会重建中性初始状态。实际订阅需按内容变化递增修订号，保持规则和布局版本兼容。编译器直接读取原始字段，保留 `isEndTurnLost`，运行时按 Refine 设置应用。

## 验证及求解

编译下面两个原生程序时，设置 `GKMS_JSON_INCLUDE` 指向含 `nlohmann\json.hpp` 的目录，`GKMS_ZLIB_LIB` 指向 x64 zlib.lib，头文件应在同一安装根目录的 include 目录内。也可使用已有的 Conan 2 zlib 缓存。无需任何客户端源码。

```powershell
$file = Join-Path $work 'solver-v1.json'
[string[]]$check = @('-B','-X','utf8',(Join-Path $tools 'verify_pack.py'),
    '--master',$orig,'--pack',$file,'--report',(Join-Path $work 'report.json'))
& python.exe @check
if ($LASTEXITCODE -ne 0) { throw '规则验证失败' }
[string[]]$build = @('-B','-X','utf8',(Join-Path $tools 'solver_bench.py'),'--build-cli',$work)
& python.exe @build
if ($LASTEXITCODE -ne 0) { throw '编译失败' }
[string[]]$example = @('-B','-X','utf8','-c',
    'import sys,json;sys.path.insert(0,sys.argv[1]);import solver_bench as b;print(json.dumps(dict(row=dict(next(b.positions()),game=1),seconds=1,conditions=dict(minimumHp=2))))',$tools)
$request = & python.exe @example
if ($LASTEXITCODE -ne 0) { throw '局面生成失败' }
[string[]]$inputs = @($file)
$request | & (Join-Path $work 'solve.exe') @inputs
if ($LASTEXITCODE -ne 0) { throw '求解进程失败' }
```

每行输入一个 UTF-8 JSON 对象，每行输出一个完整结果或 `error`。快照示例见 [solver_bench.py](tools/solver_bench.py) 的 `snapshot` 和 `tops_cases`。同一进程按对局和局面验证可继续使用的路线，独立对局请使用不同的 `game`。每条输入都应包含完整的实际状态。

| 字段 | 含义 |
| --- | --- |
| `row` | 必填的局面对象，提交条件时需含非负 `game` |
| `seconds` | 搜索预算 1 到 60 秒，默认 3 秒 |
| `prioritizeMissions` | 优先完成特殊任务，默认开启 |
| `conditions.allowed` | 从第 1 个饮料槽开始按位计数，1、2、4、8，默认允许全部可用槽 |
| `conditions.minimumHp` | 结算体力下限，0 表示不限制 |
| `conditions.share` | 歌唱、舞蹈、视觉三个整数百分比，合计 100，省略时不限制 |
| `conditions.tolerance` | 每色允许的百分点误差，默认 3 |
| `select` | 仅在选牌快照中提供 `min` 和 `max`，需要实际候选、触发来源和阶段 |

`solver_probe.cpp` 使用固定转移预算做重复测试。它和按秒计算的 `solve.cpp` 用途不同。公开测试以合成局面和本地提供的表为输入，接入端可另行提供前端回归测试。通过检查不保证任意局面达到理论最高分。
