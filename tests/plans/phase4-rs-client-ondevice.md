# Test plan: Phase 4 — RS client (on-device)

Status: **done**

## Expected outcomes

Phase 4 gives the ESP-IDF firmware a live connection to the Rendezvous
Server (RS) — the device side of what Phase 3 built on the Go side. It
covers only the device↔RS control channel, not peer-to-peer PeerLink
connections (Phase 5/6). None of the source files below exist yet; this
plan describes what they must do once implemented.

- **RS address config**: new Kconfig options `CONFIG_PEERLINK_RS_HOST`
  (string) and `CONFIG_PEERLINK_RS_PORT` (int, default `9000`). A runtime
  override, `peerlink_set_rs_address(host, port)`, is callable only
  *before* `peerlink_init()` — it is in-RAM only (not persisted to NVS;
  persistence/failover is deferred to v0.5).
- **Eager connection**: `peerlink_init()` opens the TCP connection to RS
  and sends `REGISTER` synchronously, as part of init — not lazily on
  first `peerlink_connect()`. This is required so the RS can notify the
  device of an incoming request at any time after boot.
- **Threading model**: exactly one dedicated FreeRTOS task owns the RS
  connection's blocking receive loop (permanent design — one RS
  connection per device regardless of peer-connection count;
  `request_id` multiplexes concurrent requests over it). A mutex guards
  all writes to the RS socket, since both the RS task (heartbeat,
  auto-APPROVE) and caller code (`peerlink_connect()` sending
  `CONNECT_REQUEST`) may write concurrently.
- **Heartbeat**: the RS task sends `HEARTBEAT` every 30 seconds as active
  keepalive. No reconnection logic yet (v0.5).
