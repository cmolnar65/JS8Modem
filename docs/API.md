# TCP API

The API uses UTF-8 JSON objects separated by newlines over TCP. Version 1 is
selected explicitly in each request. A connection can issue multiple requests.
The server replies with the same `id` and sends subscribed events on that
connection. No subscriptions are active initially.

## Connection and access

The default listener is `127.0.0.1:18082`. Set `api_enabled=false` to disable it.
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
| MODEM.GET_STATUS | `{}` | Engine and API state, hardware configuration flags, uptime, client and frame counters |
| SUBSCRIBE | `{"events":["RX.FRAME"]}` | Current subscriptions |
| UNSUBSCRIBE | `{"events":["RX.FRAME"]}` | Current subscriptions |

An example subscription is shown below.

```json
{"version":1,"type":"SUBSCRIBE","id":2,"payload":{"events":["RX.FRAME","RX.ACTIVITY","RX.SPOT"]}}
```

Unsupported versions, requests and event names produce errors. Subscription
changes are applied only after all requested event names are validated.
Connections are limited to 32 clients, input lines to 65536 bytes and each
client's queued output to 262144 bytes. A client exceeding these limits is
disconnected. Decoded frames may be dropped if the bounded modem event queue
is full or contended. The status response reports dropped frames.

## Receive events

| Event | Meaning |
| --- | --- |
| RX.FRAME | One decoded frame, with original packed payload and classification |
| RX.ACTIVITY | Metadata for a decoded frame |
| RX.SPOT | A callsign observed in a heartbeat or standard directed header |

`RX.FRAME` for slotted JS8 includes `packed`, `type_bits`, `classification`,
`first`, `last`, `fast_data`, `source`, `destination`, `callsign`, `command`,
`command_id`, `grid`, `content`, `parts`, `subtype`, `extra`, and `bits3`.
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

Frame boundaries and decoded commands do not establish a complete or verified
message. `message_integrity` is always `not_checked` at this stage. Directed
assembly, message checksums, `RX.DIRECTED`, `RX.INCOMPLETE` and `RX.BUFFER`
are reserved for Phase 4 and are not advertised or emitted. Transmission and
radio control are not exposed in this API stage. Clients should use capability
discovery before relying on additional operations.
