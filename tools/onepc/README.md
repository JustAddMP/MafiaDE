# One-PC in-game check (two instances, UDP loopback)

For every run, set a fresh work folder before starting and keep the same
PowerShell session for cleanup. Startup preserves existing backups and
verifies the new copy against the original files before launching either game.

```powershell
$env:MC_ONEPC_WORK = Join-Path $env:TEMP ("mafiacoop-" + [guid]::NewGuid())
```

On a busy test PC you can optionally give each instance a separate set of
logical CPUs. For example, on a 32-thread PC with two groups of 16, append
`-HostMask 4294901760 -GuestMask 65535` to the start command. This sets both
test processes to Normal priority for that run. Check the CPU layout first.
Omit both flags to leave scheduling alone. Record the masks with any
measurements, since contention affects frame rate and update latency.

## Two guests on an existing dedicated server

Use a matching Windows development build. This check takes keyboard focus,
backs up saves, changes the shared video configuration to windowed 1280x720
and starts the keeper and two game instances. Close any existing instances
first. Check the screen strip settings below before running it.

In one terminal, start the server from the repository root and leave it
running. For an existing server, use its actual port. Use loopback with
no account registry for this harness.

```powershell
.\out\MafiaServer.exe --port 27960
```

Wait for its JSON startup line showing the port. In a second Windows
PowerShell terminal at the repository root, use a fresh backup directory.

```powershell
$env:MC_ONEPC_WORK = Join-Path $env:TEMP ("mafia-dedicated-" + [guid]::NewGuid().ToString("N"))
powershell -NoProfile -ExecutionPolicy Bypass -File tools\onepc\run_start.ps1 -Dedicated -Port 27960
```

The script checks the loopback UDP listener and owning process, refuses
existing backups or pending test commands, and verifies the backup before
launch. Both clients join over UDP as Alpha and Bravo. Their log and input
tags remain `host` and `guest` for compatibility with the helpers. Both are
guests. Each client must show a fresh test marker, a successful handshake
and the exact JOIN GAME (FREE RIDE) row. The script checks both Free Ride
loads before sending loading-screen keys and reports success only after
both clients log entry into the world. Dedicated mode rejects `-Chapter`
and defaults to `-NetSim off`. Embedded host checks and trace comparisons
assume the first game controls the room and are unsuitable for this run.

After a launch or a partial startup failure, keep the same second terminal
and `MC_ONEPC_WORK` for cleanup. Check that only the two test instances
remain and that the verified backup is from this run. The existing stop
script closes all Mafia DE instances, force-closes any still running after
60 seconds, unmutes and restores the backup. Do not run it for a preflight
failure before the keeper starts. Stop the separate server with Ctrl+C
in its own terminal when finished.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\onepc\run_stop.ps1
```

## Embedded host and guest

The scripted run for the 2026-10-20 fixes (docs/test-2026-10-20.md): both games on this PC, the host at the top of
the test area and the guest below it, a co-op Free Ride, then the checks the two-PC test failed. Windows PowerShell,
from the repo root, after `build.cmd`:

```
powershell -ExecutionPolicy Bypass -File tools\onepc\run_start.ps1   # saves backed up, keeper, both games, Free Ride
                                                                      # (-NetSim "latency=20,jitter=5" / "off": the lag)
