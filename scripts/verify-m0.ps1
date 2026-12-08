<#
.SYNOPSIS
    M0 验收：初始化 MSVC x64 环境 -> 配置 -> 构建 -> 测试 -> 启动 -> 测增量构建耗时。

.DESCRIPTION
    在普通 PowerShell 里运行：
        powershell -ExecutionPolicy Bypass -File scripts\verify-m0.ps1

    自动探测本机最新的 MSVC 与 Windows SDK，强制 x64 工具集，不依赖 reg.exe / DevShell。
    同时清理小写代理变量：MSBuild 的 .NET 环境字典不区分大小写，HTTPS_PROXY 与
    https_proxy 并存会让 cl.exe 启动失败（MSB6001）。
#>

$ErrorActionPreference = 'Stop'
$ProjectDir = Split-Path -Parent $PSScriptRoot

$VsInstall = if ($env:VSINSTALLDIR) { $env:VSINSTALLDIR } else { 'D:\Visual Studio\Visual Studio 2022\Community' }

foreach ($name in @('https_proxy', 'http_proxy', 'no_proxy')) {
    # 只删确实存在的变量：重复删除已被清掉的同名变量会触发删除守卫的
    # fail-closed，把整条命令的退出码污染掉。
    if (Test-Path "Env:$name") { Remove-Item "Env:$name" -ErrorAction SilentlyContinue }
}

