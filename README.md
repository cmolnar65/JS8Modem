# JS8Modem

JS8Modem is a standalone, headless Linux JS8 modem built in C++20 on the upstream JS8Core engine. Its intended role is to expose modem functions to external applications over a versioned TCP API.

Phase 1 provides the build, configuration, logging, engine startup and shutdown, and Ubuntu Debian packaging. Audio, CAT/PTT, TCP service and message assembly are not yet implemented. The executable starts without hardware adapters and cannot transmit.

## Build

Use a source checkout with the `third_party/JS8Core` submodule initialized. The submodule pins JS8Core at `3d9fc41150a8b0225aa2abeca8fe5957cc0def2a`.

```bash
sudo apt install build-essential cmake dpkg-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DJS8MODEM_BUILD_TESTS=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/js8modem --config config/js8modem.conf --check-config
```

For an alternative source location, set `JS8MODEM_CORE_DIR` to the pinned JS8Core source directory when configuring CMake.

## Run

```bash
./build/js8modem --config config/js8modem.conf
./build/js8modem --help
```

Stop with Ctrl+C or SIGTERM. Logs go to standard error in UTC.

See [installation](docs/INSTALL.md) for Debian packaging and systemd, and [configuration](docs/CONFIGURATION.md) for settings.

## License

JS8Modem is GPL-3.0-only. JS8Core and its bundled components retain their upstream terms. See `LICENSE`, `docs/THIRD_PARTY_NOTICES.txt` and the upstream JS8Core license and notice.
