# Configuration

The default path is `/etc/js8modem/js8modem.conf`. Supply another path with `--config PATH`. Validate it without opening hardware using `--check-config`.

The format is one `key=value` per line. Blank lines and lines beginning with `#` or `;` are ignored. Whitespace around values is allowed. Unknown or duplicate keys and invalid values produce an error. Inline comments are unsupported.

| Key | Default | Accepted values |
| --- | --- | --- |
| sample_rate_hz | 48000 | 12000, 24000, 44100, 48000 |
| log_level | info | debug, info, warn, error; debug adds API request, receive event and decoded frame metadata to the journal |
| audio_enabled | false | true, false |
| audio_latency_us | 100000 | 1000 through 2000000 microseconds |
| audio_input_device | empty | Explicit ALSA PCM name |
| audio_output_device | empty | Explicit ALSA PCM name |
| rig_enabled | false | true, false |
| rig_model | 2 | Positive Hamlib model ID |
| rig_port | empty | Hamlib device path or network address |
| rig_baud | 0 | 0 for backend default, or serial baud rate |
| rig_option.NAME | omitted | Hamlib configuration token and value |
| rig_poll_ms | 1000 | 100 through 60000 |
| reconnect_ms | 5000 | 500 through 300000 |
| rig_reconnect_max_ms | 120000 | 500 through 600000, effective minimum is reconnect_ms |
| rig_network_timeout_ms | 10000 | 500 through 60000 per model 2 helper request, including open and close |
| ptt_settle_ms | 250 | 0 through 5000 milliseconds after PTT confirms on, before TX readiness is reported |
| api_enabled | false | true, false |
| api_bind | required when enabled | Numeric IPv4 address of the listening interface |
| api_port | required when enabled | 1 through 65535 |
| api_token | empty | Empty or at least 16 characters |
| api_max_clients | 32 | 1 through 1024 |
| api_max_line_bytes | 65536 | 256 through 1048576 |
| api_max_output_bytes | 262144 | 1024 through 16777216 per client |
| api_pending_frames | 1024 | 1 through 65536 |
| station_callsign | empty | JS8 station callsign; required for TX |
| station_grid | empty | 4, 6, 8 or 10-character Maidenhead locator; required for TX |
| mode_speeds | A,B,E | Comma-separated unique A, B and E |
| tx_audio_frequency_hz | 1500 | 100 through 4000 Hz |
| tx_delay_s | 0 | 0 through 30 seconds |
| tx_enabled | false | true, false; enabling requires audio, station identity, API and an appropriate PTT mode |
| tx_ptt_mode | hamlib | `hamlib` or `vox`; defaults to existing Hamlib behavior |
| vox_lead_ms | 300 | 0 through 5000 ms; used only in VOX mode |
| vox_frequency_hz | 0 | Manually configured radio dial frequency in Hz; 0 means unknown; used only in VOX mode |
| tx_queue_limit | 16 | 1 through 256 waiting requests |
| assembly_frequency_tolerance_hz | 5 | 0 through 50 |
| assembly_timeout_grace_ms | 5000 | 0 through 60000 |
| assembly_max_buffers | 128 | 1 through 4096 |
| assembly_max_frames | 128 | 1 through 1024 per message |
| assembly_max_text_bytes | 4096 | 1 through 65536 |
| assembly_seen_frames | 2048 | 1 through 65536 |
| assembly_retention_ms | 120000 | 65000 through 3600000 |

Omitted keys use the defaults. The API defaults to disabled when
`api_enabled` is omitted. The packaged configuration explicitly enables
the loopback listener. Set `api_bind` and `api_port` to select the
listening address and port. No network endpoint is selected by the executable.

Use `rig_option.NAME=value` for additional Hamlib settings supported by the
selected model. For example, `rig_option.serial_parity=None` sets a serial
option on a direct connection. Use `rig_port` and `rig_baud` for the
`rig_pathname` and `serial_speed` tokens. For a rigctld connection, set
the address and port in `rig_port`. Serial and PTT settings owned by the
rigctld service remain configured in that service.

`mode_speeds` selects startup modes. A station locator longer than six
characters is reduced to its first six characters when JS8Core builds a
compound identity frame. API mode and offset controls apply only
until restart. `tx_enabled` defaults to false and requires explicit audio input
and output, callsign and grid. In the default Hamlib mode a rig endpoint is also
required. `tx_queue_limit` bounds waiting transmission requests.

