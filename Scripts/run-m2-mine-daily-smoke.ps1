<#
.SYNOPSIS
    Verifies M2 daily shared mines: lazy first-entry generation, same-day sharing, and next-day reset.

.DESCRIPTION
    Server: -server -nullrhi -M2MineDailySmoke on /Game/Maps/Camp with studyMultiplayerGameMode.
    Four hidden clients connect and stay in Camp. The server asserts no mine generator / volumes exist yet.
    slot0 and slot1 then request mining via the real client RPC path; both must enter the same mine.
    A hole and a drop are produced, all four players ready up to advance to day 2, and the test asserts the
    old mine, holes and drops are gone. slot2 then requests mining on day 2 and gets a fresh 223-block baked-template mine.
#>
param(
    [string]$EditorCmd = 'D:\UE5\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe',
    [string]$ProjectPath = '',
    [int]$Port = 7896
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($ProjectPath)) {
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    $ProjectPath = (Resolve-Path (Join-Path $scriptDir '..\study.uproject')).Path
}
if (-not (Test-Path -LiteralPath $EditorCmd)) { throw "UnrealEditor-Cmd.exe not found: $EditorCmd" }
if (-not (Test-Path -LiteralPath $ProjectPath)) { throw "study.uproject not found: $ProjectPath" }

$projectRoot = Split-Path -Parent $ProjectPath
$workDir = Join-Path $projectRoot 'Saved\M2MineDailySmoke'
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
        "-port=$Port", '-M2MineDailySmoke', "-abslog=$serverLog", '-log'
    )
    # All windows are hidden; do not pop consoles onto either monitor.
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

    if (-not (Wait-LogPattern -Path $serverLog -Pattern '\[M2MineSmoke\] (PASS|FAIL)' -TimeoutSec 180)) {
        throw 'Server did not reach M2MineSmoke PASS/FAIL within 180s.'
    }
    Start-Sleep -Seconds 2
    $ok = (Count-LogPattern -Path $serverLog -Pattern '\[M2MineSmoke\] PASS') -gt 0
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
        Get-Content -LiteralPath $serverLog -Tail 45
    }
    Write-Output 'M2 daily shared mine smoke FAILED.'
    exit 1
}
Write-Output "M2 daily shared mine smoke PASS. Logs: $workDir"
