# 启动 QFT 桌面端（真实行情 + 虚拟资金沙盒）。
# 若可执行文件或 Qt 运行时不存在的，会给出明确提示而不是静默失败。
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$exe = Join-Path $root 'build\release\bin\qft-desktop.exe'

if (-not (Test-Path $exe)) {
  Write-Host '未找到 qft-desktop.exe。' -ForegroundColor Yellow
  Write-Host '请先构建 release（需 VS2022 + Qt 6.12 + vcpkg）：'
  Write-Host '  cmake --preset release'
  Write-Host '  cmake --build --preset release'
  Read-Host '按回车退出'
  exit 1
}

$binDir = Join-Path $root 'build\release\bin'
if (-not (Test-Path (Join-Path $binDir 'Qt6Widgets.dll'))) {
  $qtRoot = $env:QT_ROOT
  if (-not $qtRoot) { $qtRoot = 'D:\Qt\6.12.1\msvc2022_64' }
  $deploy = Join-Path $qtRoot 'bin\windeployqt.exe'
  if (Test-Path $deploy) {
    Write-Host '首次启动：部署 Qt 运行时…'
    & $deploy --release --no-translations --no-system-d3d-compiler --no-opengl-sw --dir $binDir $exe | Out-Null
  }
}

Start-Process -FilePath $exe -WorkingDirectory $root
