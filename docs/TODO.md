# JS8Modem development TODO

This inventory records candidate work and outstanding verification as of the
December 27, 2026 [development handoff](HANDOFF.md). Candidate enhancements are not approved requirements;
start work only when requested. Update this file as work is completed. Do not
modify the pinned JS8Core submodule as part of JS8Modem work.

## Development candidates

- [x] Add @ALLCALL and YES assembly diagnostics and offline replay cases
  for callsign, mailbox and YES messages (`3c2616f`).
- [ ] Compare live `assembly_detail` with BBS 0.5.8 decisions. Confirm that
  incomplete queries stay silent and only the configured owner replies.
  Check the per-requester cooldown and disabled AUTO behavior on each port.

- [ ] Verify the directed-assembly settling and collision changes under real
  decoder timing and overlapping signals. The bounded two-second settling
  interval cannot catch later conflicts; identical nearby signals may be
  indistinguishable. Out-of-order and missing slots remain conservatively
  rejected; evaluate reordering only if decoder timing evidence warrants it.
- [ ] Review visibility and handling of dropped receive frames and slow API
  clients under load; determine whether additional diagnostics or recovery
  are needed.
- [x] Implement supervised model 2 reconnects, PTT release verification
  and cached rig diagnostics in the API and monitor (`88b6187`).
- [x] Integrate cached health on JS8Modem ports in the BBS radio controls,
  RIG STATUS and Worker Status (cm_fido `5dfcd04`).
- [ ] Review playback and capture loss recovery. Verify real hardware PTT
  release and compare modem and BBS health during the operator's 24-hour
  observation. Check for sustained daemon task or descriptor growth.
- [ ] Evaluate whether runtime mode and audio-offset changes should optionally
  persist across restarts; they currently return to configuration defaults.
- [ ] Evaluate additional security and deployment options for remote API access.
  The existing TCP API sends tokens and traffic in plaintext and requires a
  secure tunnel or encrypted network for remote use.
- [ ] Review packaging and release distribution needs, including whether an APT
  repository is desired. The current local Debian package installation does not
  configure one.

These are review items, not claims that the current behavior is broken or that
each proposed change is required. Maintain API compatibility where practical
and update API, configuration, installation, and hardware documentation for
relevant changes.

## Outgoing text normalization: offline checks

Focused encoded-frame and API loopback regressions cover the reported mixed-case
message, independent CRC-16/KERMIT verification, MSG TO:, QUERY MSGS, @APRSIS,
checksum-less requests, punctuation, unsupported characters, selected and
compound callsigns, whitespace, force flags, and modes A/B/E. Existing damaged
and missing-checksum assembly cases are also exercised. These are offline
checks, not proof of interoperability with a separate JS8Call installation.

## Directed assembly collision review: offline checks

On December 25, 2026, the focused assembly regression passed when built
directly against the pinned JS8Core protocol sources. It covers settling and
conflicts in final and earlier slots, the three supported modes, single-frame
observations, duplicate and ambiguity retention, overlapping frequency
windows, old conflicts near newer candidates, and pending capacity. Existing
checksum, missing-slot, out-of-order and callsign checks also passed.

The API loopback regression passed with the new completion delay. This
workspace lacked CMake and ALSA/Hamlib development packages, so it used a
previously built JS8Core archive with the pinned engine source rebuilt into
it; the other core source and headers were compared with the pinned checkout.
The complete CMake build and CTest suite were not run in that workspace.

## Directed assembly: KO4YAW installation and production observations

On December 25, 2026, commit `253e3a7` was built in Release mode and packaged
on KO4YAW against Hamlib 4.6.5. Package
`js8modem_0~dev.01e46e4+dev.20261225224223_amd64.deb` was installed over
`0~dev.01e46e4`; its version is a local development package version. The
existing configuration was backed up, preserved and validated. The service
started and the operator reported that it continued running. The production
package build completed; no CTest run was reported.

The journal showed ongoing audio capture, decoded frames and receive events.
It also recorded `TX.START` at 22:48:30 UTC and `TX.END` at 22:48:43 UTC for
the same request. These events report modem activity, not remote reception.

The authenticated API observer recorded a local observation of KO4YAW's own
single-frame `HEARTBEAT SNR -15` response to W7FAA. Its `RX.FRAME` was
observed at 22:55:13.684 UTC, followed by `RX.INCOMPLETE` at approximately
22:55:15.731 UTC, a 2.047-second interval. The observation was structurally
complete, with `command_form="checksumless_command"`,
`reason="integrity_not_available"` and unverified integrity. The command's
reported SNR was -15 dB; the receiving modem measured -22 dB for the frame.
This verifies the settling interval and classification for this single
checksum-less observation only. It does not establish W7FAA received the
response or verify a message-level checksum, multi-frame assembly or collision
handling on air.

