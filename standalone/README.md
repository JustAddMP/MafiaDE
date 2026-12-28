# Native Free Ride server

Build the repository with submodules initialized and Visual Studio C++ Build
Tools on Windows. Run `build.cmd` from the repository root. The server can
run independently of the game, launcher and Steam.

For a server-only build, run `standalone\build.cmd` instead. It produces
`out\dedicated\MafiaServer.exe` and `out\dedicated\probe.exe`. Replace
`out` with `out\dedicated` in the commands below and run the offline check
with `node standalone/verify.mjs out/dedicated`.

```powershell
.\out\MafiaServer.exe --port 27960
```

The host binds to loopback by default. Add `--lan` to bind all IPv4 interfaces
on a trusted network. Do not expose this preview to the public Internet.
Player damage from other players requires `--pvp`. The server reserves slot
zero and accepts seven guests in the 0.19.1 preview. The 0.18.0
pre-release accepts three. Use matching versions on all clients. Stop the
direct executable with Ctrl+C. The LAN browser queries UDP 27962. If that
port is already in use, direct address joins still work.

Use the matching development client, join the server's IPv4 address and port
over UDP, then select **Join Game** for Free Ride. A Steam lobby is unnecessary.
The server checks player updates, seat ownership and hits, supplies late-join
state, and sends corrections. By default the server elects one active Free
Ride client to simulate traffic, police and pedestrians. This follows the
provider's streamed area. Entities rebuild when the role moves to another
client. The server owns time, weather and permission to heal. It accepts
local damage reports and schedules a respawn five seconds after death.
Story progression requires an embedded host. See the [one-PC test results](../docs/preview-0191.md).

To specify the starting hour, time flow and weather, set `JUSTADDMP_WORLD`
to the path of a text file containing one line such as `17 0 _default_game_rainy`.
The default is `12 1 _default_game`. The hour must be below 24, the flow
between 0 and 20. Other supported presets are `_default_game_foggy` and
`day_cycle_01`. By default the clock resets on restart. To resume the time and
actor positions, set [JUSTADDMP_STATE](persistence.md) to a unique checkpoint
path. Each server writes its own file. Periodic saves run in the background
every 30 seconds. Ctrl+C and a stop command both save before shutdown.

## Optional server traffic

Set `JUSTADDMP_ROUTES` to an absolute path before starting the native server.
The server then advances its own cars, patrols and walkers at 60 Hz and
sends snapshots at up to 20 Hz. Cars beyond 120 m and pedestrians beyond
75 m update every fourth frame for each player with a recent position. A player leaving never transfers control.
Omit the variable to restore the client election described above.

Each actor line specifies one closed loop. Supply the kind, speed in metres per
second, model token (a dash for pedestrians) and 3 to 128 XYZ triples.
The final point connects back to the start. Adjacent points must be at
least one horizontal metre apart. Use up to 16 actors with separate
starting positions. Lines can contain # comments. This synthetic test
layout illustrates the format. Survey game coordinates and choose valid
vehicle models before use in a real room.

    car 8 taxi 0 10 0 200 10 0 200 50 0
    ped 2 - 0 20 0 200 20 0 200 60 0

Use police in place of car for a patrol. Cars support 0.1 to 30 m/s and
walkers 0.1 to 6 m/s. Actors brake for nearby players and other actors.
A patrol within 90 m of a wanted player predicts their position, sounds
its siren and chooses the shortest directed route to the closest reachable
point at a junction. It searches the last target for up to six seconds.
Walkers can flee along a connected path when threatened. The chase relies
on the player's game reporting their wanted status.

Add extra loops with the keyword road or walk followed directly by XYZ
triples. These add lanes without spawning another actor. The entire file
can have up to 2,048 segments. Here a patrol can take a side street at
(8, 10, 0) and a walker can leave the original route at (5, -16, 0).

    police 9 patrol 0 10 0 8 10 0 80 10 0 80 40 0
    road 8 10 0 8 -45 0 -25 -45 0
    ped 2 - 0 -16 0 5 -16 0 12 -16 0 12 -80 0
    walk 5 -16 0 5 -50 0 -20 -50 0

Use identical XYZ vertices to join lanes of the same type. A crossing by
itself creates no turn. Cars predict crossing conflicts, give walkers and
patrols priority and brake for sharp bends. Contacts stop route actors.
The server uses circular footprints and has no city geometry or retail
physics. Cars cannot steer around a blocked lane or push player vehicles.
Use smooth curves with enough clearance for the 2.2 m vehicle radius.
This mode replaces the elected game. It accepts nearby door interactions,
vehicle handovers, damage and pedestrian death reports. It cannot scan a
player's streamed items or generate mission AI. Player vehicles still
supply motion samples. A short route based on observed traffic was tested with two local clients.

