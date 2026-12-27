# TCP API

The API uses UTF-8 JSON objects separated by newlines over TCP. Version 1 is
selected explicitly in each request. A connection can issue multiple requests.
The server replies with the same `id` and sends subscribed events on that
connection. No subscriptions are active initially.

## Connection and access

The packaged configuration listens on `127.0.0.1:18082`. Set `api_enabled=false` to disable it.
`api_bind` accepts a numeric IPv4 address. A non-loopback address requires an
`api_token` of at least 16 characters. Setting a token also requires
authentication on loopback connections. Keep the configuration readable only
by the administrator and the service account or its designated group.

Send `AUTH` with `{"token":"YOUR_TOKEN"}` in the payload before any other
request when a token is configured. Tokens and traffic are plaintext on TCP.
Use a secure tunnel or encrypted network for remote access. Avoid exposing the
listener directly to the Internet.

## Messages

A request has the following form.

```json
{"version":1,"type":"MODEM.GET_STATUS","id":"status-1","payload":{}}
```

The response has `type` set to `RESPONSE` and a request-specific payload.
Errors use `type` set to `ERROR` and a payload containing `code` and `message`.
The `id` may be a string, integer or null. Events have a null ID.

| Request | Payload | Result |
| --- | --- | --- |
| AUTH | `{"token":"..."}` | Authentication result |
| PING | `{}` | Pong |
| MODEM.GET_CAPABILITIES | `{}` | Supported versions, requests, events and feature availability |
| MODEM.GET_STATUS | `{}` | Engine and API state, hardware flags, uptime, queue and frame counters |
| TX.SEND | See below | Queue a message using a correlation `request_id` |
| TX.CANCEL | `{"request_id":"..."}` | Cancel a queued or active request |
| TX.GET_STATUS | `{}` | Instance and consistent managed TX workload snapshot |
| RIG.GET_HEALTH | `{}` | Cached rig connection, retry, error and PTT diagnostics |
| RIG.GET_STATUS | `{}` | Latest online state, frequencies, mode and PTT state |
| RIG.GET_FREQ | `{}` | Latest receive frequency |
| RIG.SET_FREQ | `{"frequency_hz":7078000}` | Queue a rig frequency change |
| MODE.GET_SPEED | `{}` | Current enabled JS8 speeds |
| MODE.SET_SPEED | `{"speeds":["A","B"]}` | Set speeds for this process |
| MODEM.GET_OFFSET | `{}` | Current TX audio offset |
| MODEM.SET_OFFSET | `{"audio_frequency_hz":1500}` | Set offset for this process |
| STATION.GET_CALLSIGN | `{}` | Configured station callsign |
| STATION.GET_GRID | `{}` | Configured station grid |
| SUBSCRIBE | `{"events":["RX.FRAME"]}` | Current subscriptions |
| UNSUBSCRIBE | `{"events":["RX.FRAME"]}` | Current subscriptions |

An example subscription is shown below.

```json
{"version":1,"type":"SUBSCRIBE","id":2,"payload":{"events":["RX.FRAME","RX.ACTIVITY","RX.SPOT"]}}
```

Unsupported versions, requests and event names produce errors. Subscription
changes are applied only after all requested event names are validated.
The packaged configuration limits connections to 32 clients, input lines to
65536 bytes and each client's queued output to 262144 bytes. Adjust
`api_max_clients`, `api_max_line_bytes`, `api_max_output_bytes` and
`api_pending_frames` in the configuration file. A client exceeding these limits is
disconnected. Decoded frames may be dropped if the bounded modem event queue
is full or contended. The status response reports dropped frames.

## Receive events

| Event | Meaning |
| --- | --- |
| RX.FRAME | One decoded frame, with original packed payload and classification |
| RX.ACTIVITY | Metadata for a decoded frame |
| RX.SPOT | A callsign observed in a heartbeat or standard directed header |
| RX.BUFFER | Assembly progress for a candidate |
| RX.DIRECTED | Complete directed message with a valid protocol checksum |
| RX.INCOMPLETE | Rejected, incomplete or unverifiable directed candidate |

