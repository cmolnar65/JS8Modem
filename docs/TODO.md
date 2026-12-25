# JS8Modem development TODO

This inventory records candidate work and outstanding verification as of the
December 25, 2026 handoff. Candidate enhancements are not approved requirements;
start work only when requested. Update this file as work is completed. Do not
modify the pinned JS8Core submodule as part of JS8Modem work.

## Development candidates

- [ ] Verify the directed-assembly settling and collision changes under real
  decoder timing and overlapping signals. The bounded two-second settling
  interval cannot catch later conflicts; identical nearby signals may be
  indistinguishable. Out-of-order and missing slots remain conservatively
  rejected; evaluate reordering only if decoder timing evidence warrants it.
- [ ] Review visibility and handling of dropped receive frames and slow API
  clients under load; determine whether additional diagnostics or recovery
  are needed.
- [ ] Evaluate recovery and operator diagnostics for audio playback failures,
  capture loss, rig disconnects, and PTT release failures. Preserve safe PTT
  behavior and existing recoverable-error handling.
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
The complete CMake build and CTest suite were not run. No on-air or production
verification of this change has been reported.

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

- [ ] Verify directed assembly on KO4YAW with actual decoder timing and, when
  authorized, independent stations: normal messages, near-frequency collisions,
  conflicting final and earlier slots, delayed decodes, missing slots, and
  continued operation after ambiguous observations. Confirm two-second event
  latency is acceptable to existing BBS and other API clients. Record any
  conflicts arriving after the grace period and any defects separately.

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
- [ ] Run the complete CMake build and CTest suite in a suitable environment;
  the full suite was not run in the previous assistant workspace.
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
