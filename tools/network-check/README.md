# Dedicated UDP network check

Use this tool to check the Mafia DE server without a game, launcher, Steam
account or graphics hardware. Each Windows x64 probe runs a real Core session,
joins the Free Ride lobby and exchanges synthetic player updates through the
native authority. Use a dedicated test room with only matching probes and no
gameplay scripts. The synthetic players expect full health and known positions.

## Build and verify locally

From the Mafia DE checkout with initialized submodules, Visual Studio C++
Build Tools and Node.js 22 or later, run the following in PowerShell.

```powershell
.\standalone\build.cmd
.\tools\network-check\build.cmd
node tools/network-check/verify.mjs
```

The verifier starts a fresh loopback-only native server and two authenticated
peer processes. A second round uses all seven guest slots. In that round each
probe simulates 5% outgoing UDP loss and 25 ms outgoing delay with uniform
jitter of plus or minus 8 ms. Server sends are unchanged. Temporary credentials
are unique to each round and are removed on completion. Tests never require
a change to the firewall or the host's clock settings.

The verifier checks every directed pair, validates the sender's slot and
state, and requires 60 distinct timed samples from each remote guest. Success
produces one JSON record per round and exits with code 0. A failure prints a
diagnostic and exits nonzero.

## Use separate machines on a trusted LAN

Copy `tools/network-check/out/NetworkCheck.exe` to the client PCs. The probe
is statically linked and needs no Node.js or build tools at runtime. Use
`out/dedicated/MafiaServer.exe` from the same build on the host. One machine
may run both the host and a probe. No ports are opened by the build scripts.

1. On the test host, run `.\MafiaServer.exe --lan --port 27960`. This binds
   all IPv4 interfaces. Use only an isolated or trusted network where the
   planned inbound UDP traffic is already permitted. Do not forward the port.
2. Start a probe on each test PC within 90 seconds. Replace the sample address
   with the authorized host's actual private IPv4 address. Choose a unique name
   on each PC. The last number is the total number of probes including the
   local one, excluding the server, from 2 to 7.
3. Check each exit code and save the JSON output from each PC. Stop the host
   with Ctrl+C. Repeat with the optional `--impaired` flag for simulated
   additional delay and loss.

```powershell
# First PC
.\NetworkCheck.exe 192.168.1.20 27960 Alpha 2
# Second PC
.\NetworkCheck.exe 192.168.1.20 27960 Bravo 2
```

Only an explicit 127.0.0.1 or RFC 1918 IPv4 address is accepted. The last
octet must be between 1 and 254. No subnet scan or discovery is performed.
For a quick same-PC check, use 127.0.0.1 and start both peers within 15 seconds.
For a server with a `JUSTADDMP_ACCOUNTS` registry, supply your registered
name and inject the corresponding 64-character lowercase hexadecimal token
through the peer's private `JUSTADDMP_CHECK_TOKEN` environment variable.
Keep the account file on the host and the token out of command lines and logs.

## Read a result

- `id` is this guest's assigned slot. `sent` counts queued player snapshots.
- `hostRttMs` is the transport's smoothed round-trip estimate to the server.
- Each `peers` entry reports the remote slot, distinct advancing samples
  received and estimated median and 95th percentile sender-to-handler age
  in milliseconds. The estimates use Core's synchronized session timestamps.
  `clockErrorMs` reports the local clock estimate's uncertainty. Path asymmetry
  and scheduling can affect the measurements.
- Different join and exit times affect counts. Dividing received by sent does
  not give an exact packet loss rate. These measurements cover native UDP
  delivery and protocol handling. They exclude rendering and live game logic.

If a timeout occurs, check the guest count, account settings, matching builds,
server port and LAN reachability. A successful loopback run alone cannot
verify connectivity between separate computers.
