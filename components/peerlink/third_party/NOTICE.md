# Vendored third-party code

## Monocypher 4.0.3 (`monocypher/`, `monocypher-ed25519/`)

Source: https://github.com/LoupVaillant/Monocypher, tag `4.0.3`
(`src/monocypher.c`/`.h` and the optional `src/optional/monocypher-ed25519.c`/`.h`).
The ESP-IDF v5.5.5 vendored mbedTLS has no Edwards-curve implementation, so
device identity keygen can't come from mbedTLS directly.

Key derivation uses `crypto_ed25519_key_pair()` from the **optional**
`monocypher-ed25519` module specifically, not plain Monocypher's
`crypto_eddsa_key_pair()` — the latter is BLAKE2b-based ("EdDSA with
curve25519 + BLAKE2b") and does not produce standard, RFC 8032-interoperable
Ed25519 keys; `monocypher-ed25519` is the SHA-512-based variant that does.
This distinction was caught by a failing RFC 8032 known-answer test in
`test_host/test_peerlink_identity.c` — see `tests/plans/phase2-device-identity.md`.

Dual-licensed: 2-clause BSD or CC0 (public domain). See `monocypher/LICENCE.md`
(applies to both directories — same upstream project/license).

## SHA-256 (`sha256/`)

Source: https://github.com/B-Con/crypto-algorithms (Brad Conte),
`sha256.c`/`sha256.h`. Used to compute `device_id = SHA-256(public_key)`.
Public domain — see the header comment in `sha256/sha256.c`.

Both are vendored (not pulled via ESP-IDF's component manager) so that
`components/peerlink/src/peerlink_identity.c` has zero ESP-IDF dependency
and can be compiled and unit-tested on the host, mirroring
`peerlink_protocol.c`.

## libjuice (`libjuice/`)

Source: https://github.com/0x1abin/libjuice (an ESP-IDF port of
https://github.com/paullouisageneau/libjuice), pinned at commit
`34bae17c9c361639f64347da689503d3b06c0803` (2026-03-26). Used for ICE/STUN/
TURN NAT traversal (Phase 5) — orchestrated, not reimplemented, per the
build-vs-buy research in the project's design log.

Licensed under MPL-2.0 (file-level copyleft) — see `libjuice/LICENSE`.
Fine to link from PeerLink's own license, disclosed here per that
research's license note.

`src/`, `include/`, `CMakeLists.txt`, `Kconfig`, and `LICENSE` are vendored
— `test/`, `examples/`, `fuzzer/`, `docs/`, `.github/`, and `Makefile`
(desktop-only) are dropped as irrelevant to this project's build(s).
`cmake/LibJuiceConfig.cmake.in` was added back (sim harness, 2026-08-16):
`third_party/libjuice/CMakeLists.txt`'s own already-portable, non-
`ESP_PLATFORM` "Standard CMake Build" branch — unused and untouched until
then — needs it for `configure_package_config_file()`'s install-config
step to configure at all; without it, `sim/`'s `add_subdirectory()` of
this same CMakeLists.txt fails to configure. Fetched verbatim from the
pinned commit above; `cmake/Modules/` (only needed if `USE_NETTLE` is
turned on, which this project never does) was not restored.

Unlike Monocypher/SHA-256 above, libjuice is **not** folded into
`peerlink`'s own `idf_component_register()` — it already ships as a
self-contained ESP-IDF component (its own `CMakeLists.txt` with an
`if(ESP_PLATFORM)` branch calling `idf_component_register()`, and its own
`Kconfig` for memory tuning: max candidates, task stack size, buffer
sizes, etc.). Refolding it into peerlink's `SRCS` would mean hand-copying
those `target_compile_definitions` calls and losing the Kconfig menu, for
no benefit. Instead, `examples/hello_peer/CMakeLists.txt` adds
`components/peerlink/third_party/` as a second `EXTRA_COMPONENT_DIRS`
entry so ESP-IDF auto-discovers `libjuice/` there as its own component
(named `libjuice`, matching its directory name — the sibling
`monocypher`/`monocypher-ed25519`/`sha256` directories have no
`CMakeLists.txt` of their own, so they're silently skipped by that same
scan). `components/peerlink/CMakeLists.txt` depends on it via
`PRIV_REQUIRES ... libjuice`.
