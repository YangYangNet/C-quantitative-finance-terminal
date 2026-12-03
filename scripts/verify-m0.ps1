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
    Remove-Item "Env:$name" -ErrorAction SilentlyContinue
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
if ($env:QFT_VCPKG_ROOT) { $env:VCPKG_ROOT = $env:QFT_VCPKG_ROOT } else { $env:VCPKG_ROOT = 'D:/Visual Studio/vcpkg' }
if (Test-Path 'D:/Tools/Ninja/ninja.exe') { $env:PATH = 'D:\Tools\Ninja;' + $env:PATH }

# vcpkg.json 的 builtin-baseline 需要 git checkout 才能解析。二进制分发版 vcpkg
# （无 .git）无法解析 baseline；若本机已有 vcpkg_installed 缓存，跳过 manifest
# install 即可继续验证，baseline 不会被解析。干净环境请装 git 版 vcpkg 并设
# QFT_VCPKG_ROOT 指向它，让 CMake 正常按 baseline 装依赖（CI 就是这么做的）。
#
# 关键：显式传 ON/OFF，不能依赖默认值。否则 CMakeCache 里残留的 OFF 会让切到
# git 版 vcpkg 后仍不安装依赖、不校验 baseline，且必须手动删 build 才能恢复。
$extraConfigureArgs = @()
if (Test-Path (Join-Path $env:VCPKG_ROOT '.git')) {
    $extraConfigureArgs = @('-DVCPKG_MANIFEST_INSTALL=ON')
    Write-Host '    git 版 vcpkg：强制启用 manifest install，按 baseline 校验依赖。' -ForegroundColor DarkGray
} else {
    $extraConfigureArgs = @('-DVCPKG_MANIFEST_INSTALL=OFF')
    Write-Host '    ! 二进制版 vcpkg：跳过 manifest install，复用已装依赖。要按 baseline 全新安装请切 git 版 vcpkg。' -ForegroundColor Yellow
}

Write-Host "    cl=$((Get-Command cl.exe -ErrorAction SilentlyContinue).Source)" -ForegroundColor DarkGray
if (-not $env:INCLUDE -or -not $env:LIB) { throw 'MSVC 环境初始化失败：INCLUDE/LIB 未设置。' }

Set-Location $ProjectDir

Invoke-Step 'cmake --preset debug' { cmake --preset debug @extraConfigureArgs }
Invoke-Step 'cmake --build --preset debug' { cmake --build --preset debug }
Invoke-Step 'ctest --preset debug' { ctest --preset debug }

$exe = Join-Path $ProjectDir 'build\debug\apps\desktop\qfterm.exe'
if (-not (Test-Path $exe)) { throw "找不到 $exe" }
Write-Host "`n==> 启动 $exe" -ForegroundColor Cyan
$proc = Start-Process -FilePath $exe -PassThru
Start-Sleep -Seconds 2
if ($proc.HasExited) { throw "qfterm.exe 启动后立即退出（exit $($proc.ExitCode)）" }
Write-Host "    OK：进程在运行（PID $($proc.Id)），关闭它" -ForegroundColor DarkGray
Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue

Write-Host "`n==> 增量构建测试（touch main.cpp -> rebuild）" -ForegroundColor Cyan
$main = Join-Path $ProjectDir 'apps\desktop\main.cpp'
(Get-Item $main).LastWriteTime = Get-Date
$sw = [Diagnostics.Stopwatch]::StartNew()
cmake --build --preset debug | Out-Null
$sw.Stop()
$secs = $sw.Elapsed.TotalSeconds
$color = if ($secs -lt 5) { 'Green' } else { 'Yellow' }
Write-Host ("    增量构建耗时：{0:N2}s" -f $secs) -ForegroundColor $color
if ($secs -lt 5) {
    Write-Host "    M0 验收通过：增量构建 < 5s" -ForegroundColor Green
} else {
    Write-Host "    ! 增量构建超过 5s。检查是否首次构建、杀毒软件扫描、或 Qt DLL 拷贝开销。" -ForegroundColor Yellow
}
