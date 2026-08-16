#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * nvs_flash_init() only ever needs to return ESP_ERR_NVS_NO_FREE_PAGES or
 * ESP_ERR_NVS_NEW_VERSION_FOUND (peerlink.c's ensure_nvs_ready() trigger
 * for calling nvs_flash_erase()) on real flash-wear/version conditions
 * that don't exist for a file-backed store, so this shim's version always
 * succeeds and that recovery path is simply never exercised on host --
 * same "unverifiable in this environment" category as every other
 * hardware-only behavior flagged across earlier phases.
 */
esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_erase(void);

#ifdef __cplusplus
}
#endif
