#requires -Version 7.0
# Local, offline exam solver. Requires 64-bit Python 3.11+, numpy, PyYAML,
# zstandard, VS x64 C++ tools and Windows SDK. MainWheel includes LICENSE/NOTICE.
[CmdletBinding()]
param(
    [string]$MasterSource,
    [string]$CoreSource = (Join-Path $PSScriptRoot '..\..'),
    [string]$Python = 'python.exe',
    [switch]$SkipMaster,
    [switch]$SkipNative
)

$ErrorActionPreference = 'Stop'
$src = (Resolve-Path -LiteralPath $CoreSource).Path
$native = Join-Path $src 'GakumasCLI\native'

function Invoke-SolverPython([string]$Code, [string[]]$Inputs) {
    [string[]]$arguments = @('-B', '-P', '-X', 'utf8', '-u', '-c', $Code) + $Inputs
    & $Python @arguments
    if ($LASTEXITCODE -ne 0) { throw "Solver preparation failed with Python exit code $LASTEXITCODE" }
}

function Build-MainWheelNative {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    [string[]]$vsArgs = @('-latest','-products','*','-requires','Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath')
    $vs = & $vswhere @vsArgs
    if ($LASTEXITCODE -ne 0) { throw "vswhere failed with exit code $LASTEXITCODE" }
    if (-not $vs) { throw 'Requires Visual Studio with MSVC x64 tools.' }
    $vcTools = Join-Path $vs 'VC\Tools\MSVC'
    $vc = Get-ChildItem -LiteralPath $vcTools -Directory | Sort-Object { [version]$_.Name } -Descending |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'bin\Hostx64\x64\cl.exe') } |
        Select-Object -First 1 -ExpandProperty FullName
    $kits = (Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -Name KitsRoot10).KitsRoot10
    $sdk = Get-ChildItem -LiteralPath (Join-Path $kits 'Lib') -Directory -Filter '10.*' |
        Sort-Object { [version]$_.Name } -Descending |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'um\x64\kernel32.lib') } |
        Select-Object -First 1 -ExpandProperty Name
    if (-not $vc -or -not $sdk) { throw 'Requires MSVC and the x64 Windows SDK.' }
    $compiler = Join-Path $vc 'bin\Hostx64\x64\cl.exe'
    $include = Join-Path $kits 'Include' $sdk
    $lib = Join-Path $kits 'Lib' $sdk
    $nativeBuild = Join-Path $native 'build'
    [void][IO.Directory]::CreateDirectory($nativeBuild)
    $dll = Join-Path $nativeBuild 'gkmscore.dll'
    [string[]]$compileArgs = @(
        '/nologo','/utf-8','/O2','/Ob3','/arch:AVX2','/std:c++17','/LD','/MD','/fp:precise','/EHs-c-','/DNDEBUG'
        "/I$(Join-Path $vc 'include')"
        "/I$(Join-Path $include 'ucrt')"
        "/I$(Join-Path $include 'shared')"
        "/I$(Join-Path $include 'um')"
        (Join-Path $native 'api.cpp')
        "/Fo:$(Join-Path $nativeBuild 'api.obj')"
        "/Fe:$dll"
        '/link'
        "/IMPLIB:$(Join-Path $nativeBuild 'gkmscore.lib')"
        "/LIBPATH:$(Join-Path $vc 'lib\x64')"
        "/LIBPATH:$(Join-Path $lib 'ucrt\x64')"
        "/LIBPATH:$(Join-Path $lib 'um\x64')"
    )
    & $compiler @compileArgs
    if ($LASTEXITCODE -ne 0) { throw "Native build failed with exit code $LASTEXITCODE" }
}

$checkPython = @'
import struct, sys
if sys.version_info < (3, 11) or struct.calcsize("P") != 8:
    raise RuntimeError("Requires Python 3.11+ x64")
import numpy, yaml, zstandard
print(f"Python {sys.version.split()[0]} at {sys.executable}")
'@
Invoke-SolverPython $checkPython @()
if (-not $SkipMaster -and !$MasterSource) { throw "Specify -MasterSource pointing to the raw master YAML directory." }
if (-not $SkipMaster) { $MasterSource = (Resolve-Path -LiteralPath $MasterSource).Path }
if (-not (Test-Path -LiteralPath (Join-Path $native 'api.cpp'))) {
    throw 'CoreSource must point to the GKMSMainWheel source directory.'
}
if (-not $SkipNative) { Build-MainWheelNative }

# Build only exam tables and the native string index. Use the local mirror's
# version label in place of upstream's optional Git subprocess.
$buildTables = @'
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from GakumasCLI.tools import master_bootstrap as bootstrap, master_convert
mirror = Path(sys.argv[2])
info = mirror.parent / "master-version.txt"
version = info.read_text(encoding="utf-8-sig").strip() if info.is_file() else "local YAML"
bootstrap._source = lambda _: f"gakumasu-diff {version}"
source, rows = bootstrap.build(mirror, bootstrap.MASTER, bootstrap.load_schema())
print(f"Built {len(rows)} tables from {source} ({sum(rows.values())} rows)")
n, added = master_convert.append_strings(bootstrap.STRINGS)
print(f"Native string table {n} -> {n + len(added)}")
'@
if (-not $SkipMaster) {
    Invoke-SolverPython $buildTables @($src, $MasterSource)
}

$verify = @'
import os, sys
sys.path.insert(0, sys.argv[1])
from GakumasCLI import paths
from GakumasCLI.engine.rng import ExamRandom
from GakumasCLI.engine.shuffle import shuffle_deck
from GakumasCLI.native.native_search import NativeSearch
from GakumasCLI.native.native_session import _lib, gk_shuffle
from GakumasCLI.scenario.exam_session import Master

# Test this build even if an existing installation sets global overrides.
os.environ["GKMS_NATIVE_LIB"] = str(paths.NATIVE_DLL)
os.environ["GKMS_NATIVE_STRINGS"] = str(paths.NATIVE_STRINGS)
native = _lib()
NativeSearch(native)
cards = list(range(17))
rng = ExamRandom(2026)
shuffled = gk_shuffle(cards, rng.state)
shuffle_deck(cards, rng)
if shuffled != (cards, rng.state):
    raise RuntimeError("Python and native shuffle results differ")
master = Master.load(paths.MASTER_DIR)
native.load_master(master, native.strings)
print(f"MainWheel loaded {len(master.cards)} card levels and {len(master.effects)} effects")
print(f"{paths.NATIVE_DLL} (rules {native.exam_rules_version}, API {native.lib.gk_api_version()})")
'@
Invoke-SolverPython $verify @($src)
