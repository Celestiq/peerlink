#pragma once

/*
 * Minimal stand-in for ESP-IDF's esp_log.h. Every PeerLink production call
 * site uses the tag+format+varargs form only (never the lower-level
 * esp_log_write/esp_log_level_set APIs), so plain stderr lines are enough
 * for a host sim -- there's no log level filtering here, everything prints.
 *
 * The trailing-comma-elision form (", ## __VA_ARGS__") is a GNU/Clang
 * extension, not standard C99/C11 -- deliberately used here since every
 * ESP_LOG* call site in production code (some with zero extra args, e.g.
 * ESP_LOGI(TAG, "peerlink_init: identity ready")) needs it, sim/ is not
 * built with -Wpedantic, and both compilers this project targets on macOS
 * (Apple Clang and gcc) support it.
 */

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_LOGE(tag, fmt, ...) fprintf(stderr, "E (%s) " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) fprintf(stderr, "W (%s) " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) fprintf(stderr, "I (%s) " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) fprintf(stderr, "D (%s) " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) fprintf(stderr, "V (%s) " fmt "\n", tag, ##__VA_ARGS__)

#ifdef __cplusplus
}
#endif