function Initialize-MsvcEnvironment {
    if (-not $env:VCToolsInstallDir) {
        $msvcRoot = Join-Path $VsInstall 'VC\Tools\MSVC'
        # 按数值版本排序：字符串排序会把 14.9 排在 14.44 之后，选错工具集。
        $latest = Get-ChildItem $msvcRoot -Directory |
                  Where-Object { $_.Name -match '^\d+\.\d+' } |
                  Sort-Object { [version]($_.Name -replace '^(\d+\.\d+\.\d+\.\d+).*', '$1') } |
                  Select-Object -Last 1
        if (-not $latest) { throw "找不到 MSVC 工具集：$msvcRoot" }
        $env:VCToolsInstallDir = $latest.FullName + '\'
    }
    if (-not $env:WindowsSdkDir) { $env:WindowsSdkDir = 'C:\Program Files (x86)\Windows Kits\10' }
    if (-not $env:WindowsSDKVersion) {
        $sdkRoot = Join-Path $env:WindowsSdkDir 'Include'
        $latest = Get-ChildItem $sdkRoot -Directory | Where-Object { $_.Name -match '^\d+\.' } |
                  Sort-Object { [version]($_.Name -replace '^(\d+\.\d+\.\d+\.\d+).*', '$1') } |
                  Select-Object -Last 1
        if (-not $latest) { throw "找不到 Windows SDK：$sdkRoot" }
        $env:WindowsSDKVersion = $latest.Name + '\'
    }

    $tools = $env:VCToolsInstallDir.TrimEnd('\')
    $sdk   = $env:WindowsSdkDir.TrimEnd('\')
    $ver   = $env:WindowsSDKVersion.TrimEnd('\')

    $env:INCLUDE = @(
        "$tools\include",
        "$sdk\Include\$ver\ucrt",
        "$sdk\Include\$ver\um",
        "$sdk\Include\$ver\winrt",
        "$sdk\Include\$ver\cppwinrt",
        "$sdk\Include\$ver\shared"
    ) -join ';'
    $env:LIB = @(
        "$tools\lib\x64",
        "$sdk\Lib\$ver\ucrt\x64",
        "$sdk\Lib\$ver\um\x64"
    ) -join ';'
    $env:LIBPATH = $env:LIB
    $env:PATH = "$tools\bin\Hostx64\x64;$sdk\bin\$ver\x64;$env:PATH"
}

function Invoke-Step {
    param([string]$Name, [scriptblock]$Action)
    Write-Host "`n==> $Name" -ForegroundColor Cyan
    $sw = [Diagnostics.Stopwatch]::StartNew()
    & $Action
    if ($LASTEXITCODE -ne 0) { throw "$Name 失败（exit $LASTEXITCODE）" }
    $sw.Stop()
    Write-Host ("    [{0:N2}s]" -f $sw.Elapsed.TotalSeconds) -ForegroundColor DarkGray
}

Write-Host '==> 初始化 MSVC x64 环境' -ForegroundColor Cyan
Initialize-MsvcEnvironment

if ($env:QFT_QT_ROOT)    { $env:QT_ROOT    = $env:QFT_QT_ROOT }    else { $env:QT_ROOT    = 'D:/Qt/6.12.1/msvc2022_64' }
# 厂商 CTP 头目录：与 dev-build.ps1 保持同一探测逻辑，否则同一个 preset 在
# 两个入口会编出不同数量的测试（多/少一个厂商头 golden 对拍），口径漂移。
if (-not $env:QFT_CTP_HEADER_DIR -and (Test-Path 'D:/Tools/ctp-sdk-6.7.11/include')) {
    $env:QFT_CTP_HEADER_DIR = 'D:/Tools/ctp-sdk-6.7.11/include'
}
# DuckDB 必须来自同一套 vcpkg（Debug/Release 双份）。本机那套在 D:/Tools/vcpkg，
# baseline 与 vcpkg.json 一致；旧的 D:/Visual Studio/vcpkg 只有部分依赖、不含 duckdb。
if ($env:QFT_VCPKG_ROOT) { $env:VCPKG_ROOT = $env:QFT_VCPKG_ROOT } else { $env:VCPKG_ROOT = 'D:/Tools/vcpkg' }
if (Test-Path 'D:/Tools/Ninja/ninja.exe') { $env:PATH = 'D:\Tools\Ninja;' + $env:PATH }

# 本机默认复用 D:/Tools/vcpkg/installed 里同一 baseline 的预装库：duckdb 同时有
# Debug/Release 两套，fmt/spdlog/tomlplusplus/gtest 也都在同一棵树里。manifest 模式
# 会把安装目录改到 build/<preset>/vcpkg_installed 并重新构建 duckdb（30–60 分钟），
# 因此这里显式关闭；CI 仍按 baseline 走 manifest 全新安装。
# 想在本机验证 manifest 可复现性，设 $env:QFT_VCPKG_MANIFEST='ON'。
#
# 关键：显式传 ON/OFF，不能依赖 CMakeCache 里的残留值。切模式时若报依赖找不到，
# 删除 build/<preset>/CMakeCache.txt 后重新 configure。
$extraConfigureArgs = @('-DVCPKG_MANIFEST_MODE=OFF', '-DVCPKG_MANIFEST_INSTALL=OFF')
if ($env:QFT_VCPKG_MANIFEST -eq 'ON') {
    if (-not (Test-Path (Join-Path $env:VCPKG_ROOT '.git'))) {
        throw 'manifest 模式需要 git 版 vcpkg（带 .git 才能解析 builtin-baseline）。'
    }
    $extraConfigureArgs = @('-DVCPKG_MANIFEST_MODE=ON', '-DVCPKG_MANIFEST_INSTALL=ON')
    Write-Host '    manifest 模式：按 vcpkg.json baseline 全新安装依赖（首次 duckdb 较慢）。' -ForegroundColor DarkGray
} else {
    Write-Host '    复用 vcpkg 全局已装依赖：duckdb Debug/Release 双配置，避免 ABI 混搭。' -ForegroundColor DarkGray
}

Write-Host "    cl=$((Get-Command cl.exe -ErrorAction SilentlyContinue).Source)" -ForegroundColor DarkGray
if (-not $env:INCLUDE -or -not $env:LIB) { throw 'MSVC 环境初始化失败：INCLUDE/LIB 未设置。' }

Set-Location $ProjectDir

Invoke-Step 'cmake --preset release' { cmake --preset release @extraConfigureArgs }
Invoke-Step 'cmake --build --preset release' { cmake --build --preset release }
Invoke-Step 'ctest --preset release' { ctest --preset release }

$exe = Join-Path $ProjectDir 'build\release\apps\desktop\qfterm.exe'
if (-not (Test-Path $exe)) { throw "找不到 $exe" }
Write-Host "`n==> 启动 $exe" -ForegroundColor Cyan
$proc = Start-Process -FilePath $exe -PassThru
Start-Sleep -Seconds 2
if ($proc.HasExited) { throw "qfterm.exe 启动后立即退出（exit $($proc.ExitCode)）" }
Write-Host "    OK：进程在运行（PID $($proc.Id)），关闭它" -ForegroundColor DarkGray
Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue

Write-Host "`n==> 增量构建测试（touch main.cpp -> rebuild）" -ForegroundColor Cyan
$main = Join-Path $ProjectDir 'apps\desktop\main.cpp'
# 先做一次不计时的预热：configure 后的首次重编还要生成 dyndep/PCH，
# 那不是稳态增量构建。显式递增 mtime，避免 NTFS 时间分辨率导致 Ninja 看不到变化。
$item = Get-Item $main
$item.LastWriteTime = $item.LastWriteTime.AddSeconds(1)
cmake --build --preset release | Out-Null
if ($LASTEXITCODE -ne 0) { throw "预热构建失败（exit $LASTEXITCODE）" }
$item = Get-Item $main
$item.LastWriteTime = $item.LastWriteTime.AddSeconds(1)
$sw = [Diagnostics.Stopwatch]::StartNew()
cmake --build --preset release | Out-Null
$sw.Stop()
if ($LASTEXITCODE -ne 0) { throw "增量构建失败（exit $LASTEXITCODE）" }
$secs = $sw.Elapsed.TotalSeconds
$color = if ($secs -lt 5) { 'Green' } else { 'Yellow' }
Write-Host ("    增量构建耗时：{0:N2}s" -f $secs) -ForegroundColor $color
if ($secs -lt 5) {
    Write-Host "    M0 验收通过：增量构建 < 5s" -ForegroundColor Green
} else {
    Write-Host "    ! 增量构建超过 5s。检查是否首次构建、杀毒软件扫描、或 Qt DLL 拷贝开销。" -ForegroundColor Yellow
}
