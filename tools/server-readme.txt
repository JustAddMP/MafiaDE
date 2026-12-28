MafiaServer 0.19.0 - Free Ride pre-release

The server runs on 64-bit Windows without a game installation. It accepts up
to seven matching MafiaCoop 0.19.0 clients. Offline checks passed. Gameplay
has not been tested in the game. Back up saves before testing any client.

Start the server from PowerShell in this folder.

    .\MafiaServer.exe --port 27960

The default address is 127.0.0.1. Use --lan to bind all interfaces on a
trusted network. Do not expose this preview to the public Internet. Add
--pvp to permit player damage. Press Ctrl+C to stop the direct executable.

In MafiaCoop, join by IP over UDP and choose JOIN GAME for Free Ride.
The browser uses UDP 27962. The server runs the clock and by default chooses one
ready player to simulate traffic, police and pedestrians. Ambient state
rebuilds after a handover. Story co-op still needs a regular game host.
Set JUSTADDMP_ROUTES to a route file to try server-controlled cars and
walkers. See the guide for limitations and the file format.
Set JUSTADDMP_STATE to a new writable file path to enable checkpoints.
Set JUSTADDMP_AMMO to a PvP ammunition budget per life (0 through 10000).
For optional JavaScript and TypeScript plugins, see the setup guide.

https://github.com/JustAddMP/MafiaDE/tree/v0.19.0/standalone
