#include "peerlink.h"

#include <stdbool.h>
#include <string.h>

#include "esp_log.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "peerlink_ice.h"
#include "peerlink_identity.h"
#include "peerlink_rs_client.h"

static const char *TAG = "peerlink";

#define PEERLINK_NVS_NAMESPACE "peerlink"
#define PEERLINK_NVS_KEY_PRIVKEY "privkey"

/* Long enough for any realistic hostname/IP literal; peerlink_set_rs_address()
 * rejects anything that doesn't fit rather than silently truncating. */
#define PEERLINK_RS_HOST_MAX_LEN 128

static bool s_identity_ready = false;
static uint8_t s_device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN];

static bool s_rs_address_overridden = false;
static char s_rs_host[PEERLINK_RS_HOST_MAX_LEN];
static uint16_t s_rs_port;

/* Same sizing/override-precedence pattern as PEERLINK_RS_HOST_MAX_LEN. */
#define PEERLINK_STUN_HOST_MAX_LEN 128
static bool s_stun_address_overridden = false;
static char s_stun_host[PEERLINK_STUN_HOST_MAX_LEN];
static uint16_t s_stun_port;

static esp_err_t ensure_nvs_ready(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err != ESP_OK) {
            return err;
        }
        err = nvs_flash_init();
    }
    return err;
}

/* Fills out_seed with fresh random bytes from the hardware RNG, via
 * mbedTLS's entropy/CTR-DRBG (ESP-IDF wires mbedtls_hardware_poll as the
 * entropy source). Returns a non-ESP_OK error rather than leaving out_seed
 * partially filled if either step fails. */
static esp_err_t generate_seed(uint8_t out_seed[PEERLINK_IDENTITY_SEED_LEN])
{
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);

    esp_err_t ret = ESP_OK;
    int mbed_err = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, NULL, 0);
    if (mbed_err != 0) {
        ESP_LOGE(TAG, "mbedtls_ctr_drbg_seed failed: -0x%04x", (unsigned int)-mbed_err);
        ret = ESP_FAIL;
        goto cleanup;
    }

    mbed_err = mbedtls_ctr_drbg_random(&drbg, out_seed, PEERLINK_IDENTITY_SEED_LEN);
    if (mbed_err != 0) {
        ESP_LOGE(TAG, "mbedtls_ctr_drbg_random failed: -0x%04x", (unsigned int)-mbed_err);
        ret = ESP_FAIL;
    }

cleanup:
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return ret;
}

/* Loads the persisted 32-byte seed from NVS, or generates and persists a new
 * one if none is stored yet (or the stored blob is the wrong length). */
static esp_err_t load_or_generate_seed(uint8_t out_seed[PEERLINK_IDENTITY_SEED_LEN])
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(PEERLINK_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }

    size_t len = PEERLINK_IDENTITY_SEED_LEN;
    err = nvs_get_blob(handle, PEERLINK_NVS_KEY_PRIVKEY, out_seed, &len);
    if (err == ESP_OK && len == PEERLINK_IDENTITY_SEED_LEN) {
        nvs_close(handle);
        return ESP_OK;
    }
    if (err == ESP_OK && len != PEERLINK_IDENTITY_SEED_LEN) {
        ESP_LOGW(TAG, "stored privkey has unexpected length %u, regenerating",
                 (unsigned int)len);
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "nvs_get_blob(privkey) failed: %s", esp_err_to_name(err));
        nvs_close(handle);
        return err;
    }

    err = generate_seed(out_seed);
    if (err != ESP_OK) {
        nvs_close(handle);
        return err;
    }

    err = nvs_set_blob(handle, PEERLINK_NVS_KEY_PRIVKEY, out_seed, PEERLINK_IDENTITY_SEED_LEN);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to persist privkey: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t peerlink_init(void)
{
    esp_err_t err = ensure_nvs_ready();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return err;
    }

    uint8_t seed[PEERLINK_IDENTITY_SEED_LEN];
    err = load_or_generate_seed(seed);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t pubkey[PEERLINK_IDENTITY_PUBKEY_LEN];
    peerlink_identity_derive(seed, pubkey, s_device_id);
    memset(seed, 0, sizeof(seed));
    memset(pubkey, 0, sizeof(pubkey));

    s_identity_ready = true;
    ESP_LOGI(TAG, "peerlink_init: identity ready");

    const char *stun_host = s_stun_address_overridden ? s_stun_host : CONFIG_PEERLINK_STUN_HOST;
    uint16_t stun_port = s_stun_address_overridden ? s_stun_port : (uint16_t)CONFIG_PEERLINK_STUN_PORT;

    /* Kicked off before the (blocking, up to 10s) RS connect below so ICE
     * gathering genuinely runs in parallel with it, in libjuice's own
     * background FreeRTOS task -- matches the Phase 5 design decision. */
    err = peerlink_ice_init(stun_host, stun_port);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "peerlink_ice_init(%s:%u) failed: %s", stun_host,
                 (unsigned int)stun_port, esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "peerlink_init: ICE gathering started");

    const char *rs_host = s_rs_address_overridden ? s_rs_host : CONFIG_PEERLINK_RS_HOST;
    uint16_t rs_port = s_rs_address_overridden ? s_rs_port : (uint16_t)CONFIG_PEERLINK_RS_PORT;

    err = peerlink_rsclient_start(rs_host, rs_port, s_device_id, CONFIG_PEERLINK_NAME);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "peerlink_rsclient_start(%s:%u) failed: %s", rs_host,
                 (unsigned int)rs_port, esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "peerlink_init: RS client connected");
    return ESP_OK;
}

