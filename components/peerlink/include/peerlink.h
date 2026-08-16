#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "peerlink_identity.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Connection state machine (Phase 6) -- lives on the ICE session struct
 * (peerlink_ice.h), guarded by that session's existing per-session mutex,
 * not a separate global (three independent tasks -- RS client, libjuice,
 * app -- all touch it). Ordinals are load-bearing: transitions only ever
 * apply if the new state's ordinal is strictly greater than the session's
 * current one, so FAILED sits last/highest so it always wins and is
 * terminal (v0.1 has no reconnection or reset back to IDLE for a second
 * attempt). See peerlink_ice.c for the transition trigger points.
 */
typedef enum {
    PEERLINK_CONN_STATE_IDLE = 0,
    PEERLINK_CONN_STATE_REGISTERING,
    PEERLINK_CONN_STATE_REQUESTING,
    PEERLINK_CONN_STATE_EXCHANGING_CANDIDATES,
    PEERLINK_CONN_STATE_CONNECTING,
    PEERLINK_CONN_STATE_CONNECTED,
    PEERLINK_CONN_STATE_FAILED,
} peerlink_conn_state_t;

/*
 * Fires on every actual connection-state advance (never on a rejected,
 * non-advancing transition -- see peerlink_conn_state_t). Runs from
 * whichever internal task drove the transition (the RS client task or
 * libjuice's own per-agent task), never the app's own task -- keep it
 * fast and non-blocking, same discipline as every other PeerLink
 * callback context (on_candidate/on_recv/etc.).
 */
typedef void (*peerlink_state_cb_t)(peerlink_conn_state_t state, void *ctx);

/*
 * Registers the callback that receives connection-state transitions.
 * Replaces any previously registered callback; pass NULL to unregister.
 * Call before peerlink_connect() to observe that attempt's transitions
 * from the start -- there is no replay of transitions that already
 * happened before registration.
 */
void peerlink_set_state_callback(peerlink_state_cb_t cb, void *ctx);

/*
 * Receive path -- Phase 6 design: one shared queue across every connected
 * device, not one per connection (memory would multiply with connection
 * count). libjuice's per-agent task pushes into it without ever blocking;
 * the app pulls via peerlink_receive() on its own task, at its own pace.
 * CONFIG_PEERLINK_RX_ITEM_MAX_LEN is a hard per-message cap -- v0.1 has no
 * fragmentation/reliability layer, so a single peer message larger than
 * this is dropped (see peerlink_get_dropped_count()), not truncated.
 */
#define PEERLINK_RX_PEER_NAME_MAX_LEN 32 /* must match PEERLINK_ICE_PEER_NAME_MAX_LEN (peerlink_ice.h) */

typedef struct {
    uint8_t data[CONFIG_PEERLINK_RX_ITEM_MAX_LEN];
    size_t len;
    char peer_name[PEERLINK_RX_PEER_NAME_MAX_LEN + 1];
} peerlink_rx_item_t;

/*
 * Pulls one received item from the shared receive queue, blocking up to
 * timeout_ms milliseconds (UINT32_MAX blocks forever). Returns
 * ESP_ERR_TIMEOUT if nothing arrived in time, ESP_ERR_INVALID_STATE if
 * called before the queue exists (i.e. before peerlink_init() has run
 * ICE init), else ESP_OK with *out_item filled in.
 */
esp_err_t peerlink_receive(peerlink_rx_item_t *out_item, uint32_t timeout_ms);

/*
 * Count of received items dropped since boot because the shared receive
 * queue was full or a single message exceeded
 * CONFIG_PEERLINK_RX_ITEM_MAX_LEN -- the producer (libjuice's task) never
 * blocks on either condition, so this counter is the only signal an app
 * gets that it isn't draining peerlink_receive() fast enough (or a peer
 * sent an oversized message).
 */
uint32_t peerlink_get_dropped_count(void);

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
 * Drives the connect state machine for peer_name: sends CONNECT_REQUEST
 * over the device's live Rendezvous Server connection (established
 * eagerly inside peerlink_init()), then returns immediately -- it does
 * not block waiting for approval, candidate exchange, or ICE
 * connectivity checks to finish. Progress is delivered asynchronously via
 * the callback registered with peerlink_set_state_callback()
 * (REGISTERING -> REQUESTING -> EXCHANGING_CANDIDATES -> CONNECTING ->
 * CONNECTED/FAILED). An end-to-end 30s timeout (separate from and in
 * addition to the 5s local-candidate-gathering cap) reports FAILED via
 * the callback if the session hasn't reached CONNECTED by then.
 *
 * Returns ESP_ERR_INVALID_STATE if the RS connection isn't up (checked
 * synchronously before anything is sent); otherwise ESP_OK once
 * CONNECT_REQUEST has been sent and the timeout armed.
 */
esp_err_t peerlink_connect(const char *peer_name);

/**
 * Sends bytes to the currently connected peer via juice_send(). Returns
 * ESP_ERR_INVALID_STATE if the (v0.1 placeholder-keyed) session's
 * connection state isn't PEERLINK_CONN_STATE_CONNECTED yet.
 */
esp_err_t peerlink_send(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
