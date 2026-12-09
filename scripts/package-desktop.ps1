<#
.SYNOPSIS
  把 Release 构建打成产品级 Windows 安装包（setup.exe，NSIS）。

.DESCRIPTION
  这是"线上产品"的那层交付：开始菜单、桌面快捷方式、添加/删除程序里可卸载。
  输入是 build/release 构建产物，输出 dist/qfterm-setup-<version>-x64.exe。

  设计约束：
    - 只打 Release 运行时，显式白名单；gmock/gtest 与 *d.dll 调试插件一律不带。
    - qfterm 在 main.cpp 用相对路径 config/config.toml，所以 config/ 随包放在
      安装根，快捷方式的工作目录必须是安装根（NSIS SetOutPath 写入 .lnk）。
    - 用户数据由 config.toml 的 data_dir 决定（默认 D:/qfterm-data），在安装目录
      之外；卸载只删安装目录，数据天然保留。
    - 不重新构建、不碰 release-ctp-real 产物；只是拷贝 + 打包。

.PARAMETER BuildDir
  Release 构建目录，默认 build/release。

.PARAMETER OutDir
  安装包输出目录，默认 dist。

.PARAMETER Version
  包版本，默认 0.1.0（与 project(VERSION) 一致）。

.PARAMETER SkipCpack
  只准备 staging 目录不打包，用于检查发布清单。

.EXAMPLE
  .\scripts\package-desktop.ps1
#>
param(
    [string]$BuildDir = 'build/release',
    [string]$OutDir = 'dist',
    [string]$Version = '0.1.0',
    [switch]$SkipCpack
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = Join-Path $root $BuildDir
$staging = Join-Path $root 'build/package-staging'
$out = Join-Path $root $OutDir

function Fail([string]$msg) { throw $msg }
function Need([string]$path) { if (-not (Test-Path -LiteralPath $path)) { Fail "缺少 $path —— 请先跑 dev-build.ps1 -Preset release" } }

# 1. 前置检查
Need $build
$exe = Join-Path $build 'apps/desktop/qfterm.exe'
Need $exe
$makensis = 'C:\Program Files (x86)\NSIS\makensis.exe'
if (-not (Test-Path -LiteralPath $makensis)) {
    # 也试 64 位默认路径
    $makensis = 'C:\Program Files\NSIS\makensis.exe'
}
if (-not $SkipCpack -and -not (Test-Path -LiteralPath $makensis)) {
    Fail "找不到 makensis.exe —— 请先 winget install --id NSIS.NSIS"
}

# 2. 重建 staging（只删我们自己的目录）
if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force }
New-Item -ItemType Directory -Path $staging -Force | Out-Null

function Copy-Runtime([string]$src, [string]$dst) {
    Need $src
    Copy-Item -LiteralPath $src -Destination $dst -Force
}
function Copy-Dir([string]$src, [string]$dst) {
    if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination $dst -Recurse -Force }
}

# 3. 白名单：qfterm + 运行时 DLL（显式列名，防 gtest/Debug 混进来）
Copy-Runtime $exe (Join-Path $staging 'qfterm.exe')
$dlls = @(
    'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Network.dll', 'Qt6Svg.dll',
    'duckdb.dll', 'fmt.dll', 'spdlog.dll', 'tomlplusplus-3.dll'
)
$srcDir = Join-Path $build 'apps/desktop'
foreach ($dll in $dlls) { Copy-Runtime (Join-Path $srcDir $dll) (Join-Path $staging $dll) }

# Qt 插件：只拷 Release 文件名（*d.dll 是 Debug，绝不进产品包）
foreach ($dir in @('platforms', 'styles', 'imageformats', 'tls', 'networkinformation')) {
    $srcPlugin = Join-Path $srcDir $dir
    $dstPlugin = Join-Path $staging $dir
    if (Test-Path -LiteralPath $srcPlugin) {
        New-Item -ItemType Directory -Path $dstPlugin -Force | Out-Null
        Get-ChildItem -LiteralPath $srcPlugin -Filter '*.dll' | Where-Object {
            $_.Name -notlike '*d.dll'
        } | ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $dstPlugin -Force }
    }
}

# 4. config 放到安装根下的 config/（qfterm 用相对路径加载）
$configDir = Join-Path $staging 'config'
New-Item -ItemType Directory -Path $configDir -Force | Out-Null
Copy-Runtime (Join-Path $root 'config/config.toml') (Join-Path $configDir 'config.toml')

# 5. 许可文件：README 里已声明 Qt LGPLv3 动态链接
$license = Join-Path $staging 'LICENSE.txt'
Copy-Runtime (Join-Path $root 'LICENSE') $license
# ISC 要求版权声明随分发保留：Lucide 图标许可单独落到 licenses/ 目录。
$licensesDir = Join-Path $staging 'licenses'
New-Item -ItemType Directory -Path $licensesDir -Force | Out-Null
Copy-Runtime (Join-Path $root 'apps/desktop/assets/icons/LICENSE-lucide.txt') `
             (Join-Path $licensesDir 'LICENSE-lucide.txt')

# 7. 产物清单（给用户核对，也是自测证据）
Write-Host "=== 发布清单 ==="
Get-ChildItem -LiteralPath $staging -Recurse -File | ForEach-Object {
    $_.FullName.Substring($staging.Length + 1)
}

if ($SkipCpack) { Write-Host "已准备 staging：$staging（未打包）"; exit 0 }

# 8. 用 NSI 模板编译安装包（不经过 CPack）。
#    为什么不用 CPack：CPack 生成 NSIS 脚本时会把 EXTRA_INSTALL_COMMANDS 里的双引号
#    替换成分号，且把快捷方式塞进 MUI 宏段，静默安装下不稳定；直接写 NSI 完全可控。
New-Item -ItemType Directory -Path $out -Force | Out-Null
$final = Join-Path $out "qfterm-setup-$Version-x64.exe"
$nsiTemplate = Join-Path $root 'cmake/qfterm-installer.nsi.in'
Need $nsiTemplate
$nsi = Join-Path $staging 'installer.nsi'
$nsiText = [IO.File]::ReadAllText($nsiTemplate)
# 输出路径统一成正斜杠（NSIS 两种都接受，避免 \q 之类转义）
$nsiText = $nsiText.Replace('@OUTPUT_EXE@', ($final -replace '\\','/'))
$nsiText = $nsiText.Replace('@VERSION@', $Version)
# NSI 不能有 UTF-8 BOM：makensis 会把 BOM 当脚本内容，导致静默安装解析异常。
# 中文字符串由 Unicode 版 makensis 按系统 ANSI 码页读取；这里用 ANSI 写出避免乱码。
[IO.File]::WriteAllText($nsi, $nsiText, [Text.Encoding]::Default)

# 编译前删旧包，避免拿上一轮产物误判成功
if (Test-Path -LiteralPath $final) { Remove-Item -LiteralPath $final -Force }
# File /r *.* 是相对路径，必须让 makensis 的工作目录 = staging
Push-Location $staging
try {
    & $makensis $nsi 2>&1 | Select-Object -Last 8
} finally {
    Pop-Location
}
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $final)) { Fail 'makensis 编译安装包失败' }

Write-Host "=== 安装包 ==="
Write-Host $final
Write-Host "大小：$([math]::Round((Get-Item $final).Length / 1MB, 1)) MB"
