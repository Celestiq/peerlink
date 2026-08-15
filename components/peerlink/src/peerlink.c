#include "peerlink.h"

#include "esp_log.h"

static const char *TAG = "peerlink";

esp_err_t peerlink_init(void)
{
    ESP_LOGI(TAG, "peerlink_init: not yet implemented (Phase 6)");
    return ESP_ERR_NOT_SUPPORTED;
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
