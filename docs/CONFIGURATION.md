# Configuration

The default path is `/etc/js8modem/js8modem.conf`. Supply another path with `--config PATH`. Validate it without opening hardware using `--check-config`.

The format is one `key=value` per line. Blank lines and lines beginning with `#` or `;` are ignored. Whitespace around values is allowed. Unknown or duplicate keys and invalid values produce an error. Inline comments are unsupported.

| Key | Default | Accepted values |
| --- | --- | --- |
| sample_rate_hz | 48000 | 12000, 24000, 44100, 48000 |
| log_level | info | debug, info, warn, error |
| audio_enabled | false | true, false |
| audio_input_device | empty | Explicit ALSA PCM name |
| audio_output_device | empty | Explicit ALSA PCM name |
| rig_enabled | false | true, false |
| rig_model | 2 | Positive Hamlib model ID |
| rig_port | empty | Hamlib device path or network address |
| rig_baud | 0 | 0 for backend default, or serial baud rate |
| rig_poll_ms | 1000 | 100 through 60000 |
| reconnect_ms | 5000 | 500 through 300000 |
| api_enabled | true | true, false |
| api_bind | 127.0.0.1 | Numeric IPv4 address |
| api_port | 18082 | 1 through 65535 |
| api_token | empty | Empty or at least 16 characters |

Omitted keys use the defaults. Enabling audio requires both PCM names. Enabling rig control requires a port. Transmission requires audio and rig control.

Logs go to standard error in UTC. Under systemd use `journalctl -u js8modem`. See [hardware integration](HARDWARE.md) for device selection and the ko4yaw rigctld example.

Non-loopback binding requires a token. See the [API reference](API.md) for authentication and secure access.
