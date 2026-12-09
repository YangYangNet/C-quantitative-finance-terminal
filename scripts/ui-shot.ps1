# 重新生成 UI 原型截图并跑一遍联动自检。
#
# 截图走 QT_QPA_PLATFORM=offscreen，因此必须在 QApplication 之前设置
# QT_QPA_FONTDIR 指向系统字体目录；否则离屏平台找不到字体，整窗都是豆腐块。
#
# 用法：
#   scripts/ui-shot.ps1                 # 构建 release 预设后截图 + 自检
#   scripts/ui-shot.ps1 -SkipBuild      # 只截图（改的是脚本/主题值时用）
param(
    [switch]$SkipBuild,
    [string]$Out = 'docs/subsystems/figures/ui-prototype.png'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not $SkipBuild) {
    & powershell -ExecutionPolicy Bypass -File scripts/dev-build.ps1 -Preset release -NoTest
    if ($LASTEXITCODE -ne 0) {
        throw "build failed: exit $LASTEXITCODE"
    }
}

$exe = 'build/release/apps/desktop/prototype/qfterm_proto.exe'
if (-not (Test-Path $exe)) {
    throw "prototype exe not found: $exe"
}

if (Test-Path 'C:/Windows/Fonts') {
    $env:QT_QPA_FONTDIR = 'C:/Windows/Fonts'
}

& $exe --selftest
if ($LASTEXITCODE -ne 0) {
    throw "prototype selftest failed: exit $LASTEXITCODE"
}

& $exe --shot $Out
if ($LASTEXITCODE -ne 0) {
    throw "screenshot failed: exit $LASTEXITCODE"
}

$file = Get-Item $Out
Write-Host ("screenshot: {0} ({1} bytes)" -f $file.FullName, $file.Length)
