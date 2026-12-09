<#
.SYNOPSIS
  启动 qfterm 桌面终端（设对工作目录）。

.DESCRIPTION
  qfterm 在 main.cpp 用相对路径 load_config("config/config.toml")，直接双击 exe 会
  找不到配置。这个脚本把它当成启动入口：优先从安装目录启动，否则从 Release 构建
  目录启动。安装包创建的快捷方式已经内置了正确工作目录，这个脚本是命令行/开发用
  的补充入口。

  不做构建、不改配置、不碰交易产物（qft-trade）。

.PARAMETER Installed
  强制从安装目录（%LOCALAPPDATA%\qfterm）启动。

.PARAMETER BuildDir
  从构建目录启动时用哪个 preset 的目录，默认 release。

.PARAMETER QftArgs
  把 --bench 等参数原样转给 qfterm（字符串数组）。

.EXAMPLE
  .\scripts\start.ps1
  .\scripts\start.ps1 -Installed
  .\scripts\start.ps1 -QftArgs --bench
#>
param(
    [switch]$Installed,
    [string]$BuildDir = 'release',
    [string[]]$QftArgs = @()
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$exeName = 'qfterm.exe'

if ($Installed) {
    $dir = Join-Path $env:LOCALAPPDATA 'qfterm'
    $exe = Join-Path $dir $exeName
} else {
    # 开发模式：exe 在 build/<preset>/apps/desktop，但工作目录必须是仓库根——
    # qfterm 用相对路径 config/config.toml，构建目录里没有 config/。
    $dir = $root
    $exe = Join-Path $root (Join-Path 'build' (Join-Path $BuildDir (Join-Path 'apps/desktop' $exeName)))
}
if (-not (Test-Path -LiteralPath $exe)) {
    throw "找不到 $exe。先运行 dev-build.ps1 -Preset release，或用安装包安装后加 -Installed。"
}
$config = Join-Path $dir 'config/config.toml'
if (-not (Test-Path -LiteralPath $config)) { throw "缺少配置 $config（qfterm 用相对路径加载）" }

Write-Host "启动 $exe（工作目录=$dir）"
# 清掉大小写重复的代理变量：Start-Process 遇到重复 key 会抛异常（本机踩过）。
foreach ($k in @('https_proxy','HTTPS_PROXY','http_proxy','HTTP_PROXY')) {
    Remove-Item "Env:$k" -ErrorAction SilentlyContinue
}
$p = Start-Process -FilePath $exe -WorkingDirectory $dir -ArgumentList $QftArgs -PassThru
Write-Host "qfterm 已启动 PID=$($p.Id)"
