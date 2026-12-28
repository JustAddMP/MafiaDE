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
server. Without a routes file the server still restores the clock and parked cars. A server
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

## Shared interactions

The server retains up to 96 parked player cars, including abandoned cars
at their last accepted transforms. Reclaiming the driver seat removes the
parked record. The car key identifies the vehicle and grants no rights to
the previous driver. Destroyed cars are omitted from parked snapshots.

With routes enabled, the checkpoint also stores these changes.

- Up to 96 changed doors. An ordinary open cannot override a server lock.
- Removed pedestrians and stolen traffic. A handover must match a current
  driver, vehicle key, nearby copy and model.
- Route vehicle part and wheel damage, fire countdowns and wrecks.
  A report can start a fire. The server expires the timer and broadcasts
  one explosion. Loading a wreck never reruns the server explosion event.
- Missing named scenery declared in the routes file.

Damage and death events rely on client observations. The server checks
their type, range and actor identity. It has no map geometry for independent
collision or visibility checks. Older route-only checkpoints remain readable.
Back up a checkpoint before upgrades. Older binaries may reject newer state.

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
