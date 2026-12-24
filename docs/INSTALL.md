# Installation and upgrades

## Ubuntu package

Build on the target Ubuntu release and architecture, or use a compatible build environment. Install build tools with `sudo apt install build-essential cmake dpkg-dev file pkg-config libasound2-dev libhamlib-dev nlohmann-json3-dev`. Start from a source checkout with the pinned JS8Core submodule initialized.

Set `PACKAGE_VERSION` to the Debian package version you intend to use. The project does not assign a release version during development.

```bash
cmake -S . -B build-package -DCMAKE_BUILD_TYPE=Release \
  -DJS8MODEM_PACKAGE_VERSION="${PACKAGE_VERSION:?Set PACKAGE_VERSION first}"
cmake --build build-package --parallel 2
(cd build-package && cpack -G DEB)
sudo apt install ./build-package/js8modem_*.deb
```

When another Hamlib installation is present under `/usr/local`, pass
`-DJS8MODEM_HAMLIB_PKGCONFIG_DIR=/usr/lib/x86_64-linux-gnu/pkgconfig`
to CMake on Ubuntu amd64. This selects the distribution's Hamlib metadata,
headers and library. Use a fresh build directory after changing the selection.
Verify the resulting library path with `ldd build-ubuntu/js8modem` when using
that build directory.

Install only the intended package if the directory contains multiple .deb files. A local package install does not configure an APT repository.

The package installs the executable in `/usr/bin`, the configuration in `/etc/js8modem/`, the systemd unit in `/usr/lib/systemd/system/`, and documentation in `/usr/share/doc/js8modem/`. Installation reloads systemd when available. It does not enable or start the service.

## Service

Hardware and transmission are disabled by default. The TCP API listens on the configured address and port (the packaged configuration uses loopback port 18082). Review [API access settings](API.md) before starting the service. Review [hardware configuration](HARDWARE.md) before enabling hardware or transmission. The unit has audio and dialout supplementary groups. It does not start automatically on package installation.

```bash
js8modem --config /etc/js8modem/js8modem.conf --check-config
sudo systemctl start js8modem
systemctl status js8modem
journalctl -u js8modem
sudo systemctl stop js8modem
```

For live debug detail, set `log_level=debug` in the configuration and restart
the service, then run `journalctl -fu js8modem`.

Use `sudo systemctl enable js8modem` if you want it to start at boot.

## Upgrade and removal

Install a newer local package with `sudo apt install ./PACKAGE.deb`. The configuration is a Debian conffile, so dpkg preserves local changes according to its normal conffile handling. Stop the service before upgrading and start it again when ready.

Use `sudo apt remove js8modem` to remove the package while retaining configuration. Use `sudo apt purge js8modem` to remove the package configuration as well.

## Browser monitor

The optional read-only browser monitor is built into the executable. To enable
it without replacing an existing `/etc/js8modem/js8modem.conf`, add the
`monitor_*` settings described in [configuration](CONFIGURATION.md), validate
with `js8modem --config /etc/js8modem/js8modem.conf --check-config`, and
restart the service. Debian conffile handling preserves local configuration.