`RX.FRAME` for slotted JS8 includes `packed`, `type_bits`, `classification`,
`first`, `last`, `fast_data`, `source`, `destination`, `callsign`, `command`,
`command_id`, `grid`, `content`, `reported_snr_db`, `parts`, `subtype`, `extra`, and `bits3`.
For SNR and HEARTBEAT SNR commands, `reported_snr_db` is the signed integer
carried in the directed frame, and `content` contains its formatted value. It is
null when no report is present. It is distinct from `snr_db`, the receiving
modem’s measurement of this frame. Assembled observations also expose
`reported_snr_db` and include the formatted report in `text`; their integrity
classification is unchanged.
Unavailable strings are empty and unavailable numeric fields are null.
Classification is one of `heartbeat`, `compound`, `compound_directed`,
`directed`, `data`, `fast_data` or `unknown`. A compound callsign may
require surrounding frames to determine its role. The original `parts` retain
upstream unpacker placeholders.

Metadata includes `observed_at` in UTC, `core_utc` as supplied by JS8Core,
`snr_db`, `offset_hz`, `dt_seconds`, `mode` and `mode_name`. Modes A, B
and E have core values 0, 1 and 4. `observed_at` is the local event receipt
time, not a reconstructed transmission slot. The separate JS8-80/160 event
format includes `payload_hex`, `is_final` and the mode name instead of the
slotted packed frame fields.

## Directed assembly

The modem correlates frames by submode, audio offset (within
`assembly_frequency_tolerance_hz` of the initial frame, default 5 Hz)
and consecutive UTC slots. Slot times are inferred from
JS8Core's HHMMSS decode-scheduling timestamp and the submode period. UTC
midnight rollover is handled. Repeated identical decodes in the same slot
are ignored. Conflicting frames, gaps, out-of-order frames, unresolved
callsigns and timeouts prevent verified completion. Buffers and retained
duplicates are bounded.

Completed candidates are held for two seconds after the final decode before
an `RX.DIRECTED` or structurally complete `RX.INCOMPLETE` event is emitted.
This gives subsequent decoder passes time to report conflicting payloads in
any slot belonging to that candidate. This applies to the directed, compound
and data classifications used by assembly; it is not a general collision
detector for every decoded frame type. A conflicting slot invalidates the
affected candidate and remains ambiguous while its bounded observations are
retained. A conflict in an older slot does not by itself discard a newer
candidate that did not use that slot. The pending-completion queue is bounded
by `assembly_max_buffers`; eviction emits an unverified `buffer_limit` event.
The API worker's polling and load may add latency beyond the two seconds.

This grace period is not a decoder completion guarantee. A conflict reported
after the candidate has been emitted cannot retract it, and identical nearby
decodes cannot always be distinguished from repeated passes. The assembler
does not infer sender identity from the checksum. Events may be lost on process
shutdown before the pending interval ends.

`RX.BUFFER` reports the current source, destination, command, mode,
offset, first and last inferred slot times, frame count and whether a header
has arrived. These fields may be empty until resolved.

`RX.DIRECTED` includes `source`, `destination`, `command`, `command_id`,
`text`, `mode`, `offset_hz`, `first_slot_utc`, `last_slot_utc`,
`frame_count` and `frames` containing the original frame records.
The checksum suffix is removed from `text`. The `integrity` object contains
`status="verified"`, `verified=true`, `checksum_bits` and `checksum`.
Only commands with an applicable, successfully validated checksum produce
this event. A checksum detects corruption and does not authenticate the sender.

`RX.INCOMPLETE` includes a `reason`, `structurally_complete` and
`integrity.verified=false`. Reasons include missing slots, conflicting
frames, unresolved callsigns, timeout, missing checksum, checksum mismatch
and `integrity_not_available`. A structurally complete command such as
ACK has no message checksum and is reported with
`structurally_complete=true` and `reason="integrity_not_available"`.
Applications should treat these diagnostics as unverified observations.
Frame-level decoding alone does not establish message integrity.

