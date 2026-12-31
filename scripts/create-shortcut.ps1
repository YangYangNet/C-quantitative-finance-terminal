# 生成带自定义图标的 Windows 快捷方式（.lnk）。
# 默认生成在仓库根目录的「QFT沙盒.lnk」；加 -Desktop 额外在桌面创建一份。
# 快捷方式目标为微软签名的 powershell.exe（隐藏窗口），由它直接拉起 qft-desktop.exe。
param(
  [string]$Destination = '',
  [switch]$Desktop
)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$icon = Join-Path $root 'assets\icons\app.ico'
$launcher = Join-Path $root 'scripts\launch-direct.ps1'
$shell_host = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'

if (-not (Test-Path $icon)) { Write-Host "未找到图标 $icon" -ForegroundColor Yellow; exit 1 }
if (-not (Test-Path $launcher)) { Write-Host "未找到启动脚本 $launcher" -ForegroundColor Yellow; exit 1 }

$command = "& '$($launcher -replace '\\', '/')'"
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
$arguments = "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -EncodedCommand $encoded"

$targets = @()
if ($Destination) { $targets += $Destination } else { $targets += (Join-Path $root 'QFT沙盒.lnk') }
if ($Desktop) { $targets += (Join-Path ([Environment]::GetFolderPath('Desktop')) 'QFT 沙盒.lnk') }

$shell = New-Object -ComObject WScript.Shell
foreach ($linkPath in $targets) {
  $lnk = $shell.CreateShortcut($linkPath)
  $lnk.TargetPath = $shell_host
  $lnk.Arguments = $arguments
  $lnk.WorkingDirectory = $root
  $lnk.IconLocation = "$icon,0"
  $lnk.Description = 'QFT 虚拟资金决策沙盒（真实行情 · 虚拟资金 · 不进市场）'
  $lnk.Save()
  # 清除可能继承的下载标记，避免资源管理器弹出「打开文件 - 安全警告」
  Unblock-File -LiteralPath $linkPath -ErrorAction SilentlyContinue
  Write-Host "已创建快捷方式: $linkPath"
}