esp_err_t peerlink_get_device_id(uint8_t out_device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN])
{
    if (!s_identity_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    memcpy(out_device_id, s_device_id, PEERLINK_IDENTITY_DEVICE_ID_LEN);
    return ESP_OK;
}

esp_err_t peerlink_reset_identity(void)
{
    esp_err_t err = ensure_nvs_ready();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return err;
    }

    nvs_handle_t handle;
    err = nvs_open(PEERLINK_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }

    err = nvs_erase_key(handle, PEERLINK_NVS_KEY_PRIVKEY);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK; /* nothing to erase — treat as success */
    }
    nvs_close(handle);

    s_identity_ready = false;
    memset(s_device_id, 0, sizeof(s_device_id));

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to erase privkey: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "peerlink_reset_identity: identity erased, "
                       "will regenerate on next peerlink_init()");
    }
    return err;
}

esp_err_t peerlink_set_rs_address(const char *host, uint16_t port)
{
    if (peerlink_rsclient_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t len = strlen(host);
    if (len == 0 || len >= PEERLINK_RS_HOST_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(s_rs_host, host, len + 1);
    s_rs_port = port;
    s_rs_address_overridden = true;
    return ESP_OK;
}

esp_err_t peerlink_set_stun_address(const char *host, uint16_t port)
{
    if (peerlink_ice_is_initialized()) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t len = strlen(host);
    if (len == 0 || len >= PEERLINK_STUN_HOST_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(s_stun_host, host, len + 1);
    s_stun_port = port;
    s_stun_address_overridden = true;
    return ESP_OK;
}

void peerlink_set_state_callback(peerlink_state_cb_t cb, void *ctx)
{
    peerlink_ice_set_state_callback(cb, ctx);
}

esp_err_t peerlink_connect(const char *peer_name)
{
    /* v0.1's registry has exactly one, always-known placeholder session
     * regardless of peer_name (same simplification the CANDIDATE_EXCHANGE
     * handler already relies on) -- peer_name only goes out on the wire
     * in CONNECT_REQUEST below. */
    peerlink_ice_session_t *session = peerlink_ice_get_or_create(PEERLINK_ICE_V01_PLACEHOLDER_KEY);
    if (session == NULL) {
        return ESP_FAIL;
    }

    peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_REGISTERING);

    if (!peerlink_rsclient_is_connected()) {
        peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_FAILED);
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = peerlink_rsclient_send_connect_request(peer_name);
    if (err != ESP_OK) {
        peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_FAILED);
        return err;
    }

    peerlink_ice_set_conn_state(session, PEERLINK_CONN_STATE_REQUESTING);
    peerlink_ice_arm_connect_timeout(session);
    return ESP_OK;
}

esp_err_t peerlink_send(const uint8_t *data, size_t len)
{
    peerlink_ice_session_t *session = peerlink_ice_get_or_create(PEERLINK_ICE_V01_PLACEHOLDER_KEY);
    if (session == NULL) {
        return ESP_FAIL;
    }
    return peerlink_ice_send(session, data, len);
}

esp_err_t peerlink_receive(peerlink_rx_item_t *out_item, uint32_t timeout_ms)
{
    return peerlink_ice_receive(out_item, timeout_ms);
}

uint32_t peerlink_get_dropped_count(void)
{
    return peerlink_ice_get_dropped_count();
}