A structurally complete directed command with no applicable message-level
checksum, including SNR?, retains `reason="integrity_not_available"` and
adds `command_form="checksumless_command"`. The event remains
`RX.INCOMPLETE` with `structurally_complete=true` and
`integrity.verified=false`; it is not an `RX.DIRECTED` event. This marker
is not used for missing or mismatched required checksums or incomplete
assembly. It describes decoded frame structure, not proof of sender identity
or protection against undetected corruption.

For `@ALLCALL` destinations and directed `YES` responses, the optional
`assembly_detail` field provides more context alongside the existing reason.

| Detail | Interpretation |
| --- | --- |
| `header_only` | Assembly stopped before a body was recovered. Check the reason for timeout, conflict or missing slots. |
| `partial_body` | Assembly stopped after part of the body arrived. |
| `complete_without_crc` | The command has no applicable message checksum. A complete `YES -10 (27M)` can have this status. |
| `bad_crc` / `missing_crc` | A required checksum failed or was unavailable. |
| `bare_query_msgs` | Final mailbox inquiry header with no body. See the structural checks below. |

A complete `@ALLCALL QUERY CALL W1ABC?` uses command 13 and a 16-bit
checksum. A header alone cannot identify the target. Clients must never
infer it from later stations' replies. The modem does not initiate replies.
The client owns participation, cooldowns and mailbox policy. These fields
are diagnostic only and do not change the v1 event types.

Resolved destinations may be station callsigns, built-in JS8 groups, or
valid custom group names. This is address validation only: group membership,
authorization and responses are client application policy.

For a bare QUERY MSGS / QUERY MSGS? request, the assembler can observe a
resolved directed header marked as the final frame, with no data frames.
Such an `RX.INCOMPLETE` event includes the additive field
`command_form="bare_query_msgs"`. For compatibility its existing
`reason="missing_checksum"` is retained; `structurally_complete=true` and
`integrity.verified=false` describe the observed form, not checksum-verified
content. This field is not emitted for data-bearing requests, missing or
mismatched checksums in received data, unresolved identities, or incomplete
frame sequences. It does not authenticate the sender or prove the sender's
original intent if frame flags or other transmitted information were corrupted.
Clients may explicitly recognize this form while continuing to reject other
`missing_checksum` and all `checksum_mismatch` events.

JS8 frames have no sequence number for individual data chunks. The modem
requires consecutive slots and a matching checksum for verified completion.
It does not reconstruct missing text. Frequency collisions or delayed decodes
can cause a valid message to be rejected.

## Transmission and controls

TX is disabled by default. Enable it only after audio, station identity, and
the selected Hamlib or external VOX configuration have been supplied. `TX.SEND` requires a unique
`request_id` and non-empty `text`; optional fields are `selected_call`, `mode`
(`A`, `B` or `E`), `audio_frequency_hz`, `tx_delay_s`, `force_identify` and
`force_data`. Requests enter a bounded FIFO queue. A response with
`accepted=true` means only that the modem queued the request.

Before queueing, the modem uppercases ASCII letters in `text` and
`selected_call`, like the JS8Call transmit editor. Supported printable ASCII
characters, including `!`, `,`, and spaces, are preserved; control characters
(including newlines and tabs), DEL, and non-ASCII/UTF-8 are rejected with an
`ERROR` response whose code is `unsupported_character`. No request is queued
in that case. Clients should handle this error; older clients sending only
supported text need no API changes. The browser's `TX.MESSAGE` shows normalized
text. Normalization also applies with `force_data`; when both force flags are
set, `force_data` takes precedence as before.

