<#
.SYNOPSIS
  SimNow / CTP 交易侧四步冒烟：开仓落库 -> 重启对账 -> 撤单(ActionFlag='0') -> OrderRef 递增。

.DESCRIPTION
  四步任一步失败立即停，不掩盖柜台错误码；所有输出同时落 logs/simnow-YYYYMMDD.log。
  默认是真实 SimNow；-Stub 切到仓库内的严格桩，不联网、不需要账号，用于验证脚本本身。

  Step 1: 限价开仓，等待终态，SQLite 落库。
  Step 2: 同一 DB 重启，查单/查成交对账，审计零差异（覆盖 priced_qty 重启回放）。
  Step 3: --cancel-after-ms 发起撤单，检查柜台接受（无 [ctp-session] 撤单被拒）。
  Step 4: 连续两次新 DB 开仓，检查 OrderRef 继续递增（跨 session 单调）。

.EXAMPLE
  .\scripts\simnow_smoke.ps1 -Exe build\release-ctp-real\apps\live\qft-trade.exe `
      -Investor 283483 -Password '<交易密码>' -Front tcp://182.254.243.31:40001

.EXAMPLE
  .\scripts\simnow_smoke.ps1 -Stub -Exe build\release-ctp\apps\live\qft-trade.exe
#>
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$Front = 'tcp://182.254.243.31:40001',
    [string]$Broker = '9999',
    [string]$Investor = '',
    [string]$Password = '',
    [string]$AppId = 'simnow_client_test',
    [string]$AuthCode = '0000000000000000',
    [string]$Instrument = 'rb2601',
    [string]$Exchange = 'SHFE',
    [int]$Price = 3500,
    [int]$Qty = 1,
    [int]$Multiplier = 10,
    [int]$LastPrice = 3500,
    [int]$WaitMs = 30000,
    [int]$CancelAfterMs = 5000,
    [switch]$Stub,
    [string]$Root = ''
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

if (-not $Root) { $Root = Split-Path -Parent $PSScriptRoot }
$exePath = (Resolve-Path -Path (Join-Path $Root $Exe) -ErrorAction Stop).Path
$logDir = Join-Path $Root 'logs'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$logPath = Join-Path $logDir ("simnow-{0}.log" -f (Get-Date -Format 'yyyyMMdd'))
$dataDir = Join-Path $Root 'data'
New-Item -ItemType Directory -Force -Path $dataDir | Out-Null

function Write-Log {
    param([string]$Message)
    $line = "[simnow-smoke] $Message"
    Write-Host $line
    Add-Content -LiteralPath $logPath -Value $line -Encoding utf8
}

$script:stepFailures = 0
function Invoke-Step {
    param([string]$Name, [string]$Db, [int]$Wait, [int]$CancelAfter, [hashtable]$ExtraEnv = @{})
    Write-Log "STEP $Name BEGIN db=$Db wait=$Wait cancel=$CancelAfter"
    $args = @(
        '--feed', 'ctp', '--db', $Db,
        '--flow', (Join-Path $dataDir 'ctp_flow'),
        '--front', $Front, '--broker', $Broker, '--investor', $Investor,
        '--password', $Password, '--app-id', $AppId, '--auth-code', $AuthCode,
        '--instrument', $Instrument, '--exchange', $Exchange,
        '--price', "$Price", '--qty', "$Qty",
        '--multiplier', "$Multiplier", '--last-price', "$LastPrice",
        '--wait-ms', "$Wait"
    )
    if ($CancelAfter -gt 0) { $args += @('--cancel-after-ms', "$CancelAfter") }

    $old = @{}
    foreach ($k in $ExtraEnv.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, [string]$ExtraEnv[$k]) }
    $oldPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'  # 原生 exe 写 stderr 是正常回报，不是脚本异常
    try {
        $output = & $exePath @args 2>&1 | Out-String
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $oldPref
        foreach ($k in $ExtraEnv.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) }
    }

    Add-Content -LiteralPath $logPath -Value $output -Encoding utf8
    if ($code -ne 0) {
        $script:stepFailures++
        Write-Log "STEP $Name FAILED exit=$code"
        # 柜台错误码/中文失败原因原样打印，不吞掉。
        $output -split "`r?`n" | Where-Object { $_ -match 'Failed|失败|错误|ErrorID|拒单|未完成|无效|不一致' } | ForEach-Object { Write-Log "  $_" }
        throw "STEP $Name 失败 (exit=$code)，详见 $logPath"
    }
    # 退出码是 0 不等于通过：撤单没确认、柜台与本地状态不一致这两类降级信号
    # 以前只打印一行字，脚本只看退出码就会把它们当成 PASS。每步都盯住。
    if ($output -match '\[recon-warn\]') {
        $script:stepFailures++
        throw "STEP $Name 出现对账告警（本地在途但柜台查无此单），不能算通过"
    }
    if ($output -match '撤单未确认数=(\d+)') {
        $unconfirmed = [int]$Matches[1]
        if ($unconfirmed -ne 0) {
            $script:stepFailures++
            throw "STEP $Name 撤单未确认数=$unconfirmed，撤单没有落到终态"
        }
    }
    if ($output -match 'cancel_unconfirmed=(\d+)') {
        $unconfirmed = [int]$Matches[1]
        if ($unconfirmed -ne 0) {
            $script:stepFailures++
            throw "STEP $Name cancel_unconfirmed=$unconfirmed，撤单没有落到终态"
        }
    }
    Write-Log "STEP $Name OK exit=$code"
    return $output
}

try {
    Write-Log "==== SimNow smoke START stub=$Stub exe=$exePath ===="
    if (-not $Stub -and (-not $Investor -or -not $Password)) {
        throw "真实模式必须提供 -Investor (6 位 InvestorID，不是手机号) 与 -Password (交易密码)"
    }
    if ($Stub) {
        $Investor = 'stub-user'; $Password = 'stub-pass'; $AppId = 'stub_app'; $AuthCode = 'stub_code'
        $Instrument = 'rb2610'; $Front = 'tcp://stub:1'
    }

    # Step 1: 开仓落库。
    $db1 = Join-Path $dataDir 'simnow_smoke_orders.db'
    Remove-Item -Force $db1 -ErrorAction SilentlyContinue
    $stubFillEnv = $(if ($Stub) { @{ QFT_CTP_STUB_FILL = '1' } } else { @{} })
    $out1 = Invoke-Step -Name '1-开仓落库' -Db $db1 -Wait $WaitMs -CancelAfter 0 `
        -ExtraEnv $stubFillEnv
    if ($out1 -notmatch 'OrderRef=(\d+)') { throw 'Step1 输出缺少 OrderRef，不能继续' }
    $ref1 = [int]$Matches[1]
    Write-Log "Step1 OrderRef=$ref1"

    # Step 2: 同一 DB 重启，查单/查成交对账。
    $out2 = Invoke-Step -Name '2-重启对账' -Db $db1 -Wait $WaitMs -CancelAfter 0 -ExtraEnv $stubFillEnv
    if ($out2 -notmatch '审计落库') { throw 'Step2 缺少审计落库统计' }

    # Step 3: 撤单。桩需要未成交的在途单，因此用新 DB + 不开自动成交。
    $db3 = Join-Path $dataDir 'simnow_smoke_cancel.db'
    Remove-Item -Force $db3 -ErrorAction SilentlyContinue
    $out3 = Invoke-Step -Name '3-撤单' -Db $db3 -Wait $WaitMs -CancelAfter $CancelAfterMs
    if ($out3 -match '撤单被拒|ActionFlag 必须是删除') { throw 'Step3 柜台拒绝撤单（ActionFlag 不是删除 0）' }

    # Step 4: 连续两次新 DB 开仓，OrderRef 必须递增。
    $db4a = Join-Path $dataDir 'simnow_smoke_ref_a.db'
    $db4b = Join-Path $dataDir 'simnow_smoke_ref_b.db'
    Remove-Item -Force $db4a, $db4b -ErrorAction SilentlyContinue
    $out4a = Invoke-Step -Name '4a-OrderRef基准' -Db $db4a -Wait $WaitMs -CancelAfter 0 -ExtraEnv $stubFillEnv
    if ($out4a -notmatch 'OrderRef=(\d+)') { throw 'Step4a 输出缺少 OrderRef' }
    $ref4a = [int]$Matches[1]
    $out4b = Invoke-Step -Name '4b-OrderRef递增' -Db $db4b -Wait $WaitMs -CancelAfter 0 -ExtraEnv $stubFillEnv
    if ($out4b -notmatch 'OrderRef=(\d+)') { throw 'Step4b 输出缺少 OrderRef' }
    $ref4b = [int]$Matches[1]
    if ($Stub) {
        # 桩的 MaxOrderRef 固定，每轮都是 1000002；递增只能由真柜台验证。
        Write-Log "桩模式 OrderRef 固定=$ref4a/$ref4b，递增断言仅在真实 SimNow 有效"
    } else {
        if ($ref4b -le $ref4a) { throw "Step4 OrderRef 未递增: $ref4a -> $ref4b" }
        Write-Log "OrderRef 递增: $ref4a -> $ref4b"
    }

    Write-Log "==== SimNow smoke ALL PASS ===="
    Write-Host "PASS: 四步全过，日志 $logPath"
}
catch {
    Write-Log "ABORT: $($_.Exception.Message)"
    throw
}
