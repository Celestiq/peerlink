#pragma once

/*
 * PeerLink v0.1 — Rendezvous Server (RS) client, on-device.
 *
 * Owns the device's single persistent TCP connection to the RS: opening
 * it, sending REGISTER, and running the dedicated FreeRTOS task that owns
 * the connection's blocking receive loop and periodic HEARTBEAT keepalive.
 * See docs/WIRE_PROTOCOL.md for the message formats.
 *
 * Exactly one RS connection exists per device, regardless of how many
 * peer-to-peer PeerLink connections it later holds (a separate, unscoped
 * problem) — so this module has no notion of "which connection", only
 * process-global state. request_id (see peerlink_protocol.h) is what
 * multiplexes concurrent connect requests over this one link.
 *
 * v0.1 has no reconnection logic: if the connection fails after
 * peerlink_rsclient_start() succeeds, the receive task logs it and exits.
 * Recovery is deferred to v0.5.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "peerlink_identity.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Opens a TCP connection to host:port, sends REGISTER for
 * (device_id, name), and starts the receive-loop task. Blocks until the
 * connection is established and REGISTER has actually been sent (not
 * merely queued) — returns an error without starting the task if either
 * step fails. ESP_ERR_INVALID_STATE if a connection is already up.
 */
esp_err_t peerlink_rsclient_start(const char *host, uint16_t port,
                                   const uint8_t device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN],
                                   const char *name);

/*
 * True once peerlink_rsclient_start() has completed successfully and the
 * connection has not since failed.
 */
bool peerlink_rsclient_is_connected(void);

/*
 * Sends CONNECT_REQUEST for target_name over the RS connection. Safe to
 * call from any task — writes are serialized against the receive task's
 * own sends (HEARTBEAT, auto-APPROVE) by an internal mutex.
 *
 * ESP_ERR_INVALID_STATE if the RS connection isn't up.
 * ESP_ERR_INVALID_ARG if target_name is empty or longer than 32 bytes.
 */
esp_err_t peerlink_rsclient_send_connect_request(const char *target_name);

/*
 * Sends a CANDIDATE_EXCHANGE with request_id=0 over the RS connection --
 * the RS does not validate this field against a pending request for the
 * sender's own side (see docs/WIRE_PROTOCOL.md), so a fixed placeholder
 * is spec-compliant for the eager, unprompted send peerlink_ice triggers
 * once local gathering is done enough. Safe to call from any task, same
 * mutex-serialization guarantee as peerlink_rsclient_send_connect_request.
 *
 * ice_ufrag/ice_pwd are this device's own ICE short-term credentials
 * (each <= PEERLINK_PROTO_MAX_ICE_CRED_LEN bytes) -- the peer needs them
 * to call juice_set_remote_description() and unfreeze candidate pairs.
 *
 * ESP_ERR_INVALID_STATE if the RS connection isn't up.
 */
esp_err_t peerlink_rsclient_send_candidate_exchange(const char *ice_ufrag, uint8_t ice_ufrag_len,
                                                      const char *ice_pwd, uint8_t ice_pwd_len,
                                                      const uint8_t *const *candidates,
                                                      const uint16_t *candidate_lens,
                                                      uint8_t count);

#ifdef __cplusplus
}
#endif
