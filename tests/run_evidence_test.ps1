# No desktop access. Use the same evidence parser as the one-PC runner.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../tools/onepc/run_evidence.ps1')
$log = @"
23:59:00 trace window start 20261220-235900
00:10:00 verified seated rejoin 1
00:20:00 verified seated rejoin 2
00:30:00 verified seated rejoin 3
00:31:00 seat cycles complete
00:32:00 unmuted sessions: 2
00:32:01 unmuted sessions: 0
00:32:03 profile and save files changed by the run: 0 (must be 0)
00:32:05 saves: 0 file(s) differ from the backup
00:32:06 trace window end 20261221-003206
"@
$files = @('guest-20261221-003000','host-20261220-235905','guest-20261220-235915',
           'guest-20261221-001000','guest-20261221-002000','guest-20261220-210000',
           'host-20261221-030000','guest-20261221-030100') |
         ForEach-Object { [pscustomobject]@{ Name = "mafiacoop-$_.trace"; Header = "1.0 H trace=1 role=$(($_ -split '-')[0])" } }
$files += [pscustomobject]@{ Name = 'mafiacoop-guest-20261221-000101.trace'; Header = '1.1 H trace=1 role=host local=0' }
$run = Get-RunTraces $log $files
if ($run.GuestTraces.Count -ne 4 -or $run.GuestTraces[0].Name -ne 'mafiacoop-guest-20261220-235915.trace') {
    throw 'Incorrect guest selection'
}
if (@(Get-ReleaseGaps $log 4).Count) { throw 'Complete run was rejected' }
foreach ($bad in @($log.Replace('rejoin 2','rejoin 1'), $log.Replace('seat cycles complete',''),
                   $log.Replace('saves: 0','saves: 1'),$log.Replace('by the run: 0','by the run: 2'),
                   ($log + "`n00:32:08 unmuted sessions: 3"))) {
    if (!@(Get-ReleaseGaps $bad 4).Count) { throw 'Incomplete release was accepted' }
}
if (!@(Get-ReleaseGaps $log 5).Count) { throw 'Extra guest trace was accepted' }
foreach ($bad in @($log.Replace('window end','missing'), $log.Replace('235900','235906'), ($log + $log))) {
    $rejected = $false
    try { Get-RunTraces $bad $files | Out-Null } catch { $rejected = $true }
    if (!$rejected) { throw 'Invalid trace window was accepted' }
}
Write-Output 'PASS one-PC evidence checks'
