/*
 * Backing storage for the sdkconfig.h CONFIG_PEERLINK_NAME/RX_QUEUE_DEPTH
 * redirection -- see sdkconfig.h for why these two specifically need this
 * indirection instead of the runtime setters peerlink.h already exposes
 * for RS/STUN address.
 */

#include "peerlink_sim_config.h"

const char *g_peerlink_sim_device_name = "peerlink-sim-device";
int g_peerlink_sim_rx_queue_depth = 16;

void peerlink_sim_set_device_name(const char *name)
{
    g_peerlink_sim_device_name = name;
}

void peerlink_sim_set_rx_queue_depth(int depth)
{
    g_peerlink_sim_rx_queue_depth = depth;
}
