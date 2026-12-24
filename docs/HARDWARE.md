# Linux hardware integration

JS8Modem uses ALSA for mono signed 16-bit audio and supports Hamlib 4.x CAT/PTT or opt-in external audio-triggered VOX. Hardware and transmission are disabled in the default configuration. The TCP API exposes receive events, radio controls and optional transmission lifecycle events.

## Audio

Use `js8modem --list-audio` to list ALSA PCM names. Select explicit input and output names in the configuration. Device names should be verified on the host. ALSA numeric card indexes can change.

The configured sample rate applies to capture and playback. The input adapter reconnects after device errors. Playback is opened when the engine requests it. A playback failure stops the modem, and capture loss prevents or releases application-owned PTT. The adapter estimates sample timing from ALSA buffer delay.

A device may already be in use by another application or audio server. Select an available ALSA PCM appropriate to the service account. User-session audio configuration may be inaccessible to the system service.

## Hamlib

Use `js8modem --list-rigs` to list Hamlib model IDs. The configured model and port determine the connection. Model 2 uses a rigctld server. With a network rig, leave `rig_baud=0` and configure the serial link and PTT method on the existing rigctld service.

The following is a historical ko4yaw rigctld configuration example. Device and service names are labels and do not establish which radio is currently connected. Verify the current installation before using it:

```ini
rig_enabled=true
rig_model=2
rig_port=127.0.0.1:4532
rig_baud=0
```

The address and port are set in `rig_port` and can be changed for another
rigctld endpoint. Additional Hamlib options can be supplied with
`rig_option.NAME=value` when using a direct connection. See
[configuration](CONFIGURATION.md).

These settings are an example and are not enabled by default. Keep the existing service as the CAT device owner. Confirm the audio devices and any competing modem applications before enabling hardware.

The rig adapter polls frequency, mode and PTT, retries disconnected control links, and never replays a queued key-up after reconnect. It attempts to release application-owned PTT on shutdown or failure. If PTT release cannot be confirmed, check the radio locally.

For a queued transmission, the journal reports when PTT is waiting for the first
capture buffer, when a PTT-on command is sent through Hamlib, and whether Hamlib
confirms it. `ALSA capture connected and started` indicates that the capture stream started;
`ALSA capture receiving audio buffers` confirms that a buffer arrived. If PTT remains
unconfirmed, inspect the rigctld service and physical PTT path. The settle interval
begins only after PTT is observed on; it also applies when confirmation arrives
in a later poll.

A JS8Core PTT deadline or readiness-loss abort fails that transmission without
stopping JS8Modem. Other core errors retain fatal handling. `TX.ERROR` reports an
unsuccessful transmission; a queued request does not establish that the radio
keyed or that any signal was transmitted.

In Hamlib mode, transmission remains disabled until `tx_enabled=true` and explicit audio, rig,
callsign and grid settings are present. `TX.START` reflects JS8Core audio
modulation beginning and `TX.END` reflects modem completion. Neither event
confirms receipt by another station.

## External VOX / SignaLink

In `tx_ptt_mode=vox`, no Hamlib rig is used and `rig_enabled` must be false.
The SignaLink detects TX audio and controls the physical PTT connection.
`vox_lead_ms` supplies a pre-frame tone to allow key-up; its correct duration
and the radio's audio/deviation settings must be verified on the actual setup.
The lead tone can itself transmit RF. Keep the VOX output device dedicated to
this modem, since unrelated playback may key the radio. Do not assume audio
card indexes or the radio attached to a named device without checking.

`vox_frequency_hz` is optional operator-entered metadata, not CAT telemetry.
The physical PTT state, radio mode and actual frequency remain unconfirmed;
`TX.START` and `TX.END` do not report a physical PTT or receiver confirmation.
The SignaLink may hold PTT after the output stops. See
[configuration](CONFIGURATION.md#external-audio-triggered-vox) for settings,
capture loss, and restrictions.

## Offline verification

Configure with `-DJS8MODEM_BUILD_TESTS=ON`, build, and run CTest. The tests use an ALSA null PCM, Hamlib's in-process dummy model, and a simulated rig for failure and reconnection checks. They do not connect to a radio or rigctld.
