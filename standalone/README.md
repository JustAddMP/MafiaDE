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
zero and accepts three guests. Stop the direct executable with Ctrl+C.

Use the matching development client, join the server's IPv4 address and port
over UDP, then select **Join Game** for Free Ride. A Steam lobby is unnecessary.
The server checks player updates, seat ownership and hits, supplies late-join
state, and sends corrections. The game still runs local physics. There is no
host avatar, shared ambient simulation or story progression on this server.
Use an embedded host for those features. Live gameplay is unverified.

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

## Offline check

Run `node standalone/verify.mjs` after building. The test starts the real
server on a temporary loopback port and connects two simulated clients. It
checks Free Ride mode, private messages, health, outfit, late-join replay and
conflicting driver claims. It exits without starting a game.
