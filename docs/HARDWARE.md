# Linux hardware integration

JS8Modem uses ALSA for mono signed 16-bit audio and Hamlib 4.x for CAT and PTT. Hardware and transmission are disabled in the default configuration. The TCP API exposes receive events, radio controls and optional transmission lifecycle events.

## Audio

Use `js8modem --list-audio` to list ALSA PCM names. Select explicit input and output names in the configuration. Device names should be verified on the host. ALSA numeric card indexes can change.

The configured sample rate applies to capture and playback. The input adapter reconnects after device errors. Playback is opened when the engine requests it. A playback failure stops the modem, and capture loss prevents or releases application-owned PTT. The adapter estimates sample timing from ALSA buffer delay.

A device may already be in use by another application or audio server. Select an available ALSA PCM appropriate to the service account. User-session audio configuration may be inaccessible to the system service.

## Hamlib

Use `js8modem --list-rigs` to list Hamlib model IDs. The configured model and port determine the connection. Model 2 uses a rigctld server. With a network rig, leave `rig_baud=0` and configure the serial link and PTT method on the existing rigctld service.

For ko4yaw, the reported service is `rigctld-710.service`, using model 2009, `/dev/FT-818-CAT`, 4800 baud, RTS PTT and TCP port 4532. The JS8Modem connection settings for that service are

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

Transmission remains disabled until `tx_enabled=true` and explicit audio, rig,
callsign and grid settings are present. `TX.START` reflects JS8Core audio
modulation beginning and `TX.END` reflects modem completion. Neither event
confirms receipt by another station.

## Offline verification

Configure with `-DJS8MODEM_BUILD_TESTS=ON`, build, and run CTest. The tests use an ALSA null PCM, Hamlib's in-process dummy model, and a simulated rig for failure and reconnection checks. They do not connect to a radio or rigctld.
