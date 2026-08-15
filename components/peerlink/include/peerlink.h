#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialize the PeerLink component (device identity, RS client, ICE agent).
 * Implemented in Phase 6 — stubbed for now.
 */
esp_err_t peerlink_init(void);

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
