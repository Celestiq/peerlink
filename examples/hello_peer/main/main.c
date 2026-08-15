#include "esp_log.h"
#include "peerlink.h"

static const char *TAG = "hello_peer";

void app_main(void)
{
    ESP_LOGI(TAG, "PeerLink Phase 0 skeleton build");
    esp_err_t err = peerlink_init();
    ESP_LOGI(TAG, "peerlink_init() returned %s", esp_err_to_name(err));
}