JS8Core parses station and selected-call headers and strips the separator and
leading spaces from buffered command bodies as before; spaces within a body
are retained when representable. Checksums are computed on the normalized
body passed to the encoder. The modem decodes the generated data frames before
transmission and rejects a directed body or forced-data payload if it does not
match the expected encoded text and checksum. A request accepted into the
queue can therefore subsequently produce `TX.ERROR` with reason
`message_cannot_be_encoded_losslessly`; no transmission is started for that
request. For example, forced data beginning with the modem's own callsign and
a colon is rejected because the pinned JS8Core would strip that prefix. Other
existing encoding failures remain `message_cannot_be_encoded`.

The JS8Core `@APRSIS` exception remains in effect: `MSG` and `MSG TO:` data
addressed to `@APRSIS` do not get a message-level checksum. Bare commands and
other checksum-less messages also remain unverified; a checksum does not
establish sender identity or remote delivery.

Station locators longer than six characters are reduced to six characters
when JS8Core creates a compound identity frame.

Subscribe to `TX.QUEUED`, `TX.START`, `TX.FRAME`, `TX.END`, `TX.CANCEL` and
`TX.ERROR`. Each event includes the `request_id`. `TX.START` is emitted after
JS8Core reports audio modulation active. `TX.FRAME` contains packed frame data
and flags, indexed from zero. `TX.END` reports modem completion. Its
`remote_delivery` value is `unknown`; modem completion is not a remote
acknowledgement. Active cancellation stops the core transmission. Queued
cancellation removes the request before start.

`RIG.SET_FREQ` acknowledges acceptance by the rig worker, not confirmation
that hardware has settled. Query rig status to read the latest reported state.
Mode and offset changes apply to the current process and are restored from
configuration after restart. Capability discovery reports whether TX is enabled.

## External VOX status

Capability discovery and modem/TX status include `tx_ptt_mode`, `hamlib` or
`vox`. In VOX mode no rig adapter is connected: `RIG.GET_STATUS` and
`RIG.GET_FREQ` report `online=false`, radio frequency fields null, `ptt=null`,
`ptt_source="unavailable"`, and `frequency_source` as `configured` or
`unavailable`. `configured_frequency_hz` is optional operator-provided metadata,
not a radio reading. Rig frequency changes remain unavailable. In VOX mode
`TX.GET_STATUS` also reports `physical_ptt=null`, capture freshness and the
configured frequency.
The browser labels this frequency unconfirmed.

VOX audio requires a capture buffer within the preceding two seconds before a
request starts; otherwise TX.ERROR
reports `audio_capture_not_ready` and the request is not automatically retried.
A loss of capture during VOX playback causes a playback error and follows the
existing fatal playback-error handling. The modem cannot confirm physical PTT
keying or release, the VOX hang time, actual radio frequency, or remote receipt.
`TX.START`, `TX.END` and `TX.GET_STATUS` do not establish those outcomes.
Existing Hamlib rig responses and behavior are retained.

## TX recovery status

`TX.GET_STATUS` is a read-only version-1 request. It follows the same access
and authentication rules as other requests, and is advertised by
`MODEM.GET_CAPABILITIES`. Existing `MODEM.GET_STATUS` fields, including
`tx_queued`, and the TX lifecycle events retain their existing meanings. Older
servers do not advertise this request; clients must treat its absence or an error
as unknown status rather than infer idleness from `tx_queued` and PTT.

```json
{"version":1,"type":"TX.GET_STATUS","id":"tx-status-1","payload":{}}
```

A response payload has this shape (the instance ID is an example):

```json
{
  "instance_id": "0123456789abcdef0123456789abcdef",
  "generation": 18,
  "state": "waiting",
  "idle": false,
  "engine_running": true,
  "core_transmitting": true,
  "tx_enabled": true,
  "tx_ptt_mode": "hamlib",
  "stopping": false,
  "active": {"request_id": "bbs-42", "phase": "waiting"},
  "queued_request_ids": ["bbs-43"]
}
```

