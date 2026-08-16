#include "peerlink_ice.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/queue.h"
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

/* --- Phase 6: connection state machine --- */

static peerlink_state_cb_t s_state_cb = NULL;
static void *s_state_cb_ctx = NULL;

void peerlink_ice_set_state_callback(peerlink_state_cb_t cb, void *ctx)
{
    s_state_cb = cb;
    s_state_cb_ctx = ctx;
}

void peerlink_ice_set_conn_state(peerlink_ice_session_t *session, peerlink_conn_state_t new_state)
{
    xSemaphoreTake(session->mutex, portMAX_DELAY);
    bool advanced = new_state > session->conn_state;
    if (advanced) {
        session->conn_state = new_state;
    }
    xSemaphoreGive(session->mutex);

    if (advanced) {
        ESP_LOGI(TAG, "conn_state -> %d", (int)new_state);
        if (s_state_cb != NULL) {
            s_state_cb(new_state, s_state_cb_ctx);
        }
    }
}

peerlink_conn_state_t peerlink_ice_get_conn_state(peerlink_ice_session_t *session)
{
    xSemaphoreTake(session->mutex, portMAX_DELAY);
    peerlink_conn_state_t state = session->conn_state;
    xSemaphoreGive(session->mutex);
    return state;
}

static void connect_timeout_task(void *arg)
{
    peerlink_ice_session_t *session = (peerlink_ice_session_t *)arg;
    vTaskDelay(pdMS_TO_TICKS(PEERLINK_ICE_CONNECT_TIMEOUT_MS));

    /* FAILED's ordinal is the highest in peerlink_conn_state_t, so the
     * monotonic-advance rule in peerlink_ice_set_conn_state() alone can't
     * stop a stale timeout from clobbering an already-successful
     * connection -- this explicit check is what protects CONNECTED. */
    if (peerlink_ice_get_conn_state(session) != PEERLINK_CONN_STATE_CONNECTED) {
        ESP_LOGW(TAG, "connect timeout elapsed (%d ms) without reaching CONNECTED",
                 PEERLINK_ICE_CONNECT_TIMEOUT_MS);
        peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_FAILED);
    }
    vTaskDelete(NULL);
}

void peerlink_ice_arm_connect_timeout(peerlink_ice_session_t *session)
{
    BaseType_t ok = xTaskCreate(connect_timeout_task, "peerlink_ice_conn_to", 3072, session,
                                 tskIDLE_PRIORITY + 1, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create connect-timeout task");
    }
}

