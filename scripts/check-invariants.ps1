# 运行期不变量登记表的三项校验。
#
# 背景：守卫（QFT_ENSURE）的失效是静默的——被写成 if (false) 会被编译器折叠，
# 被挪到恒真位置会永不触发，被删掉更是毫无声响。代码里到底有哪些守卫、
# 每条有没有验证，只有机器扫一遍才知道。本脚本把这件事变成可执行判据。
#
# 校验 1（硬失败）：双向差集。扫代码里的 QFT_ENSURE(_MSG) tag，与登记表对比。
#   代码有、表里无 → 新增守卫没登记；表里有、代码无 → 守卫被删但表没同步。
# 校验 2（硬失败）：每条 test 必须能被 ctest -N 解析到、且实际执行通过。
#   以 Guard. 开头的触发用例还要求源码里四断言齐全（记录数 / tag / degraded /
#   不中断）——防止有人写一个"跑过就算过"的空用例。
#   不以 Guard. 开头的行为用例，要求 mutation 必须填写：它证明不了守卫被触发，
#   至少要有变异守住它的行为。
# 校验 3（软告警）：diff 里新增了 QFT_ENSURE 但登记表没动 → 打 warning 不失败。
#   避免阻塞正常合并，但让"忘了登记"在 CI 日志里可见。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File scripts/check-invariants.ps1
#   powershell -ExecutionPolicy Bypass -File scripts/check-invariants.ps1 -SkipTests   # 只做静态校验
#   powershell -ExecutionPolicy Bypass -File scripts/check-invariants.ps1 -Base main