powershell -ExecutionPolicy Bypass -File tools\onepc\run_test.ps1    # the checks, screenshots
powershell -ExecutionPolicy Bypass -File tools\onepc\run_stop.ps1    # keeper off, unmute, close, saves restored + checked
powershell -ExecutionPolicy Bypass -File tools\onepc\compare.ps1     # sync_compare --check + log counts
```

Settings (environment): `MC_GAME_DOCS` (the game's `My Games\Mafia Definitive Edition`, default under Documents; it is
OneDrive-redirected on the test PC), `MC_AREA_X` / `MC_AREA_R` (the screen strip the windows must stay in, default
2916 / 4233), `MC_ONEPC_WORK` (notes, screenshots, the save backup; default `%TEMP%\mafiacoop-onepc`).

Simulated lag (on by default): run_start.ps1 starts both games with `--net-sim latency=8,jitter=2,loss=0,dup=0`
(core `net/net_sim.h`, ini `net_sim = ...` in any section): every UDP datagram a game sends waits 8 ms +-2 ms, so
the round trip in game is 20-30 ms like a real link instead of ~7-10 ms (the games' own frames add ~8 ms: with
12 ms +-3 the 2026-10-21 01:45 run's SUM `rtt=` read 29-47 ms, median 34; core `tests/net_sim.cpp` measures 12 ms
+-3 on bare transports at 23 ms). The guest's `net: ... rtt` log lines and the SUM `rtt=` show it. It is a test tool, not a sync
setting: Steam P2P never gets it, the logs say `SIMULATED LAG ON` at the transport start and in the session start
block, and the SES `part=netsim` record puts it into sync_compare's session headers (`SIMULATED LAG ON ...`, and the
`session.mismatch` line names it). `-NetSim off` runs without it; any other value is passed on as it is.

Windows (the strip x `MC_AREA_X`..`MC_AREA_R`): the games are started with `--window-area <x>,<r>,<y>` (core
`dll/window_place.h`: every top-level window the game creates is made at x, y - its 480x481 start window used to come
up in the middle of the primary monitor, 2320,479, for about 3 s) and `Saves\videoconfig.cfg` says windowed (`x y
1280 720 0 ...`; the old `... 1 ...` made the game a fullscreen window over the whole primary monitor, 0,0, for
~0.3 s). The keeper starts before the games: a WinEvent hook moves any window of the game or MafiaCoop.exe that is
created, shown or moved outside the strip at once (before it is shown when it can), with a 50 ms poll as the
fallback; `keeper.log` has a line `OUTSIDE ... (VISIBLE)` for every window seen outside while shown (and the totals
when it stops: `windows seen outside the strip while shown: N`) - report every one. Left over: hidden system windows
of the game (SystemUserAdapterWindowClass, the D3D / DXGI helper windows) are made at 0,0 by Windows, never shown;
the keeper moves them anyway. Key presses go only to a game window that is in front;
screenshots copy only a game window's rectangle; run_stop.ps1 stops the keeper before unmuting (it would mute again)
and must end with `unmuted sessions: 0`, `profile and save files changed by the run: 0` and `saves: 0 file(s) differ`. Never pick New Game.

## What run_test.ps1 does and what to look for

| Step | Screenshots (`shots\`) | Must see |
|---|---|---|
| spawn | 01-spawn-host/guest | each window shows the other player standing near |
| suppress (10 s, and after the minute) | (run.log lines `guest suppress` / `host world extent`, tools/onepc/suppress_probe.lua and world_extent.lua) | guest: `own moving cars: 0-50 m 0, 50-100 m 0, 100-150 m 0, 150- m 0; own ambient humans: ... 0 ...` (every band 0), `switches off`, `budget 0` (or `nil`: not readable, then the log says so), `puppets 1 of 1`, `ped copies` > 0 once the host has pedestrians near, npc copies when the host has NPCs near; guest log `guest world: our own traffic, police and pedestrians are off (the first world of the session): ambient traffic ok, police ok, pedestrian budget 0 (it was N)`; host: `cars/humans per band (m): 0-50: ..., 400+: ...` (where the bands run empty is where a guest's streets end: the leash numbers, host-authority D1) and `pedestrian budget N`, host log `guest world: we host: our own world stays on; the pedestrian budget here is N` |
| on foot | 02-guest-walked, 03-host-walked | the walker's puppet followed (face.lua line: dist a few m, st=alive, hidden=false) |
| fall | 04-host-fell, 05-guest-fell | puppet on the ground next to its player, one fall; no "put at its player's spot" loop |
| motorbike | 06-host-on-bike, 07-host-off-bike | guest: a motorcycle with the host's puppet on it (log `puppet 0 rides bike`), then the puppet on foot; host log: `a motorbike (...)` with a key `0:16000001`-like, no `cars error` |
| garage | - | host: `garage_take.lua` answers with what it called (`CheatAddVehicle=...`; `no game.garage` = the garage cannot be scripted: take a car from the Free Ride garage by hand, it is next to the start); run.log `host garage.pf: kept out >= 1, written for real 0`; host log `savesys: profile write #n kept out of the player's profile (progress: the cars in the player's garage)` |
| car | 08-guest-in-car, 09-guest-out-of-car | host: a car copy with the guest's puppet at the wheel (`puppet 1 sits in car`), then on foot |
| character | 10-guest-new-character | host: `puppet 1 removed (his character changed)` then `spawned` with the new profile within ~1 s |
| loss | 11-after-loss | guest log: `puppet 0 is gone (removed by the game, #1)`, `... (loaded before) not ready in 1.5 s: the spawner is stuck`, `factory reset: the spawner is stuck`, `factory: obtaining crewed car` in the same tick, `puppet 0 spawned` within ~2 s (was 5.0-5.1 s); never `did not load in 12 s` for a known profile |
| a minute | 12-a-minute-later | traffic and pedestrians around both; both puppets still there |
| leash (by hand, after the steps above: `Lua 1 tools\onepc\leash_test.lua`, then again in a car, then once with the host in his pause menu) | a guest screenshot at the countdown and after the pull | run.log: `moved to ... (450 m from the host, ...)`; guest: banner `TOO FAR FROM THE HOST - BACK IN 10 S` counting down, log `leash: ... -> countdown`, after ~10 s the screen fades and `leash: pulled back beside the host (foot)` (in the car: `(road)` or `(beside)`, still in the car), `PULLED BACK TO THE HOST` for 3 s, never falling through the street after it (if the ground there was not loaded yet: `leash: ... m under the spot we were pulled to ...: put back on it`, trace `LSH ev=hold`, and no `we are down`); host status panel `<NAME> IS FAR AWAY (450 M)`; host paused: banner `THE HOST PAUSED`, no pull until he resumes, then the rest of the countdown |
| traffic | (run.log lines `host traffic:` / `guest traffic:`, tools/onepc/traffic_probe.lua) | host: `ours: 0-40 m N (no driver 0), 40-60 m ..., 60- m N (no driver K)`: the cars without a driver are the far ones (the game streams drivers out beyond ~50 m; one within 40 m is a real get-out); guest: `copies N: driver seated M (within 40 m: K of K), crew out 0` (unless a host car's driver really got out next to the host; beyond 40 m his game streams the copies' crews out, they are not put back: M may be less than N) |
| peds | (guest log / trace; walk a busy street together for a minute, look around) | guest log: `peds: copy spawner ready`, `copy profile <name> loaded` for several of the six looks, `spawned a copy for the host's pedestrian N`, later `pool copy N is the copy of the host's pedestrian M now`; never `copy profile ... not used again` for all six; no `ev=adopt` / `ev=show` in the guest's PDE (0.16 rules gone); host log: no pedestrians received (a guest sends none) |

