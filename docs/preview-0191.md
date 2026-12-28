# Windows preview tests, 28 December 2026

## Dedicated Free Ride, 0.19.1

Two 1280×720 clients joined the [packaged server](https://github.com/JustAddMP/MafiaDE/releases/tag/v0.19.1)
over UDP loopback with no simulated delay. The test used a separate group of
16 logical CPUs for each client, a fixed 17:00 clock, rain, a scripted room
and routes with two vehicles and a pedestrian. Both clients showed the other
player and two cars with drivers. The server received four F6 commands across
the two clients, each submitted with one Enter press. After the driver left,
the passenger changed from seat 1 to seat 0 in the same car and drove 28 m.

| Receiving client | Player update samples | Median | 95th percentile |
| --- | ---: | ---: | ---: |
| Alpha | 819 | 5.9 ms | 11.7 ms |
| Bravo | 1,037 | 4.7 ms | 9.8 ms |

These are non-held player messages from the other client in the LAT records.
The interval runs from send to application. Internet round trips, rendering
and input delay require different measurements. Both games closed normally.
After restoring video settings, all 20 files matched the backup.

## Chapter start, 0.19.1

Both clients loaded Taxi from its built-in chapter start and followed
checkpoint cp_010. Save writes were redirected and all files matched after
cleanup. This was a startup test only.

The trace failed four checks during loading. The host and guest copies
showed height errors of 25.20 m and 1.81 m at p95. Visibility in one
direction was 97.06% and the snap rate was 1.17 per minute. Positions
settled by the end of the test. The packaged preview still has this issue.

## Longer embedded Free Ride run, 0.19.0

With 8 ms of simulated delay and 2 ms of jitter in each direction, player
update p95 reached 64.1 ms on the guest and 21.5 ms on the host. The
target is 40 ms. Guest frame rate fell over time. Scheduling was adjusted
during the run. The shorter dedicated test used different conditions and
does not establish a speedup.

Both players completed 20 front passenger and 20 motorcycle cycles with
assisted retries. The trace includes an early ejection and an unconfirmed
ride. A blocked motorcycle needed to move before the rider appeared.
The 0.19.1 placement changes have regression tests. A fully obstructed
location can still delay the copy.

Median ratios of replica to target ground speed were 1.01 and 1.00 on
sustained drives. The first host attempt lacked usable horizontal movement
and was repeated on a clear road.

Three guest returns showed the host seated in the same car. A fourth
attempt was interrupted when a second server bound the active port.
The release check reported incomplete coverage. Visibility on reconnect
also fell below the 98% target. The preview now reserves session ports
exclusively. Repeat the long run on the patch and test separate machines,
Steam invites and contested seats before treating this as stable.