### External audio-triggered VOX

VOX is optional and intended for audio-triggered interfaces such as a
SignaLink. Existing configurations use `tx_ptt_mode=hamlib` when omitted;
`vox_lead_ms` and `vox_frequency_hz` have no effect in Hamlib mode. To opt in,
set `tx_ptt_mode=vox` and `rig_enabled=false`; mixed CAT plus VOX is not
supported. Configure dedicated ALSA input and output devices, `audio_enabled`,
the API, station identity, and `tx_enabled` separately. The same radio cannot
be safely shared with another application without explicit coordination.

`vox_lead_ms` configures the JS8Core pre-frame audio tone. The 300 ms default
is an unverified starting value, not a guaranteed keying time. Measure it with
the actual interface and radio. The tone itself can key and transmit before the
message frame, and can defer a frame to the next slot if there is insufficient
lead time. A value of 0 disables the lead tone. `vox_frequency_hz` is
optional operator-supplied metadata, not a radio reading; zero means unknown.
Changing the radio frequency manually does not update it.

VOX TX requests fail with `audio_capture_not_ready` when capture has not
provided a buffer in the last two seconds. If capture fails or stalls for over
two seconds during VOX playback, output reports an
error and the current process follows the existing fatal playback-error path;
the service may restart. There is no automatic retransmission. Audio already
buffered and the interface's VOX hang time can outlast a stop request. No
software feedback establishes that the SignaLink or radio keyed, unkeyed, or
transmitted RF. Use a dedicated playback device and verify the physical path.

Assembly tolerance controls how close audio offsets must be to associate
frames. Wider tolerances increase the chance of ambiguous signals. Timeout
grace is added to two submode periods. Retention controls both duplicate
history age and acceptable decode timestamp age. Enabling audio requires both PCM names. Enabling rig control requires a port. Transmission requires audio; Hamlib mode additionally requires rig control.

Logs go to standard error in UTC. Under systemd, both output streams are sent to
the journal with identifier `js8modem`. Set `log_level=debug`, restart the
service, and follow activity with `journalctl -fu js8modem`. Debug records omit
API tokens and decoded message text. See [hardware integration](HARDWARE.md)
for device selection and the ko4yaw rigctld example.

Non-loopback binding requires a token. See the [API reference](API.md) for authentication and secure access.

## Browser monitor

The optional browser monitor is read-only and disabled by default. Add these
settings to an existing configuration; no other settings need to be replaced:

```ini
monitor_enabled=true
monitor_bind=0.0.0.0
monitor_port=18083
monitor_allow=127.0.0.1/32,192.168.2.0/24
```

`monitor_bind` is the numeric IPv4 interface address; `0.0.0.0` listens on
all IPv4 interfaces. `monitor_allow` is a comma-separated list of IPv4
addresses or CIDR networks allowed to connect, checked against the direct peer
address. The default is `127.0.0.1/32` and does not permit LAN access. Choose a
free port from 1 through 65535. Changes require a service restart. Open
`http://<modem-host-address>:18083/` from an allowed device.

The traffic panel includes received frames and assembly observations, and
transmission lifecycle events when the TCP API is enabled. The monitor has no
login or encryption: every allowed address can see decoded
traffic and logs. Use a trusted network or secure tunnel; do not expose it to
the Internet. An IPv4 allowlist is not user authentication. The browser monitor
is separate from the authenticated TCP API and cannot issue modem commands.

The spectrum and waterfall show received audio frequencies up to 4 kHz, using
JS8Core spectrum snapshots. The displayed USB RF value is the rig dial
frequency plus the current default TX audio offset; it is not a wideband RF
spectrum and does not account for LSB or other rig modes. Frame and log history
is bounded and can drop under load or while a browser is paused. Browser logs
follow `log_level`; use `log_level=debug` for debug messages. The monitor does
not read historical journal entries.

Rig reconnect waits start at `reconnect_ms` and double up to the maximum,
including a one-minute step when crossing that threshold. Defaults give
5, 10, 20, 40, 60 and 120 seconds. Pending PTT release bypasses this backoff.
Audio capture continues to use the fixed reconnect interval. Existing
configuration files may omit both new keys. Allow enough network time for
the whole rig handshake or a combined frequency, mode and PTT poll.
See HARDWARE.md for recovery behavior and safety limits.