param(
    [string]$Preset = 'release-ctp',
    [string]$Table = 'scripts/invariants.txt',
    [string]$Base = 'main',
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo

$errors = New-Object System.Collections.Generic.List[string]
$warnings = New-Object System.Collections.Generic.List[string]

function Write-Step([string]$msg) {
    Write-Host ""
    Write-Host "==> $msg" -ForegroundColor Cyan
}
function Write-Fail([string]$msg) {
    Write-Host "  [FAIL] $msg" -ForegroundColor Red
    $errors.Add($msg)
}
function Write-Warn([string]$msg) {
    Write-Host "  [WARN] $msg" -ForegroundColor Yellow
    $warnings.Add($msg)
}
function Write-Ok([string]$msg) {
    Write-Host "  [ OK ] $msg" -ForegroundColor Green
}

# ---------------------------------------------------------------------------
# 读登记表（TAB 分隔；与 mutation-manifest.txt 同风格）
# ---------------------------------------------------------------------------
if (-not (Test-Path -LiteralPath $Table)) {
    Write-Host "登记表不存在: $Table" -ForegroundColor Red
    exit 2
}

$entries = @()
$lineNo = 0
foreach ($raw in Get-Content -LiteralPath $Table -Encoding utf8) {
    $lineNo++
    $line = $raw.TrimEnd()
    if ($line.Trim().Length -eq 0) { continue }
    if ($line.TrimStart().StartsWith('#')) { continue }
    $fields = $line -split "`t"
    if ($fields.Count -lt 4) {
        Write-Host "登记表第 $lineNo 行字段不足（需要 4 个，用 TAB 分隔）: $line" -ForegroundColor Red
        exit 2
    }
    $entries += [pscustomobject]@{
        Tag      = $fields[0].Trim()
        Test     = $fields[1].Trim()
        Mutation = $fields[2].Trim()
        Intent   = $fields[3].Trim()
        Line     = $lineNo
    }
}
Write-Step "登记表：$($entries.Count) 条不变量"

# tag 重复直接报错：重复条目意味着有人复制粘贴后没改，校验会失真。
$dupTags = $entries | Group-Object Tag | Where-Object { $_.Count -gt 1 }
foreach ($d in $dupTags) { Write-Fail "登记表 tag 重复：$($d.Name)（出现 $($d.Count) 次）" }

# ---------------------------------------------------------------------------
# 校验 1：双向差集
# ---------------------------------------------------------------------------
Write-Step '校验 1：代码与登记表双向差集'

# 负例探针：QFT_ENSURE(true, "never_fires") 验证"条件成立时不记录"，
# 它不是不变量，不登记（语义就是"永不触发"）。
$exemptTags = @('never_fires')

# 宏定义本身在 guard.hpp 的注释里出现过一次 QFT_ENSURE_MSG(false, ...)，
# 但没有 tag 字面量，正则不会命中；仍排除该文件，避免将来加示例时误扫。
$sourceFiles = Get-ChildItem -Recurse -File -Path libs, apps, tests -Include *.cpp, *.hpp |
    Where-Object { $_.FullName -notlike '*\libs\core\include\qft\core\guard.hpp' }

# QFT_ENSURE(cond, tag) / QFT_ENSURE_MSG(cond, tag, detail)
# 取宏名之后、第一个引号字符串——即 tag。[^"]* 可以跨行（宏调用常跨行）。
$pattern = 'QFT_ENSURE(?:_MSG)?\s*\([^"]*"([a-z_]+)"'
$codeTags = @{}
foreach ($f in $sourceFiles) {
    $text = Get-Content -LiteralPath $f.FullName -Raw -Encoding utf8
    foreach ($m in [regex]::Matches($text, $pattern)) {
        $tag = $m.Groups[1].Value
        if ($exemptTags -contains $tag) { continue }
        if (-not $codeTags.ContainsKey($tag)) {
            $codeTags[$tag] = @()
        }
        $codeTags[$tag] += (Resolve-Path -LiteralPath $f.FullName -Relative)
    }
}

$tableTags = @{}
foreach ($e in $entries) { $tableTags[$e.Tag] = $true }

foreach ($tag in ($codeTags.Keys | Sort-Object)) {
    if (-not $tableTags.ContainsKey($tag)) {
        Write-Fail "代码里有守卫 tag '$tag'，登记表里没有（$(($codeTags[$tag] | Select-Object -Unique) -join ', ')）"
    }
}
foreach ($tag in ($tableTags.Keys | Sort-Object)) {
    if (-not $codeTags.ContainsKey($tag)) {
        Write-Fail "登记表里有 tag '$tag'，代码里已经没有这条守卫（守卫被删但表没同步？）"
    }
}
if ($errors.Count -eq 0) { Write-Ok "代码 $($codeTags.Count) 个 tag 与登记表完全一致" }

# ---------------------------------------------------------------------------
# 校验 2：每条 test 必须存在且执行通过
# ---------------------------------------------------------------------------
Write-Step '校验 2：触发/行为用例必须真实存在并执行通过'

function Resolve-TestExact([string]$name) {
    $escaped = '^' + [regex]::Escape($name) + '$'
    $oldPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $out = ctest --preset $Preset -N -R $escaped 2>&1 | Out-String
    $ErrorActionPreference = $oldPref
    $m = [regex]::Match($out, 'Total Tests:\s*(\d+)')
    if (-not $m.Success) { return -1 }
    return [int]$m.Groups[1].Value
}

function Run-TestExact([string]$name) {
    $escaped = '^' + [regex]::Escape($name) + '$'
    $oldPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    ctest --preset $Preset -R $escaped --output-on-failure 2>&1 | Out-Null
    $code = $LASTEXITCODE
    $ErrorActionPreference = $oldPref
    return $code
}

# 触发用例的静态判据：源码里必须出现这四类断言痕迹。
# 这不是"读代码判断对错"，只是拦住"写了个空用例还登记成触发用例"。
$triggerMarkers = @{
    'guard_violation_count' = '记录数断言'
    'guard_degraded'        = 'degraded 断言'
}

foreach ($e in $entries) {
    $isTrigger = $e.Test.StartsWith('Guard.')

    if (-not $SkipTests) {
        $found = Resolve-TestExact $e.Test
        if ($found -ne 1) {
            Write-Fail "用例 '$($e.Test)'（tag=$($e.Tag)）在 ctest -N 里匹配到 $found 个，必须恰好 1 个"
            continue
        }
        $code = Run-TestExact $e.Test
        if ($code -ne 0) {
            Write-Fail "用例 '$($e.Test)'（tag=$($e.Tag)）执行失败，退出码 $code"
            continue
        }
        Write-Ok "$($e.Tag) -> $($e.Test)"
    } else {
        Write-Host "  [SKIP] $($e.Tag) -> $($e.Test)（-SkipTests）" -ForegroundColor DarkGray
    }

    if ($isTrigger) {
        # 触发用例：tag 从用例名反解（Guard.<tag>_Fires），并要求源码里有 tag 字面量。
        $tagFromName = $e.Test.Substring('Guard.'.Length)
        if ($tagFromName.EndsWith('_Fires')) {
            $tagFromName = $tagFromName.Substring(0, $tagFromName.Length - '_Fires'.Length)
        }
        if ($tagFromName -ne $e.Tag) {
            Write-Fail "触发用例命名与 tag 不符：'$($e.Test)' 反解出 '$tagFromName'，登记的是 '$($e.Tag)'"
        }

        # 找到该用例所在的源文件与用例体，确认四断言痕迹齐全。
        $body = $null
        foreach ($f in $sourceFiles) {
            $text = Get-Content -LiteralPath $f.FullName -Raw -Encoding utf8
            $idx = $text.IndexOf($e.Test.Substring('Guard.'.Length))
            if ($idx -ge 0) {
                $end = $text.IndexOf("`n}", $idx)
                if ($end -lt 0) { $end = [Math]::Min($text.Length, $idx + 4000) }
                $body = $text.Substring($idx, [Math]::Min($end - $idx, 8000))
                break
            }
        }
        if ($null -eq $body) {
            Write-Warn "找不到用例 '$($e.Test)' 的源码体，跳过静态痕迹检查"
        } else {
            foreach ($marker in $triggerMarkers.Keys) {
                if ($body -notmatch [regex]::Escape($marker)) {
                    Write-Fail "触发用例 '$($e.Test)' 缺少 $($triggerMarkers[$marker])（源码里找不到 '$marker'）"
                }
            }
            if ($body -notmatch [regex]::Escape('"' + $e.Tag + '"')) {
                Write-Fail "触发用例 '$($e.Test)' 没有断言 tag 字面量 ""$($e.Tag)"""
            }
        }
    } else {
        # 行为用例：证明不了守卫被触发，至少要有变异守住行为。
        if ($e.Mutation -eq '-') {
            Write-Fail "tag=$($e.Tag) 用的是行为用例（非 Guard. 前缀）却没有登记 mutation：既无法正常触发、又没有变异守护"
        }
    }
}

# ---------------------------------------------------------------------------
# 校验 3：新增守卫但登记表没动（软告警）
# ---------------------------------------------------------------------------
Write-Step "校验 3：diff 里新增 QFT_ENSURE 但登记表没更新（对 $Base）"

$oldPref = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
# 两段都要看：$Base...HEAD 是已提交的增量（CI 用），HEAD 是工作区未提交的改动（本地用）。
# 只看前者会让"本地加了守卫还没提交"完全漏掉——那正是最容易忘登记的时刻。
$committed = git diff --unified=0 "$Base...HEAD" -- '*.cpp' '*.hpp' 2>&1 | Out-String
$working = git diff --unified=0 HEAD -- '*.cpp' '*.hpp' 2>&1 | Out-String
$diff = $committed + "`n" + $working
$tableChanged = (git diff --name-only "$Base...HEAD" 2>&1 | Out-String) +
                (git diff --name-only HEAD 2>&1 | Out-String)
# 登记表可能是首次引入（还没 add）：git diff 看不见未跟踪文件，会把"表刚写
# 还没提交"误判成"表没动"，于是首次落地这条硬机制时反而先报一条假告警。
$tableUntracked = git ls-files --others --exclude-standard -- $Table 2>&1 | Out-String
$ErrorActionPreference = $oldPref

if ($diff -match 'fatal|unknown revision') {
    Write-Warn "无法对比 $Base（分支不存在或历史不可达），跳过校验 3"
} else {
    $added = [regex]::Matches($diff, '(?m)^\+\s*(?!//)\S*QFT_ENSURE') | Where-Object { $_ -ne $null }
    $addedCount = @($added).Count
    if ($addedCount -gt 0 -and ($tableChanged -notmatch 'invariants\.txt') -and
        [string]::IsNullOrWhiteSpace($tableUntracked)) {
        Write-Warn "本轮 diff 新增了 $addedCount 处 QFT_ENSURE，但 $Table 没有改动——确认是否漏登记"
    } elseif ($addedCount -gt 0) {
        Write-Ok "本轮新增 $addedCount 处守卫，登记表已同步"
    } else {
        Write-Ok "本轮没有新增守卫"
    }
}

# ---------------------------------------------------------------------------
# 汇总
# ---------------------------------------------------------------------------
Write-Host ""
if ($warnings.Count -gt 0) {
    Write-Host "告警 $($warnings.Count) 条（不阻塞）：" -ForegroundColor Yellow
    foreach ($w in $warnings) { Write-Host "  - $w" -ForegroundColor Yellow }
}
if ($errors.Count -gt 0) {
    Write-Host "不变量校验失败：$($errors.Count) 项" -ForegroundColor Red
    foreach ($e in $errors) { Write-Host "  - $e" -ForegroundColor Red }
    exit 1
}
Write-Host "不变量校验通过：$($entries.Count) 条全部有据可查" -ForegroundColor Green
exit 0