## Outgoing text normalization: production observations

On December 25, 2026, commit `01e46e4` was built and packaged on KO4YAW
against Hamlib 4.6.5, installed with the existing configuration preserved,
and started successfully. In Normal mode, Anything Goes BBS submitted two
mixed-case MSG messages, to WD5EED and WB7TSQ. Both completed at the modem;
the local receive observations were uppercase and classified `RX.DIRECTED`,
indicating valid message-level checksums. Each station subsequently sent an
ACK to KO4YAW, which the BBS reported as a possible direct match without a
message ID. The ACKs do not prove storage or reading, nor do they independently
verify the received text. WB7TSQ also responded to a separate SNR? query with
-13 dB. KO4YAW's outgoing WD4U SNR? was observed as structurally complete,
unverified, with reason `integrity_not_available`. No independent JS8Call
receiver test was reported.

A self-addressed test beginning `KO4YAW MSG ...` was encoded as plain data:
JS8Core stripped KO4YAW as the sender prefix. It demonstrated uppercase text,
but did not test a directed message checksum. Use a valid distinct destination
with the operator's authorization for any further on-air directed test.

## Outstanding verification

- [ ] Observe a complete multi-frame directed message on KO4YAW and inspect
  `RX.FRAME`, `RX.BUFFER` and checksum-verified `RX.DIRECTED` events, including
  frame order, mode, frequency, text and settling delay. Verify checksummed and
  unverified classifications, missing slots, and delayed or out-of-order
  decodes without reconstructing missing text. Use independent stations when
  available and obtain authorization before additional transmissions.
- [ ] Observe or otherwise verify near-frequency collisions, conflicting final
  and earlier slots, and continued operation after ambiguity. Confirm an
  affected candidate is not completed when a conflict arrives during its
  settling interval, and that an unrelated newer candidate is not discarded.
  Record conflicts arriving after the grace period and defects separately;
  absence of a naturally occurring collision is not a pass.
- [ ] Confirm the two-second receive-event delay is acceptable for the BBS
  console, BBS-managed replies and other API clients. Record BBS-specific
  results in the BBS testing records. The single checksum-less observation
  above is a partial production pass, not a multi-frame or collision pass.

- [ ] Verify mixed-case MSG and MSG TO: with punctuation and compound callsigns
  against an independent JS8Call receiver, including Fast and Slow as practical.
  Test the `@APRSIS` exception, rejected unsupported characters and existing
  clients. Obtain authorization before additional transmissions.

- [ ] When authorized, add and run focused VOX checks for config defaults and
  validation, legacy Hamlib operation, capture readiness and loss, playback
  failure, VOX pre-frame tone and timing, cancellation, shutdown, and API and
  browser reporting of unknown physical PTT and operator-set frequency.
- [ ] Build and verify with the actual SignaLink and FTM-150R: identify the
  audio devices and existing cabling, verify ownership, radio mode and DATA
  band, measure VOX lead and release, levels/deviation, and decode with an
  independent receiver. Verify failures and restarts do not accidentally key
  the radio. The 300 ms lead is an initial value, not production-verified.

- [ ] When authorized, add and run focused `TX.GET_STATUS` coverage for
  authentication and capability discovery; instance stability on reconnect and
  change after process restart; queued-to-active handoff; waiting, transmitting,
  cancellation, completion, failure, shutdown and concurrent requests. Verify
  snapshot consistency, unavailable and untracked states, and that no message
  text or credentials are returned. Exercise old clients and servers.
- [ ] Verify on KO4YAW and with the BBS that a disconnect during pending or
  active TX holds correctly, reconnection and restart are identified, and the
  BBS applies its own configurable recovery delay. Check delayed PTT release,
  offline rig, concurrent producers and uncertain earlier outcomes. Do not
  treat modem completion or a status snapshot as remote-delivery confirmation.

- [ ] Verify waterfall scaling across quiet conditions and strong signals and
  confirm the spectrum remains readable at different input levels. The palette
  update was installed on KO4YAW and the user reported the colors look better.

- [ ] Add and run focused browser monitor regression checks when authorized: configuration and CIDR validation,
  default-disabled and loopback behavior, permitted and denied client networks,
  request bounds, slow clients, and read-only endpoints.
- [ ] Verify spectrum and waterfall frequency scale, dial frequency and runtime
  TX offset on KO4YAW; check received frame and assembled observation display,
  reconnect, pause/clear, and live journal-style output at each log level.
