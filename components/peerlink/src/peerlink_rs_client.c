#include "peerlink_rs_client.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

#include "peerlink_ice.h"
#include "peerlink_protocol.h"

static const char *TAG = "peerlink_rs";

/* Worst-case CANDIDATE_EXCHANGE frame, computed from the actual vendored
 * limits rather than assumed from typical SDP string lengths (a candidate
 * can legitimately use the full JUICE_MAX_CANDIDATE_SDP_STRING_LEN-1
 * bytes libjuice allows, not just the ~100 realistic bytes seen in
 * practice): request_id (2B) + ice_ufrag (1B prefix + up to
 * PEERLINK_PROTO_MAX_ICE_CRED_LEN bytes) + ice_pwd (same) + count (1B) +
 * PEERLINK_ICE_MAX_CANDIDATES x (2B length prefix + up to
 * JUICE_MAX_CANDIDATE_SDP_STRING_LEN-1 bytes of candidate data) + the 3B
 * frame header (2B length + 1B type). This is also the largest message
 * either buffer below ever needs to hold -- REGISTER/CONNECT_REQUEST/
 * APPROVE/HEARTBEAT all top out far smaller (REGISTER's 32 + 1 + 32 = 65
 * bytes). No per-message dynamic allocation. */
#define PEERLINK_RS_CANDIDATE_EXCHANGE_FRAME_MAX                                                 \
    (2 + 2 * (1 + PEERLINK_PROTO_MAX_ICE_CRED_LEN) + 1 +                                         \
     PEERLINK_ICE_MAX_CANDIDATES * (2 + (JUICE_MAX_CANDIDATE_SDP_STRING_LEN - 1)) +               \
     PEERLINK_PROTO_FRAME_HEADER_LEN + 1)

#define RX_BUF_LEN PEERLINK_RS_CANDIDATE_EXCHANGE_FRAME_MAX
#define RECV_CHUNK_LEN 256
#define SEND_BUF_LEN PEERLINK_RS_CANDIDATE_EXCHANGE_FRAME_MAX

#define HEARTBEAT_INTERVAL_MS 30000
#define CONNECT_TIMEOUT_MS 10000
#define RECV_POLL_TIMEOUT_MS 1000
/* send_frame()'s own SEND_BUF_LEN-sized stack buffer needs real headroom
 * now that SEND_BUF_LEN covers the CANDIDATE_EXCHANGE worst case rather
 * than REGISTER's ~65 bytes. */
#define RS_TASK_STACK_SIZE 6144
#define RS_TASK_PRIORITY 5

static int s_sock = -1;
static SemaphoreHandle_t s_send_mutex = NULL;
static TaskHandle_t s_task = NULL;
static volatile bool s_connected = false;

/* Serializes every write to s_sock -- both the receive task (HEARTBEAT,
 * auto-APPROVE) and caller-invoked peerlink_rsclient_send_connect_request()
 * send frames, and a torn/interleaved write would corrupt framing for
 * whichever peer reads it next. */
static esp_err_t send_frame(peerlink_msg_type_t type, const uint8_t *payload,
                             size_t payload_len)
{
    if (s_sock < 0) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t buf[SEND_BUF_LEN];
    int n = peerlink_proto_write_frame(buf, sizeof(buf), type, payload, payload_len);
    if (n < 0) {
        ESP_LOGE(TAG, "send_frame: encode failed: %d", n);
        return ESP_FAIL;
    }

    xSemaphoreTake(s_send_mutex, portMAX_DELAY);
    esp_err_t ret = ESP_OK;
    size_t sent = 0;
    while (sent < (size_t)n) {
        int w = send(s_sock, buf + sent, (size_t)n - sent, 0);
        if (w <= 0) {
            ESP_LOGE(TAG, "send_frame: send() failed: errno %d", errno);
            ret = ESP_FAIL;
            break;
        }
        sent += (size_t)w;
    }
    xSemaphoreGive(s_send_mutex);
    return ret;
}

/* Opens a TCP connection to host:port with a bounded connect timeout, so a
 * boot with an unreachable RS fails peerlink_init() instead of hanging it
 * forever -- v0.1 has no reconnection logic, but an indefinite hang here
 * would be a worse failure mode than a clean error. */