## Expected `compare.ps1` (sync_compare --check)

| metric | expected |
|---|---|
| world.guest_own_cars / world.guest_own_peds | 0 (the guest's own moving cars within 150 m / ambient humans within 80 m still shown, max after 10 s in a world: `GW` records) |
| foot.shown | >= 98 % both ways (was 19.5-40 % in the 2026-10-20 two-PC test) |
| foot.respawns | 0 both ways |
| foot.respawn_s | <= 5 s (the simulated loss on the guest; ~1.6 s since onepc-fixes, was 5.03 / 5.10) |
| foot.dz_p95 | <= 0.5 m both ways (was 0.76-0.79: a bike rider sent as on foot) |
| foot.p95 / mean / gait | PASS (one PC: ~0.1-0.5 m) |
| car.* | PASS for the guest's car on the host |
| traffic.*, npc.*, ped.*, world.time_err, lat.player.p95, bw.host_up | PASS |
| npc.guest_sent | 0 (no state or message of the guest's own NPCs; his NPCs without a host NPC are held: `NHD` in his trace) |
| ped.coverage | >= 80 % on the guest (the host's pedestrians within 40 m with a copy; the replays in tests/ped_test.cpp: 82 % for session A with its hidden spawner, 92 % for B; recorded on 2026-10-20: 18.2 / 82.1 %) |
| ped.p95 | <= 1.5 m (replays: 0.40 / 0.37 m; recorded 3.2 m; the one-PC runs of 2026-10-20: 2.05 / 1.72 m with the NPC blend, the copies now have the puppets' FootDriver) |
| ped.copy_fail_per_min | <= 2 (replays: 0.55 / 0; recorded in session A: 86 a minute, the hidden spawner) |
| traffic.true_p95 | <= 1.5 m (was 2.14 m in session A: copies of standing cars driven off them; the replay of A in tests/traffic_test.cpp: 0.75 m) |
| traffic.crew_exits_per_min | <= 1 per minute of copies (was 26.5 on the guest in session A, 5.2 in B: drivers the host's game streamed out 45-76 m from him counted as gone) |
| traffic.reseats_per_min | <= 3 per minute of copies (was 71.6 on the guest in session A: crews leaving copies that were pushed off their standing car, and every get-out put back) |
| traffic "driven off" line | `copies of a standing car driven off it` near 0 % (was 13 % of the standing rows in session A) |
| leash.false_pulls / leash.pulls | 0 / 1-3 (one per leash_test.lua move; none while the host was paused) |
| join.complete_s | <= 10 s (now timed from the world's load, not from joining in the menu) |
| log counts, files | `savesys: written: (garage\|my2k\|profile_data\|.slot)` 0 and `savesys: written: save` 0 on both (only settings are written for real in co-op, the host's too: he hosts a FREE RIDE, not his story); `save write #n kept out` >= 1 and `kept out of the player's profile` >= 1 on the host |
| run_stop.ps1 | `profile and save files changed by the run: 0` (before anything is put back; was garage.pf and aslot\save1.sav for the host in the 2026-10-20 test) and `saves: 0 file(s) differ`; only settings (gamesettings.pf, videoconfig.cfg, ...) may be listed as `restored` |
| log counts | `cars error` 0 on both; `did not load in` 0; `rides bike` >= 1 (guest); `sits in car` >= 1 (host); `has no driver (for 1 s` and `is driven again: our crew gets back in` 0 or a handful (guest), `keeps leaving seat` 0; `the game streams drivers out` (host) whenever a host car farther than 40 m from him lost its driver |

## run_more.ps1: the longer scenarios (docs/host-authority.md section 6)

After run_test.ps1, before run_stop.ps1 (`-Steps drive,ride,leashcar,down,rejoin,crime`, any of them, in this order).
Both games get four-seat cars (`culver_airmaster`, not the taxi: see run_more.ps1; car_spawn.lua with `MafiaCoop.tcarModel`), spawned one after
the other (two cars of one model spawned at once 3 m apart are taken for one car by M.FindLocalCar's adoption).

| Step | Screenshots | Must see (run.log, logs) |
|---|---|---|
| drive | 20-drove | `seat_probe.lua` on both: each sees the other's puppet `seated true` in the other's car key, not hidden |
| ride | 21-guest-rides-seat1/2, 22-host-rides-seat1/2 | ridealong.lua puts the rider into the other's car (seat 1 front, 2 back); both games show the rider's puppet `seated true` in that car and seat while the driver drives 5 s; never a fall under the street (ridealong.lua puts a rider back where he stood if the seat did not take him) |
| leashcar | 23-leash-car-countdown, 24-leash-car-pulled | `guest leash pulls in a car: 1 (... leash: pulled back beside the host (road|beside))`, the guest still at the wheel |
| down | 25-guest-down-far, 26-guest-respawned | `guest downed 1, respawned next to the host 1, died 0` (down_far.lua: 200 m away, hurt to health <= 12) |
| rejoin | 27-guest-main-menu, 29-guest-rejoined | `guest left: True`, the quit to the main menu, `guest connected again: True`, `JOIN GAME (FREE RIDE)` picked, `guest in the world again: True`; compare.ps1's `join.complete_s` has a second (rejoin) value |
| crime | 30-guest-wanted, 31-guest-chased | crime.lua makes the guest wanted (his own zone, HUNT 2); `host police on the guest` >= 1 when host police are near (`our police take him on`), `guest own police shown 0` |

`run_start.ps1 -Chapter TAXI` starts the lobby's CHAPTER 2: TAXI (mm_20_taxi from the game's own chapter start
save, saves kept out like a guest's) instead of the Free Ride: the MODE row is stepped and dumped until it shows the
chapter, START only then (never STORY, the player's own story).

## The harsh network profile

Use `run_start.ps1 -NetSim "latency=40,jitter=15,loss=2,dup=0"` and `compare.ps1 -ProfileName stress`.
Core accepts **percentage points** and divides by 100 in net_sim.h. The October 21 recording used
`loss=0.02` (0.02% loss). Its figures below are historical only. Replay it with
`tools/sync_compare.py HOST GUEST --profile archive --require drive`. The stress profile checks the SES
records for 2% on both peers. A fresh live test at that setting is outstanding.

| metric | default | harsh profile | archived 0.02% run (2026-10-21 07:30, run_test + run_more, SUM rtt median 91 ms) |
|---|---|---|---|
| `lat.player.p95` | <= 40 ms | **<= 100 ms** (the 40 ms +-15 one way is in it) | 66.0 (host) / 70.8 (guest); after the rejoin 66.0 / 79.5 |
| `seat.flips_per_min` | 0 | **<= 2** (an AI passenger / driver put in at once and thrown out, put back, 2-3 times before the slower re-seat; more often with this lag) | 1.60 (host on the guest: his puppet in the guest's front passenger seat, thrown out 3 times) / 0.35 |
| everything else | as above | as above | PASS: foot.p95 0.10 / 0.10, foot.shown 99.6 / 99.8 %, car.p95 0.29 / 0.49 m, car.speed_ratio 0.90 / 1.06, traffic.true_p95 0.79 m, npc.p95 0.01 m, ped.coverage 98.2 %, ped.p95 0.59 m, join.complete_s 5.05 s, leash 2 pulls / 0 false, bw.host_up 10.7 KB/s |

The scenarios all ran as with the default lag (ride along both ways and seats, the leash in a car, the guest downed
200 m away and back beside the host, leave and rejoin, the host's police on the wanted guest), no save or profile
file changed, all three session bundles written.

One PC cannot show: Steam P2P, real latency / loss, two different machines' timing, the real Free Ride garage
removing a puppet (simulated by losstest.lua), a bike from the garage (spawned by bike_spawn.lua instead), a car
taken out of the real garage menu (garage_take.lua changes the garage by script; that the script API is
`game.garage` is UNVERIFIED), a STORY host (his story saves stay real, only the profile is kept out: a STORY run
would change aslot\save*.sav on purpose).

## Seat recovery checks

The short run uses `compare.ps1 -Require foot` (the default). For a two-way driving run include
`run_more.ps1` and use `compare.ps1 -Require drive`. For the longer release run use
`run_more.ps1 -Steps drive,ride,leashcar,down` after `run_test.ps1`, then `run_seats.ps1`.
After `run_stop.ps1`, run `compare.ps1 -Require release` with the matching profile.
Use a fresh MC_ONEPC_WORK for each profile.
`run_seats.ps1` expects both games already in a test Free Ride, on foot, and uses the keyboard.
It never starts a game. A failed probe ends the scenario. Always finish with run_stop.ps1.

The paired checker returns 0 for a covered pass, 1 for a failed target and 2 for incomplete evidence.
The original exploratory `--check` alone continues to print missing measurements without requiring all of them.
`--require release` is a paired trace check. The one-PC wrapper additionally checks the rejoin segments,
audio and save restoration. Neither result certifies physical PCs or Steam.

The one-PC wrapper uses the start and end timestamps in the same run.log. It skips traces outside
that window and returns 2 if the window or host is ambiguous. Keep the work folder until comparison
finishes. Older recordings without markers can still be checked by passing a pair to sync_compare.py.
Rejoins must have distinct sequence numbers, and the final audio and save checks must read zero.
Run tests/run_evidence_test.ps1 to check selection and release evidence without starting a game.
