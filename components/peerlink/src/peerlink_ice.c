#include "peerlink_ice.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/task.h"

#include "peerlink_rs_client.h"

static const char *TAG = "peerlink_ice";

/* v0.1 has exactly one, always-known relationship. The registry itself is
 * written generically (linear search by key, create-on-miss) so growing
 * this to v0.2's per-spoke count is a capacity change, not a logic
 * change -- callers change *when* they call peerlink_ice_get_or_create(),
 * not this module. */
#define PEERLINK_ICE_MAX_SESSIONS 1

static peerlink_ice_session_t s_sessions[PEERLINK_ICE_MAX_SESSIONS];

static bool s_ice_initialized = false;
/* Long enough for any realistic hostname/IP literal, matching
 * peerlink.c's PEERLINK_RS_HOST_MAX_LEN sizing rationale. */
#define PEERLINK_ICE_STUN_HOST_MAX_LEN 128
static char s_stun_host[PEERLINK_ICE_STUN_HOST_MAX_LEN];
static uint16_t s_stun_port;

static void default_turn_credential_resolver(peerlink_turn_credentials_t *out)
{
    snprintf(out->username, sizeof(out->username), "%s", CONFIG_PEERLINK_TURN_USERNAME);
    snprintf(out->password, sizeof(out->password), "%s", CONFIG_PEERLINK_TURN_PASSWORD);
}

static peerlink_turn_credential_resolver_t s_turn_resolver = default_turn_credential_resolver;

void peerlink_ice_set_turn_credential_resolver(peerlink_turn_credential_resolver_t resolver)
{
    s_turn_resolver = resolver ? resolver : default_turn_credential_resolver;
}

/* Sends the session's gathered local candidates as one batched
 * CANDIDATE_EXCHANGE, exactly once (guarded by candidates_sent) --
 * called from either on_gathering_done or the gathering-timeout task,
 * whichever fires first. request_id=0: the RS does not validate
 * CANDIDATE_EXCHANGE's request_id from the sender (see
 * docs/WIRE_PROTOCOL.md's "decisions made while implementing" section),
 * so a fixed placeholder is spec-compliant for v0.1's eager,
 * unprompted send. */
static void try_send_candidates_once(peerlink_ice_session_t *session)
{
    xSemaphoreTake(session->mutex, portMAX_DELAY);
    if (session->candidates_sent) {
        xSemaphoreGive(session->mutex);
        return;
    }
    session->candidates_sent = true;

    uint8_t count = session->local_candidate_count;
    const uint8_t *candidates[PEERLINK_ICE_MAX_CANDIDATES];
    uint16_t lens[PEERLINK_ICE_MAX_CANDIDATES];
    for (uint8_t i = 0; i < count; i++) {
        candidates[i] = (const uint8_t *)session->local_candidates[i];
        lens[i] = (uint16_t)strlen(session->local_candidates[i]);
    }
    xSemaphoreGive(session->mutex);

    ESP_LOGI(TAG, "sending CANDIDATE_EXCHANGE with %u local candidate(s)", (unsigned)count);
    esp_err_t err = peerlink_rsclient_send_candidate_exchange(candidates, lens, count);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "peerlink_rsclient_send_candidate_exchange failed: %s", esp_err_to_name(err));
    }
}

static void on_candidate(juice_agent_t *agent, const char *sdp, void *user_ptr)
{
    (void)agent;
    peerlink_ice_session_t *session = (peerlink_ice_session_t *)user_ptr;

    xSemaphoreTake(session->mutex, portMAX_DELAY);
    if (session->local_candidate_count < PEERLINK_ICE_MAX_CANDIDATES) {
        snprintf(session->local_candidates[session->local_candidate_count],
                 JUICE_MAX_CANDIDATE_SDP_STRING_LEN, "%s", sdp);
        session->local_candidate_count++;
    } else {
        ESP_LOGW(TAG, "local candidate list full (%d), dropping: %s",
                 PEERLINK_ICE_MAX_CANDIDATES, sdp);
    }
    xSemaphoreGive(session->mutex);
}

