# Configuration

The default path is `/etc/js8modem/js8modem.conf`. Supply another path with `--config PATH`. The file must exist. Validate it without starting the engine using `--check-config`.

The format is one `key=value` per line. Blank lines and lines beginning with `#` or `;` are ignored. Whitespace around values is allowed. Unknown or duplicate keys and invalid values produce an error with the line number. Inline comments are unsupported.

| Key | Default | Accepted values |
| --- | --- | --- |
| sample_rate_hz | 48000 | 12000, 24000, 44100, 48000 |
| log_level | info | debug, info, warn, error |

Omitted keys use the defaults. The sample rate configures the engine only. Phase 1 does not open an audio device.

Logs are written to standard error in UTC. Under systemd they are available through `journalctl -u js8modem`.
