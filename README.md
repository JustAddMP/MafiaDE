# Mafia: Definitive Edition — Co-op

**In development.** Embedded co-op uses a game host and supports Steam invites.
Players see each other walking, running, armed and driving, can shoot, punch and run each
other over, and each picks the character he plays as. Weather, time and the story follow the host (chapter,
checkpoint, objectives, cutscenes); mission NPCs are kept in step with the host's (deaths, your hits on them) and
mission cars are not doubled. Since 0.17.0 the host's game runs the whole world for everyone: traffic, police,
pedestrians and enemies (a friend's game shows copies of them and makes none of its own); a friend who goes more than
400 m from the host is counted down and brought back beside him.

## [0.19.1 Free Ride preview](https://github.com/JustAddMP/MafiaDE/releases/tag/v0.19.1)

The [dedicated server guide](standalone/README.md) covers seven UDP guests, LAN discovery,
scripted accounts and inventory, F6 commands, hit validation and optional
[world checkpoints](standalone/persistence.md). A server can elect a guest for
ambient simulation or run cars, patrols and pedestrians along configured routes.
Use matching clients and server. This patch retries blocked vehicle placement,
reserves UDP session ports on Windows and fixes lost F6 keystrokes.

Two live clients on one PC tested server traffic, commands and driver handover.
See the [test results and limitations](docs/preview-0191.md) before testing.

## Pre-release 0.18.0

[Native Free Ride server](https://github.com/JustAddMP/MafiaDE/tree/v0.18.0/standalone) supports three UDP guests and optional
JavaScript or TypeScript plugins. The server runs without a game installation.
Story, mission AI and shared ambient simulation still require a game host.

Starting MafiaCoop opens a private server inside the game process. It accepts no guests, advertises no Steam
lobby and keeps solo saves and profile progression enabled. Use **CO-OP** to host for friends or join a game.
An explicit host, join address or Steam invite takes precedence. Set `auto_host=0` in `MafiaCoop.ini` to start
without a private session. Everyone in a shared session needs the same build and game.

The server checks local and guest player updates before relay, arbitrates seats, and sends accepted player
appearance and state to newcomers. See [server rules and limits](docs/protocol.md#server-rules-in-0180).
This pre-release has passed offline checks. Live game testing is still pending.

## Download

**Everyone needs 0.18.0** to join a 0.18.0 session. Get
[MafiaCoop-0.18.0.zip](https://github.com/JustAddMP/MafiaDE/releases/download/v0.18.0/MafiaCoop-0.18.0.zip)
and extract it into a fresh folder. Read README.txt before playing. Only dedicated Free Ride hosts
need [MafiaServer-0.18.0.zip](https://github.com/JustAddMP/MafiaDE/releases/download/v0.18.0/MafiaServer-0.18.0.zip).
See the [changelog](CHANGELOG.md) or [previous pre-release](https://github.com/JustAddMP/MafiaDE/releases/tag/v0.17.1).

## What you need

- Windows 10/11 (64-bit) and Mafia: Definitive Edition on Steam (build 16502642, the current one), with Steam running

## Play

1. Run `MafiaCoop.exe`. It starts the game with co-op built in.
2. Host: choose **CO-OP → Host Co-op Game** in the main menu. The co-op lobby opens: invite friends (or let them join
   by IP), wait until everyone is ready, pick the mode and press **START**: **FREE RIDE**, **STORY** (the host
   continues his story; everyone else joins him at his checkpoint) or a **CHAPTER** from its start. In the story the
   friends follow the host: his checkpoints, objectives and cutscenes. A friend's game saves nothing into his own
   save slots while he is in a co-op game (story or Free Ride), and neither does the host's in a CHAPTER (that chapter
   is not his story); the host of a STORY game saves his own story as in single player.
3. Join: accept the Steam invite, or choose **CO-OP → Join by IP**. You land in the lobby: pick your character and
   set **READY**.
4. Your character: pause menu → **CO-OP** → **CHARACTER** / **OUTFIT** (Left/Right). Tommy, Paulie, Sam, Salieri,
   Frank and more of the story cast; everyone sees the change at once, and your pick is remembered.
5. In the world the other players' names float over them and they show on your minimap. Name, name tags, map
   markers and friendly fire: **CO-OP → SETTINGS**.

## Start from Steam (optional)

To start the game from Steam as usual and still have co-op, run `MafiaCoop.exe --install` once (from a command
prompt in the MafiaCoop folder). It asks first, then puts two small files into the game folder: `version.dll` (loads
MafiaCoop when the game starts) and `mafiacoop_path.txt` (where your MafiaCoop folder is). Keep the MafiaCoop folder
where it is; settings come from `MafiaCoop.ini` next to `mafiacoop.dll`. If another mod already uses a
`version.dll`, MafiaCoop changes nothing and tells you. To remove it, run `MafiaCoop.exe --uninstall` (or delete
those two files); it only ever deletes its own files.

## Known issues

- Back up saves before testing 0.18.0. Movement corrections, seat exits and solo save handling
  still need live checks. **Update from 0.17.0:** in 0.17.0
  a Free Ride host who died had his real story save written; 0.17.1 fixes that.
- **The leash:** the streets only live around the host (Mafia brings the world to life around its own player only).
  From 300 m away from the host a friend sees a warning, beyond 400 m a 10 s countdown, then he is put back beside
  the host (in his car if he drives). The host can change the numbers in his `MafiaCoop.ini` (`leash_warn_m`,
  `leash_max_m`, `leash_countdown_s`; his count for everyone).
- **Sending logs:** after playing, both players send the newest zip from the `logs\bundles` folder next to
  `MafiaCoop.exe` (one per session, made when the session ends or the game closes; after a crash a
  `...-recovered.zip` is made at the next start).
- A player sitting in a car cannot be shot; a motorbike's copy may stay up to a second after its rider got off.
- When the game keeps throwing a rider's copy off its motorbike, the copy is put on the saddle for the rest of the
  ride; a copy in a car's front seat is occasionally thrown out; once the host's world reloaded after he got into a
  taxi; after a rejoin the lobby shows READY instead of JOIN GAME for a few seconds.
- Story co-op was tested in a few chapters (Omerta, Taxi, Bon Appetit) and a few more chapter starts only; enemy
  fights in one chapter's shootout (Bon Appetit's restaurant).
- JOIN FRIEND and a physical gamepad have not been tested between two PCs / with a real controller yet.

## For developers

Source, build steps and design notes: `README-dev.md` and `docs/`. The game-agnostic part (launcher, networking,
overlay, co-op UI) is [JustAddMP/core](https://github.com/JustAddMP/core), a git submodule in `external/core`
(clone with `git clone --recursive`, or run `git submodule update --init`).

## Screenshots

| | |
|---|---|
| ![CO-OP in the main menu](docs/screenshots/main-menu.png) | ![Co-op menu while hosting](docs/screenshots/coop-menu-hosting.png) |
| CO-OP entry in the game's own main menu | The co-op page while hosting |
| ![Co-op panel in the pause menu](docs/screenshots/pause-menu-coop.png) | ![Two players in the world](docs/screenshots/in-game-two-players.png) |
| Pause menu: players, ping, invite friends | Host's view: the guest standing next to them |
| ![Guest's view](docs/screenshots/in-game-guest-view.png) | ![Character choice](docs/screenshots/character-panel.png) |
| Guest's view after joining mid-game | Picking a character and outfit in the co-op panel |
| ![The guest as Sam](docs/screenshots/character-sam-puppet.png) | ![A punch](docs/screenshots/punch.png) |
| Host's view: the guest picked Sam in a suit | Punching the other player hurts him on his own game |
| ![The co-op lobby](docs/screenshots/lobby.png) | ![Name tag and map marker](docs/screenshots/name-tag-map-marker.png) |
| The lobby: characters, ready, mode, start | Free Ride together: the guest's name and his marker on the minimap |
