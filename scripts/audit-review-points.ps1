<#
.SYNOPSIS
    自动生成"本轮复审焦点清单"：把改动里所有并发原语与状态分支列出来。

.DESCRIPTION
    复审者（包括我自己）都是抽样的：顺着实现读一遍会撞上一批问题，
    但不读就漏掉。这个脚本不判断对错，只保证**每个并发原语和每个状态
    分支都被列出来过一遍**——把抽样阅读变成有边界、有清单的阅读。

    它扫描本轮 diff，命中的模式：
      - 原子量的 store/load/exchange/CAS：内存序与可见性
      - cv_.notify_*/wait_for：丢唤醒窗口
      - wait_until / wait_for：超时兜底式通过
      - Req[A-Z]*：柜台请求的幂等与重试
      - switch (status) / OrderStatus：状态分支是否穷举
      - transition / apply_event：状态机入口
      - QFT_ENSURE：运行期守卫的接线

    输出是一份清单，贴进提交说明或复审意见里。

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\audit-review-points.ps1
    powershell -ExecutionPolicy Bypass -File scripts\audit-review-points.ps1 -Base main
#>
param(
    [string]$Base = 'main',
    [string]$Path = '',
    [switch]$IncludeAll  # 扫描整个仓库而不是只看本轮 diff
)

$ErrorActionPreference = 'Stop'
$ProjectDir = Split-Path -Parent $PSScriptRoot
Set-Location $ProjectDir

# 关注点定义：标签 => 正则。顺序即输出顺序（按风险从高到低排）。
$patterns = [ordered]@{
    '原子量'     = '\.store\(|\.exchange\(|\.compare_exchange|memory_order'
    '条件变量'   = 'cv_\.|notify_all|notify_one|wait_for|wait_until'
    '超时兜底'   = 'wait_until\(|wait_for\(|timeout_ms|sleep_for'
    '柜台请求'   = 'Req[A-Z]\w*'
    '状态分支'   = 'switch\s*\(\s*\w*status|OrderStatus::'
    '状态机入口' = '\btransition\(|\bapply_event\(|cancel_action_for'
    '运行期守卫' = 'QFT_ENSURE'
    '定点金额'   = 'saturated_mul|saturated_add|from_raw|\.raw\(\)'
    '错误吞掉'   = 'catch\s*\(\s*\.\.\.\s*\)|catch\s*\(\s*const std::exception&\s*\)\s*\{\s*\}'
}

function Get-ReviewFiles {
    if ($IncludeAll) {
        return @(git ls-files '*.cpp' '*.hpp')
    }
    $changed = @(git diff --name-only "$Base...HEAD" -- '*.cpp' '*.hpp')
    if ($changed.Count -eq 0) {
        $changed = @(git diff --name-only -- '*.cpp' '*.hpp')
    }
    return @($changed | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
}

$files = Get-ReviewFiles
if ($files.Count -eq 0) {
    Write-Host "相对 $Base 没有改动文件可扫（用 -IncludeAll 扫全仓库）" -ForegroundColor Yellow
    exit 0
}

Write-Host "复审焦点清单：$($files.Count) 个文件（相对 $Base）" -ForegroundColor Cyan
Write-Host ''

$total = 0
foreach ($file in $files) {
    $lines = Get-Content -LiteralPath $file -Encoding utf8
    $hits = @()
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $text = $lines[$i]
        foreach ($label in $patterns.Keys) {
            if ($text -match $patterns[$label]) {
                $hits += [pscustomobject]@{
                    Label = $label
                    Line  = $i + 1
                    Text  = $text.Trim()
                }
                break  # 一行只归到第一个命中的类别，避免刷屏
            }
        }
    }
    if ($hits.Count -eq 0) { continue }
    Write-Host "── $file ($($hits.Count) 处)" -ForegroundColor White
    $grouped = $hits | Group-Object Label
    foreach ($group in $grouped) {
        Write-Host ("   [{0}] {1} 处" -f $group.Name, $group.Count) -ForegroundColor DarkGray
        foreach ($hit in ($group.Group | Select-Object -First 6)) {
            Write-Host ("     L{0}: {1}" -f $hit.Line, $hit.Text) -ForegroundColor DarkGray
        }
        if ($group.Count -gt 6) {
            Write-Host ("     … 另有 {0} 处" -f ($group.Count - 6)) -ForegroundColor DarkGray
        }
    }
    $total += $hits.Count
    Write-Host ''
}

Write-Host "合计 $total 处需要人工确认的点。" -ForegroundColor Cyan
Write-Host '提示：清单只保证"不漏读"，不保证"读对"——判据仍要靠测试与守卫。' -ForegroundColor DarkGray