static esp_err_t tcp_connect(const char *host, uint16_t port, int *out_sock)
{
    char port_str[6];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned int)port);

    struct addrinfo hints = {
        .ai_family = AF_UNSPEC,
        .ai_socktype = SOCK_STREAM,
    };
    struct addrinfo *res = NULL;
    int gai_err = getaddrinfo(host, port_str, &hints, &res);
    if (gai_err != 0 || res == NULL) {
        ESP_LOGE(TAG, "getaddrinfo(%s:%u) failed: %d", host, (unsigned int)port, gai_err);
        return ESP_FAIL;
    }

    int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock < 0) {
        ESP_LOGE(TAG, "socket() failed: errno %d", errno);
        freeaddrinfo(res);
        return ESP_FAIL;
    }

    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);

    int conn_err = connect(sock, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (conn_err < 0 && errno != EINPROGRESS) {
        ESP_LOGE(TAG, "connect() failed: errno %d", errno);
        close(sock);
        return ESP_FAIL;
    }

    if (conn_err < 0) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        struct timeval tv = {
            .tv_sec = CONNECT_TIMEOUT_MS / 1000,
            .tv_usec = (CONNECT_TIMEOUT_MS % 1000) * 1000,
        };
        int sel = select(sock + 1, NULL, &wfds, NULL, &tv);
        if (sel <= 0) {
            ESP_LOGE(TAG, "connect() to %s:%u timed out after %d ms", host,
                      (unsigned int)port, CONNECT_TIMEOUT_MS);
            close(sock);
            return ESP_ERR_TIMEOUT;
        }
        int so_err = 0;
        socklen_t so_err_len = sizeof(so_err);
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &so_err_len) < 0 || so_err != 0) {
            ESP_LOGE(TAG, "connect() to %s:%u failed: so_error %d", host,
                      (unsigned int)port, so_err);
            close(sock);
            return ESP_FAIL;
        }
    }

    /* Back to blocking: send_frame()/recv() below rely on blocking
     * semantics, with a receive timeout applied separately so the task
     * loop can still poll the heartbeat timer. */
    fcntl(sock, F_SETFL, flags);

    struct timeval rcv_tv = {
        .tv_sec = RECV_POLL_TIMEOUT_MS / 1000,
        .tv_usec = (RECV_POLL_TIMEOUT_MS % 1000) * 1000,
    };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));

    *out_sock = sock;
    return ESP_OK;
}

/* Handles one decoded frame from the RS. Returns false if the connection
 * should be torn down (protocol violation / undecodable frame); true to
 * keep going. */
static bool handle_frame(peerlink_msg_type_t type, const uint8_t *payload, size_t payload_len)
{
    switch (type) {
    case PEERLINK_MSG_NOTIFY: {
        peerlink_msg_notify_t notify;
        int err = peerlink_proto_decode_notify(payload, payload_len, &notify);
        if (err != PEERLINK_PROTO_OK) {
            ESP_LOGE(TAG, "failed to decode NOTIFY: %d", err);
            return false;
        }
        ESP_LOGI(TAG, "NOTIFY: request_id=%u requester=%.*s",
                 (unsigned int)notify.request_id, (int)notify.requester_name_len,
                 notify.requester_name);

        /* Auto-approve: no real allowlist in v0.1, matching the RS's own
         * hardcoded always-approve decision function. */
        uint8_t resp[2];
        int resp_len = peerlink_proto_encode_request_id(resp, sizeof(resp), notify.request_id);
        if (resp_len >= 0) {
            send_frame(PEERLINK_MSG_APPROVE, resp, (size_t)resp_len);
        } else {
            ESP_LOGE(TAG, "failed to encode APPROVE: %d", resp_len);
        }

        /* Receiver side of the Phase 6 connect state machine -- mirrors
         * peerlink_connect()'s initiator-side transitions. Wiring this
         * doesn't gate the auto-approve above: APPROVE is still sent even
         * if session lookup/creation fails here. */
        peerlink_ice_session_t *session =
            peerlink_ice_get_or_create(PEERLINK_ICE_V01_PLACEHOLDER_KEY);
        if (session != NULL) {
            peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_REGISTERING);
            peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_REQUESTING);
            peerlink_ice_arm_connect_timeout(session);
        } else {
            ESP_LOGW(TAG, "no ICE session available to track connect state for NOTIFY");
        }
        return true;
    }
    case PEERLINK_MSG_CANDIDATE_EXCHANGE: {
        peerlink_msg_candidate_exchange_t ce;
        int err = peerlink_proto_decode_candidate_exchange(payload, payload_len, &ce);
        if (err != PEERLINK_PROTO_OK) {
            ESP_LOGE(TAG, "failed to decode CANDIDATE_EXCHANGE: %d", err);
            return false;
        }
        ESP_LOGI(TAG, "CANDIDATE_EXCHANGE: request_id=%u count=%u ufrag_len=%u pwd_len=%u",
                 (unsigned int)ce.request_id, (unsigned int)ce.count,
                 (unsigned int)ce.ice_ufrag_len, (unsigned int)ce.ice_pwd_len);

        peerlink_ice_session_t *session =
            peerlink_ice_get_or_create(PEERLINK_ICE_V01_PLACEHOLDER_KEY);
        if (session != NULL) {
            esp_err_t ice_err = peerlink_ice_add_remote_candidates(session, &ce);
            if (ice_err != ESP_OK) {
                ESP_LOGW(TAG, "peerlink_ice_add_remote_candidates failed: %s",
                         esp_err_to_name(ice_err));
            }
        } else {
            ESP_LOGW(TAG, "no ICE session available for incoming candidates");
        }
        return true;
    }
    case PEERLINK_MSG_HEARTBEAT: {
        peerlink_msg_heartbeat_t hb;
        int err = peerlink_proto_decode_heartbeat(payload, payload_len, &hb);
        if (err != PEERLINK_PROTO_OK) {
            ESP_LOGE(TAG, "failed to decode HEARTBEAT: %d", err);
            return false;
        }
        return true; /* no-op, no ack expected */
    }
    case PEERLINK_MSG_ERROR: {
        peerlink_msg_error_t e;
        int err = peerlink_proto_decode_error(payload, payload_len, &e);
        if (err != PEERLINK_PROTO_OK) {
            ESP_LOGE(TAG, "failed to decode ERROR: %d", err);
            return false;
        }
        ESP_LOGW(TAG, "RS ERROR: code=0x%02x message=%.*s", e.error_code,
                 (int)e.message_len, e.message);
        /* TARGET_NOT_FOUND is business-level -- the RS keeps the
         * connection open. Every other code is a protocol violation the
         * RS is closing its side over. */
        return e.error_code == PEERLINK_PROTO_ERRCODE_TARGET_NOT_FOUND;
    }
    default:
        ESP_LOGE(TAG, "unexpected message type 0x%02x from RS", (unsigned int)type);
        return false;
    }
}

