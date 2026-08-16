#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "peerlink.h"

static const char *TAG = "hello_peer";

void app_main(void)
{
    ESP_LOGI(TAG, "PeerLink device name: %s", CONFIG_PEERLINK_NAME);
    esp_err_t err = peerlink_init();
    ESP_LOGI(TAG, "peerlink_init() returned %s", esp_err_to_name(err));
    if (err != ESP_OK) {
        return;
    }

    uint8_t device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    err = peerlink_get_device_id(device_id);
    if (err == ESP_OK) {
        char hex[2 * PEERLINK_IDENTITY_DEVICE_ID_LEN + 1];
        for (size_t i = 0; i < PEERLINK_IDENTITY_DEVICE_ID_LEN; i++) {
            snprintf(&hex[2 * i], 3, "%02x", device_id[i]);
        }
        ESP_LOGI(TAG, "device_id: %s", hex);
    } else {
        ESP_LOGE(TAG, "peerlink_get_device_id() returned %s", esp_err_to_name(err));
    }
}
