#pragma once

/*
 * PeerLink v0.1 — ICE orchestration (Phase 5).
 *
 * Owns the device's ICE session registry, keyed by peer relationship, and
 * the plumbing between it and libjuice (candidate gathering, remote
 * candidate ingestion, connectivity-check state). Unlike
 * peerlink_protocol.{h,c}/peerlink_identity.{h,c}, this module is
 * inherently ESP-IDF/FreeRTOS-dependent (libjuice itself requires them),
 * so it is not host-testable and carries no such constraint.
 *
 * v0.1 has exactly one, always-known hub<->spoke relationship, so the
 * registry is called once at peerlink_init() time with a fixed
 * placeholder key and gathering starts eagerly, in parallel with the RS
 * connection (peerlink_rs_client). v0.2 will grow the registry to be
 * called once per spoke, keyed by device_id/request_id, as connections
 * are discovered rather than known upfront — that changes *when*
 * callers call peerlink_ice_get_or_create(), not the registry or session
 * logic itself.
 *
 * Callbacks (on_candidate, on_gathering_done, on_state_changed, on_recv)
 * fire from libjuice's own internal FreeRTOS task per agent, not the
 * caller's -- every field they touch on peerlink_ice_session_t is guarded
 * by that session's own mutex, same discipline as peerlink_rs_client's
 * send_mutex.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "juice/juice.h"

#include "peerlink.h"
#include "peerlink_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Matches libjuice's own default JUICE_ICE_MAX_CANDIDATES Kconfig value --
 * no benefit to storing more locally than libjuice itself will gather. */
#define PEERLINK_ICE_MAX_CANDIDATES 8
#define PEERLINK_ICE_PEER_NAME_MAX_LEN 32
/* No trickle-ICE support in the wire protocol (Phase 1) -- one batched
 * CANDIDATE_EXCHANGE is sent once gathering is "done enough": the
 * gathering-done callback, or this timeout, whichever comes first. */
#define PEERLINK_ICE_GATHERING_TIMEOUT_MS 5000

/* End-to-end peerlink_connect() timeout (Phase 6) -- covers the full flow
 * (RS round-trip + candidate exchange + ICE connectivity checks), separate
 * from and in addition to PEERLINK_ICE_GATHERING_TIMEOUT_MS above, which
 * only bounds local candidate gathering. */
#define PEERLINK_ICE_CONNECT_TIMEOUT_MS 30000

/* v0.1's registry key: exactly one, always-known hub<->spoke relationship,
 * so both peerlink_init() (creates/gathers) and peerlink_rs_client's
 * CANDIDATE_EXCHANGE handler (looks up) address the same fixed session
 * through this key. v0.2 replaces it with a real device_id/request_id. */
#define PEERLINK_ICE_V01_PLACEHOLDER_KEY "peerlink-v0.1-hub-spoke"

typedef struct {
    char username[32];
    char password[64];
} peerlink_turn_credentials_t;

typedef void (*peerlink_turn_credential_resolver_t)(peerlink_turn_credentials_t *out);

