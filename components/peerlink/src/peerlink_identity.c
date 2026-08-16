#include "peerlink_identity.h"

#include <string.h>

#include "monocypher-ed25519.h"
#include "sha256.h"

void peerlink_identity_derive(const uint8_t seed[PEERLINK_IDENTITY_SEED_LEN],
                               uint8_t out_pubkey[PEERLINK_IDENTITY_PUBKEY_LEN],
                               uint8_t out_device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN])
{
    /* crypto_ed25519_key_pair() wipes its seed argument as a side effect —
     * operate on a local copy so the caller's buffer is left untouched.
     * This is the RFC 8032-compatible (SHA-512-based) Ed25519 API; plain
     * Monocypher's crypto_eddsa_key_pair() is BLAKE2b-based and does NOT
     * produce standard Ed25519 keys. */
    uint8_t seed_copy[PEERLINK_IDENTITY_SEED_LEN];
    memcpy(seed_copy, seed, PEERLINK_IDENTITY_SEED_LEN);

    uint8_t secret_key[64];
    crypto_ed25519_key_pair(secret_key, out_pubkey, seed_copy);

    SHA256_CTX ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, out_pubkey, PEERLINK_IDENTITY_PUBKEY_LEN);
    sha256_final(&ctx, out_device_id);

    crypto_wipe(secret_key, sizeof(secret_key));
}
