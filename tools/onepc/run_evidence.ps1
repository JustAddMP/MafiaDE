# Pure checks shared by compare.ps1 and the offline harness tests. No game or UI access.
function Get-RunTraces([string]$RunLog, [object[]]$Files) {
    $starts = [regex]::Matches($RunLog, 'trace window start (\d{8}-\d{6})\b')
    $ends = [regex]::Matches($RunLog, 'trace window end (\d{8}-\d{6})\b')
    if ($starts.Count -ne 1 -or $ends.Count -ne 1 -or $starts[0].Index -ge $ends[0].Index) {
        throw 'missing or ambiguous trace window in run.log'
    }
    $start = $starts[0].Groups[1].Value
    $end = $ends[0].Groups[1].Value
    $hosts = @()
    $guests = @()
    foreach ($file in ($Files | Sort-Object Name)) {
        if ($file.Name -notmatch '^mafiacoop-(host|guest)-(\d{8}-\d{6})\.trace$') { continue }
        $stamp = $Matches[2]
        if ($stamp -lt $start -or $stamp -gt $end) { continue }
        $tag = $Matches[1]
        # The log tag belongs to the process. After Leave, a guest may briefly
        # run a private host before joining again. Only count actual guest sessions.
        $header = if ($file -is [IO.FileInfo]) {
            Get-Content -LiteralPath $file.FullName -TotalCount 1 -ErrorAction Stop
        } else { $file.Header }
        if ($header -notmatch '^\d+(?:\.\d+)? H .*\brole=(host|guest)\b') {
            throw "Missing session role in $($file.Name)"
        }
        $role = $Matches[1]
        if ($tag -eq 'guest' -and $role -eq 'host') { continue }
        if ($role -ne $tag) { throw "Unexpected session role in $($file.Name)" }
        if ($tag -eq 'host') {
            $hosts += $file
            $hostStamp = $stamp
        } else {
            if (!$guests.Count) { $firstGuest = $stamp }
            $guests += $file
        }
    }
    if ($hosts.Count -ne 1 -or !$guests.Count -or $firstGuest -lt $hostStamp) {
        throw 'expected one host followed by at least one guest in the recorded window'
    }
    [pscustomobject]@{ HostTrace = $hosts[0]; GuestTraces = $guests }
}

function Get-ReleaseGaps([string]$RunLog, [int]$GuestCount) {
    $ids = @([regex]::Matches($RunLog, 'verified seated rejoin (\d+)\b') |
             ForEach-Object { [int]$_.Groups[1].Value } | Sort-Object -Unique)
    if ($GuestCount -lt 4 -or $ids.Count -ne ($GuestCount - 1) -or
        ($ids -join ',') -ne ((1..($GuestCount - 1)) -join ',')) { 'missing distinct seated rejoins' }
    if ($RunLog -notmatch 'seat cycles complete') { 'missing cycle completion' }
    foreach ($item in 'profile and save files changed by the run', 'saves', 'unmuted sessions') {
        $values = [regex]::Matches($RunLog, "(?m)^\d\d:\d\d:\d\d " + [regex]::Escape($item) + ': (\d+)\b')
        if (!$values.Count -or $values[$values.Count - 1].Groups[1].Value -ne '0') { "missing or nonzero final count for $item" }
    }
}
