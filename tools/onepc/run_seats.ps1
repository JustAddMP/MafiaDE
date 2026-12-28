# Only for an active one-PC Free Ride started by run_start. Requires exclusive keyboard focus.
# Both players begin on foot. run_stop remains responsible for closing and restoring the session.
param([ValidateRange(1,100)][int]$Cycles=20, [ValidateRange(5,600)][int]$HoldSeconds=125,
      [ValidateRange(0,10)][int]$Rejoins=3)
$ErrorActionPreference = "Stop"
. "$PSScriptRoot\common.ps1"
if (@(Games).Count -ne 2 -or !(Test-Path "$Work\save-hashes.txt") -or (Test-Path "$Work\keeper.stop")) {
    throw "Start a backed-up one-PC session first."
}
function Read-Rider([int]$Index) {
    (Lua $Index "$PSScriptRoot\seat_probe.lua") -join " "
}
function Wait-Rider([int]$Index, [string]$Pattern) {
    for ($n=0; $n -lt 25; $n++) {
        $status = Read-Rider $Index
        if ($status -match $Pattern) { return $status }
        Start-Sleep 1
    }
    throw "Game $Index did not reach $Pattern. Last observation was $status"
}
function Leave-Ride([int]$Index) {
    if ((Read-Rider $Index) -notmatch 'we: car \S+ seat [0-3]') { throw "Expected a seated player in game $Index" }
    $sent = Keys $Index @("E") 300
    if ($sent -notlike "sent *") { throw $sent }
    Wait-Rider $Index 'we: on foot' | Out-Null
    Start-Sleep 3
}
function Check-Replica([int]$Index,[int]$Seat) {
    $local = Wait-Rider $Index "we: car (\S+) seat $Seat\b"
    $key = [regex]::Match($local,"we: car (\S+) seat $Seat\b").Groups[1].Value
    $remote = Wait-Rider (1-$Index) ("puppet \d+: veh " + [regex]::Escape($key) + " seat $Seat seated true perch false hidden (false|nil)")
    Say "seat check $Index $key $Seat $remote"
}
foreach ($i in 0,1) {
    Wait-Rider $i 'we: on foot' | Out-Null
    Lua $i -code "MafiaCoop.tcarModel='culver_airmaster'; MafiaCoop.rideSeat=1; return 'ready'" | Out-Null
}
foreach ($driver in 0,1) {
    $rider = 1-$driver
    Lua $driver "$PSScriptRoot\car_spawn.lua" | Out-Null
    Check-Replica $driver 0
    for ($k=1; $k -le $Cycles; $k++) {
        Say "front passenger $rider cycle $k"
        Lua $rider "$PSScriptRoot\ridealong.lua" | Out-Null
        Check-Replica $rider 1
        if ($k -eq 1) { Start-Sleep $HoldSeconds } else { Start-Sleep 6 }
        Check-Replica $rider 1
        Leave-Ride $rider
    }
    Leave-Ride $driver
    for ($k=1; $k -le $Cycles; $k++) {
        Say "bike rider $driver cycle $k"
        if ($k -eq 1) { Lua $driver "$PSScriptRoot\bike_spawn.lua" | Out-Null }
        else {
            # Scripted GetOnVehicle can return successfully without remounting a parked bike.
            $sent = Keys $driver @("E") 300
            if ($sent -notlike "sent *") { throw $sent }
        }
        Check-Replica $driver 0
        $mounted = Lua $driver -code "local m=MafiaCoop; return (m.my and m.my.c and m.my.c.ent == m.tbike.ent) and 'same bike' or 'wrong vehicle'"
        if ($mounted -notmatch 'same bike') { throw "Bike identity check failed: $mounted" }
        if ($k -eq 1) { Start-Sleep $HoldSeconds } else { Start-Sleep 6 }
        Check-Replica $driver 0
        Leave-Ride $driver
    }
}
if ($Rejoins -gt 0) {
    Lua 0 "$PSScriptRoot\car_spawn.lua" | Out-Null
    Check-Replica 0 0
    for ($k=1; $k -le $Rejoins; $k++) {
        Say "host stays at the wheel during guest rejoin $k"
        & powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\run_more.ps1" -Steps rejoin -StationaryHost
        if ($LASTEXITCODE) { throw "Rejoin $k failed" }
        Check-Replica 0 0
        Say "verified seated rejoin $k"
    }
    Leave-Ride 0
}
Say "seat cycles complete"
