/*
 * peerlink_sim -- host simulation binary for PeerLink v0.1.
 *
 * Links the real production sources under components/peerlink/src/ against
 * the POSIX shim in sim/host_shim/ instead of ESP-IDF. Runs exactly one
 * PeerLink device; which one is a CLI flag (--name/--connect), not a
 * compile-time choice, so the same binary plays both sides of a
 * register -> connect -> candidate-exchange -> ICE round trip.
 *
 * This is the host build target from "virtual two-device validation"
 * (Notion, "PeerLink -- v0.1 design logs"), steps 1-2 only: it proves the
 * full protocol/ICE-negotiation logic works end to end against a real
 * Rendezvous Server (and, if pointed at one, real coturn). Running two
 * instances on one machine/one IP does NOT prove traversal across
 * genuinely separate NAT'd networks -- that's steps 3-4 (Linux
 * network-namespace isolation), explicitly out of scope here. See
 * sim/README.md.
 */

#include "peerlink.h"
#include "peerlink_sim_config.h"

#include "juice/juice.h"

#include <getopt.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static _Atomic int g_state = PEERLINK_CONN_STATE_IDLE;

static const char *state_name(peerlink_conn_state_t s)
{
    switch (s) {
    case PEERLINK_CONN_STATE_IDLE:
        return "IDLE";
    case PEERLINK_CONN_STATE_REGISTERING:
        return "REGISTERING";
    case PEERLINK_CONN_STATE_REQUESTING:
        return "REQUESTING";
    case PEERLINK_CONN_STATE_EXCHANGING_CANDIDATES:
        return "EXCHANGING_CANDIDATES";
    case PEERLINK_CONN_STATE_CONNECTING:
        return "CONNECTING";
    case PEERLINK_CONN_STATE_CONNECTED:
        return "CONNECTED";
    case PEERLINK_CONN_STATE_FAILED:
        return "FAILED";
    default:
        return "UNKNOWN";
    }
}

static void on_state_change(peerlink_conn_state_t state, void *ctx)
{
    (void)ctx;
    atomic_store(&g_state, (int)state);
    fprintf(stderr, "[peerlink_sim] state -> %s\n", state_name(state));
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s --name <device-name> [options]\n"
            "\n"
            "Host simulation binary for PeerLink v0.1 -- links the real production\n"
            "peerlink sources against a POSIX shim (no ESP-IDF). Which device this\n"
            "process acts as is a CLI flag, not a compile-time choice.\n"
            "\n"
            "Each option is also settable via the listed PEERLINK_SIM_* env var;\n"
            "a CLI flag wins if both are given.\n"
            "\n"
            "  -n, --name <name>          device name registered with the RS [required]\n"
            "                              (PEERLINK_SIM_NAME)\n"
            "  -c, --connect <peer-name>  call peerlink_connect(peer-name) after init\n"
            "                              (PEERLINK_SIM_CONNECT)\n"
            "  -r, --rs-host <host>       Rendezvous Server host, default 127.0.0.1\n"
            "                              (PEERLINK_SIM_RS_HOST)\n"
            "  -p, --rs-port <port>       Rendezvous Server port, default 9000\n"
            "                              (PEERLINK_SIM_RS_PORT)\n"
            "  -s, --stun-host <host>     STUN/TURN host, default 127.0.0.1\n"
            "                              (PEERLINK_SIM_STUN_HOST)\n"
            "  -P, --stun-port <port>     STUN/TURN port, default 3478\n"
            "                              (PEERLINK_SIM_STUN_PORT)\n"
            "  -q, --rx-queue-depth <n>   receive queue depth, default 16\n"
            "                              (PEERLINK_SIM_RX_QUEUE_DEPTH)\n"
            "  -d, --data-dir <path>      file-backed NVS storage dir, default\n"
            "                              ./peerlink_sim_data/<name> (PEERLINK_SIM_DATA_DIR)\n"
            "  -m, --send <message>       send this once CONNECTED (PEERLINK_SIM_SEND)\n"
            "  -t, --duration <seconds>   exit after this many seconds, default 60\n"
            "                              (PEERLINK_SIM_DURATION)\n"
            "  -v, --verbose              enable libjuice's own DEBUG-level ICE logging\n"
            "  -h, --help                 show this help\n",
            prog);
}

