#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "peerlink_identity.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Loads this device's Ed25519 identity from NVS (namespace "peerlink", key
 * "privkey"), generating and persisting a new one via hardware RNG if none
 * exists yet. Must succeed before peerlink_get_device_id() can be used.
 */
esp_err_t peerlink_init(void);

/*
 * Copies the 32-byte device_id (SHA-256 of the Ed25519 public key) derived
 * during peerlink_init() into out_device_id. Returns ESP_ERR_INVALID_STATE
 * if peerlink_init() has not completed successfully yet.
 */
esp_err_t peerlink_get_device_id(
    uint8_t out_device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN]);

/*
 * Debug/dev use only: erases the stored private key from NVS. The identity
 * regenerates naturally the next time peerlink_init() runs — this call does
 * not regenerate it eagerly.
 */
esp_err_t peerlink_reset_identity(void);

/**
 * Establish a connection to a peer known by its registered name.
 * Implemented in Phase 6 — stubbed for now.
 */
esp_err_t peerlink_connect(const char *peer_name);

/**
 * Send bytes to the currently connected peer.
 * Implemented in Phase 6 — stubbed for now.
 */
esp_err_t peerlink_send(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