typedef struct {
    juice_agent_t *agent;
    char peer_name[PEERLINK_ICE_PEER_NAME_MAX_LEN + 1];

    /* Guards every field below, since on_candidate/on_gathering_done/
     * on_state_changed/on_recv fire from libjuice's own task. */
    SemaphoreHandle_t mutex;

    char local_candidates[PEERLINK_ICE_MAX_CANDIDATES][JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
    uint8_t local_candidate_count;
    bool gathering_done;

    /* This session's own ICE short-term credentials, captured once from
     * juice_get_local_description() right after juice_create() succeeds
     * (see peerlink_ice_get_or_create()) -- fixed for the agent's whole
     * lifetime, so unlike the fields above these are written once,
     * single-threaded, before the session is registered/visible to any
     * other task, and read-only after. No mutex needed for these two. */
    char local_ice_ufrag[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    uint8_t local_ice_ufrag_len;
    char local_ice_pwd[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    uint8_t local_ice_pwd_len;
    /* Set once the gathering-done callback or the 5s timeout task has
     * triggered the one-time outgoing CANDIDATE_EXCHANGE send, whichever
     * comes first -- prevents sending it twice. */
    bool candidates_sent;

    juice_state_t state;

    /* Phase 6 connection state machine -- see peerlink_conn_state_t
     * (peerlink.h) for the ordinal/monotonic-advance contract. Guarded by
     * `mutex` above, same as every other field in this struct. */
    peerlink_conn_state_t conn_state;
} peerlink_ice_session_t;

/*
 * Resolves stun_host:stun_port (already applying any
 * peerlink_set_stun_address() override or the CONFIG_PEERLINK_STUN_HOST/
 * PORT Kconfig default -- the caller's job, mirroring
 * peerlink_rsclient_start()), creates the v0.1 fixed placeholder ICE
 * session, and starts candidate gathering. ESP_ERR_INVALID_STATE if
 * already initialized. ESP_ERR_INVALID_ARG if stun_host is empty or
 * doesn't fit the internal buffer.
 */
esp_err_t peerlink_ice_init(const char *stun_host, uint16_t stun_port);

/* True once peerlink_ice_init() has completed successfully. */
bool peerlink_ice_is_initialized(void);

/*
 * Overrides how TURN credentials are resolved for every ICE session
 * created after this call. Passing NULL restores the default resolver
 * (CONFIG_PEERLINK_TURN_USERNAME/PASSWORD, a static v0.1 shared
 * credential). Real per-device credentials (v0.1.1) plug in here as a
 * new resolver -- no changes needed to anything that calls into this
 * interface.
 */
void peerlink_ice_set_turn_credential_resolver(peerlink_turn_credential_resolver_t resolver);

/*
 * Returns the ICE session for `key`, creating one (and starting candidate
 * gathering against it) if none exists yet. v0.1's registry holds exactly
 * one session (its single, always-known hub<->spoke relationship);
 * subsequent calls with the same key return the existing session rather
 * than creating a second one. Returns NULL if the registry is full or
 * session creation (juice_create()/mutex allocation) fails.
 */
peerlink_ice_session_t *peerlink_ice_get_or_create(const char *key);

/*
 * On a real, non-empty batch (ce->count > 0) carrying both ice_ufrag and
 * ice_pwd, first calls juice_set_remote_description() with a minimal SDP
 * built from them -- this supplies the peer's ICE short-term credentials,
 * which is what lets libjuice actually unfreeze and connectivity-check
 * the candidate pairs added below (agent.c's agent_add_candidate_pair is
 * gated on agent->remote.ice_ufrag being non-empty). Then feeds every
 * candidate into the local libjuice agent (juice_add_remote_candidate()),
 * and marks remote gathering done (juice_set_remote_gathering_done()) --
 * the wire protocol has no trickle-ICE, so one batch is everything the
 * remote side has. ESP_ERR_INVALID_STATE if session or session->agent is
 * NULL.
 */
esp_err_t peerlink_ice_add_remote_candidates(peerlink_ice_session_t *session,
                                              const peerlink_msg_candidate_exchange_t *ce);

/* Current ICE connectivity state for the session (JUICE_STATE_*). */
juice_state_t peerlink_ice_get_state(peerlink_ice_session_t *session);

/*
 * Applies new_state to session's connection state machine iff its ordinal
 * is strictly greater than the session's current state (monotonic
 * advance-only -- see peerlink_conn_state_t in peerlink.h), then fires
 * the registered peerlink_state_cb_t exactly once iff the state actually
 * advanced. A no-op call (new_state <= current) neither mutates state nor
 * fires the callback. Every Phase 6 transition trigger point goes through
 * this, including the mapped libjuice on_state_changed transitions --
 * there is no direct/unchecked field write to session->conn_state
 * anywhere else.
 */
void peerlink_ice_set_conn_state(peerlink_ice_session_t *session, peerlink_conn_state_t new_state);

/* Current connection state for the session (see peerlink_conn_state_t). */
peerlink_conn_state_t peerlink_ice_get_conn_state(peerlink_ice_session_t *session);

/*
 * Registers the app-facing state-change callback (see
 * peerlink_set_state_callback() in peerlink.h, which forwards here).
 */
void peerlink_ice_set_state_callback(peerlink_state_cb_t cb, void *ctx);

/*
 * Spawns the one-shot PEERLINK_ICE_CONNECT_TIMEOUT_MS timer for session.
 * If the session hasn't reached PEERLINK_CONN_STATE_CONNECTED by the time
 * it fires, it sets FAILED -- guarded by an explicit "not already
 * CONNECTED" check before calling peerlink_ice_set_conn_state(), since
 * FAILED's ordinal is the highest in peerlink_conn_state_t and the
 * monotonic-advance rule alone would otherwise let a stale timeout
 * clobber an already-successful connection. Shared by both
 * peerlink_connect() (initiator) and the NOTIFY handler (receiver) --
 * one implementation, two call sites.
 */
void peerlink_ice_arm_connect_timeout(peerlink_ice_session_t *session);

/*
 * Sends data to session's peer via juice_send(). Returns
 * ESP_ERR_INVALID_STATE if session/session->agent is NULL or the
 * session's connection state isn't PEERLINK_CONN_STATE_CONNECTED yet
 * (checked without calling juice_send()); otherwise propagates
 * juice_send()'s result as an esp_err_t.
 */
esp_err_t peerlink_ice_send(peerlink_ice_session_t *session, const uint8_t *data, size_t len);

/*
 * Pulls one item from the shared receive queue (see peerlink_receive()
 * in peerlink.h, which forwards here) -- created once inside
 * peerlink_ice_init(), depth CONFIG_PEERLINK_RX_QUEUE_DEPTH, shared
 * across every session rather than one queue per session.
 */
esp_err_t peerlink_ice_receive(peerlink_rx_item_t *out_item, uint32_t timeout_ms);

/* See peerlink_get_dropped_count() in peerlink.h, which forwards here. */
uint32_t peerlink_ice_get_dropped_count(void);

#ifdef __cplusplus
}
#endif