static void rs_task(void *arg)
{
    (void)arg;
    static uint8_t rx_buf[RX_BUF_LEN];
    size_t rx_len = 0;
    TickType_t last_heartbeat = xTaskGetTickCount();

    while (s_connected) {
        uint8_t tmp[RECV_CHUNK_LEN];
        int n = recv(s_sock, tmp, sizeof(tmp), 0);
        if (n > 0) {
            if (rx_len + (size_t)n > RX_BUF_LEN) {
                ESP_LOGE(TAG, "RS message buffer overflow (have %u, +%d > %d), dropping connection",
                         (unsigned int)rx_len, n, RX_BUF_LEN);
                break;
            }
            memcpy(rx_buf + rx_len, tmp, (size_t)n);
            rx_len += (size_t)n;

            for (;;) {
                peerlink_msg_type_t type;
                const uint8_t *payload;
                size_t payload_len;
                int consumed = peerlink_proto_read_frame(rx_buf, rx_len, &type, &payload, &payload_len);
                if (consumed == PEERLINK_PROTO_ERR_TRUNCATED) {
                    break; /* need more bytes before the next frame decodes */
                }
                if (consumed < 0) {
                    ESP_LOGE(TAG, "malformed frame from RS: %d, dropping connection", consumed);
                    goto done;
                }
                bool keep_going = handle_frame(type, payload, payload_len);
                memmove(rx_buf, rx_buf + consumed, rx_len - (size_t)consumed);
                rx_len -= (size_t)consumed;
                if (!keep_going) {
                    goto done;
                }
            }
        } else if (n == 0) {
            ESP_LOGW(TAG, "RS closed the connection");
            break;
        } else if (errno != EWOULDBLOCK && errno != EAGAIN) {
            ESP_LOGE(TAG, "recv() failed: errno %d", errno);
            break;
        }
        /* else: recv() timed out (SO_RCVTIMEO) -- fall through to the
         * heartbeat check below and loop back. */

        TickType_t now = xTaskGetTickCount();
        if ((now - last_heartbeat) * portTICK_PERIOD_MS >= HEARTBEAT_INTERVAL_MS) {
            peerlink_msg_heartbeat_t hb = {.has_nonce = 0, .nonce = 0};
            uint8_t hb_payload[4];
            int hb_len = peerlink_proto_encode_heartbeat(hb_payload, sizeof(hb_payload), &hb);
            if (hb_len >= 0) {
                send_frame(PEERLINK_MSG_HEARTBEAT, hb_payload, (size_t)hb_len);
            }
            last_heartbeat = now;
        }
    }

done:
    s_connected = false;
    close(s_sock);
    s_sock = -1;
    ESP_LOGW(TAG, "RS client task exiting (no reconnection in v0.1)");
    s_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t peerlink_rsclient_start(const char *host, uint16_t port,
                                   const uint8_t device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN],
                                   const char *name)
{
    if (s_connected) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_send_mutex == NULL) {
        s_send_mutex = xSemaphoreCreateMutex();
        if (s_send_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    size_t name_len = strlen(name);
    if (name_len < PEERLINK_PROTO_MIN_NAME_LEN || name_len > PEERLINK_PROTO_MAX_NAME_LEN) {
        ESP_LOGE(TAG, "device name length %u out of range", (unsigned int)name_len);
        return ESP_ERR_INVALID_ARG;
    }

    int sock = -1;
    esp_err_t err = tcp_connect(host, port, &sock);
    if (err != ESP_OK) {
        return err;
    }
    s_sock = sock;

    peerlink_msg_register_t reg = {0};
    memcpy(reg.device_id, device_id, PEERLINK_PROTO_DEVICE_ID_LEN);
    memcpy(reg.name, name, name_len);
    reg.name_len = (uint8_t)name_len;

    uint8_t payload[PEERLINK_PROTO_DEVICE_ID_LEN + 1 + PEERLINK_PROTO_MAX_NAME_LEN];
    int payload_len = peerlink_proto_encode_register(payload, sizeof(payload), &reg);
    if (payload_len < 0) {
        ESP_LOGE(TAG, "encode_register failed: %d", payload_len);
        close(sock);
        s_sock = -1;
        return ESP_FAIL;
    }

    err = send_frame(PEERLINK_MSG_REGISTER, payload, (size_t)payload_len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to send REGISTER: %s", esp_err_to_name(err));
        close(sock);
        s_sock = -1;
        return err;
    }

    s_connected = true;

    BaseType_t ok = xTaskCreate(rs_task, "peerlink_rs", RS_TASK_STACK_SIZE, NULL,
                                 RS_TASK_PRIORITY, &s_task);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create RS client task");
        s_connected = false;
        close(sock);
        s_sock = -1;
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "RS client connected to %s:%u, REGISTER sent (name=%s)", host,
             (unsigned int)port, name);
    return ESP_OK;
}