- **Message buffer**: a fixed 1024-byte static buffer for parsing incoming
  RS messages, no dynamic allocation per message (sized against
  `CANDIDATE_EXCHANGE`'s ~811-byte worst case for 8 candidates).
- **Incoming-message behavior**, dispatched by the RS task's receive loop:
  - `NOTIFY` → auto-approve: immediately send `APPROVE` with the same
    `request_id` (no real allowlist yet, matching the RS's own hardcoded
    always-approve).
  - `CANDIDATE_EXCHANGE` → decoded and logged only (no ICE agent to hand
    candidates to yet — Phase 5). Must not crash or mishandle the buffer.
  - `HEARTBEAT` → no-op (no ack expected, per spec).
  - `ERROR` → decoded and logged; connection-closing errors (protocol
    violations) end the RS task's loop and tear the connection down;
    `TARGET_NOT_FOUND` (business-level) does not close the connection.
  - A malformed/undecodable frame, or one that would overflow the
    1024-byte buffer, is logged and the connection torn down — no
    crash/undefined behavior.
- **`peerlink_connect(peer_name)`**: sends `CONNECT_REQUEST` for
  `peer_name` over the live RS connection (through the same
  mutex-guarded send path). Returns `ESP_ERR_INVALID_STATE` if the RS
  connection isn't up. Does **not** drive the full connect state machine
  (approval wait, candidate consumption, ICE) — that's Phase 6.
  `peerlink_send()` stays stubbed (Phase 6, data plane).
- **Protocol gap closed this phase**: the C mirror of the wire protocol
  (`components/peerlink/{include,src}/peerlink_protocol.{h,c}`) never got
  the `ERROR` (`0x08`) message type that the Go side
  (`rendezvous/internal/protocol/protocol.go`) has had since Phase 3 —
  `Error{Code, Message}`, 5 error codes (`UNKNOWN_TYPE`=0x01,
  `MALFORMED_PAYLOAD`=0x02, `NAME_TOO_LONG`=0x03,
  `UNKNOWN_REQUEST_ID`=0x04, `TARGET_NOT_FOUND`=0x05), message a
  1-byte-length-prefixed string where length `0` is valid (unlike name
  fields). The device needs to decode `ERROR` frames from the RS, so this
  is added to `peerlink_protocol.c` this phase, mirroring the existing
  `peerlink_proto_encode_request_id`/`decode_request_id` and
  `put_name`/`get_name` patterns (analogous `put_msg`/`get_msg` allowing
  zero length, matching Go's `putMsg`/`getMsg`). This piece is pure C, no
  ESP-IDF dependency — fully host-testable.
- Expected new/changed files (naming an implementer should feel free to
  deviate from slightly — the plan's cases are what matter):
  - `components/peerlink/include/peerlink_protocol.h` /
    `src/peerlink_protocol.c` — add `PEERLINK_MSG_ERROR`, an error-code
    enum, `peerlink_proto_encode_error`/`decode_error`.
  - `components/peerlink/include/peerlink_rs_client.h` /
    `src/peerlink_rs_client.c` — new module owning the RS TCP socket,
    FreeRTOS task, heartbeat timer, send mutex, and the 1024-byte receive
    buffer/dispatch loop.
  - `components/peerlink/src/peerlink.c` /
    `include/peerlink.h` — `peerlink_init()` wired to eagerly connect via
    the new RS client module and send `REGISTER`; new
    `peerlink_set_rs_address()` declaration/implementation;
    `peerlink_connect()` wired to send `CONNECT_REQUEST`.
  - `components/peerlink/Kconfig` — `CONFIG_PEERLINK_RS_HOST` /
    `CONFIG_PEERLINK_RS_PORT`.

**Known environment limitation (stated up front, same as Phase 2):** the
RS client module needs a real TCP/IP stack (lwIP), FreeRTOS tasking, and
ideally a reachable RS — none of which this dev environment has (no
physical ESP32 board, no flashing setup). Group B below can only be
checked by (1) a clean `idf.py build` and (2) manual code review against
the behaviors listed above — not by actually executing the RS client and
observing a live TCP/REGISTER round trip. Each group-B case will be
marked with how far it was actually verified when this plan is next run
(after implementation) — build/review, not assumed-passing.

## Test cases

### A. `ERROR` message type — `peerlink_protocol.{h,c}` (host-testable)

Appended to `components/peerlink/test_host/test_peerlink_protocol.c`,
compiled with the updated `peerlink_protocol.c`, mirroring
`rendezvous/internal/protocol/protocol_test.go`'s Phase 3 `ERROR` cases
test-for-test.

- [x] Round-trip encode/decode of `ERROR` with a non-empty message string
- [x] Round-trip encode/decode of `ERROR` with an empty (0-length)
      message string — confirms `0` is valid here, unlike name fields
- [x] Round-trip with a max-length (255-byte) message string
- [x] Each of the 5 error codes (`UNKNOWN_TYPE`, `MALFORMED_PAYLOAD`,
      `NAME_TOO_LONG`, `UNKNOWN_REQUEST_ID`, `TARGET_NOT_FOUND`)
      round-trips correctly
- [x] Truncated payload: buffer too short to even contain the
      `error_code` byte is rejected
- [x] Truncated payload: `error_code` present but the message
      length-prefix byte declares more bytes than are actually present
      is rejected
- [x] Trailing bytes after a valid `ERROR` payload are rejected

### B. RS client integration layer (ESP-IDF, not host-testable)

Verifiability in this environment is limited — see the note above. Each
case will be marked with what was actually checked (build-only vs.
code-review vs. unverifiable-here) when run, not assumed to pass.

- [x] `idf.py build` succeeds with the new RS client source(s) and the
      updated `peerlink.c`/`peerlink_protocol.c` linked into the
      `peerlink` component (no missing-symbol/include errors for LwIP
      sockets, FreeRTOS task/mutex APIs, etc.) — build-verifiable
- [x] Code review: `peerlink_set_rs_address(host, port)` stores the
      override in RAM only (no NVS write) and is honored only when
      called before `peerlink_init()`; calling it after `peerlink_init()`
      has already run returns `ESP_ERR_INVALID_STATE` and does not affect
      the already-open connection — review-only
- [x] Code review: absent an explicit override, `peerlink_init()` uses
      `CONFIG_PEERLINK_RS_HOST`/`CONFIG_PEERLINK_RS_PORT` — review-only
- [x] Code review: `peerlink_init()` opens a TCP connection to the
      resolved RS address and sends `REGISTER` synchronously as part of
      init — init does not report success until `REGISTER` has actually
      been sent, not merely queued — review-only
- [x] Code review: `peerlink_init()` starts exactly one dedicated
      FreeRTOS task owning the RS connection's blocking receive loop —
      review-only
- [x] Code review: a mutex guards every write to the RS socket, taken by
      both the RS task (heartbeat, auto-APPROVE) and by
      caller-invoked `peerlink_connect()` — review-only
- [x] Code review: the RS task sends `HEARTBEAT` on a 30-second interval
      while the connection is up — review-only (timing itself not
      exercised at runtime in this environment)
- [x] Code review: the incoming-message buffer is a fixed 1024-byte
      static buffer; no per-message dynamic allocation in the receive
      path (no `malloc`/`heap_caps_malloc` there) — review-only
- [x] Code review: `NOTIFY` dispatch — the RS task immediately sends
      `APPROVE` with the same `request_id` it received — review-only
- [x] Code review: `CANDIDATE_EXCHANGE` dispatch — decoded and logged
      only, no crash/buffer misuse, no attempt to hand candidates to an
      ICE agent (doesn't exist until Phase 5) — review-only
- [x] Code review: `HEARTBEAT` received from RS is a no-op — no ack sent
      — review-only
- [x] Code review: `ERROR` received from RS is decoded and logged; a
      connection-closing (protocol-violation-class) error ends the RS
      task's receive loop and tears the connection down;
      `TARGET_NOT_FOUND` does not close the connection — review-only
- [x] Code review: a malformed/undecodable frame, or an incoming frame
      that would overflow the 1024-byte buffer, is logged and the
      connection torn down without crash/undefined behavior (bounded
      reads/copies only, no unchecked `memcpy` past the buffer) —
      review-only
- [x] Code review: `peerlink_connect(peer_name)` sends `CONNECT_REQUEST`
      for `peer_name` over the live RS connection through the same
      mutex-guarded send path, and returns `ESP_ERR_INVALID_STATE` if the
      RS connection is not currently up — review-only
- [x] Code review: `peerlink_connect()` only sends the request — it does
      not wait for approval, consume candidates, or touch ICE —
      review-only
- [x] Code review: `peerlink_send()` remains stubbed, unchanged in
      behavior from before this phase — review-only (confirmed via
      `git diff` on `peerlink.c`: no `+`/`-` lines touch the
      `peerlink_send` function body)

### C. Kconfig — `CONFIG_PEERLINK_RS_HOST` / `CONFIG_PEERLINK_RS_PORT`

- [x] Both options appear in `sdkconfig` and
      `build/config/sdkconfig.h` after `idf.py build`/`idf.py reconfigure`
      in `examples/hello_peer`; `CONFIG_PEERLINK_RS_PORT` defaults to
      `9000` when unset in `sdkconfig.defaults` — build-verifiable
- [x] If `examples/hello_peer/sdkconfig.defaults` sets an override for
      either value, that value is what's reflected in
      `sdkconfig`/`sdkconfig.h`, mirroring the `CONFIG_PEERLINK_NAME`
      precedent from Phase 2 — build-verifiable. `examples/hello_peer`'s
      own `sdkconfig.defaults` does not itself override either RS value,
      so this was verified out-of-tree instead: a scratch
      `sdkconfig.defaults` (in the tester's scratchpad, not committed to
      the repo) setting `CONFIG_PEERLINK_RS_HOST="rs.example.test"` /
      `CONFIG_PEERLINK_RS_PORT=12345` was fed to `idf.py -B <scratch
      dir> -D SDKCONFIG_DEFAULTS=<scratch file> -D SDKCONFIG=<scratch
      file> reconfigure` in an isolated build directory; the resulting
      `sdkconfig`/`sdkconfig.h` reflected the overridden values
      correctly.

### D. Explicitly out of reach in this environment

- [ ] **Unverifiable here (needs physical hardware + a reachable RS):**
      an actual boot → TCP connect to a live RS → `REGISTER` accepted
      round trip, confirmed via RS-side state (e.g. the device's name
      appearing in the RS's `Directory`) and/or a `NOTIFY` successfully
      arriving after a second registered peer sends `CONNECT_REQUEST`
      for it. No physical ESP32 board is available in this environment
      (same limitation as Phase 2's flash/reboot case) — this must be
      flagged as explicitly unverified when the plan is next run, not
      assumed to pass because the build succeeded or the code review
      matched spec.

      **Confirmed still unverified as of this run (2026-08-16)** — no
      physical ESP32 board or flashing setup in this environment, same
      as Phase 2. Left unchecked deliberately; not assumed passing.

## Run

```bash
# A. ERROR message type (host-only, no ESP-IDF toolchain needed)
cd components/peerlink/test_host
cc -std=c99 -Wall -Wextra -Wpedantic -I../include \
   ../src/peerlink_protocol.c test_peerlink_protocol.c \
   -o /tmp/test_peerlink_protocol && /tmp/test_peerlink_protocol

# B/C. RS client integration + Kconfig (build-only verification; requires ESP-IDF env sourced)
cd examples/hello_peer
idf.py build
grep -E "CONFIG_PEERLINK_RS_(HOST|PORT)" sdkconfig build/config/sdkconfig.h
```

## Result

- Date/time: 2026-08-16, ~evening (all commands run and verified in this
  session; ESP-IDF v5.5.5, esp32 target, `$HOME/esp/esp-idf/export.sh` sourced)

- **Group A** — `cc -std=c99 -Wall -Wextra -Wpedantic -I../include
  ../src/peerlink_protocol.c test_peerlink_protocol.c -o
  /tmp/test_peerlink_protocol && /tmp/test_peerlink_protocol` (8 new
  `ERROR` test functions appended, covering all 7 listed cases —
  the "each of the 5 error codes" case is one function looping over all
  5 codes): **`124 checks, 0 failures`**. All 7 Group A cases pass;
  no compiler warnings.

- **Group B** — `idf.py build` in `examples/hello_peer` (re-run
  independently, not trusting the implementer's report): exit 0,
  `hello_peer.bin` 0x50110 bytes, 69% free. `grep -iE
  "warning:|error:"` over the full build log: 0 matches anywhere in the
  build (not just peerlink files). Every listed review-only case was
  checked by reading `peerlink_rs_client.c`/`.h` and the diff to
  `peerlink.c`/`.h` directly (not from the implementer's description) —
  all 16 Group B cases match the described/spec'd behavior. Notable
  points checked closely: the receive-buffer overflow guard
  (`rx_len + n > RX_BUF_LEN`) correctly bounds `memcpy`/`memmove`
  before they'd run past `rx_buf`; `handle_frame`'s `ERROR` case
  returns `true` (keep connection) only for `TARGET_NOT_FOUND` and
  `false` otherwise, matching spec; `peerlink_send()`'s function body
  has zero `+`/`-` lines in `git diff -- components/peerlink/src/peerlink.c`,
  confirming it's byte-for-byte unchanged from before this phase, not
  just "as described." No bugs found — implementation matches the plan.

- **Group C** — `grep -E "CONFIG_PEERLINK_RS_(HOST|PORT)"
  sdkconfig build/config/sdkconfig.h` in `examples/hello_peer`:
  `CONFIG_PEERLINK_RS_HOST="127.0.0.1"`, `CONFIG_PEERLINK_RS_PORT=9000`
  present in both, matching the Kconfig defaults (repo's
  `sdkconfig.defaults` doesn't override either). Override-precedence
  case verified separately, out-of-tree: a scratch
  `sdkconfig.defaults` (not committed) setting
  `CONFIG_PEERLINK_RS_HOST="rs.example.test"` /
  `CONFIG_PEERLINK_RS_PORT=12345`, fed via `idf.py -B <scratch build
  dir> -D SDKCONFIG_DEFAULTS=<scratch file> -D SDKCONFIG=<scratch file>
  reconfigure`, produced a `sdkconfig`/`sdkconfig.h` correctly
  reflecting the overridden values. Both Group C cases pass.

- **Group D** — explicitly left unverified: no physical ESP32 board or
  flashing setup in this environment (same limitation as Phase 2's
  flash/reboot case). Not assumed to pass.

- All checkable cases passing: **yes** (31 of 32 boxes checked — Group
  A: 7/7, Group B: 16/16, Group C: 2/2; Group D's 1 case is
  intentionally left unchecked as hardware-unverifiable, matching
  Phase 2's precedent, and does not block Status: done).

- Bugs found: **none.**
