<#
.SYNOPSIS
    Verifies the M2 waiting room: clock frozen until four players ready, then Day 1 08:00 starts.
#>
param(
    [string]$EditorCmd = 'D:\UE5\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe',
    [string]$ProjectPath = '',
    # Reuses the daily-smoke local port; do not run both scripts at the same time.
    [int]$Port = 7894
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($ProjectPath)) {
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    $ProjectPath = (Resolve-Path (Join-Path $scriptDir '..\study.uproject')).Path
}
if (-not (Test-Path -LiteralPath $EditorCmd)) { throw "UnrealEditor-Cmd.exe not found: $EditorCmd" }
if (-not (Test-Path -LiteralPath $ProjectPath)) { throw "study.uproject not found: $ProjectPath" }

$projectRoot = Split-Path -Parent $ProjectPath
$workDir = Join-Path $projectRoot 'Saved\M2LobbySmoke'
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
        "-port=$Port", '-M2LobbySmoke', "-abslog=$serverLog", '-log'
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

    if (-not (Wait-LogPattern -Path $serverLog -Pattern '\[M2LobbySmoke\] (PASS|FAIL)' -TimeoutSec 120)) {
        throw 'Server did not reach M2LobbySmoke PASS/FAIL within 120s.'
    }
    Start-Sleep -Seconds 1
    $ok = (Count-LogPattern -Path $serverLog -Pattern '\[M2LobbySmoke\] PASS') -gt 0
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
    Write-Output 'M2 lobby smoke FAILED.'
    exit 1
}
Write-Output "M2 lobby smoke PASS. Logs: $workDir"
