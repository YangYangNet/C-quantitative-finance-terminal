<#
.SYNOPSIS
    变异测试：故意破坏关键不变量，验证测试能不能发现它。

.DESCRIPTION
    人读代码只能抽样，"这次刚好读到了"靠不住。变异测试把"测试能不能发现
    错误"变成机器判据：

      对清单里的每一条：
        1. 把目标文件的一处代码换成"坏"的版本；
        2. 重建并只跑指定的那条 ctest；
        3. 用例必须失败——失败说明这条用例有牙（能抓住这个 bug）；
        4. 还原文件。

    全部变异跑完、每条都被抓住 → 退出码 0。
    只要有一条变异没被抓住（用例仍然全绿）→ 报告"测试没牙"并以非零码退出。

    安全性：任何一步异常（Ctrl-C、构建失败、用例超时）都会走 finally 还原文件，
    绝不会把仓库留在被破坏的状态。还原用 git checkout 之外的备份副本，
    以免丢掉使用者尚未提交的改动。

.PARAMETER Preset
    构建预设。默认 release-ctp（只编 Release 是本项目的验收口径，ADR-035）。
    清单里有 4 条变异针对 TradeCtpSdkSession.*，这些用例只在桩链编译；
    用 release 默认跑会得到 NO_MATCH，那是跑错了链，不是"测试没牙"。

.PARAMETER Only
    只跑指定 id 的变异（可多选）。不指定则跑全部。

.PARAMETER Manifest
    变异清单路径。默认 scripts\mutation-manifest.txt。

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\mutation-check.ps1
    powershell -ExecutionPolicy Bypass -File scripts\mutation-check.ps1 -Only refresh_gap
#>
param(
    [string]$Preset = 'release-ctp',
    [string[]]$Only = @(),
    [string]$Manifest = ''
)

$ErrorActionPreference = 'Stop'
$ProjectDir = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($Manifest)) {
    $Manifest = Join-Path $PSScriptRoot 'mutation-manifest.txt'
}
if (-not (Test-Path -LiteralPath $Manifest)) {
    Write-Error "变异清单不存在: $Manifest"
    exit 2
}

Set-Location $ProjectDir

function Write-Step($message) { Write-Host "==> $message" -ForegroundColor Cyan }

# 构建一次，只在"文件被占用"时重试。
#
# 为什么要重试：连续重建会让 exe/静态库被占用（杀毒软件扫描刚写完的二进制、
# 索引服务、上一次 ctest 的进程还没完全退出），表现为 LNK1104 "cannot open file"
# 或 PostBuild 的 "Error copying"。这类失败与变异质量无关，但会让"11 条全抓住"
# 的脚本以非零码退出，读日志的人会误以为变异没被抓住。
#
# 关键是不能对所有失败都重试：编译错误（error C####）重试三次只是浪费时间，
# 还会把"这条变异破坏了编译"这个有效信号淹没在重试日志里。所以只认锁类错误。
function Invoke-Build([string]$PresetName, [int]$MaxAttempts = 3) {
    $log = ''
    for ($attempt = 1; $attempt -le $MaxAttempts; $attempt++) {
        $oldPref = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        $log = cmake --build --preset $PresetName 2>&1 | Out-String
        $code = $LASTEXITCODE
        $ErrorActionPreference = $oldPref
        if ($code -eq 0) { return @{ Ok = $true; Log = $log } }
        $locked = $log -match 'LNK1104|cannot open file|Error copying|being used by another process|另一个程序正在使用'
        if (-not $locked -or $attempt -eq $MaxAttempts) {
            return @{ Ok = $false; Log = $log }
        }
        Write-Host "    构建遇到文件占用（第 $attempt 次），3 秒后重试…" -ForegroundColor DarkYellow
        Start-Sleep -Seconds 3
    }
    return @{ Ok = $false; Log = $log }
}

# 清单解析：字段用 | 分隔，find/replace 里不允许出现 |（换行用 \n 表达）。
$entries = @()
$lineNo = 0
foreach ($raw in Get-Content -LiteralPath $Manifest -Encoding utf8) {
    $lineNo++
    $line = $raw.TrimEnd()
    if ($line.Trim().Length -eq 0) { continue }
    if ($line.TrimStart().StartsWith('#')) { continue }
    # 分隔符用 TAB 而不是 |：代码里 || && 之类很常见，用 | 分隔会被切断
    # （C++ 的 `a || b` 会把 find 截成 `a `，变异变成语法错误而不是真的破坏语义）。
    $fields = $line -split "`t"
    if ($fields.Count -lt 6) {
        Write-Error "清单第 $lineNo 行字段不足（需要 6 个，用 TAB 分隔）: $line"
        exit 2
    }
    # find/replace 里的 \n 表示换行：清单必须一行一条，但代码片段常跨行。
    # 注意正则里要写 '\\n'（匹配一个字面反斜杠 + n），不是 '\n'（那是换行）。
    $find = $fields[2].Trim() -replace '\\n', "`n"
    $replace = $fields[3].Trim() -replace '\\n', "`n"
    $entries += [pscustomobject]@{
        Id      = $fields[0].Trim()
        File    = $fields[1].Trim()
        Find    = $find
        Replace = $replace
        CTest   = $fields[4].Trim()
        Note    = $fields[5].Trim()
    }
}

