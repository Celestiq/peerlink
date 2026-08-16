#pragma once

/*
 * File-backed key/value stub standing in for ESP-IDF's nvs.h, matching the
 * subset of real NVS semantics components/peerlink/src/peerlink.c actually
 * depends on (see nvs_shim.c for the implementation):
 *
 *  - nvs_get_blob on a key that was never set (and has no pending,
 *    uncommitted write on this handle) returns ESP_ERR_NVS_NOT_FOUND.
 *  - nvs_get_blob on a stored blob larger than the caller's buffer
 *    (*length in) returns ESP_ERR_NVS_INVALID_LENGTH and sets *length to
 *    the actual stored size, distinct from not-found -- peerlink.c takes
 *    a different branch for each.
 *  - nvs_set_blob stages the write in memory; it is only durably visible
 *    to a fresh nvs_get_blob after nvs_commit() on the same handle.
 *  - nvs_erase_key returns ESP_ERR_NVS_NOT_FOUND for a key with neither a
 *    committed value nor a pending write (peerlink_reset_identity()
 *    explicitly tolerates this and treats it as success).
 */

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t nvs_handle_t;

typedef enum {
    NVS_READONLY,
    NVS_READWRITE,
} nvs_open_mode_t;

#define ESP_ERR_NVS_BASE 0x1100
#define ESP_ERR_NVS_NOT_FOUND (ESP_ERR_NVS_BASE + 1)
#define ESP_ERR_NVS_NO_FREE_PAGES (ESP_ERR_NVS_BASE + 2)
#define ESP_ERR_NVS_NEW_VERSION_FOUND (ESP_ERR_NVS_BASE + 3)
#define ESP_ERR_NVS_INVALID_LENGTH (ESP_ERR_NVS_BASE + 4)

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle);
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out_value, size_t *length);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t length);
esp_err_t nvs_commit(nvs_handle_t handle);
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key);
void nvs_close(nvs_handle_t handle);

#ifdef __cplusplus
}
#endif
