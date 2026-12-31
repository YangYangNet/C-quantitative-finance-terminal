# 直接以 CreateProcess 启动桌面程序（UseShellExecute = false），不经过 Shell 的
# SmartScreen/未知发布者检查；快捷方式的目标是微软签名的 powershell.exe，因此也不弹安全警告。
$ErrorActionPreference = 'SilentlyContinue'

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'build\release\bin\qft-desktop.exe'
if (-not (Test-Path $exe)) {
  $log = Join-Path $root 'logs'
  New-Item -ItemType Directory -Force -Path $log | Out-Null
  "未找到 $exe，请先构建 release。" | Add-Content -Path (Join-Path $log 'launch-error.txt') -Encoding UTF8
  exit 1
}

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $exe
$psi.WorkingDirectory = $root
$psi.UseShellExecute = $false
[System.Diagnostics.Process]::Start($psi) | Out-Null
