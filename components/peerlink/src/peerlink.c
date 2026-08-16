#include "peerlink.h"

#include <stdbool.h>
#include <string.h>

#include "esp_log.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "peerlink_identity.h"

static const char *TAG = "peerlink";

#define PEERLINK_NVS_NAMESPACE "peerlink"
#define PEERLINK_NVS_KEY_PRIVKEY "privkey"

static bool s_identity_ready = false;
static uint8_t s_device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN];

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

esp_err_t peerlink_connect(const char *peer_name)
{
    ESP_LOGI(TAG, "peerlink_connect(%s): not yet implemented (Phase 6)", peer_name);
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t peerlink_send(const uint8_t *data, size_t len)
{
    (void)data;
    (void)len;
    ESP_LOGI(TAG, "peerlink_send: not yet implemented (Phase 6)");
    return ESP_ERR_NOT_SUPPORTED;
}