if ($Only.Count -gt 0) {
    $entries = @($entries | Where-Object { $Only -contains $_.Id })
    if ($entries.Count -eq 0) {
        Write-Error "没有匹配 -Only 的变异条目: $($Only -join ', ')"
        exit 2
    }
}

Write-Step "变异测试：$($entries.Count) 条变异，预设 $Preset"

# 先跑一次 dev-build.ps1：它负责探测并设置 MSVC/Ninja/vcpkg 环境。
# 这些环境变量设在当前进程里，之后 cmake 子进程才找得到编译器。
# 顺带把基线构建一遍——基线就编译不过的话，后面的变异结果没有意义。
$baselineLog = & scripts\dev-build.ps1 -Preset $Preset -NoTest 6>&1 2>&1 | Out-String
if ($LASTEXITCODE -ne 0) {
    Write-Host '基线构建失败，先修好基线再谈变异测试' -ForegroundColor Red
    $baselineLog -split "`r?`n" | Select-Object -Last 15 | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
    exit 2
}

$results = @()
$failed = 0

foreach ($entry in $entries) {
    $path = Join-Path $ProjectDir $entry.File
    if (-not (Test-Path -LiteralPath $path)) {
        Write-Host "跳过 $($entry.Id)：文件不存在 $($entry.File)" -ForegroundColor Yellow
        $results += [pscustomobject]@{ Id = $entry.Id; Outcome = 'SKIP'; Detail = '文件不存在' }
        continue
    }

    $original = Get-Content -LiteralPath $path -Raw -Encoding utf8
    $backup = Join-Path ([System.IO.Path]::GetTempPath()) ("qft_mutation_" + $entry.Id + ".bak")
    Copy-Item -LiteralPath $path -Destination $backup -Force

    try {
        # find 必须唯一出现。匹配不到说明清单过时（代码已改），报错而不是跳过——
        # 静默跳过会让"变异没生效"被误读成"测试有牙"。
        # 仓库文件是 CRLF：清单里的 \n 转成 LF 后要再试 CRLF，否则永远匹配不上。
        $occurrences = ([regex]::Matches($original, [regex]::Escape($entry.Find))).Count
        $actualFind = $entry.Find
        $actualReplace = $entry.Replace
        if ($occurrences -eq 0 -and $original.Contains("`r`n")) {
            $crlfFind = $entry.Find -replace "`n", "`r`n"
            $crlfMatches = ([regex]::Matches($original, [regex]::Escape($crlfFind))).Count
            if ($crlfMatches -eq 1) {
                $occurrences = 1
                $actualFind = $crlfFind
                $actualReplace = $entry.Replace -replace "`n", "`r`n"
            }
        }
        if ($occurrences -ne 1) {
            Write-Host "跳过 $($entry.Id)：find 匹配 $occurrences 次（必须恰好 1 次）" -ForegroundColor Yellow
            $results += [pscustomobject]@{ Id = $entry.Id; Outcome = 'ERROR'; Detail = "find 匹配 $occurrences 次" }
            $failed++
            continue
        }

        $mutated = $original.Replace($actualFind, $actualReplace)
        # 字节级写回：Set-Content -Encoding utf8 会加 BOM 并改写行尾，
        # 让被测文件的格式与变异前不一致（后续 diff 全是噪音，构建也可能挂）。
        [System.IO.File]::WriteAllText($path, $mutated, (New-Object System.Text.UTF8Encoding($false)))

        Write-Step "$($entry.Id)：$($entry.Note)"
        # 构建失败也算"未验证"：变异可能破坏了编译。
        # 这里直接跑 cmake --build：dev-build.ps1 的 Write-Host 输出接不住
        # （Write-Host 走 Information 流，重定向到变量里只剩 Write-Error 的消息），
        # 拿不到真正的编译错误行。MSVC 环境由 dev-build.ps1 事先探测并留在
        # 当前进程的环境里，所以直接调 cmake 也能找到编译器。
        $build = Invoke-Build -PresetName $Preset
        $buildFailed = -not $build.Ok
        $buildLog = $build.Log
        if ($buildFailed) {
            Write-Host "  变异后构建失败——这条变异可能破坏了编译，视为未验证" -ForegroundColor Yellow
            $logPath = Join-Path ([System.IO.Path]::GetTempPath()) ("qft_mutation_build_" + $entry.Id + ".log")
            Set-Content -LiteralPath $logPath -Value $buildLog -Encoding utf8
            $buildLog -split "`r?`n" | Where-Object { $_ -match 'error|warning' } |
                Select-Object -First 8 | ForEach-Object { Write-Host "    $_" -ForegroundColor Yellow }
            Write-Host "    完整日志: $logPath" -ForegroundColor Yellow
            $results += [pscustomobject]@{ Id = $entry.Id; Outcome = 'BUILD_FAIL'; Detail = '构建失败' }
            $failed++
            continue
        }

        # 只跑指定用例。用例必须失败才算"有牙"。
        # $ErrorActionPreference='Stop' 会把 ctest 的非零退出码变成致命异常，
        # 这里必须显式吞掉它：非零正是我们要的信号。
        $oldPref = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        # 先确认正则确实匹配到用例：ctest 匹配不到任何用例时也返回 0，
        # 那会被误判成"测试没牙"（其实是"根本没跑"）。
        $listed = ctest --preset $Preset -N -R $entry.CTest 2>&1 | Out-String
        $matched = ([regex]::Matches($listed, 'Test\s+#\d+:')).Count
        if ($matched -eq 0) {
            Write-Host "  无法验证：ctest 正则 '$($entry.CTest)' 没匹配到任何用例" -ForegroundColor Yellow
            $results += [pscustomobject]@{ Id = $entry.Id; Outcome = 'NO_MATCH'; Detail = '正则未匹配用例' }
            $failed++
            continue
        }
        $testOut = ctest --preset $Preset -R $entry.CTest --output-on-failure 2>&1 | Out-String
        $testCode = $LASTEXITCODE
        $ErrorActionPreference = $oldPref
        if ($testCode -eq 0) {
            Write-Host "  测试没牙：'$($entry.CTest)' 在被破坏后仍然全绿" -ForegroundColor Red
            $results += [pscustomobject]@{ Id = $entry.Id; Outcome = 'NO_TOOTH'; Detail = '用例仍然全绿' }
            $failed++
        } else {
            Write-Host "  有牙：'$($entry.CTest)' 抓住了这条变异" -ForegroundColor Green
            $results += [pscustomobject]@{ Id = $entry.Id; Outcome = 'CAUGHT'; Detail = '用例按预期失败' }
        }
    } finally {
        # 还原：用备份副本而不是 git checkout，避免丢掉未提交的改动。
        Copy-Item -LiteralPath $backup -Destination $path -Force
        Remove-Item -LiteralPath $backup -Force -ErrorAction SilentlyContinue
        # 关键：还原后必须让构建系统知道源码变了。
        # 备份是变异前取的，Copy-Item 会连它的时间戳一起还原，于是还原后的源码
        # 比 .obj 还旧，构建系统认为"没变"——变异期间编出来的坏 .obj 会被
        # 当成有效产物留下来，后面所有测试都在跑被破坏的二进制。
        # 只 touch 源码不够：静态库变了，链接它的可执行文件也必须重链。
        # 这里直接删掉该目标的对象文件，强制重编 + 重链。
        (Get-Item -LiteralPath $path).LastWriteTime = Get-Date
        # MSVC 的 obj 名是 <源文件名>.obj，位置在
        # build/<preset>/libs/<模块>/CMakeFiles/<target>.dir/<子目录>/。
        # 不要按源文件路径拼目录——曾经拼成 build/.../libs/domain/src/CMakeFiles，
        # 那里根本没有 obj，删除逻辑静默失效（看着做了防护，其实没做）。
        # 按叶子名递归定位，与目标名无关。
        $buildRoot = Join-Path $ProjectDir ("build\" + $Preset)
        $leafObj = (Split-Path -Leaf $entry.File) + '.obj'
        if (Test-Path -LiteralPath $buildRoot) {
            # 必须走 ForEach-Object 显式取路径：`Get-ChildItem | Remove-Item -Force` 在
            # 管道为空时仍会执行一次、把 $null 当路径，报 "Remove-Item: missing path operand"
            # ——那会在 finally 里中断整轮变异测试（变异本身明明已经抓住了）。
            Get-ChildItem -LiteralPath $buildRoot -Recurse -Filter $leafObj -ErrorAction SilentlyContinue |
                ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }
        }
    }
}

# 还原后重建一次，保证工作区的产物与源码一致（变异期间的产物是坏的）。
Write-Step '还原后重建'
$rebuild = Invoke-Build -PresetName $Preset
if (-not $rebuild.Ok) {
    $rebuild.Log -split "`r?`n" | Where-Object { $_ -match 'error' } |
        Select-Object -First 8 | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
    Write-Error '还原后重建失败'
    exit 2
}

Write-Host ''
Write-Host '==== 变异测试结果 ====' -ForegroundColor Cyan
$results | Format-Table -AutoSize | Out-String | Write-Host

$noTooth = @($results | Where-Object { $_.Outcome -ne 'CAUGHT' })
if ($noTooth.Count -gt 0) {
    Write-Host "失败：$($noTooth.Count) 条变异没被抓住（测试没牙或无法验证）" -ForegroundColor Red
    foreach ($item in $noTooth) { Write-Host "  $($item.Id): $($item.Outcome) $($item.Detail)" -ForegroundColor Red }
    exit 1
}
Write-Host "通过：$($results.Count) 条变异全部被测试抓住" -ForegroundColor Green
exit 0
