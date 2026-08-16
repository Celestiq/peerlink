#pragma once

/*
 * Stand-in for the ESP-IDF-generated sdkconfig.h that components/peerlink
 * normally builds against. Kconfig values become CLI args/env vars on the
 * peerlink_sim binary per the design decision recorded in the "PeerLink --
 * v0.1 design logs" Notion page (virtual two-device validation, step 1):
 * device name, RS host/port, STUN/TURN host/port, RX queue depth.
 *
 * Two different mechanisms are used, chosen per whether production code
 * already exposes a runtime setter:
 *
 *  - RS host/port and STUN host/port: production already has
 *    peerlink_set_rs_address()/peerlink_set_stun_address() runtime
 *    overrides (peerlink.h) that peerlink_sim's main() calls with its
 *    parsed CLI/env values before peerlink_init(). The CONFIG_* fallbacks
 *    below exist only so peerlink_init() has *something* if a caller
 *    somehow skipped the override -- they're not meant to be the actual
 *    channel for these two.
 *
 *  - Device name and RX queue depth have no such setter in production
 *    code (CONFIG_PEERLINK_NAME's own Kconfig help text says as much:
 *    "Compile-time only in v0.1 -- there is no runtime renaming API").
 *    Rather than add one to production .c files just for the sim, these
 *    two macros are redirected to runtime-settable globals (defined in
 *    sim_config.c, set via peerlink_sim_set_device_name()/
 *    peerlink_sim_set_rx_queue_depth() from main() before peerlink_init())
 *    -- the token substitution happens at preprocess time, but the actual
 *    *value* seen at runtime is whatever CLI/env input main() set, so
 *    zero production source changes were needed to make these into CLI
 *    inputs.
 *
 * CONFIG_PEERLINK_RX_ITEM_MAX_LEN is deliberately NOT on the CLI/env list
 * above -- it sizes peerlink_rx_item_t.data (peerlink.h), a fixed array,
 * so it must stay a compile-time constant regardless. TURN username/
 * password are likewise out of scope for this harness (v0.1 shared dev
 * credential, not exercised by the localhost sanity flow) and stay fixed.
 */

extern const char *g_peerlink_sim_device_name;
extern int g_peerlink_sim_rx_queue_depth;

#define CONFIG_PEERLINK_NAME g_peerlink_sim_device_name
#define CONFIG_PEERLINK_RX_QUEUE_DEPTH g_peerlink_sim_rx_queue_depth

#define CONFIG_PEERLINK_RS_HOST "127.0.0.1"
#define CONFIG_PEERLINK_RS_PORT 9000
#define CONFIG_PEERLINK_STUN_HOST "127.0.0.1"
#define CONFIG_PEERLINK_STUN_PORT 3478

#define CONFIG_PEERLINK_TURN_USERNAME "peerlink"
#define CONFIG_PEERLINK_TURN_PASSWORD "devsecret"

#define CONFIG_PEERLINK_RX_ITEM_MAX_LEN 512
