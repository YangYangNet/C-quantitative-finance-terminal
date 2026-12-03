<#
.SYNOPSIS
    M0 验收：初始化 VS 环境 → 配置 → 构建 → 测试 → 启动 → 测增量构建耗时。

.DESCRIPTION
    在普通 PowerShell 里运行：
        powershell -ExecutionPolicy Bypass -File scripts\verify-m0.ps1

    这个脚本解决一个关键问题：vcpkg 在 MSVC triplet 下编译依赖（gtest 等）
    时，需要完整的 VS 开发者环境（INCLUDE/LIB/PATH + mt.exe/rc.exe）。
    在普通 shell 里直接跑 `cmake --preset debug` 会因 CMAKE_MT-NOTFOUND 失败。
#>

$ErrorActionPreference = 'Stop'
$ProjectDir = Split-Path -Parent $PSScriptRoot
$VsInstall = 'D:\Visual Studio\Visual Studio 2022\Community'
$DevShellDll = Join-Path $VsInstall 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll'

# 清理小写代理变量：某些环境下 DevShell 会因大小写重复键而失败
Remove-Item Env:https_proxy -ErrorAction SilentlyContinue
Remove-Item Env:http_proxy -ErrorAction SilentlyContinue
Remove-Item Env:no_proxy -ErrorAction SilentlyContinue

Write-Host '==> 初始化 VS 2022 开发者环境' -ForegroundColor Cyan
Import-Module $DevShellDll
Enter-VsDevShell -VsInstallPath $VsInstall -SkipAutomaticLocation | Out-Null
if (-not $env:INCLUDE -or -not $env:LIB) {
    throw 'VS 环境初始化失败：INCLUDE/LIB 未设置。请在 x64 Native Tools Command Prompt 里运行本脚本。'
}

Set-Location $ProjectDir

function Invoke-Step {
    param([string]$Name, [scriptblock]$Action)
    Write-Host "`n==> $Name" -ForegroundColor Cyan
    $sw = [Diagnostics.Stopwatch]::StartNew()
    & $Action
    if ($LASTEXITCODE -ne 0) { throw "$Name 失败（exit $LASTEXITCODE）" }
    $sw.Stop()
    Write-Host ("    [{0:N2}s]" -f $sw.Elapsed.TotalSeconds) -ForegroundColor DarkGray
}

# 第 1 步：configure（首次会触发 vcpkg 安装依赖，可能几十秒到几分钟）
Invoke-Step 'cmake --preset debug' { cmake --preset debug }

# 第 2 步：build
Invoke-Step 'cmake --build --preset debug' { cmake --build --preset debug }

# 第 3 步：test
Invoke-Step 'ctest --preset debug' { ctest --preset debug }

# 第 4 步：启动 exe，确认不崩溃
$exe = Join-Path $ProjectDir 'build\debug\apps\desktop\qfterm.exe'
if (-not (Test-Path $exe)) { throw "找不到 $exe" }
Write-Host "`n==> 启动 $exe" -ForegroundColor Cyan
$proc = Start-Process -FilePath $exe -PassThru
Start-Sleep -Seconds 2
if ($proc.HasExited) { throw "qfterm.exe 启动后立即退出（exit $($proc.ExitCode)）" }
Write-Host "    OK：进程在运行（PID $($proc.Id)），关闭它" -ForegroundColor DarkGray
Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue

# 第 5 步：增量构建耗时（M0 验收指标 < 5s）
Write-Host "`n==> 增量构建测试（touch main.cpp → rebuild）" -ForegroundColor Cyan
$main = Join-Path $ProjectDir 'apps\desktop\main.cpp'
(Get-Item $main).LastWriteTime = Get-Date
$sw = [Diagnostics.Stopwatch]::StartNew()
cmake --build --preset debug | Out-Null
$sw.Stop()
$secs = $sw.Elapsed.TotalSeconds
$color = if ($secs -lt 5) { 'Green' } else { 'Yellow' }
Write-Host ("    增量构建耗时：{0:N2}s" -f $secs) -ForegroundColor $color
if ($secs -lt 5) {
    Write-Host "    ✓ M0 验收通过：增量构建 < 5s" -ForegroundColor Green
} else {
    Write-Host "    ! 增量构建超过 5s。检查是否首次构建、杀毒软件扫描、或 Qt DLL 拷贝开销。" -ForegroundColor Yellow
}