int main(int argc, char **argv)
{
    const char *name = getenv("PEERLINK_SIM_NAME");
    const char *connect_peer = getenv("PEERLINK_SIM_CONNECT");
    const char *rs_host = getenv("PEERLINK_SIM_RS_HOST");
    const char *rs_port_s = getenv("PEERLINK_SIM_RS_PORT");
    const char *stun_host = getenv("PEERLINK_SIM_STUN_HOST");
    const char *stun_port_s = getenv("PEERLINK_SIM_STUN_PORT");
    const char *rx_depth_s = getenv("PEERLINK_SIM_RX_QUEUE_DEPTH");
    const char *data_dir = getenv("PEERLINK_SIM_DATA_DIR");
    const char *send_msg = getenv("PEERLINK_SIM_SEND");
    const char *duration_s = getenv("PEERLINK_SIM_DURATION");

    static const struct option long_opts[] = {
        {"name", required_argument, NULL, 'n'},
        {"connect", required_argument, NULL, 'c'},
        {"rs-host", required_argument, NULL, 'r'},
        {"rs-port", required_argument, NULL, 'p'},
        {"stun-host", required_argument, NULL, 's'},
        {"stun-port", required_argument, NULL, 'P'},
        {"rx-queue-depth", required_argument, NULL, 'q'},
        {"data-dir", required_argument, NULL, 'd'},
        {"send", required_argument, NULL, 'm'},
        {"duration", required_argument, NULL, 't'},
        {"verbose", no_argument, NULL, 'v'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    bool verbose = false;
    int opt;
    while ((opt = getopt_long(argc, argv, "n:c:r:p:s:P:q:d:m:t:vh", long_opts, NULL)) != -1) {
        switch (opt) {
        case 'n':
            name = optarg;
            break;
        case 'c':
            connect_peer = optarg;
            break;
        case 'r':
            rs_host = optarg;
            break;
        case 'p':
            rs_port_s = optarg;
            break;
        case 's':
            stun_host = optarg;
            break;
        case 'P':
            stun_port_s = optarg;
            break;
        case 'q':
            rx_depth_s = optarg;
            break;
        case 'd':
            data_dir = optarg;
            break;
        case 'm':
            send_msg = optarg;
            break;
        case 't':
            duration_s = optarg;
            break;
        case 'v':
            verbose = true;
            break;
        case 'h':
            print_usage(argv[0]);
            return 0;
        default:
            print_usage(argv[0]);
            return 2;
        }
    }

    if (name == NULL || name[0] == '\0') {
        fprintf(stderr, "peerlink_sim: --name is required\n");
        print_usage(argv[0]);
        return 2;
    }

    if (rs_host == NULL) {
        rs_host = "127.0.0.1";
    }
    uint16_t rs_port = rs_port_s != NULL ? (uint16_t)atoi(rs_port_s) : 9000;
    if (stun_host == NULL) {
        stun_host = "127.0.0.1";
    }
    uint16_t stun_port = stun_port_s != NULL ? (uint16_t)atoi(stun_port_s) : 3478;
    int rx_depth = rx_depth_s != NULL ? atoi(rx_depth_s) : 16;
    int duration = duration_s != NULL ? atoi(duration_s) : 60;

    char default_data_dir[512];
    if (data_dir == NULL) {
        snprintf(default_data_dir, sizeof(default_data_dir), "./peerlink_sim_data/%s", name);
        data_dir = default_data_dir;
    }

    if (verbose) {
        juice_set_log_level(JUICE_LOG_LEVEL_VERBOSE);
    }

    peerlink_sim_set_device_name(name);
    peerlink_sim_set_rx_queue_depth(rx_depth);
    peerlink_sim_set_nvs_dir(data_dir);
    peerlink_set_state_callback(on_state_change, NULL);

    fprintf(stderr,
            "[peerlink_sim] name=%s rs=%s:%u stun=%s:%u data-dir=%s rx-queue-depth=%d "
            "duration=%ds\n",
            name, rs_host, (unsigned)rs_port, stun_host, (unsigned)stun_port, data_dir, rx_depth,
            duration);

    esp_err_t err = peerlink_set_rs_address(rs_host, rs_port);
    if (err != ESP_OK) {
        fprintf(stderr, "peerlink_sim: peerlink_set_rs_address failed: %s\n", esp_err_to_name(err));
        return 1;
    }
    err = peerlink_set_stun_address(stun_host, stun_port);
    if (err != ESP_OK) {
        fprintf(stderr, "peerlink_sim: peerlink_set_stun_address failed: %s\n",
                esp_err_to_name(err));
        return 1;
    }

    err = peerlink_init();
    if (err != ESP_OK) {
        fprintf(stderr, "peerlink_sim: peerlink_init failed: %s\n", esp_err_to_name(err));
        return 1;
    }

    uint8_t device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    peerlink_get_device_id(device_id);
    char hex[PEERLINK_IDENTITY_DEVICE_ID_LEN * 2 + 1];
    for (size_t i = 0; i < PEERLINK_IDENTITY_DEVICE_ID_LEN; i++) {
        snprintf(hex + i * 2, 3, "%02x", device_id[i]);
    }
    fprintf(stderr, "[peerlink_sim] device_id=%s\n", hex);

    if (connect_peer != NULL) {
        fprintf(stderr, "[peerlink_sim] connecting to %s...\n", connect_peer);
        err = peerlink_connect(connect_peer);
        if (err != ESP_OK) {
            fprintf(stderr, "peerlink_sim: peerlink_connect failed: %s\n", esp_err_to_name(err));
        }
    }

    bool sent = false;
    time_t start = time(NULL);
    while (difftime(time(NULL), start) < (double)duration) {
        peerlink_conn_state_t state = (peerlink_conn_state_t)atomic_load(&g_state);

        if (send_msg != NULL && !sent && state == PEERLINK_CONN_STATE_CONNECTED) {
            err = peerlink_send((const uint8_t *)send_msg, strlen(send_msg));
            fprintf(stderr, "[peerlink_sim] send(\"%s\") -> %s\n", send_msg, esp_err_to_name(err));
            sent = true;
        }

        peerlink_rx_item_t item;
        if (peerlink_receive(&item, 500) == ESP_OK) {
            fprintf(stderr, "[peerlink_sim] recv %zu bytes from %s: %.*s\n", item.len,
                    item.peer_name, (int)item.len, (const char *)item.data);
        }

        if (state == PEERLINK_CONN_STATE_FAILED) {
            fprintf(stderr, "[peerlink_sim] connection FAILED, exiting early\n");
            break;
        }
    }

    fprintf(stderr, "[peerlink_sim] exiting, final state=%s, dropped=%u\n",
            state_name((peerlink_conn_state_t)atomic_load(&g_state)),
            (unsigned)peerlink_get_dropped_count());
    return 0;
}
