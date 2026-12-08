<#
.SYNOPSIS
    Dev loop: init MSVC x64 env -> build -> test (optional) -> run optional exe.

    默认走 Release：本项目只编 Release（ADR-035），Debug 不再是验收基线。
    /WX 是全局 add_compile_options，Release 同样对告警致命。

    powershell -ExecutionPolicy Bypass -File scripts\dev-build.ps1 `
        [-Preset release] [-Configure] [-NoTest] [-Run 'apps\desktop\qfterm.exe' -RunArgs '--bench-paging']
#>
param(
    [string]$Preset = 'release',
    [switch]$Configure,
    [switch]$UseManifest,
    [switch]$NoTest,
    [string[]]$Target = @(),
    [string]$Run,
    [string[]]$RunArgs = @()
)

$ErrorActionPreference = 'Stop'
$ProjectDir = Split-Path -Parent $PSScriptRoot
$VsInstall = if ($env:VSINSTALLDIR) { $env:VSINSTALLDIR } else { 'D:\Visual Studio\Visual Studio 2022\Community' }

foreach ($name in @('https_proxy', 'http_proxy', 'no_proxy')) {
    # 只删确实存在的变量：重复删除已被清掉的同名变量会触发删除守卫的
    # fail-closed，把整条命令的退出码污染掉。
    if (Test-Path "Env:$name") { Remove-Item "Env:$name" -ErrorAction SilentlyContinue }
}

if (-not $env:VCToolsInstallDir) {
    $msvcRoot = Join-Path $VsInstall 'VC\Tools\MSVC'
    $latest = Get-ChildItem $msvcRoot -Directory |
              Where-Object { $_.Name -match '^\d+\.\d+' } |
              Sort-Object { [version]($_.Name -replace '^(\d+\.\d+\.\d+\.\d+).*', '$1') } |
              Select-Object -Last 1
    if (-not $latest) { throw "MSVC toolset not found: $msvcRoot" }
    $env:VCToolsInstallDir = $latest.FullName + '\'
}
if (-not $env:WindowsSdkDir) { $env:WindowsSdkDir = 'C:\Program Files (x86)\Windows Kits\10' }
if (-not $env:WindowsSDKVersion) {
    $sdkRoot = Join-Path $env:WindowsSdkDir 'Include'
    $latest = Get-ChildItem $sdkRoot -Directory | Where-Object { $_.Name -match '^\d+\.' } |
              Sort-Object { [version]($_.Name -replace '^(\d+\.\d+\.\d+\.\d+).*', '$1') } |
              Select-Object -Last 1
    if (-not $latest) { throw "Windows SDK not found: $sdkRoot" }
    $env:WindowsSDKVersion = $latest.Name + '\'
}
$tools = $env:VCToolsInstallDir.TrimEnd('\')
$sdk   = $env:WindowsSdkDir.TrimEnd('\')
$ver   = $env:WindowsSDKVersion.TrimEnd('\')
$env:INCLUDE = @("$tools\include", "$sdk\Include\$ver\ucrt", "$sdk\Include\$ver\um",
                 "$sdk\Include\$ver\winrt", "$sdk\Include\$ver\cppwinrt",
                 "$sdk\Include\$ver\shared") -join ';'
$env:LIB = @("$tools\lib\x64", "$sdk\Lib\$ver\ucrt\x64", "$sdk\Lib\$ver\um\x64") -join ';'
$env:LIBPATH = $env:LIB
$env:PATH = "$tools\bin\Hostx64\x64;$sdk\bin\$ver\x64;$env:PATH"
if (Test-Path 'D:/Tools/Ninja/ninja.exe') { $env:PATH = 'D:\Tools\Ninja;' + $env:PATH }
$env:VCPKG_ROOT = 'D:/Tools/vcpkg'
$env:QT_ROOT = 'D:/Qt/6.12.1/msvc2022_64'
# 厂商 CTP 头目录：存在就把协议常量逐条对拍厂商 6.7.11 头（golden 用例）。
# 之前它只靠 CMakeCache 里的残留值生效，导致新建的构建目录悄悄少一道门禁；
# 现在由 preset 显式声明 + 这里自动探测，两条链口径一致。
if (-not $env:QFT_CTP_HEADER_DIR -and (Test-Path 'D:/Tools/ctp-sdk-6.7.11/include')) {
    $env:QFT_CTP_HEADER_DIR = 'D:/Tools/ctp-sdk-6.7.11/include'
}
# 厂商交易 SDK 根目录：import lib 与 DLL 都在才认为真 SDK 链可构建
# （release-ctp-real 需要它；缺 lib 时不要让 CMake 去链一个空路径）。
if (-not $env:QFT_CTP_SDK_ROOT -and (Test-Path 'D:/Tools/ctp-sdk-6.7.11/lib/thosttraderapi_se.lib')) {
    $env:QFT_CTP_SDK_ROOT = 'D:/Tools/ctp-sdk-6.7.11'
}

Set-Location $ProjectDir
# vcpkg 用共享的 installed 目录（与 CI 一致）：经典模式会把包装进各自的
# build/<preset>/vcpkg_installed，各目录的包集合会随时间漂移——本机就出现过
# build/core-only 目录缺 sqlite3/duckdb（合并后新增的测试要链接它们），
# 于是"昨天能配的今天配不了"，且报错信息指向 vcpkg 内部看不出缺哪个包。
$extra = @()
if (-not $UseManifest) {
    $extra = @('-DVCPKG_MANIFEST_MODE=OFF', '-DVCPKG_MANIFEST_INSTALL=OFF',
               '-DZ_VCPKG_CHECK_MANIFEST_MODE=OFF')
}
if ($env:VCPKG_ROOT -and (Test-Path (Join-Path $env:VCPKG_ROOT 'installed'))) {
    $extra += "-DVCPKG_INSTALLED_DIR=$(Join-Path $env:VCPKG_ROOT 'installed')"
}

if ($Configure) {
    Write-Host "==> cmake --preset $Preset" -ForegroundColor Cyan
    cmake --preset $Preset @extra
    if ($LASTEXITCODE -ne 0) { Write-Error "configure failed"; exit 1 }
}
Write-Host "==> cmake --build --preset $Preset" -ForegroundColor Cyan
if ($Target.Count -gt 0) {
    cmake --build --preset $Preset --target @Target
} else {
    cmake --build --preset $Preset
}
if ($LASTEXITCODE -ne 0) { Write-Error "build failed"; exit 1 }

if (-not $NoTest) {
    Write-Host "==> ctest --preset $Preset" -ForegroundColor Cyan
    ctest --preset $Preset --output-on-failure
    if ($LASTEXITCODE -ne 0) { Write-Error "ctest failed"; exit 1 }
}

if ($Run) {
    $exe = Join-Path $ProjectDir ('build\' + $Preset + '\' + $Run)
    if (-not (Test-Path $exe)) { Write-Error "not found: $exe"; exit 1 }
    Write-Host "==> $exe $RunArgs" -ForegroundColor Cyan
    & $exe @RunArgs
    if ($LASTEXITCODE -ne 0) { Write-Error "run failed (exit $LASTEXITCODE)"; exit 1 }
}