static void on_gathering_done(juice_agent_t *agent, void *user_ptr)
{
    (void)agent;
    peerlink_ice_session_t *session = (peerlink_ice_session_t *)user_ptr;

    xSemaphoreTake(session->mutex, portMAX_DELAY);
    session->gathering_done = true;
    uint8_t count = session->local_candidate_count;
    xSemaphoreGive(session->mutex);

    ESP_LOGI(TAG, "gathering done (%u candidates)", (unsigned)count);
    /* Runs on libjuice's own agent task (CONFIG_JUICE_TASK_STACK_SIZE,
     * default 6144) here, not the dedicated 8192-byte gathering-timeout
     * task -- try_send_candidates_once()'s call chain briefly needs ~4KB
     * for two stacked SEND_BUF_LEN buffers in the worst case (8 candidates
     * at the full JUICE_MAX_CANDIDATE_SDP_STRING_LEN each), which real
     * STUN/TURN/host candidates never actually reach (~60-120 bytes in
     * practice). If this ever stack-overflows on real hardware with
     * unusually large candidates, raise CONFIG_JUICE_TASK_STACK_SIZE. */
    try_send_candidates_once(session);
}

static void on_state_changed(juice_agent_t *agent, juice_state_t state, void *user_ptr)
{
    (void)agent;
    peerlink_ice_session_t *session = (peerlink_ice_session_t *)user_ptr;

    xSemaphoreTake(session->mutex, portMAX_DELAY);
    session->state = state;
    xSemaphoreGive(session->mutex);

    ESP_LOGI(TAG, "ICE state -> %s", juice_state_to_string(state));
}

static void on_recv(juice_agent_t *agent, const char *data, size_t size, void *user_ptr)
{
    (void)agent;
    (void)data;
    peerlink_ice_session_t *session = (peerlink_ice_session_t *)user_ptr;

    /* Delivering received bytes to the application is Phase 6's job
     * (peerlink_send()'s receive-side counterpart, wired to this same
     * cb_recv per the "ICE succeeding is the connection" decision). This
     * still needs the session mutex since it fires from libjuice's own
     * task context, same as every other callback here. */
    xSemaphoreTake(session->mutex, portMAX_DELAY);
    ESP_LOGI(TAG, "received %u bytes from peer (Phase 6 will deliver to app)", (unsigned)size);
    xSemaphoreGive(session->mutex);
}

static void gathering_timeout_task(void *arg)
{
    peerlink_ice_session_t *session = (peerlink_ice_session_t *)arg;
    vTaskDelay(pdMS_TO_TICKS(PEERLINK_ICE_GATHERING_TIMEOUT_MS));
    ESP_LOGI(TAG, "gathering timeout elapsed (%d ms), sending candidates gathered so far",
             PEERLINK_ICE_GATHERING_TIMEOUT_MS);
    try_send_candidates_once(session);
    vTaskDelete(NULL);
}

