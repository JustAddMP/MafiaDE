# Saving a standalone Free Ride world

World checkpoints are optional. Without `JUSTADDMP_STATE`, the server starts
from its clock and route configuration each time and writes no checkpoint.

## Setup

Choose a local, writable directory and a new filename for each server. These
PowerShell commands assume you are in the Mafia DE repository root and have
built the standalone server.

```powershell
$env:JUSTADDMP_STATE = Join-Path $HOME 'free-ride.state'
.\out\dedicated\MafiaServer.exe --port 27960
```

The server also reads the existing `JUSTADDMP_WORLD` and `JUSTADDMP_ROUTES`
settings. To use custom files, set their absolute paths before starting the
server. With no routes file, only the game clock is restored. A server
started through the script wrapper inherits the same variables.

Use Ctrl+C for a direct server or send stop through the script wrapper. Use the same state path and configuration
on restart. Remove the environment setting with
`Remove-Item Env:JUSTADDMP_STATE` to run without saving.

## What resumes

The first start uses the configured game hour, weather and time flow. The
server checkpoints at startup, every 30 seconds and on a clean shutdown. The clock
resumes at its saved hour, with no advance during downtime. Route actors
resume on the same edge with their distance along it, speed, heading and
remaining collision stop time. The simulation also restores the fractional
tick. Active alerts, pursuit targets, player sessions and player identities
are omitted. The scripting database stores account and plugin data separately.

## Recovery

- One process holds the adjacent `.lock` file open exclusively. The empty
  file may remain after shutdown. Windows releases the lock when the process
  exits. A second server needs a separate state path.
- Each write flushes a new file in the same directory before replacing the
  checkpoint. A forced shutdown can lose changes since the last successful
  write and may leave an unused `.tmp.*` file. Only the configured checkpoint
  is read at startup.
- The server refuses to start with an unreadable, malformed or incompatible
  checkpoint. It validates the format version, fingerprints of both input
  files, payload checksum, hour and actor state before applying anything.
  Inputs are compared by file contents, including comments and line endings.
  Stop the server before editing them.
- Keep the state and its matching configuration files together when making
  backups. To change routes or climate, select a new state path. To recover
  an existing world, restore all three files from the same backup.
- A failed periodic save logs an error. Check free space, folder permissions
  and file locks. A failed final save makes the process exit with an error.

The version 1 snapshot is limited to 64 KiB. Its checksum detects accidental
corruption. Store it in a trusted folder with restricted write access.
