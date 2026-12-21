<#
.SYNOPSIS
    Runs the M2 Camp-merchant interaction smoke test (dialog -> client callback -> Server RPC -> server state).

.DESCRIPTION
    Server: -server -nullrhi -M2MerchantSmoke on the original /Game/Maps/Camp map with studyMultiplayerGameMode.
    Exercises the real Camp NPC actors through the M2 dialog layer: mine manager, bed ready toggle, roulette,
    black-market gold sale, loan borrow/repay, legitimate buyer on day 2, and appraiser entry.
    All helper windows are hidden. The legacy single-player AI rivals must not tick in this session.
#>
param(
    [string]$EditorCmd = 'D:\UE5\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe',
    [string]$ProjectPath = '',
    [int]$Port = 7794
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($ProjectPath)) {
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    $ProjectPath = (Resolve-Path (Join-Path $scriptDir '..\study.uproject')).Path
}
if (-not (Test-Path -LiteralPath $EditorCmd)) { throw "UnrealEditor-Cmd.exe not found: $EditorCmd" }
if (-not (Test-Path -LiteralPath $ProjectPath)) { throw "study.uproject not found: $ProjectPath" }

$projectRoot = Split-Path -Parent $ProjectPath
$workDir = Join-Path $projectRoot 'Saved\M2MerchantSmoke'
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
        "-port=$Port", '-M2MerchantSmoke', "-abslog=$serverLog", '-log'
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
        $deadline = (Get-Date).AddSeconds(130)
        $loggedIn = $false
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 500
            if ((Count-LogPattern -Path $serverLog -Pattern '\[NetTest\] PostLogin') -ge $i) { $loggedIn = $true; break }
            if ($client.HasExited -or $server.HasExited) { break }
        }
        if (-not $loggedIn) { throw "Client $i did not reach PostLogin within 130s." }
        Write-Output "Client $i logged in."
    }

    if (-not (Wait-LogPattern -Path $serverLog -Pattern '\[M2MerchantSmoke\] (PASS|FAIL)' -TimeoutSec 180)) {
        throw 'Server did not reach M2MerchantSmoke PASS/FAIL within 180s.'
    }
    Start-Sleep -Seconds 4
    $ok = (Count-LogPattern -Path $serverLog -Pattern '\[M2MerchantSmoke\] PASS') -gt 0
    if ($ok -and (Count-LogPattern -Path $serverLog -Pattern '\[Rival\]') -gt 0) {
        Write-Output 'M2 merchant smoke saw legacy [Rival] logs on the server; AI isolation failed.'
        $ok = $false
    }
    if ($ok) {
        for ($i = 1; $i -le 4; $i++) {
            $clientLog = Join-Path $workDir "client$i.log"
            if ((Count-LogPattern -Path $clientLog -Pattern 'MERCHANT_NOT_FOUND') -gt 0) { $ok = $false }
        }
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
        Get-Content -LiteralPath $serverLog -Tail 60
    }
    for ($j = 1; $j -le 4; $j++) {
        $clientLog = Join-Path $workDir "client$j.log"
        if (Test-Path -LiteralPath $clientLog) {
            Write-Output "--- client $j tail ---"
            Get-Content -LiteralPath $clientLog -Tail 18
        }
    }
    Write-Output 'M2 merchant smoke FAILED.'
    exit 1
}

Write-Output "M2 merchant smoke PASS. Logs: $workDir"
