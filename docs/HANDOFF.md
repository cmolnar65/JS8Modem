# JS8Modem development handoff

December 27, 2026 · `cmolnar65/JS8Modem` · `develop` · source checkpoint `3c2616f1820cdd66ada9c9b3b35251e40`

Start with the [verification backlog](TODO.md) and the [build instructions](../README.md).
Keep JS8Core pinned at `3d9fc41150a8b0225aa2abeca8fe5957cc0def2a`.
Coordinate BBS changes in [cm_fido on develop](https://github.com/cmolnar65/cm_fido/blob/0.5.8/docs/development/Anything_Goes_BBS_Development_Handoff_058.md).

## What changed

- At `3c2616f`, [assembly diagnostics](API.md) add optional `assembly_detail` for
  @ALLCALL and directed YES. Replay fixtures cover QUERY CALL, QUERY MSGS and
  YES. A header alone cannot identify a queried station. A checksum-less YES
  can be complete. Preserve the existing API event types.
- Anything Goes BBS 0.5.8 owns automatic replies on BBS-managed ports. Its
  AUTO and @ALLCALL switches default on, with a configurable 30-minute
  per-requester cooldown. Verify local operating rules and single reply
  ownership before on-air tests. The BBS tag does not change the modem version.
- KO4YAW reported one connection from one attempt after 44,662 seconds,
  PTT off and zero failures in the current streak, cleanup errors or transient
  reads. This single observation leaves long-duration verification open.

- Directed assembly waits two seconds for conflicting frames before completion.
  The December 25 observation covered a single checksum-less heartbeat reply.
  Multi-frame integrity and overlapping signals still need field evidence.
- Linux Hamlib model 2 uses a supervised helper per connection. The parent
  controls reconnect backoff and reaps timed-out helpers. The default
  `rig_network_timeout_ms` is 10000. An eligible idle read may retry once.
  Preserve the rule against replaying writes across reconnects.
- A pending unkey requires PTT-off readback before returning online. Check
  the transmitter locally if release is uncertain. Keep an independent
  transmit time limit. See [rig link recovery](HARDWARE.md#rig-link-recovery).
- [RIG.GET_HEALTH](API.md#rig-health) and the monitor's `rig_health` expose
  cached diagnostics without opening another rig connection. Check poll
  age, connection state, release pending and PTT confirmation together.
  Unknown PTT must never be interpreted as idle. A retained last error can
  outlive an outage.
- Anything Goes BBS `5dfcd04` reads health in radio controls, RIG STATUS
  and Worker Status for each JS8Modem port. The BBS owns reply policy and
  TX recovery. Port 7 is one installation example.

## KO4YAW evidence

The operator found 1,021 tasks in `rigctld-710.service` during the incident.
After a restart and loopback binding, one sample showed three tasks, eight
open descriptors, one established connection and zero CLOSE-WAIT sockets.
This sample predates the supervised build. The trigger and any long-term
growth remain unconfirmed.

The running daemon resolved to `/usr/bin/rigctld` with Ubuntu Hamlib 4.6.5
and libhamlib.so.4. The shell also found a local 5.0.0 development build
under `/usr/local/bin`. Check the running executable and library mappings
before comparing versions. The local daemon listens on `127.0.0.1:4532`.

The operator pulled `88b6187` and installed the package ending in
`+dev.20261227020344`. The existing configuration was retained and validated.
The service started December 26 at 19:04:09 MST. The package label contains
an older base revision. Use the build log to identify the source.

## Where to resume

1. Review the [recorded offline tests](TODO.md#hamlib-recovery-and-diagnostics).
   Both Hamlib builds passed 10 CTest cases. The loopback exercise used a
   dummy rig. No new hardware test was performed for this handoff.
2. During the operator's pending 24-hour observation, correlate cached
   connection attempts, successful connections, poll age and cleanup errors
   with daemon PID, tasks, descriptors and TCP states. Record UTC timestamps
   and process restarts so counter resets are visible. See the passive
   commands in [Hardware](HARDWARE.md#rig-link-recovery).
3. Verify the installed BBS port display against the modem monitor. Keep
   physical PTT release, audio loss, browser behavior, directed assembly and
   independent reception checks open. A local TX.END or reception report
   alone cannot establish delivered message text.
