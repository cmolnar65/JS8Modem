# JS8Modem development TODO

This is a starting inventory based on the current source, documentation, and
the December 24, 2026 handoff. Candidate enhancements below are not approved
requirements. Add previously agreed roadmap items when their details are
available, and update this file as work is completed. Do not modify the pinned
JS8Core submodule as part of JS8Modem work.

## Development candidates

- [ ] Review directed-message assembly behavior for frequency collisions,
  delayed or out-of-order decodes, missing slots, and ambiguous frame
  associations; identify safe improvements and maintain the distinction between
  verified messages and unverified observations. Do not reconstruct missing text.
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

## Outstanding verification

- [ ] Verify JS8Net-style waterfall colors and adaptive noise-floor scaling on
  KO4YAW, including quiet conditions and strong signals. Confirm the spectrum
  remains readable across input levels. The browser monitor was installed and
  reported running on KO4YAW; this palette update remains unverified.

- [ ] Build the browser monitor on a provisioned host and add/run focused
  regression checks when authorized: configuration and CIDR validation,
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
- [ ] Verify reception of a JS8Modem transmission by another station or an
  independent receiver. The logged heartbeat reached TX.END and PTT released,
  but TX.END alone does not confirm remote reception.
- [ ] Continue production verification of receive and transmit behavior,
  including multi-frame directed messages, integrity classification, SNR
  reports, queue and cancellation events, and recovery from hardware or rig
  interruptions. Record results and any observed defects separately.
- [ ] Before changing audio device configuration, verify the live KO4YAW device
  mapping. The previously working FT-818 path was the C-Media device on ALSA
  card 3, but numeric indexes may change.

The shared Anything Goes BBS JS8 Console receive display was reported verified.
Its detailed testing status belongs in the current BBS checklist and handoff.
