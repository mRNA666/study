<#
.SYNOPSIS
    Runs the M2 v4.0 daily-loop smoke test with a UE 5.9 Dedicated Server and four headless clients.

.DESCRIPTION
    Server: -server -nullrhi -M2DailySmoke on /Game/Maps/Camp with studyMultiplayerGameMode.
    Verifies server-authoritative roulette, mandatory daily bet gating, 20:00 late-return fee /
    auto-stashed gold, market reset at 08:00, day-2 carry-over, and day-12 lock (no day 13).
    All helper windows are hidden. This test exercises the M2 GameMode/PlayerState path only;
    the legacy single-player AI rivals must not tick or write any [Rival] log in this session.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-daily-smoke.ps1

.EXAMPLE
    # Also tick UMG: run only client 1 in a hidden window on the secondary monitor.
    powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-daily-smoke.ps1 -WindowedFirstClient
#>
param(
    [string]$EditorCmd = 'D:\UE5\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe',
    [string]$ProjectPath = '',
    [int]$Port = 7792,
    # Optional UI path check: start client 1 in a hidden window on the secondary monitor so UMG ticks (legacy Camp HUD).
    [switch]$WindowedFirstClient
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($ProjectPath)) {
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    $ProjectPath = (Resolve-Path (Join-Path $scriptDir '..\study.uproject')).Path
}
if (-not (Test-Path -LiteralPath $EditorCmd)) { throw "UnrealEditor-Cmd.exe not found: $EditorCmd" }
if (-not (Test-Path -LiteralPath $ProjectPath)) { throw "study.uproject not found: $ProjectPath" }

$projectRoot = Split-Path -Parent $ProjectPath
$workDir = Join-Path $projectRoot 'Saved\M2DailySmoke'
New-Item -ItemType Directory -Force -Path $workDir | Out-Null
$serverLog = Join-Path $workDir 'server.log'

function Wait-LogPattern {
    param([string]$Path, [string]$Pattern, [int]$TimeoutSec = 60)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 500
        if (Test-Path -LiteralPath $Path) {
            $text = Get-Content -LiteralPath $Path -Raw -ErrorAction SilentlyContinue
            if ($text -and $text -match $Pattern) { return $true }
        }
    }
    return $false
}
function Count-LogPattern {
    param([string]$Path, [string]$Pattern)
    if (-not (Test-Path -LiteralPath $Path)) { return 0 }
    return @(Select-String -LiteralPath $Path -Pattern $Pattern -ErrorAction SilentlyContinue).Count
}

$owned = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()
$ok = $false
try {
    Get-ChildItem -LiteralPath $workDir -Filter '*.log' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
    $serverArgs = @(
        $ProjectPath, '/Game/Maps/Camp?game=/Script/study.studyMultiplayerGameMode', '-server', '-nullrhi', '-unattended', '-nosplash', '-nop4',
        "-port=$Port", '-M2DailySmoke', "-abslog=$serverLog", '-log'
    )
    $server = Start-Process -FilePath $EditorCmd -PassThru -WindowStyle Hidden -ArgumentList $serverArgs
    $owned.Add($server)
    if (-not (Wait-LogPattern -Path $serverLog -Pattern '\[M2\] InitGameState' -TimeoutSec 120)) { throw 'Server did not reach InitGameState within 120s.' }
    Write-Output "Server ready (PID $($server.Id))."
    Start-Sleep -Seconds 2

    for ($i = 1; $i -le 4; $i++) {
        $clientLog = Join-Path $workDir "client$i.log"
        $clientArgs = @(
            $ProjectPath, "127.0.0.1:$Port", '-game', '-nullrhi', '-unattended', '-nosplash', '-nop4',
            "-abslog=$clientLog", '-log'
        )
        if ($WindowedFirstClient -and $i -eq 1) {
            # -WindowStyle Hidden keeps it off the main desktop; explicit geometry also targets the secondary monitor.
            $clientArgs = @(
                $ProjectPath, "127.0.0.1:$Port", '-game', '-unattended', '-nosplash', '-nop4',
                '-windowed', '-ResX=1280', '-ResY=720', '-WinX=2240', '-WinY=150',
                "-abslog=$clientLog", '-log'
            )
        }
        $client = Start-Process -FilePath $EditorCmd -PassThru -WindowStyle Hidden -ArgumentList $clientArgs
        $owned.Add($client)
        $deadline = (Get-Date).AddSeconds(120)
        $loggedIn = $false
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 500
            if ((Count-LogPattern -Path $serverLog -Pattern '\[NetTest\] PostLogin') -ge $i) { $loggedIn = $true; break }
            if ($client.HasExited -or $server.HasExited) { break }
        }
        if (-not $loggedIn) { throw "Client $i did not reach PostLogin within 120s." }
        Write-Output "Client $i logged in."
    }

    if (-not (Wait-LogPattern -Path $serverLog -Pattern '\[M2DailySmoke\] (PASS|FAIL)' -TimeoutSec 180)) {
        throw 'Server did not reach M2DailySmoke PASS/FAIL within 180s.'
    }
    Start-Sleep -Seconds 4
    $ok = (Count-LogPattern -Path $serverLog -Pattern '\[M2DailySmoke\] PASS') -gt 0
    if ($ok -and (Count-LogPattern -Path $serverLog -Pattern '\[Rival\]') -gt 0) {
        Write-Output 'M2 daily smoke saw legacy single-player [Rival] logs on the server; AI isolation failed.'
        $ok = $false
    }
    if ($ok -and (Count-LogPattern -Path $serverLog -Pattern '\[M2DailySmoke\] Day2AssertionFailed') -gt 0) {
        $ok = $false
    }
}
finally {
    foreach ($p in $owned) {
        if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
    Start-Sleep -Seconds 2
}

if (-not $ok) {
    if (Test-Path -LiteralPath $serverLog) {
        Write-Output '--- server tail ---'
        Get-Content -LiteralPath $serverLog -Tail 55
    }
    for ($j = 1; $j -le 4; $j++) {
        $clientLog = Join-Path $workDir "client$j.log"
        if (Test-Path -LiteralPath $clientLog) {
            Write-Output "--- client $j tail ---"
            Get-Content -LiteralPath $clientLog -Tail 15
        }
    }
    Write-Output 'M2 daily smoke FAILED.'
    exit 1
}

Write-Output "M2 daily smoke PASS. Logs: $workDir"
