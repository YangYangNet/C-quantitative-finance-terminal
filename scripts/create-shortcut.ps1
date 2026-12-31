# 生成带自定义图标的 Windows 快捷方式（.lnk）。
# 默认生成在仓库根目录的「启动QFT.lnk」；加 -Desktop 额外在桌面创建一份。
param(
  [string]$Destination = '',
  [switch]$Desktop
)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'build\release\bin\qft-desktop.exe'
$icon = Join-Path $root 'assets\icons\app.ico'

if (-not (Test-Path $exe)) {
  Write-Host "未找到 $exe，请先构建 release。" -ForegroundColor Yellow
  exit 1
}

$targets = @()
if ($Destination) { $targets += $Destination } else { $targets += (Join-Path $root '启动QFT.lnk') }
if ($Desktop) { $targets += (Join-Path ([Environment]::GetFolderPath('Desktop')) 'QFT 沙盒.lnk') }

$shell = New-Object -ComObject WScript.Shell
foreach ($linkPath in $targets) {
  $lnk = $shell.CreateShortcut($linkPath)
  $lnk.TargetPath = $exe
  $lnk.WorkingDirectory = $root
  $lnk.IconLocation = "$icon,0"
  $lnk.Description = 'QFT 虚拟资金决策沙盒（真实行情 · 虚拟资金 · 不进市场）'
  $lnk.Save()
  Write-Host "已创建快捷方式: $linkPath"
}