`instance_id` is a randomly generated 128-bit identifier, encoded as 32 hex
characters. It is stable for the lifetime of the JS8Modem process, including an
API client reconnect, and changes with overwhelming probability when the
process restarts. `generation` is a process-local counter incremented for
tracked workload, phase, engine-running and shutdown transitions. It is not a
clock, durable sequence, lease, or guarantee that no unobserved core transition
occurred between reads.

`active` is null or contains the request ID and the worker's last observed
phase: `starting` (removed from the queue and being prepared), `waiting`
(accepted by the core; audio start has not yet been observed), `transmitting`
(audio start was observed), `cancelling` (cancellation or shutdown requested),
or `stopping` (the worker is finalizing a completed or failed request).
`queued_request_ids` contains all waiting request IDs in FIFO order, without
message text. `state` is the active phase when active, `queued` when there is
only queued work, `untracked` when the core reports TX active without a
tracked active request, `idle` when no tracked work or core TX is observed, or
`unavailable` when the engine is not running or the API is stopping. If
unavailable, the active and queued fields may still contain work. `idle` is true
only for `state="idle"`; it does not mean TX is enabled or ready to accept a
request. `core_transmitting` is a sampled core TX flag, or null when unavailable.

The active request, phase, queued IDs, generation and engine-running state are
captured under the same lock used for workload transitions. The core TX flag is
sampled while that lock is held, but is maintained independently by JS8Core.
A phase reflects the worker's latest observation and can lag the hardware or
core state; any active phase must be treated as non-idle. Once the lock is
released a request can arrive or a state can change immediately, even before the
response reaches a client. A client requiring exclusive idle time must
coordinate all TX producers; this read does not reserve the transmitter.

`idle` means only that no JS8Modem-managed work or core TX was observed at the
snapshot. PTT and radio operations are asynchronous; it does **not** confirm
that physical PTT is off or that an unkey has completed. `RIG.GET_STATUS`
reports the latest rig observation separately, which can be stale or unavailable
and is not atomic with this snapshot. Neither API guarantees hardware safety
against other rig controllers. Clients must apply their own recovery policy and
handle unknown or unavailable conditions conservatively.

A changed instance ID does not say whether an earlier request was transmitted,
completed, or received remotely. Request IDs are retained only while queued or
active and can be reused after completion. Absence from a snapshot is not a
receipt, replay decision, or proof of non-transmission. No message text,
credentials, or tokens are included in this status.

## Browser monitor

The optional read-only browser monitor is a separate HTTP listener, not an
extension of this JSON TCP protocol. Its network allowlist and operational
limits are documented in [configuration](CONFIGURATION.md#browser-monitor).

## Rig health

`RIG.GET_HEALTH` takes an empty object and returns a cached snapshot without
contacting the rig. It is advertised in MODEM.GET_CAPABILITIES. The monitor
uses the same object under `rig_health` in its snapshot.

- `connection_state` is disabled, connecting, connected, offline, retry_wait,
  prolonged_outage, release_pending or stopped. Check `release_pending` even
  while connecting. `online` indicates a valid published rig state.
- `connection_attempts`, `successful_connections`, `transient_reads` and
  `cleanup_errors` count events during adapter lifetime. A connection needs
  a successful first poll. `consecutive_failures` resets after stable recovery.
- `connection_age_ms`, `last_attempt_age_ms`, `last_successful_poll_age_ms`,
  `last_error_age_ms` and `next_retry_ms` use monotonic time and are null
  when unavailable. Retry time excludes any operation still in progress.
- `last_error` retains the last failure description after recovery. It starts
  null. `last_error_code` is a negative Hamlib result, positive system error,
  or zero when unspecified. `last_error_duration_ms` measures the failed
  operation (a full read can include frequency, mode and PTT).
- `ptt` is null when `ptt_confirmed` is false, including VOX, offline and
  pending confirmation. This is the last reported state. Check poll age
  before using it. Physical release and message delivery require independent
  verification. Client TX recovery policy remains with the BBS.
