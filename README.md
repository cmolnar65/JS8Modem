# JS8Modem

JS8Modem is a standalone, headless Linux JS8 modem built in C++20 on the upstream JS8Core engine. Its intended role is to expose modem functions to external applications over a versioned TCP API.

The modem includes structured receive events and verified directed-message assembly, plus an optional TCP transmission queue, lifecycle events, rig frequency controls and runtime JS8 speed controls. Transmission and audio remain disabled until explicitly configured; Hamlib CAT/PTT is the default and external audio-triggered VOX is optional. Modem completion is reported separately from remote delivery.

## Build

Use a source checkout with the `third_party/JS8Core` submodule initialized. The submodule pins JS8Core at `3d9fc41150a8b0225aa2abeca8fe5957cc0def2a`.

```bash
sudo apt install build-essential cmake dpkg-dev file pkg-config libasound2-dev libhamlib-dev nlohmann-json3-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DJS8MODEM_BUILD_TESTS=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/js8modem --config config/js8modem.conf --check-config
```

For an alternative source location, set `JS8MODEM_CORE_DIR` to the pinned JS8Core source directory when configuring CMake.

If a separate Hamlib installation under `/usr/local` is selected first, choose the distribution package explicitly when configuring a fresh build directory.

```bash
cmake -S . -B build-ubuntu -DCMAKE_BUILD_TYPE=Release \
  -DJS8MODEM_BUILD_TESTS=ON \
  -DJS8MODEM_HAMLIB_PKGCONFIG_DIR=/usr/lib/x86_64-linux-gnu/pkgconfig
cmake --build build-ubuntu --parallel 2
ctest --test-dir build-ubuntu --output-on-failure
```

## Run

```bash
./build/js8modem --config config/js8modem.conf
./build/js8modem --help
```

Stop with Ctrl+C or SIGTERM. Logs go to standard error in UTC.

Use `./build/js8modem --list-audio` and `./build/js8modem --list-rigs` to list available names and models. Offline tests use simulated hardware.

See the [TCP API reference](docs/API.md), [hardware integration](docs/HARDWARE.md), [installation](docs/INSTALL.md) for Debian packaging and systemd, and [configuration](docs/CONFIGURATION.md) for settings.

## License

JS8Modem is GPL-3.0-only. JS8Core and its bundled components retain their upstream terms. See `LICENSE`, `docs/THIRD_PARTY_NOTICES.txt` and the upstream JS8Core license and notice.

## Browser monitor

An optional read-only browser monitor displays receive traffic, transmission events, audio spectrum,
waterfall, and live journal-style logs. It is disabled by default. See
[browser monitor configuration](docs/CONFIGURATION.md#browser-monitor) for
binding, network access, and its security and display limitations.