### Coordinated patrols and scenery

Add a backup car and mark a point on a road vertex. For example, append
these two lines to the patrol example above.

    backup 6 backup_car 28 -20 0 34 -20 0 95 -20 0 95 -60 0
    roadblock 34 -20 0

A pursuit needs a primary patrol within 90 metres. A nearby backup unit
can drive to a designated point near the projected path and brake there
while the pursuit continues. Give it a connected path to the point.
The backup releases when the report clears, decays or expires. Up to
32 roadblock sites are supported. No extra vehicles are spawned.

Add a line such as the following for a named destructible scene object.
Use the name and location from the actual scene.

    object barrel_1 6 4 0

A reported object explosion must match a configured name, fall within
4 metres of the recorded location and come from a player within 120 metres.
The server remembers up to 64 objects. A returning client hides the nearby
matching entity without replaying its explosion. These checks cannot
independently verify what a game observed.

### Combat and reconnects

To limit PvP gunfire set JUSTADDMP_AMMO to an integer from 0 through
10000 before starting with --pvp. Unset means unlimited. The budget
covers all guns for one life. Observed shots consume rounds, including
misses. A hit arriving ahead of its corresponding shot is charged once.
A player receives a notice on entry, at five remaining rounds and at
depletion. Empty budgets block further gun damage in PvP. The local
game still manages its own ammunition and firing effects.

Direct hits use the server's measured round trip to look back up to
150 ms through the victim's recent positions. The server checks freshness,
direction, range and firing rate. It cannot raycast through the city.
A registered account retains health and remaining rounds when reconnecting
to the same running server. Anonymous resumes require a held slot and a
valid resume token. Joining as a new anonymous player begins a fresh life.
No ammunition, health or credentials are written to world checkpoints.

## Plugins

Clone [server](https://github.com/JustAddMP/server) and
[sdk](https://github.com/JustAddMP/sdk) alongside this repository. With Node.js
22 or newer, start the wrapper from the Mafia DE repository root.

```powershell
node ../server/server.mjs --native ./out/MafiaServer.exe --game mafia-de --port 27960 --plugin ../sdk/examples/welcome.mjs --sdk ../sdk/src/index.mjs
```

Type `stop` to close the wrapper and server. Plugins are trusted local code.
The server emits connection, health change, death and disconnect events.
Commands include a slot and its join sequence, so a delayed command from
a previous connection cannot change its replacement. Use a curated character
alias such as `tommy_suit` for `setOutfit`. Scripted outfits last one session.

## Registered players and roleplay

Use Node.js 22.13 or later for SQLite resources. In a private terminal,
create one account per player. The command prints a private token once.
Keep the registry outside the project and restrict access to the server
operator. Never post tokens in chat or use them in public command lines.

```powershell
$env:JUSTADDMP_ACCOUNTS = "$HOME\justaddmp-accounts.txt"
node ../server/src/accounts.mjs $env:JUSTADDMP_ACCOUNTS operator
node ../server/server.mjs --native ./out/MafiaServer.exe --game mafia-de --port 27960 --sdk ../sdk/src/index.mjs --resource ../sdk/examples/roleplay.mjs --database "$HOME\justaddmp.sqlite" --admin operator --watch
```

Before joining, set the co-op name to the registered account name and enter
its 64-character token at the session password prompt. Restart the native
server after changing the registry. An unconfigured server accepts guests
without granting persistent profiles or account administrator rights.

Press F6 during a dedicated session, type a command after the slash and
press Enter. Escape cancels. Try `/help`, `/inventory` or `/balance`.
An operator can grant an item with `/grant 1 rev_alf_a_v1`. Player 1 can
then use `/equip rev_alf_a_v1`. Script profiles store earned items, roles
and balances. They do not import the retail save or its inventory.

## Offline check

Run `node standalone/verify.mjs` after building. The test starts the real
server on a temporary loopback port and connects two simulated clients. It
checks LAN discovery, account authentication, restricted commands, weather,
private messages, health, weapon, outfit, late-join replay, provider handover
and conflicting driver claims. It restarts the server and verifies SQLite
world and inventory data. Further runs check independent movement after
the first guest leaves, checkpoint recovery, pursuit, pedestrian escape,
collision avoidance and per-client snapshot rates. No game is launched.
