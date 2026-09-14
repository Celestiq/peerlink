# PeerLink

**Direct peer-to-peer connections between ESP32 devices anywhere on the Internet, with no cloud broker in the data path.**

<p align="center">
  <img src="docs/assets/how-it-works.gif" alt="How PeerLink connects two ESP32 devices behind NAT" width="820">
</p>

Two IoT devices on different networks usually can't talk to each other. Both sit behind NAT, so neither one can accept an incoming connection. The usual fix is to send every message through a cloud broker. PeerLink is an ESP-IDF component that finds a **direct path** instead. It uses the same standards as WebRTC (ICE, STUN and TURN), sized to fit on a microcontroller.

```c
peerlink_init();
peerlink_connect("device-b");         // find the peer by name and traverse NAT
peerlink_send(data, len);             // bytes go straight to the peer
peerlink_receive(&item, timeout_ms);
```

## See it run

<p align="center">
  <img src="docs/assets/demo.gif" alt="scripts/demo.sh: two devices register, exchange candidates, connect and deliver a message" width="820">
</p>

`scripts/demo.sh` starts a real coturn server and a real rendezvous server. It then runs two simulated devices on the **unmodified production C code**. The devices register, swap ICE candidates, connect directly and deliver a message.

## How it's built

| Part | Role | Stack |
|---|---|---|
| [`components/peerlink`](components/peerlink) | Public API, connection state machine, ICE orchestration, device identity (Ed25519 keypair, `device_id = SHA-256(pubkey)`) | C · ESP-IDF 5.5 · FreeRTOS · libjuice |
| [`rendezvous/`](rendezvous) | Registers devices, brokers connect requests and relays candidates. Stays out of the data path | Go |
| [`rendezvous/internal/protocol`](rendezvous/internal/protocol) · [`peerlink_protocol.c`](components/peerlink/src/peerlink_protocol.c) | Wire protocol: compact binary framing with 8 message types, implemented identically in Go and C | Go · C |
| [`sim/`](sim) | Runs the production sources on macOS/Linux through a FreeRTOS/NVS shim, so the full system can be tested without hardware | C · pthreads |
| [`infra/coturn`](infra/coturn) | Public-endpoint discovery (STUN) and relay fallback (TURN) | coturn |

Each feature starts with a written test plan, and that plan's cases must pass before the feature counts as done. See [`tests/plans/`](tests/plans).

## Run it

```bash
brew install cmake go coturn
scripts/demo.sh
```

To try it on hardware, build [`examples/hello_peer`](examples/hello_peer) with `idf.py build flash monitor`.

## Status

**v0.1 works end to end in simulation.** That run used the real protocol, servers and ICE stack, all on a single host. **Next:** two physical ESP32 boards on separate networks (home Wi-Fi ↔ a mobile network behind CGNAT). After that come encryption (DTLS), peer authentication, and several concurrent peers for a hub-and-spoke fleet.
