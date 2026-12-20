# One-PC test, step 4: the run's recorded host and guest traces through sync_compare --check, plus the log lines that
# must not be there. Output: $Work\compare.txt.
param([ValidateSet("default","stress")][string]$ProfileName = "default",
      [ValidateSet("foot","drive","release")][string]$Require = "foot")
. "$PSScriptRoot\common.ps1"
$resultCode = 0
. "$PSScriptRoot\run_evidence.ps1"
try {
  $run = Get-Content "$Work\run.log" -Raw -ErrorAction Stop
  $files = @(Get-ChildItem "$Out\logs\trace" -Filter '*.trace' -File -ErrorAction Stop)
  $session = Get-RunTraces $run $files
  $host_ = $session.HostTrace
  $guests = $session.GuestTraces
} catch {
  Write-Output "INCOMPLETE - $_"
  exit 2
}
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
  $gaps = @(Get-ReleaseGaps $run $guests.Count)
  if ($gaps.Count) {
    Write-Output "INCOMPLETE - $($gaps -join ', ')"
    exit 2
  }
}
exit $resultCode
