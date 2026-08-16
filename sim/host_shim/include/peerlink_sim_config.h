#pragma once

/*
 * Setters for the sim-only runtime configuration used by the shim
 * (sdkconfig.h's CONFIG_PEERLINK_NAME/RX_QUEUE_DEPTH redirection, and the
 * NVS shim's storage directory). peerlink_sim's main.c calls these with
 * its parsed CLI/env values before peerlink_init() -- see sim_config.c
 * and nvs_shim.c for the backing storage.
 */

#ifdef __cplusplus
extern "C" {
#endif

void peerlink_sim_set_device_name(const char *name);
void peerlink_sim_set_rx_queue_depth(int depth);

/* Directory the file-backed NVS shim reads/writes blobs under. Must be
 * distinct per simulated device sharing one machine -- two peerlink_sim
 * instances pointed at the same data-dir would corrupt/share identity. */
void peerlink_sim_set_nvs_dir(const char *dir);

#ifdef __cplusplus
}
#endif
