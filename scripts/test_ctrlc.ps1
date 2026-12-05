param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$Out,
    [int]$WaitMs = 3000
)

# Keep this script pure ASCII: Windows PowerShell 5.1 parses BOM-less UTF-8 as GBK.
$ErrorActionPreference = 'Stop'
$exePath = (Resolve-Path $Exe).Path

# Start-Process in PS 5.1 throws on case-duplicated env keys (HTTPS_PROXY/https_proxy).
foreach ($name in @('https_proxy', 'HTTPS_PROXY', 'http_proxy', 'HTTP_PROXY')) {
    [Environment]::SetEnvironmentVariable($name, $null, 'Process')
}

Remove-Item $Out -ErrorAction SilentlyContinue
Remove-Item "$Out.stdout.log" -ErrorAction SilentlyContinue
Remove-Item "$Out.stderr.log" -ErrorAction SilentlyContinue
$parts = ($Out -replace '\.parquet$', '_parts')
Remove-Item $parts -Recurse -Force -ErrorAction SilentlyContinue

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class CtrlEvent {
    [DllImport("kernel32.dll")]
    public static extern bool GenerateConsoleCtrlEvent(uint eventType, uint groupId);
    [DllImport("kernel32.dll")]
    public static extern bool FreeConsole();
    [DllImport("kernel32.dll")]
    public static extern bool AttachConsole(uint pid);
}
'@

$proc = Start-Process -FilePath $exePath `
    -ArgumentList @('--symbol', 'BTCUSDT', '--streams', 'bookTicker', '--record', $Out) `
    -PassThru -RedirectStandardOutput "$Out.stdout.log" -RedirectStandardError "$Out.stderr.log" `
    -WindowStyle Hidden
Start-Sleep -Milliseconds $WaitMs

# Attach to the child console so the signal reaches it; our handler treats
# CTRL_BREAK_EVENT(1) the same as Ctrl+C.
[void][CtrlEvent]::FreeConsole()
if (-not [CtrlEvent]::AttachConsole([uint32]$proc.Id)) {
    $proc.Kill()
    throw 'AttachConsole failed'
}
if (-not [CtrlEvent]::GenerateConsoleCtrlEvent(1, [uint32]$proc.Id)) {
    [void][CtrlEvent]::FreeConsole()
    $proc.Kill()
    throw 'GenerateConsoleCtrlEvent failed'
}
[void][CtrlEvent]::FreeConsole()
if (-not $proc.WaitForExit(15000)) {
    $proc.Kill()
    throw 'qft-live did not exit after Ctrl+C'
}
# PS 5.1 caches ExitCode as null unless the process object is refreshed.
$proc.Refresh()
$code = $proc.ExitCode
if ($null -eq $code) { throw 'qft-live exit code is unavailable' }
Write-Host "exit_code=$code"
Get-Content "$Out.stdout.log" -Tail 3
Get-Content "$Out.stderr.log" -Tail 3
if ($code -ne 0) { throw "qft-live exited with code $code (expected 0)" }
if (-not (Test-Path $Out)) { throw 'single merged parquet was not produced' }
if (Test-Path $parts) { throw "parts directory still exists: $parts" }
Write-Host 'Ctrl+C graceful shutdown passed: single merged parquet produced.'
