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
