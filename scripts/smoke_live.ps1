param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [int]$DurationSec = 4,
    [string]$RecordOut = ''
)

$ErrorActionPreference = 'Stop'
$exePath = (Resolve-Path $Exe).Path
$exeDir = Split-Path -Parent $exePath
if (-not $RecordOut) {
    $RecordOut = Join-Path $env:TEMP 'qft-live-smoke-record.parquet'
}

# Qt DLL next to the exe also moves the plugin prefix: missing tls plugins make
# QSslSocket fail with "No functional TLS backend was found" on wss.
$tlsDir = Join-Path $exeDir 'tls'
if (-not (Get-ChildItem $tlsDir -Filter '*.dll' -ErrorAction SilentlyContinue)) {
    throw "TLS plugins were not deployed to $tlsDir"
}

# Prove the deployed exe runs standalone, not via a developer PATH.
$env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and ($_ -notmatch 'Qt') }) -join ';'

$portFile = Join-Path $env:TEMP "qft-live-smoke-port-$PID.txt"
Remove-Item $portFile -ErrorAction SilentlyContinue

$job = Start-Job -ScriptBlock {
    param($portFile, $duration)
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    [System.IO.File]::WriteAllText($portFile, [string]$listener.LocalEndpoint.Port)
    $client = $listener.AcceptTcpClient()
    $stream = $client.GetStream()
    $buffer = [byte[]]::new(1)
    $request = New-Object System.Text.StringBuilder
    while ($true) {
        $read = $stream.Read($buffer, 0, 1)
        if ($read -eq 0) { break }
        [void]$request.Append([char]$buffer[0])
        if ($request.ToString().EndsWith("`r`n`r`n")) { break }
    }
    $key = [regex]::Match($request.ToString(), 'Sec-WebSocket-Key:\s*(\S+)').Groups[1].Value
    $guid = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11'
    $sha1 = [System.Security.Cryptography.SHA1]::Create()
    $accept = [Convert]::ToBase64String($sha1.ComputeHash([Text.Encoding]::ASCII.GetBytes($key + $guid)))
    $response = "HTTP/1.1 101 Switching Protocols`r`nUpgrade: websocket`r`nConnection: Upgrade`r`nSec-WebSocket-Accept: $accept`r`n`r`n"
    $bytes = [Text.Encoding]::ASCII.GetBytes($response)
    $stream.Write($bytes, 0, $bytes.Length)
    $stream.Flush()
    $payload = [Text.Encoding]::ASCII.GetBytes('{"s":"BTCUSDT","b":"50473.5","B":"1","a":"50473.6","A":"1","E":1735689600123}')
    $frame = [byte[]]::new(2 + $payload.Length)
    $frame[0] = 0x81
    $frame[1] = [byte]$payload.Length
    [Array]::Copy($payload, 0, $frame, 2, $payload.Length)
    $stream.Write($frame, 0, $frame.Length)
    $stream.Flush()
    Start-Sleep -Seconds $duration
    $stream.Close()
    $client.Close()
    $listener.Stop()
} -ArgumentList $portFile, ($DurationSec + 3)

try {
    for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); ++$i) { Start-Sleep -Milliseconds 50 }
    if (-not (Test-Path $portFile)) { throw 'local fake WS server did not start' }
    $port = (Get-Content $portFile).Trim()
    Remove-Item $RecordOut -ErrorAction SilentlyContinue
    $parts = ($RecordOut -replace '\.parquet$', '_parts')
    Remove-Item $parts -Recurse -Force -ErrorAction SilentlyContinue
    $output = & $exePath --ws-base "ws://127.0.0.1:$port" --streams bookTicker `
        --duration $DurationSec --record $RecordOut 2>&1
    $text = $output | Out-String
    Write-Host $text
    if ($LASTEXITCODE -ne 0) { throw "qft-live exit code $LASTEXITCODE" }
    if ($text -notmatch 'state=subscribed') { throw 'never reached subscribed' }
    $match = [regex]::Match($text, 'msgs=(\d+)')
    if (-not $match.Success -or [int]$match.Groups[1].Value -le 0) { throw 'msgs must be greater than 0' }
    if ($text -notmatch 'decode_errors=0') { throw 'decode errors detected' }
    # Graceful shutdown must produce ONE merged parquet, not a parts directory.
    if (-not (Test-Path $RecordOut)) { throw 'graceful shutdown did not produce merged parquet' }
    if (Test-Path $parts) { throw "parts directory not cleaned up: $parts" }

    # Directory presence is not proof the backend loads. A refused wss connection
    # is fine; a missing TLS backend prints "No functional TLS backend was found".
    $wss = & $exePath --ws-base wss://127.0.0.1:9/ws --streams bookTicker --duration 2 2>&1
    $wssText = $wss | Out-String
    Write-Host $wssText
    if ($wssText -match 'No functional TLS backend') {
        throw 'TLS backend failed to load in deployed exe'
    }
    Write-Host 'deployed qft-live smoke passed: TLS backend loads, standalone exe received ticks.'
} finally {
    Stop-Job $job -ErrorAction SilentlyContinue
    Remove-Job $job -ErrorAction SilentlyContinue
    Remove-Item $portFile -ErrorAction SilentlyContinue
}
