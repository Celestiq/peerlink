#pragma once

/*
 * Minimal stand-in for ESP-IDF's esp_err.h -- just enough of the numeric
 * error-code surface the peerlink production sources actually reference.
 * Values match the real ESP-IDF ones where PeerLink code checks them
 * symbolically only (never against a hardcoded number), so exact values
 * don't need to match, but are kept aligned anyway for anyone cross
 * referencing real ESP-IDF logs.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t esp_err_t;

#define ESP_OK 0
#define ESP_FAIL -1

#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT 0x107

const char *esp_err_to_name(esp_err_t code);

#ifdef __cplusplus
}
#endif