peerlink_ice_session_t *peerlink_ice_get_or_create(const char *key)
{
    for (int i = 0; i < PEERLINK_ICE_MAX_SESSIONS; i++) {
        if (s_sessions[i].agent != NULL &&
            strncmp(s_sessions[i].peer_name, key, PEERLINK_ICE_PEER_NAME_MAX_LEN) == 0) {
            return &s_sessions[i];
        }
    }

    int slot = -1;
    for (int i = 0; i < PEERLINK_ICE_MAX_SESSIONS; i++) {
        if (s_sessions[i].agent == NULL) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        ESP_LOGE(TAG, "ICE session registry full (max %d)", PEERLINK_ICE_MAX_SESSIONS);
        return NULL;
    }

    peerlink_ice_session_t *session = &s_sessions[slot];
    memset(session, 0, sizeof(*session));
    session->mutex = xSemaphoreCreateMutex();
    if (session->mutex == NULL) {
        ESP_LOGE(TAG, "failed to create ICE session mutex");
        return NULL;
    }
    snprintf(session->peer_name, sizeof(session->peer_name), "%s", key);

    peerlink_turn_credentials_t creds;
    s_turn_resolver(&creds);

    /* coturn serves both STUN and TURN on the same listening port
     * (infra/coturn/turnserver.conf), so the TURN entry reuses the
     * resolved STUN host/port. juice_create() deep-copies every string
     * in juice_config_t/juice_turn_server_t, so these stack locals don't
     * need to outlive this call. */
    juice_turn_server_t turn_server = {
        .host = s_stun_host,
        .username = creds.username,
        .password = creds.password,
        .port = s_stun_port,
    };

    juice_config_t config = {0};
    config.stun_server_host = s_stun_host;
    config.stun_server_port = s_stun_port;
    config.turn_servers = &turn_server;
    config.turn_servers_count = 1;
    config.cb_state_changed = on_state_changed;
    config.cb_candidate = on_candidate;
    config.cb_gathering_done = on_gathering_done;
    config.cb_recv = on_recv;
    config.user_ptr = session;

    session->agent = juice_create(&config);
    if (session->agent == NULL) {
        ESP_LOGE(TAG, "juice_create failed");
        vSemaphoreDelete(session->mutex);
        session->mutex = NULL;
        return NULL;
    }

    int ret = juice_gather_candidates(session->agent);
    if (ret != JUICE_ERR_SUCCESS) {
        ESP_LOGE(TAG, "juice_gather_candidates failed: %d", ret);
    }

    /* try_send_candidates_once() calls down through
     * peerlink_rsclient_send_candidate_exchange() into send_frame() --
     * unlike peerlink_rs_client's own RS_TASK_STACK_SIZE, both of those
     * SEND_BUF_LEN-sized stack buffers (now sized to the CANDIDATE_EXCHANGE
     * worst case, ~2KB each) are live simultaneously here, since the outer
     * call hasn't returned when the inner one allocates its own. 8192
     * gives that ~4KB pair real headroom alongside normal frame/ESP_LOG
     * overhead. */
    BaseType_t ok = xTaskCreate(gathering_timeout_task, "peerlink_ice_gto", 8192, session,
                                 tskIDLE_PRIORITY + 1, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create ICE gathering-timeout task");
    }

    return session;
}

esp_err_t peerlink_ice_init(const char *stun_host, uint16_t stun_port)
{
    if (s_ice_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t len = strlen(stun_host);
    if (len == 0 || len >= PEERLINK_ICE_STUN_HOST_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(s_stun_host, stun_host, len + 1);
    s_stun_port = stun_port;
    s_ice_initialized = true;

    peerlink_ice_session_t *session = peerlink_ice_get_or_create(PEERLINK_ICE_V01_PLACEHOLDER_KEY);
    if (session == NULL) {
        s_ice_initialized = false;
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "ICE initialized, gathering against %s:%u", s_stun_host, (unsigned)s_stun_port);
    return ESP_OK;
}

bool peerlink_ice_is_initialized(void)
{
    return s_ice_initialized;
}

esp_err_t peerlink_ice_add_remote_candidates(peerlink_ice_session_t *session,
                                              const peerlink_msg_candidate_exchange_t *ce)
{
    if (session == NULL || session->agent == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    for (uint8_t i = 0; i < ce->count; i++) {
        const peerlink_candidate_view_t *view = &ce->candidates[i];
        if (view->len >= JUICE_MAX_CANDIDATE_SDP_STRING_LEN) {
            ESP_LOGW(TAG, "remote candidate %u too long (%u bytes), skipping", (unsigned)i,
                     (unsigned)view->len);
            continue;
        }
        /* view->data is not NUL-terminated -- it points into the RS
         * client's RX buffer, bounded only by view->len. */
        char sdp[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
        memcpy(sdp, view->data, view->len);
        sdp[view->len] = '\0';

        int ret = juice_add_remote_candidate(session->agent, sdp);
        if (ret != JUICE_ERR_SUCCESS) {
            ESP_LOGW(TAG, "juice_add_remote_candidate failed for candidate %u: %d", (unsigned)i, ret);
        }
    }

    /* No trickle-ICE in the wire protocol -- one CANDIDATE_EXCHANGE batch
     * is everything the remote side has. */
    juice_set_remote_gathering_done(session->agent);

    return ESP_OK;
}

juice_state_t peerlink_ice_get_state(peerlink_ice_session_t *session)
{
    xSemaphoreTake(session->mutex, portMAX_DELAY);
    juice_state_t state = session->state;
    xSemaphoreGive(session->mutex);
    return state;
}
