<#
.SYNOPSIS
    Release-only dev loop: init MSVC x64 env -> build -> ctest.

    powershell -ExecutionPolicy Bypass -File scripts\dev-build.ps1 [-Preset release|core-only] [-Configure]
#>
param(
    [string]$Preset = 'release',
    [switch]$Configure,
    [switch]$NoTest
)

$ErrorActionPreference = 'Stop'
$ProjectDir = Split-Path -Parent $PSScriptRoot
$VsInstall = if ($env:VSINSTALLDIR) { $env:VSINSTALLDIR } else { 'D:\Visual Studio\Visual Studio 2022\Community' }

foreach ($name in @('https_proxy', 'http_proxy', 'no_proxy')) {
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
$env:QT_ROOT = 'D:/Qt/6.12.1/msvc2022_64'
$env:VCPKG_ROOT = 'D:/Tools/vcpkg'

Set-Location $ProjectDir
if ($Configure) {
    Write-Host "==> cmake --preset $Preset" -ForegroundColor Cyan
    cmake --preset $Preset
    if ($LASTEXITCODE -ne 0) { Write-Error "configure failed"; exit 1 }
}
Write-Host "==> cmake --build --preset $Preset" -ForegroundColor Cyan
cmake --build --preset $Preset
if ($LASTEXITCODE -ne 0) { Write-Error "build failed"; exit 1 }

if (-not $NoTest) {
    Write-Host "==> ctest --preset $Preset" -ForegroundColor Cyan
    ctest --preset $Preset --output-on-failure
    if ($LASTEXITCODE -ne 0) { Write-Error "ctest failed"; exit 1 }
}