- [ ] Verify multiple browser clients and load do not disrupt capture, rig/PTT,
  receive decoding, or the existing authenticated TCP API. Confirm upgrade
  preserves the existing configuration and service shutdown closes the monitor.

- [ ] Add and run encoded-frame regression coverage for valid custom group
  destinations (including @IDARES), standard groups, standard and compound
  station callsigns, and compound identity sequences. Cover invalid group
  syntax and unresolved identities without accepting them.
- [ ] Verify that structurally complete checksum-less commands such as SNR?
  produce the additive `command_form="checksumless_command"` marker while
  retaining unverified integrity and `reason="integrity_not_available"`.
  Check incomplete, ambiguous, missing-checksum and checksum-mismatch paths,
  including bare QUERY MSGS, for unchanged behavior and correct markers.
- [ ] After building and deploying this change, observe an actual custom-group
  request and inspect the raw modem event. Coordinate BBS end-to-end testing
  of group membership and authorization separately; the observed W7WXV event's
  original modem reason was not captured, and this fix has not been verified
  in production.

- [ ] Add and run encoded-frame regression coverage for bare QUERY MSGS /
  QUERY MSGS? requests, including supported standard and compound callsign
  forms and modes A, B, and E. Verify that the final directed header with no
  data produces `RX.INCOMPLETE` with `command_form="bare_query_msgs"`,
  `reason="missing_checksum"`, `structurally_complete=true`, and unverified
  integrity; it must not produce `RX.DIRECTED`.
- [ ] Cover data-bearing QUERY MSGS with a valid checksum, missing checksum,
  and checksum mismatch. Verify that only valid checksummed content is
  verified and that none of these cases receives the bare-command marker.
  Also check incomplete sequences, unresolved identities, and unrelated
  commands for absence of the marker.
- [ ] Verify the installed JS8Modem build on KO4YAW with an actual bare
  QUERY MSGS request and inspect its API event. After the corresponding BBS
  integration is available, verify end-to-end handling and port-card
  authorization in the BBS; record results in the BBS testing records.
  The package has been installed and the service restarted, but this behavior
  has not yet been reported verified.
- [x] Complete CMake builds and CTest on Debian 13 with Hamlib 4.6.2 and
  4.6.5. Both runs passed 10/10 as recorded below.
- [x] Install the supervised build on KO4YAW, validate the retained
  configuration and confirm service startup. See [installation evidence](HANDOFF.md#ko4yaw-evidence).
- [ ] Verify transmitted message text and integrity with an independent receiver.
  WB7TSQ responded to an SNR? query, and WD5EED and WB7TSQ sent possible
  matching ACKs after MSG transmissions. TX.END alone does not confirm remote
  reception; ACKs without message IDs do not independently establish content.
- [ ] Continue production verification of receive and transmit behavior,
  including multi-frame directed messages, integrity classification, SNR
  reports, queue and cancellation events, and recovery from hardware or rig
  interruptions. Record results and any observed defects separately.
- [ ] Before changing audio device configuration, verify the live KO4YAW device
  mapping. The previously configured C-Media devices were `hw:3,0` and
  `plughw:3,0`; their FT-818 labels are historical and that radio is no longer
  in use. Numeric indexes and the actual hardware mapping may change.

The shared Anything Goes BBS JS8 Console receive display was reported verified.
Its detailed testing status belongs in the current BBS checklist and handoff.

## Hamlib recovery and diagnostics

Implemented supervised model 2 operations, bounded reconnect backoff,
idle telemetry retry, release verification and cached health in the API
and monitor. The broader audio and live hardware recovery review remains open.

Offline verification on Debian 13 with JS8Core v2.0.0 and
JS8MODEM_BUILD_TESTS=ON passed all 10 CTest cases with Hamlib 4.6.2
and again with source-built 4.6.5. The timeout test uses a silent local TCP
listener and checks repeated child cleanup. Simulation covers extended
outage, capped retry, failed cleanup, idle retry, unconfirmed release,
failed reopen and recovery without key replay. The dummy model needs
ptt_type=RIG for actual readback with the client cache bypassed.

A separate loopback run against Hamlib 4.6.5 rigctld model 1 with -P RIG,
audio and TX disabled, verified 25 cached health requests without new
attempts, monitor snapshot, unknown PTT on daemon loss and successful
reconnect after daemon replacement. The dummy without simulated PTT
returned -11 during earlier checks. Monitor JavaScript passed node --check.
Live browser rendering, real radio PTT, long-duration resource behavior
and the original daemon stall trigger remain unverified.
