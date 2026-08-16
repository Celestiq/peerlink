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
    /* Set once the gathering-done callback or the 5s timeout task has
     * triggered the one-time outgoing CANDIDATE_EXCHANGE send, whichever
     * comes first -- prevents sending it twice. */
    bool candidates_sent;

    juice_state_t state;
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
 * Feeds every candidate in a decoded CANDIDATE_EXCHANGE into the local
 * libjuice agent (juice_add_remote_candidate()), then marks remote
 * gathering done (juice_set_remote_gathering_done()) -- the wire protocol
 * has no trickle-ICE, so one batch is everything the remote side has.
 * ESP_ERR_INVALID_STATE if session or session->agent is NULL.
 */
esp_err_t peerlink_ice_add_remote_candidates(peerlink_ice_session_t *session,
                                              const peerlink_msg_candidate_exchange_t *ce);

/* Current ICE connectivity state for the session (JUICE_STATE_*). */
juice_state_t peerlink_ice_get_state(peerlink_ice_session_t *session);

#ifdef __cplusplus
}
#endif
