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
zero and accepts seven guests in the 0.19.0 development build. The 0.18.0
pre-release accepts three. Use matching versions on all clients. Stop the
direct executable with Ctrl+C. The LAN browser queries UDP 27962. If that
port is already in use, direct address joins still work.

Use the matching development client, join the server's IPv4 address and port
over UDP, then select **Join Game** for Free Ride. A Steam lobby is unnecessary.
The server checks player updates, seat ownership and hits, supplies late-join
state, and sends corrections. By default 0.19.0 elects one active Free
Ride client to simulate traffic, police and pedestrians. This follows the
provider's streamed area. Entities rebuild when the role moves to another
client. The server owns time, weather and permission to heal. It accepts
local damage reports and schedules a respawn five seconds after death.
Story progression requires an embedded host. Live gameplay is unverified.

To specify the starting hour, time flow and weather, set `JUSTADDMP_WORLD`
to the path of a text file containing one line such as `17 0 _default_game_rainy`.
The default is `12 1 _default_game`. The hour must be below 24, the flow
between 0 and 20. Other supported presets are `_default_game_foggy` and
`day_cycle_01`. The clock starts again from this configuration on restart.

## Optional server traffic in 0.19.0

Set `JUSTADDMP_ROUTES` to an absolute path before starting the native server.
The server then advances its own cars, patrols and walkers at 60 Hz and
sends snapshots at up to 20 Hz. A player leaving never transfers control.
Omit the variable to restore the client election described above.

Each line specifies one closed loop. Supply the kind, speed in metres per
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
Patrols sound sirens and speed up near wanted players. Walkers may panic.
Use smooth, nonintersecting routes. Turns are instantaneous and blocked
lanes can stall. The server has no city collision map, pathfinding or
retail AI. This mode replaces the elected game, so its other streamed
events such as door and item updates are unavailable. Player vehicles
still supply motion samples. Only synthetic routes have been tested.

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
world and inventory data. A third run checks independent actor motion after the first guest leaves. It exits without starting a game.
