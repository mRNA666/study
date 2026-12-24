<#
Runs the actual menu-driven LAN room flow in isolated local UE game processes.
All logs stay in the project; only processes started by this script are stopped.
#>
param(
    [string]$EditorCmd = 'D:\UE5\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe',
    [int]$Port = 7921,
    [string]$RoomCode = 'M2TEST',
    [switch]$JoinOneOnly,
    [switch]$SkipCodeRejectionCases,
    [switch]$RandomCode
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$project = Join-Path $root 'study.uproject'
if (!(Test-Path -LiteralPath $project) -or !(Test-Path -LiteralPath $EditorCmd)) {throw 'Project or engine executable missing.'}
if ($RoomCode -cnotmatch '^[A-Z0-9]{6}$') {throw 'RoomCode must contain exactly six uppercase ASCII alphanumerics.'}
$directory=Join-Path $root ('Saved\M2RoomCodeSmoke\'+(Get-Date -Format yyyyMMdd_HHmmss))
[void](New-Item -ItemType Directory -Path $directory -Force)
$owned=[Collections.Generic.List[Diagnostics.Process]]::new()
$hostLog=Join-Path $directory 'host.log'
function Launch-Client([string]$name,[string[]]$extra,[string]$entry="/Game/Maps/Camp"){
    $log=Join-Path $directory "$name.log"
    $opts=@($project,$entry,'-game','-nullrhi','-unattended','-nosplash','-nosound','-nop4','-log',"-abslog=$log")+$extra
    $p=Start-Process -FilePath $EditorCmd -ArgumentList $opts -WorkingDirectory $root -PassThru -WindowStyle Hidden
    $owned.Add($p)
    Write-Host "Launched $name as PID $($p.Id)"
    return [pscustomobject]@{Process=$p;Log=$log;Name=$name}
}
function Count-Pattern([string]$log,[string]$pattern){
    if (!(Test-Path -LiteralPath $log)) {return 0}
    return @(Select-String -LiteralPath $log -Pattern $pattern -ErrorAction SilentlyContinue).Count
}
function Await-Pattern($item,[string]$pattern,[int]$seconds=150){
    $deadline=(Get-Date).AddSeconds($seconds)
    while((Get-Date)-lt $deadline){
        if((Count-Pattern $item.Log $pattern)-gt 0){return}
        if($item.Process.HasExited){break}
        Start-Sleep -Milliseconds 500
    }
    throw "$($item.Name) did not produce pattern $pattern (see $($item.Log))"
}
function Stop-Owned($item){
    if($item -and $item.Process -and !$item.Process.HasExited){
        $item.Process.Kill()
        $null=$item.Process.WaitForExit(10000)
    }
}
try {
    $hostOptions=@("-port=$Port",'-M2MenuHostSmoke','-M2LobbySmoke')
    if(!$RandomCode){$hostOptions+= "-M2TestRoomCode=$RoomCode"}
    $hostRoom=Launch-Client 'host' $hostOptions
    Await-Pattern $hostRoom "\[RoomCode\] CreateComplete success=1"
    if($RandomCode){
        Await-Pattern $hostRoom '\[RoomCode\] HostTravel code=[A-Z0-9]{6}'
        $line=Select-String -Path $hostRoom.Log -Pattern '\[RoomCode\] HostTravel code=([A-Z0-9]{6})' | Select-Object -Last 1
        $RoomCode=$line.Matches[0].Groups[1].Value
        Write-Output "PASS production-generated room code '$RoomCode' is exactly six uppercase alphanumerics."
    }
    Await-Pattern $hostRoom "\[NetTest\] PostLogin"
    Await-Pattern $hostRoom "\[M2\] BeginPlay|\[M2\] InitGameState"
    Write-Output "PASS host menu produced room code $RoomCode and real listen-server login."
    if(!$JoinOneOnly -and !$SkipCodeRejectionCases){
        $bad=Launch-Client 'invalid-code' @('-M2MenuJoinInvalidSmoke','-M2JoinCode=ab12')
        Await-Pattern $bad '\[RoomCode\] InvalidCode length=4'
        if((Count-Pattern $bad.Log '\[RoomCode\] JoinTravel') -ne 0){throw 'Invalid code traveled.'}
        Write-Output 'PASS invalid four-character code rejected by real menu.'
        Stop-Owned $bad
        $missingCode=if($RoomCode -eq 'ZZZZZZ'){'AAAAAA'}else{'ZZZZZZ'}
        $missing=Launch-Client 'missing-code' @('-M2MenuJoinFailSmoke',"-M2JoinCode=$missingCode")
        Await-Pattern $missing "\[RoomCode\] JoinNotFoundOrFailed code=$missingCode"
        if((Count-Pattern $missing.Log '\[RoomCode\] JoinTravel') -ne 0){throw 'Unknown room traveled.'}
        Write-Output 'PASS nonexistent room code stays on join page.'
        Stop-Owned $missing
    }
    if(!$JoinOneOnly){
        $wrong = if($RoomCode -eq 'BAD123'){'BAD124'}else{'BAD123'}
        $wrongClient=Launch-Client 'server-code-mismatch' @() "127.0.0.1:${Port}?RoomCode=$wrong"
        Await-Pattern $hostRoom '\[RoomCode\] PreLogin rejected wrong code' 150
        if((Count-Pattern $hostRoom.Log '\[NetTest\] PostLogin')-ne 1){throw 'Server accepted wrong room code.'}
        Write-Output 'PASS server itself rejected a deliberately incorrect room code.'
        Stop-Owned $wrongClient
    }
    $count=if($JoinOneOnly){1}else{3}
    for($i=1;$i-le$count;$i++){
        $client=Launch-Client "client-$i" @('-M2MenuJoinSmoke',"-M2JoinCode=$RoomCode")
        Await-Pattern $client "\[RoomCode\] JoinTravel code=$RoomCode address=.+:$Port"
        $deadline=(Get-Date).AddSeconds(150)
        while((Get-Date)-lt $deadline -and (Count-Pattern $hostRoom.Log '\[NetTest\] PostLogin')-lt($i+1)){
            if($client.Process.HasExited -or $hostRoom.Process.HasExited){break}
            Start-Sleep -Milliseconds 500
        }
        if((Count-Pattern $hostRoom.Log '\[NetTest\] PostLogin')-lt($i+1)){throw "Client $i failed actual server login."}
        Write-Output "PASS client $i discovered code $RoomCode and logged into listen server (player count $($i+1))."
    }
    if(!$JoinOneOnly){
        Await-Pattern $hostRoom '\[M2LobbySmoke\] (PASS|FAIL)' 180
        if((Count-Pattern $hostRoom.Log '\[M2LobbySmoke\] FAIL')-gt 0){throw 'Existing four-player lobby regression failed.'}
        Write-Output 'PASS original four-player waiting/ready/start gameplay regression.'
        $full=Launch-Client 'fifth-client' @('-M2MenuJoinSmoke',"-M2JoinCode=$RoomCode")
        Await-Pattern $full '\[RoomCode\] JoinNotFoundOrFailed|JoinFailure|Connection failed|TravelFailure|NetworkFailure' 120
        if((Count-Pattern $hostRoom.Log '\[NetTest\] PostLogin')-ne 4){throw 'Full room permitted fifth client.'}
        Write-Output 'PASS fifth client did not enter four-player room.'
        Stop-Owned $full
    }
    Write-Output "ROOM CODE SMOKE PASS. Project log directory: $directory"
}
finally {
    foreach($p in $owned){
        if($p -and !$p.HasExited){$p.Kill();$null=$p.WaitForExit(10000)}
    }
}
