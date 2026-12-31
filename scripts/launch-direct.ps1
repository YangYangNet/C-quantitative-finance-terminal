# 直接以 CreateProcess 启动桌面程序（UseShellExecute = false），不经过 Shell。
# 快捷方式的目标是微软签名的 powershell.exe，避免 Shell 对未签名程序的拦截。
$ErrorActionPreference = 'SilentlyContinue'

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'build\release\bin\qft-desktop.exe'
if (-not (Test-Path $exe)) {
  $log = Join-Path $root 'logs'
  New-Item -ItemType Directory -Force -Path $log | Out-Null
  "未找到 $exe，请先构建 release。" | Add-Content -Path (Join-Path $log 'launch-error.txt') -Encoding UTF8
  exit 1
}

# 清理可能残留的 Internet 下载标记，否则 SmartScreen 会再次拦截
Unblock-File -LiteralPath $exe -ErrorAction SilentlyContinue
Unblock-File -LiteralPath $PSCommandPath -ErrorAction SilentlyContinue

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $exe
$psi.WorkingDirectory = $root
$psi.UseShellExecute = $false
[System.Diagnostics.Process]::Start($psi) | Out-Null