bool peerlink_rsclient_is_connected(void)
{
    return s_connected;
}

esp_err_t peerlink_rsclient_send_connect_request(const char *target_name)
{
    if (!s_connected) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t len = strlen(target_name);
    if (len < PEERLINK_PROTO_MIN_NAME_LEN || len > PEERLINK_PROTO_MAX_NAME_LEN) {
        return ESP_ERR_INVALID_ARG;
    }

    peerlink_msg_connect_request_t msg = {0};
    memcpy(msg.target_name, target_name, len);
    msg.target_name_len = (uint8_t)len;

    uint8_t payload[1 + PEERLINK_PROTO_MAX_NAME_LEN];
    int payload_len = peerlink_proto_encode_connect_request(payload, sizeof(payload), &msg);
    if (payload_len < 0) {
        ESP_LOGE(TAG, "encode_connect_request failed: %d", payload_len);
        return ESP_FAIL;
    }

    return send_frame(PEERLINK_MSG_CONNECT_REQUEST, payload, (size_t)payload_len);
}

esp_err_t peerlink_rsclient_send_candidate_exchange(const char *ice_ufrag, uint8_t ice_ufrag_len,
                                                      const char *ice_pwd, uint8_t ice_pwd_len,
                                                      const uint8_t *const *candidates,
                                                      const uint16_t *candidate_lens,
                                                      uint8_t count)
{
    if (!s_connected) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t payload[SEND_BUF_LEN];
    int payload_len = peerlink_proto_encode_candidate_exchange(
        payload, sizeof(payload), 0, ice_ufrag, ice_ufrag_len, ice_pwd, ice_pwd_len, count,
        candidates, candidate_lens);
    if (payload_len < 0) {
        ESP_LOGE(TAG, "encode_candidate_exchange failed: %d", payload_len);
        return ESP_FAIL;
    }

    return send_frame(PEERLINK_MSG_CANDIDATE_EXCHANGE, payload, (size_t)payload_len);
}
