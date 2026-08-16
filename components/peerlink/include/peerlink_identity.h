#pragma once

/*
 * PeerLink v0.1 device identity — Ed25519 keypair derivation.
 *
 * Deliberately free of ESP-IDF dependencies (only <stdint.h>) so it can be
 * unit tested on the host; see components/peerlink/test_host. Backed by the
 * vendored Monocypher (Ed25519) and a vendored SHA-256 in
 * components/peerlink/third_party/ — neither leaks into this header.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PEERLINK_IDENTITY_SEED_LEN 32
#define PEERLINK_IDENTITY_PUBKEY_LEN 32
#define PEERLINK_IDENTITY_DEVICE_ID_LEN 32

/*
 * Derives the Ed25519 public key and device_id = SHA-256(public_key) from a
 * 32-byte private key seed. Pure and deterministic: the same seed always
 * yields the same outputs, and neither `seed` nor its contents are modified
 * or retained.
 */
void peerlink_identity_derive(const uint8_t seed[PEERLINK_IDENTITY_SEED_LEN],
                               uint8_t out_pubkey[PEERLINK_IDENTITY_PUBKEY_LEN],
                               uint8_t out_device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN]);

#ifdef __cplusplus
}
#endif
