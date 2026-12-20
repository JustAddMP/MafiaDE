# One-PC test, step 4: the run's newest host and guest traces through sync_compare --check, plus the log lines that
# must not be there. Output: $Work\compare.txt.
param([ValidateSet("default","stress")][string]$ProfileName = "default",
      [ValidateSet("foot","drive","release")][string]$Require = "foot")
. "$PSScriptRoot\common.ps1"
$resultCode = 0
$host_ = Get-ChildItem "$Out\logs\trace\mafiacoop-host-*.trace" | Sort-Object LastWriteTime | Select-Object -Last 1
# every guest trace of the host's session: a guest who left and joined again (run_more.ps1 rejoin) wrote a second
# one; each is compared with the host's (one report after the other, each with its own target list)
$guests = @(Get-ChildItem "$Out\logs\trace\mafiacoop-guest-*.trace" | Where-Object { $_.LastWriteTime -ge $host_.CreationTime } | Sort-Object CreationTime)
if (-not $host_ -or -not $guests) { Write-Error "INCOMPLETE - missing matching session traces"; exit 2 }
Remove-Item "$Work\compare.txt" -ErrorAction SilentlyContinue
foreach ($guest in $guests) {
  Add-Content "$Work\compare.txt" "######## $($host_.Name) vs $($guest.Name)"
  $scenario = $Require
  if ($guest.FullName -ne $guests[0].FullName) {
    if ($Require -eq "drive") { $scenario = "foot" }
    if ($Require -eq "release") { $scenario = "seated-rejoin" }
  }
  python -I "$Repo\tools\sync_compare.py" $host_.FullName $guest.FullName --check --require $scenario --profile $ProfileName | Add-Content "$Work\compare.txt"
  if ($LASTEXITCODE -ne 0) {
    if ($LASTEXITCODE -eq 2) { $resultCode = 2 }
    elseif ($resultCode -eq 0) { $resultCode = 1 }
  }
}
foreach ($tag in "host", "guest") {
  $log = "$Out\logs\mafiacoop-$tag.log"
  foreach ($p in "cars error", "did not load in", "is gone \(removed by the game", "spawner is stuck", "rides bike",
      "bike copy ready", "put at its player's spot", "sits in car", "savesys: written: (garage|my2k|profile_data|.slot)", "savesys: written: save", "kept out of the player's profile", "save write #\d+ kept out",
      "has no driver \(for 1 s", "is driven again: our crew gets back in", "keeps leaving seat", "the game streams drivers out") {
    Add-Content "$Work\compare.txt" ("{0,-6} {1,-40} {2}" -f $tag, $p, @(Select-String -Path $log -Pattern $p).Count)
  }
}
# guest_world (docs/host-authority.md WP-A): guest: "are off" >= 1 per world, "is back" 1 at the end, no fallback
# line unless the budget call failed; host: "we host: our own world stays on" once per world
foreach ($tag in "host", "guest") {
  $log = "$Out\logs\mafiacoop-$tag.log"
  foreach ($p in "guest world: our own traffic, police and pedestrians are off", "guest world: our own world is back",
      "SetMaxHumanElements failed", "guest world: we host: our own world stays on", "in the world, still shown") {
    Add-Content "$Work\compare.txt" ("{0,-6} {1,-40} {2}" -f $tag, $p, @(Select-String -Path $log -Pattern $p).Count)
  }
}
Get-Content "$Work\compare.txt" | Select-String "INCOMPLETE|FAIL|PASS|shown:|removed by the game|puppet spawns|height|^(host|guest) "
Get-Content "$Work\run.log" -ErrorAction SilentlyContinue | Select-String "host garage|changed by the run|saves: "

if ($Require -eq "release") {
  $run = Get-Content "$Work\run.log" -Raw -ErrorAction SilentlyContinue
  if ($guests.Count -lt 4 -or ([regex]::Matches([string]$run, "verified seated rejoin [0-9]+")).Count -lt 3 -or
      $run -notmatch "seat cycles complete" -or $run -notmatch "profile and save files changed by the run: 0 " -or
      $run -notmatch "saves: 0 file" -or $run -notmatch "unmuted sessions: 0") {
    Write-Output "INCOMPLETE - missing seated rejoins, cycle completion or save and audio checks"
    exit 2
  }
}
exit $resultCode
