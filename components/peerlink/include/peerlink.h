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

/*
 * Overrides the Rendezvous Server address peerlink_init() connects to,
 * in place of the CONFIG_PEERLINK_RS_HOST/CONFIG_PEERLINK_RS_PORT Kconfig
 * defaults. Must be called before peerlink_init() — returns
 * ESP_ERR_INVALID_STATE if the RS connection is already up. Not
 * persisted to NVS (v0.1): resets to the Kconfig default on reboot
 * unless overridden again each boot; address persistence/failover is
 * v0.5 territory. host is copied internally; the caller's buffer need
 * not outlive the call.
 */
esp_err_t peerlink_set_rs_address(const char *host, uint16_t port);

/*
 * Overrides the STUN/TURN (coturn) server address peerlink_init() points
 * libjuice at for ICE candidate gathering, in place of the
 * CONFIG_PEERLINK_STUN_HOST/CONFIG_PEERLINK_STUN_PORT Kconfig defaults.
 * Must be called before peerlink_init() -- returns ESP_ERR_INVALID_STATE
 * if ICE gathering has already started. Same non-persistence caveats as
 * peerlink_set_rs_address().
 */
esp_err_t peerlink_set_stun_address(const char *host, uint16_t port);

/**
 * Sends CONNECT_REQUEST for peer_name over the device's live Rendezvous
 * Server connection (established eagerly inside peerlink_init()).
 * Returns ESP_ERR_INVALID_STATE if that connection isn't up.
 *
 * Only sends the request — does not wait for approval, exchange
 * candidates, or run ICE. Driving the full connect state machine to a
 * usable peer connection is Phase 6.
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