esp_err_t peerlink_ice_send(peerlink_ice_session_t *session, const uint8_t *data, size_t len)
{
    if (session == NULL || session->agent == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (peerlink_ice_get_conn_state(session) != PEERLINK_CONN_STATE_CONNECTED) {
        return ESP_ERR_INVALID_STATE;
    }

    int ret = juice_send(session->agent, (const char *)data, len);
    if (ret != JUICE_ERR_SUCCESS) {
        ESP_LOGE(TAG, "juice_send failed: %d", ret);
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* --- Phase 6: shared receive queue ---
 *
 * One queue for every connected device (not one per session/connection),
 * created once in peerlink_ice_init(). on_recv() (libjuice's own task)
 * pushes with a zero timeout and never blocks; peerlink_ice_receive()
 * pulls on the app's own task/pace. s_dropped_count is written from
 * on_recv() and read from peerlink_ice_get_dropped_count() -- different
 * tasks, so both go through the same spinlock rather than a plain
 * increment/read (v0.1 has exactly one ICE session/writer today, but this
 * makes it correct on both ESP32 cores now rather than needing revisiting
 * when v0.2 grows the registry past one session/writer task). */
static QueueHandle_t s_rx_queue = NULL;
static portMUX_TYPE s_dropped_count_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_dropped_count = 0;

static void increment_dropped_count(void)
{
    portENTER_CRITICAL(&s_dropped_count_mux);
    s_dropped_count++;
    portEXIT_CRITICAL(&s_dropped_count_mux);
}

uint32_t peerlink_ice_get_dropped_count(void)
{
    portENTER_CRITICAL(&s_dropped_count_mux);
    uint32_t count = s_dropped_count;
    portEXIT_CRITICAL(&s_dropped_count_mux);
    return count;
}

esp_err_t peerlink_ice_receive(peerlink_rx_item_t *out_item, uint32_t timeout_ms)
{
    if (s_rx_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    TickType_t ticks = (timeout_ms == UINT32_MAX) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    if (xQueueReceive(s_rx_queue, out_item, ticks) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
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
    /* Fixed for the agent's lifetime once set at creation (see the field
     * comments in peerlink_ice.h) -- safe to read without the mutex, but
     * reading them here while still holding it costs nothing and keeps
     * this whole snapshot consistent under one critical section. */
    char ufrag[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    uint8_t ufrag_len = session->local_ice_ufrag_len;
    memcpy(ufrag, session->local_ice_ufrag, ufrag_len);
    char pwd[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    uint8_t pwd_len = session->local_ice_pwd_len;
    memcpy(pwd, session->local_ice_pwd, pwd_len);
    xSemaphoreGive(session->mutex);

    ESP_LOGI(TAG, "sending CANDIDATE_EXCHANGE with %u local candidate(s)", (unsigned)count);
    esp_err_t err = peerlink_rsclient_send_candidate_exchange(ufrag, ufrag_len, pwd, pwd_len,
                                                                candidates, lens, count);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "peerlink_rsclient_send_candidate_exchange failed: %s", esp_err_to_name(err));
    }
}

/* Captures this session's own ICE short-term credentials right after
 * juice_create() succeeds, before juice_gather_candidates() is called --
 * at that point agent->local.candidates_count is guaranteed 0, so
 * juice_get_local_description()'s output is just the ufrag/pwd + a
 * trailing ice-options line (well under 256 bytes), not the full
 * candidate-laden SDP JUICE_MAX_SDP_STRING_LEN (4096) budgets for. Uses
 * only the public juice.h API (no agent.h internals) -- see
 * third_party/libjuice/src/ice.c's ice_generate_sdp() for the exact,
 * always-"a=ice-ufrag:%s\r\na=ice-pwd:%s\r\n..."-first line format this
 * parses. */
static void extract_local_ice_credentials(juice_agent_t *agent, peerlink_ice_session_t *session)
{
    char sdp[256];
    if (juice_get_local_description(agent, sdp, sizeof(sdp)) != JUICE_ERR_SUCCESS) {
        ESP_LOGE(TAG, "juice_get_local_description failed, cannot capture local ICE credentials");
        return;
    }

    static const char ufrag_prefix[] = "a=ice-ufrag:";
    static const char pwd_prefix[] = "a=ice-pwd:";

    const char *p = strstr(sdp, ufrag_prefix);
    if (p != NULL) {
        p += sizeof(ufrag_prefix) - 1;
        const char *end = strpbrk(p, "\r\n");
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > PEERLINK_PROTO_MAX_ICE_CRED_LEN) {
            len = PEERLINK_PROTO_MAX_ICE_CRED_LEN;
        }
        memcpy(session->local_ice_ufrag, p, len);
        session->local_ice_ufrag_len = (uint8_t)len;
    }

    p = strstr(sdp, pwd_prefix);
    if (p != NULL) {
        p += sizeof(pwd_prefix) - 1;
        const char *end = strpbrk(p, "\r\n");
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > PEERLINK_PROTO_MAX_ICE_CRED_LEN) {
            len = PEERLINK_PROTO_MAX_ICE_CRED_LEN;
        }
        memcpy(session->local_ice_pwd, p, len);
        session->local_ice_pwd_len = (uint8_t)len;
    }

    if (session->local_ice_ufrag_len == 0 || session->local_ice_pwd_len == 0) {
        ESP_LOGE(TAG, "failed to parse local ICE ufrag/pwd from local description: %s", sdp);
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

    /* Maps libjuice's raw state to the Phase 6 conn_state machine, through
     * the same monotonic-advance setter every other trigger point uses.
     * JUICE_STATE_GATHERING has no mapping. Unlike the connect-timeout
     * task, FAILED/DISCONNECTED here are applied unconditionally (via the
     * normal setter) -- this is libjuice's own authoritative report that
     * connectivity actually failed/dropped, not a stale guess, so it's
     * correct for it to override even a prior CONNECTED. */
    switch (state) {
    case JUICE_STATE_CONNECTING:
        peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_CONNECTING);
        break;
    case JUICE_STATE_CONNECTED:
    case JUICE_STATE_COMPLETED:
        peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_CONNECTED);
        break;
    case JUICE_STATE_FAILED:
    case JUICE_STATE_DISCONNECTED:
        peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_FAILED);
        break;
    default:
        break;
    }
}

static void on_recv(juice_agent_t *agent, const char *data, size_t size, void *user_ptr)
{
    (void)agent;
    peerlink_ice_session_t *session = (peerlink_ice_session_t *)user_ptr;

    if (size > CONFIG_PEERLINK_RX_ITEM_MAX_LEN) {
        ESP_LOGW(TAG, "received %u bytes, exceeds CONFIG_PEERLINK_RX_ITEM_MAX_LEN (%d), dropping",
                 (unsigned)size, CONFIG_PEERLINK_RX_ITEM_MAX_LEN);
        increment_dropped_count();
        return;
    }

    /* Copied into a plain struct (no pointer into libjuice's own buffer
     * queued) so on_recv can return and libjuice can reuse that buffer
     * immediately -- the queue send below is non-blocking regardless. */
    peerlink_rx_item_t item;
    memcpy(item.data, data, size);
    item.len = size;

    xSemaphoreTake(session->mutex, portMAX_DELAY);
    snprintf(item.peer_name, sizeof(item.peer_name), "%s", session->peer_name);
    xSemaphoreGive(session->mutex);

    if (s_rx_queue == NULL || xQueueSend(s_rx_queue, &item, 0) != pdTRUE) {
        increment_dropped_count();
        ESP_LOGW(TAG, "RX queue full or unavailable, dropping %u bytes from %s",
                 (unsigned)size, item.peer_name);
    }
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

    /* Must run before juice_gather_candidates() below -- see
     * extract_local_ice_credentials()'s own comment for why that ordering
     * keeps its stack buffer small. */
    extract_local_ice_credentials(session->agent, session);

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

    /* One queue for every connected device (Phase 6 design) -- created
     * once here, ahead of the first session below, rather than per
     * peerlink_ice_get_or_create() call. */
    s_rx_queue = xQueueCreate(CONFIG_PEERLINK_RX_QUEUE_DEPTH, sizeof(peerlink_rx_item_t));
    if (s_rx_queue == NULL) {
        ESP_LOGE(TAG, "failed to create RX queue (depth %d)", CONFIG_PEERLINK_RX_QUEUE_DEPTH);
        return ESP_ERR_NO_MEM;
    }

    s_ice_initialized = true;

    peerlink_ice_session_t *session = peerlink_ice_get_or_create(PEERLINK_ICE_V01_PLACEHOLDER_KEY);
    if (session == NULL) {
        s_ice_initialized = false;
        vQueueDelete(s_rx_queue);
        s_rx_queue = NULL;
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

    if (ce->count == 0) {
        /* The RS relays an empty CANDIDATE_EXCHANGE snapshot at APPROVE
         * time (server.go's resolveRequest), before either side has
         * necessarily gathered anything yet -- that's "nothing yet", not
         * "the remote side has no candidates". Only a non-empty batch is
         * authoritative that remote gathering is done: each device still
         * only ever sends once (try_send_candidates_once), so a real
         * batch, whenever it arrives, is genuinely everything that peer
         * has. Marking gathering done here would be premature and, per
         * libjuice, terminal -- a later real batch would then be
         * rejected (JUICE_ERR_* from juice_add_remote_candidate: "Remote
         * candidate added after remote gathering done"), exactly the
         * live-round-trip failure the sim harness caught. */
        return ESP_OK;
    }

    if (ce->ice_ufrag_len > 0 && ce->ice_pwd_len > 0) {
        /* Supplies the peer's ICE short-term credentials so libjuice will
         * actually unfreeze and connectivity-check the candidate pairs
         * added below, instead of leaving them frozen forever (the
         * previously-documented, now-resolved ufrag/pwd gap -- see
         * docs/WIRE_PROTOCOL.md). Setting this *before* the
         * juice_add_remote_candidate() loop means each call below
         * unfreezes its own new pair immediately
         * (agent.c:agent_add_candidate_pair is gated on
         * agent->remote.ice_ufrag being non-empty) rather than needing a
         * later trigger. */
        char sdp[160];
        int n = snprintf(sdp, sizeof(sdp), "a=ice-ufrag:%.*s\r\na=ice-pwd:%.*s\r\n",
                          (int)ce->ice_ufrag_len, ce->ice_ufrag,
                          (int)ce->ice_pwd_len, ce->ice_pwd);
        if (n > 0 && (size_t)n < sizeof(sdp)) {
            int ret = juice_set_remote_description(session->agent, sdp);
            if (ret != JUICE_ERR_SUCCESS) {
                ESP_LOGW(TAG, "juice_set_remote_description failed: %d", ret);
            }
        } else {
            ESP_LOGW(TAG, "remote ICE credentials too long to build SDP (n=%d), skipping", n);
        }
    } else {
        ESP_LOGW(TAG, "CANDIDATE_EXCHANGE batch (%u candidates) has no ICE credentials -- "
                 "connectivity checks will not unfreeze", (unsigned)ce->count);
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

    /* No trickle-ICE in the wire protocol -- the one non-empty
     * CANDIDATE_EXCHANGE batch each peer ever sends
     * (try_send_candidates_once) is everything they have. */
    juice_set_remote_gathering_done(session->agent);

    /* Deliberately not set on the local-send path (try_send_candidates_once)
     * -- local gathering/send happens eagerly at boot regardless of
     * whether a connect attempt is in progress, so it isn't a meaningful
     * "this attempt is now exchanging candidates" signal. Receiving the
     * peer's batch, here, is -- by the time this fires, REQUESTING has
     * already been set (by peerlink_connect() or the NOTIFY handler),
     * since CANDIDATE_EXCHANGE only arrives after the RS relays it
     * following an approval that necessarily followed one of those. */
    peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_EXCHANGING_CANDIDATES);

    return ESP_OK;
}

juice_state_t peerlink_ice_get_state(peerlink_ice_session_t *session)
{
    xSemaphoreTake(session->mutex, portMAX_DELAY);
    juice_state_t state = session->state;
    xSemaphoreGive(session->mutex);
    return state;
}
