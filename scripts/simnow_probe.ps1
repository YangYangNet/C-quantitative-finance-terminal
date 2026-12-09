<#
.SYNOPSIS
  SimNow 单次登录探测：只验证凭据是否有效，不下单、不查单、不出日报。

.DESCRIPTION
  16:00 服务窗口开启后先跑这一步：一次进程最多消耗 1 次登录机会。
  会话到 Ready 即 PASS；绝不自动重试——密码错误时重试只会加速锁定。
  退出码带语义：0 通过 / 10 密码错 / 11 账号未激活 / 12 结算未确认 /
  13 网络不通 / 14 运行期守卫降级 / 15 其他未知。全部输出落
  logs/simnow-probe-YYYYMMDD.log。

.EXAMPLE
  # 推荐：密码走文件，不进进程列表/PowerShell 历史
  .\scripts\simnow_probe.ps1 -Exe build\release-ctp-real\apps\live\qft-trade.exe `
      -Investor 283483 -PasswordFile 'C:\secret\simnow.txt'

.EXAMPLE
  .\scripts\simnow_probe.ps1 -Exe build\release-ctp-real\apps\live\qft-trade.exe `
      -Investor 283483 -Password '<交易密码>'

.EXAMPLE
  .\scripts\simnow_probe.ps1 -Stub -Exe build\release-ctp\apps\live\qft-trade.exe
#>
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$Front = 'tcp://182.254.243.31:40001',
    [string]$Broker = '9999',
    [string]$Investor = '',
    [string]$Password = '',
    # 密码走文件，避免明文出现在进程列表与 PowerShell 历史里。
    # 与 -Password 二选一；同时给出视为用法错误，不静默偏向其中一个。
    [string]$PasswordFile = '',
    [string]$AppId = 'simnow_client_test',
    [string]$AuthCode = '0000000000000000',
    [string]$Instrument = 'rb2610',
    [string]$Exchange = 'SHFE',
    [switch]$Stub,
    [string]$Root = ''
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

if (-not $Root) { $Root = Split-Path -Parent $PSScriptRoot }
$exePath = (Resolve-Path -Path (Join-Path $Root $Exe) -ErrorAction Stop).Path
$logDir = Join-Path $Root 'logs'
$dataDir = Join-Path $Root 'data'
New-Item -ItemType Directory -Force -Path $logDir, $dataDir | Out-Null
$logPath = Join-Path $logDir ("simnow-probe-{0}.log" -f (Get-Date -Format 'yyyyMMdd'))

function Write-Log {
    param([string]$Message)
    $line = "[simnow-probe] $Message"
    Write-Host $line
    Add-Content -LiteralPath $logPath -Value $line -Encoding utf8
}

# 计数用：探测失败绝不重试，这里只做一次性分类。
function Finish {
    param([int]$Code, [string]$Reason)
    Write-Log "RESULT exit=$Code reason=$Reason"
    exit $Code
}

try {
    Write-Log "==== SimNow login probe START stub=$Stub exe=$exePath ===="

    if (-not $Stub) {
        # 手机号是网站登录名，不是 CTP InvestorID。先挡住这个最常见的误判。
        if ($Investor -notmatch '^\d{6}$') {
            Finish 15 "InvestorID 必须是 6 位纯数字，收到 '$Investor'（手机号不是交易账号）"
        }
        if ($Password -and $PasswordFile) {
            Finish 15 '-Password 与 -PasswordFile 只能给一个（同时给出不静默偏向）'
        }
        if ($PasswordFile) {
            if (-not (Test-Path -LiteralPath $PasswordFile -PathType Leaf)) {
                Finish 15 "密码文件不存在: $PasswordFile"
            }
            # 只取第一行并去掉 BOM/CRLF/前后空白；不要 Trim 密码内部字符。
            $Password = [IO.File]::ReadAllLines($PasswordFile)[0].Trim("`r", "`n").TrimStart([char]0xFEFF)
        }
        if (-not $Password) { Finish 15 '必须提供 -Password 或 -PasswordFile（交易密码）' }

        # TCP 预检不消耗登录次数。连不通就别把失败算到密码头上。
        $endpoint = $Front -replace '^tcp://', ''
        $parts = $endpoint.Split(':')
        if ($parts.Count -ne 2) { Finish 15 "Front 格式不对: $Front" }
        $hostName = $parts[0]
        $port = 0
        if (-not [int]::TryParse($parts[1], [ref]$port)) { Finish 15 "Front 端口不是整数: $Front" }
        $client = New-Object System.Net.Sockets.TcpClient
        try {
            $iar = $client.BeginConnect($hostName, $port, $null, $null)
            $ok = $iar.AsyncWaitHandle.WaitOne(3000, $false)
            if (-not $ok -or -not $client.Connected) {
                Finish 13 "前置 $endpoint 连不上（网络/服务窗口问题，与密码无关）"
            }
            Write-Log "TCP 预检 $endpoint OPEN"
        } finally {
            $client.Close()
        }
    } else {
        $Investor = 'stub-user'; $Password = 'stub-pass'
        $Front = 'tcp://stub:1'
        $Instrument = 'rb2610'
    }

    # 每次用独立的 DB / flow 目录：探测不应污染真实审计库，也不应受旧 .con 影响。
    $stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
    $db = Join-Path $dataDir "simnow_probe_$stamp.db"
    $flow = Join-Path $dataDir "ctp_probe_flow_$stamp"
    New-Item -ItemType Directory -Force -Path $flow | Out-Null

    $cliArgs = @(
        '--feed', 'ctp', '--db', $db,
        '--flow', $flow,
        '--front', $Front, '--broker', $Broker, '--investor', $Investor,
        '--password', $Password, '--app-id', $AppId, '--auth-code', $AuthCode,
        '--instrument', $Instrument, '--exchange', $Exchange,
        '--probe'
    )
    Write-Log "单次登录探测开始（不重试）investor=$Investor front=$Front"

    $oldPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'  # 原生 exe 写 stderr 是正常回报，不是脚本异常
    try {
        $output = & $exePath @cliArgs 2>&1 | Out-String
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $oldPref
    }
    Add-Content -LiteralPath $logPath -Value $output -Encoding utf8

    if ($code -eq 0 -and $output -match '登录探测通过 trading_day=(\d+)') {
        Write-Log "trading_day=$($Matches[1])"
        Finish 0 "登录成功，结算确认完成，新密码有效"
    }
    # 分类顺序要紧：先认已知的柜台错误原文，再兜底网络与未知，避免把密码错
    # 报成"网络问题"这种会诱导人反复重试的模糊结论。
    if ($output -match '不合法的登录') {
        Finish 10 '交易密码不对或环境不匹配；先看柜台剩余次数，别连续重试'
    }
    if ($output -match '用户不活跃') {
        Finish 11 'InvestorID 不对/未激活；确认用的是 6 位投资者代码而非手机号'
    }
    if ($output -match '结算结果未确认') {
        Finish 12 '结算单未确认；检查 ReqSettlementInfoConfirm 是否成功'
    }
    if ($code -eq 5 -or $output -match '\[guard\]|运行守卫触发') {
        Finish 14 '运行期守卫触发降级，不能算探测通过'
    }
    if ($output -match '超时|timeout|Timeout|无法连接|Network|网络') {
        Finish 13 '登录超时/连接失败；检查前置地址与服务窗口'
    }
    Finish 15 "未识别结果 exit=$code，请查看 $logPath"
}
catch {
    Write-Log "ABORT: $($_.Exception.Message)"
    Finish 15 "脚本自身异常: $($_.Exception.Message)"
}
