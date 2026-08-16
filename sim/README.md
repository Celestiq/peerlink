# PeerLink host simulation harness

Steps 1-2 of the "virtual two-device validation" plan (Notion, "PeerLink —
v0.1 design logs", dated 2026-08-16) — a permanent, checked-in way to run
PeerLink's real production logic on a plain macOS/Linux host, without
ESP-IDF or physical hardware. Useful again for v0.2's regression testing,
not a one-off script.

## What this is

`peerlink_sim` links the actual production sources from
`components/peerlink/src/` (not a reimplementation) against a POSIX shim in
`host_shim/` that stands in for the two ESP-IDF-specific things they
assume:

- **FreeRTOS tasks/mutexes/queues → pthreads** (`host_shim/src/freertos_shim.c`)
- **NVS → a file-backed key/value stub** (`host_shim/src/nvs_shim.c`), get/set/commit/erase semantics matching what `peerlink.c`'s identity persistence depends on

Plus a handful of thin compile-shims (`esp_err.h`, `esp_log.h`, `mbedtls`
entropy/DRBG → host CSPRNG, `lwip/*` → real POSIX socket headers) needed
only so the unmodified production `.c` files compile on host — see the
comments in each `host_shim/include/` header for exactly what real
behavior each one stands in for.

Kconfig values become CLI args / env vars on the `peerlink_sim` binary:
device name, RS host/port, STUN/TURN host/port, RX queue depth. One binary;
which simulated device it acts as is a CLI flag (`--name`), not a
compile-time choice. Run `peerlink_sim --help` for the full flag list.

libjuice needed no changes at all — its own `CMakeLists.txt` already ships
a portable, non-ESP-IDF "Standard CMake Build" branch, added here via
`add_subdirectory` unmodified.

## What this proves — and what it doesn't

Proves the full control-plane flow end to end against a real Rendezvous
Server: REGISTER → CONNECT_REQUEST → NOTIFY/APPROVE → CANDIDATE_EXCHANGE,
with real ICE candidates (host/srflx/relay, gathered against real local
coturn) reaching both peers correctly, **and now reaches
`JUICE_STATE_CONNECTED`/`COMPLETED` on both sides**, with a working
bidirectional `peerlink_send()`/`peerlink_receive()` payload path. Running
this live round trip is exactly what caught and got three real,
pre-existing bugs fixed — two candidate-relay/gathering-done bugs on
2026-08-16, and the ICE ufrag/pwd credential-exchange gap on 2026-08-16
(later) — see `docs/WIRE_PROTOCOL.md`'s "decisions made while
implementing" section and `docs/BUILD_LOGS.md`'s 2026-08-16 entries for
both.

Run `peerlink_sim --verbose` to watch the full ICE handshake succeed:
`Setting remote SDP description: a=ice-ufrag:...` appears once each
side's real candidate batch arrives, followed by `STUN entry N: Sending
request`/`Binding success response from peer` for the actual candidate
pairs (not just entries `0`/`1`'s STUN/TURN server-gathering requests),
then `ICE state -> connected`/`completed` on both sides instead of a 30s
timeout to `FAILED`.

Also does **not** prove NAT traversal, separately from the above. Two
`peerlink_sim` instances on one machine share one IP, so this cannot
exercise ICE across genuinely separate NAT'd networks — that's steps 3-4
of the Notion plan (Linux network-namespace isolation with independent
NAT per namespace), explicitly out of scope for this harness. It also
doesn't prove real FreeRTOS task/stack behavior, real NVS flash behavior,
or real ESP-IDF build correctness — those stay unverified until physical
hardware exists, same as every ESP-IDF-only case flagged across Phases
2-6.

## Build

```sh
cmake -S sim -B sim/build
cmake --build sim/build
```

Produces `sim/build/peerlink_sim`.

## Run a localhost sanity round trip

```sh
# terminal 1 — real RS
cd rendezvous && go run ./cmd/rendezvous -addr :9000

# terminal 2 — device-b (listener)
sim/build/peerlink_sim --name device-b --duration 60

# terminal 3 — device-a (initiator)
sim/build/peerlink_sim --name device-a --connect device-b --send "hello from a" --duration 60
```

Watch both logs progress through `state -> REQUESTING` /
`EXCHANGING_CANDIDATES` / `CONNECTING` / `CONNECTED` — add `--verbose` to
either instance to see libjuice's own ICE-level tracing. (This requires a
real local STUN/TURN server for full end-to-end candidate gathering, e.g.
`infra/coturn/run-local.sh`, and `--stun-host`/`--stun-port` pointed at
it if not using the defaults — see `peerlink_sim --help`.) Each instance's
identity is persisted under
`./peerlink_sim_data/<name>/` by default (`--data-dir` to override) —
delete that directory to force fresh identity generation on the next run.
