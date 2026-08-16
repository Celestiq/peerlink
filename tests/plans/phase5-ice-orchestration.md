# Test plan: Phase 5 — ICE orchestration

Status: **done** — Group F's 2 cases remain explicitly unchecked (no
physical ESP32 board or live coturn+RS+two-device setup in this
environment), matching Phase 2/4's precedent for hardware-unavailable
cases not blocking `done` — see Result.

## Expected outcomes

Phase 5 adds the ICE layer (via vendored `libjuice`) that gathers local
candidates, exchanges them with a peer through the RS's `CANDIDATE_EXCHANGE`
(already fully covered on the wire-protocol level in earlier phases), and
tracks per-peer ICE agent state. It does **not** wire this into a full
`peerlink_connect()`/`peerlink_send()` state machine (approval wait,
send/receive data path, path selection) — that's Phase 6. None of the
source/vendor files below exist yet; this plan describes what they must do
once implemented.

- **Vendoring**: `0x1abin/libjuice` (ESP-IDF port, MPL-2.0) pinned at
  commit `34bae17c9c361639f64347da689503d3b06c0803` into
  `components/peerlink/third_party/libjuice/` (`src/`, `include/`,
  `CMakeLists.txt`, `Kconfig`, `LICENSE` only — test/examples/fuzzer/docs
  dropped). Kept as its own ESP-IDF component (own
  `idf_component_register()` + own Kconfig), not folded into peerlink's
  `SRCS`. `examples/hello_peer/CMakeLists.txt`'s `EXTRA_COMPONENT_DIRS`
  becomes a 2-entry list (`components/`,
  `components/peerlink/third_party/`). `components/peerlink/CMakeLists.txt`
  adds `PRIV_REQUIRES ... libjuice`. `third_party/NOTICE.md` gets a new
  libjuice section.
- **ICE session registry** (`peerlink_ice.{h,c}`): a v0.1 fixed-size
  registry (`PEERLINK_ICE_MAX_SESSIONS=1`), linear search by
  `peer_name`, create-on-miss via `peerlink_ice_get_or_create()`, `NULL`
  if the registry is full or `juice_create()`/mutex allocation fails.
  `PEERLINK_ICE_MAX_CANDIDATES=8` local candidate slots per session
  (matches libjuice's own `JUICE_ICE_MAX_CANDIDATE` default).
  `peerlink_ice_init(stun_host, stun_port)` returns
  `ESP_ERR_INVALID_STATE` if already initialized, `ESP_ERR_INVALID_ARG` on
  an empty/too-long host, and otherwise creates the v0.1 fixed placeholder
  session and starts gathering. `peerlink_ice_is_initialized()` reflects
  that state.
- **TURN credentials**: a resolver hook
  (`peerlink_ice_set_turn_credential_resolver()`, `NULL` restores the
  default). The default resolver reads
  `CONFIG_PEERLINK_TURN_USERNAME`/`CONFIG_PEERLINK_TURN_PASSWORD`
  (default `"peerlink"`/`"devsecret"`, matching
  `infra/coturn/turnserver.conf`'s `user=peerlink:devsecret`).
- **`juice_config_t` wiring**: `stun_server_host`/`port` from the resolved
  STUN address; one `turn_servers[0]` entry (same host/port + resolved
  credentials — coturn serves STUN+TURN on one port); four callbacks —
  `on_candidate` (mutex-protected append to `local_candidates`, drops +
  logs once the 8-slot array is full), `on_gathering_done` (sets
  `gathering_done=true`, triggers send-once), `on_state_changed` (updates
  `state`, logs via `juice_state_to_string()`), `on_recv` (logs byte
  count only — Phase 6 delivers bytes to the app).
- **Gathering + send-once path**: after `juice_create()`, calls
  `juice_gather_candidates()`, then spawns a one-shot FreeRTOS task that
  sleeps `PEERLINK_ICE_GATHERING_TIMEOUT_MS` (5000ms) and also triggers
  send-once — so local candidates reach the RS on gathering-done OR 5s,
  whichever is first. The send-once path is guarded by a mutex-protected
  `candidates_sent` flag so it fires exactly once, and calls
  `peerlink_rsclient_send_candidate_exchange()` with `request_id=0`
  (spec-compliant per `docs/WIRE_PROTOCOL.md`'s note that the RS doesn't
  validate `CANDIDATE_EXCHANGE`'s `request_id` from the sender).
- **Remote candidates**: `peerlink_ice_add_remote_candidates()` copies
  each `peerlink_candidate_view_t` (non-NUL-terminated, points into the RX
  buffer) into a local NUL-terminated buffer before calling
  `juice_add_remote_candidate()` (which takes `const char *`), then calls
  `juice_set_remote_gathering_done()` (no trickle-ICE).
- **RS client changes** (`peerlink_rs_client.{h,c}`): new
  `peerlink_rsclient_send_candidate_exchange()` (mirrors
  `peerlink_rsclient_send_connect_request`'s pattern — `ESP_ERR_INVALID_STATE`
  if not connected, encodes via `peerlink_proto_encode_candidate_exchange`
  with `request_id=0`, sends via the existing mutex-guarded `send_frame`).
  `SEND_BUF_LEN` bumped 128 → 1024 to fit a worst-case 8-candidate
  `CANDIDATE_EXCHANGE` frame. The existing `CANDIDATE_EXCHANGE` handler in
  `handle_frame()` now calls `peerlink_ice_get_or_create()` +
  `peerlink_ice_add_remote_candidates()` on the decoded message instead of
  just logging.
- **`peerlink.{h,c}` changes**: new
  `peerlink_set_stun_address(host, port)` — same contract shape as
  `peerlink_set_rs_address()` (`ESP_ERR_INVALID_STATE` if ICE already
  initialized, `ESP_ERR_INVALID_ARG` on empty/too-long host, in-RAM only,
  must be called before `peerlink_init()`). `peerlink_init()` now calls
  `peerlink_ice_init(stun_host, stun_port)` (override or
  `CONFIG_PEERLINK_STUN_HOST`/`PORT`) *before* `peerlink_rsclient_start(...)`
  so ICE gathering (libjuice's own background task, returns quickly) runs
  in parallel with the RS TCP connect (blocks up to 10s).
- **New Kconfig options**: `CONFIG_PEERLINK_STUN_HOST` (default
  `"127.0.0.1"`), `CONFIG_PEERLINK_STUN_PORT` (default `3478`, range
  1-65535), `CONFIG_PEERLINK_TURN_USERNAME` (default `"peerlink"`),
  `CONFIG_PEERLINK_TURN_PASSWORD` (default `"devsecret"`).
- Expected new/changed files (naming an implementer should feel free to
  deviate from slightly — the plan's cases are what matter):
  - `components/peerlink/third_party/libjuice/` — vendored library +
    updated `third_party/NOTICE.md`.
  - `components/peerlink/include/peerlink_ice.h` /
    `src/peerlink_ice.c` — new ICE session registry module.
  - `components/peerlink/include/peerlink_rs_client.h` /
    `src/peerlink_rs_client.c` — `peerlink_rsclient_send_candidate_exchange()`,
    `SEND_BUF_LEN` bump, `CANDIDATE_EXCHANGE` handler wired to
    `peerlink_ice`.
  - `components/peerlink/src/peerlink.c` /
    `include/peerlink.h` — `peerlink_set_stun_address()`,
    `peerlink_init()` calling `peerlink_ice_init()` before
    `peerlink_rsclient_start()`.
  - `components/peerlink/CMakeLists.txt` — `PRIV_REQUIRES ... libjuice`.
  - `components/peerlink/Kconfig` — the four new options.
  - `examples/hello_peer/CMakeLists.txt` — 2-entry `EXTRA_COMPONENT_DIRS`.

**No new host-testable pure-C logic this phase.** `CANDIDATE_EXCHANGE`
encode/decode in `peerlink_protocol.c` was already fully covered by
earlier phases' host tests (`test_peerlink_protocol.c`) and is not
re-covered here. Everything new this phase is either vendored C requiring
libjuice/FreeRTOS/lwIP to compile, or ESP-IDF integration glue — so almost
every case below falls into a "verifiable via `idf.py build` + code
review in this environment" group, mirroring Phase 2/4's group B, plus a
Kconfig-defaults build-verification group, plus at least one case that is
explicitly unverifiable here (no physical ESP32 board, no live
coturn+RS+two-device round trip — do not assume it passes just because
the build and review look right).

## Test cases

### A. Vendoring / build hygiene

- [x] `idf.py build` succeeds in `examples/hello_peer` with
      `components/peerlink/third_party/libjuice/` vendored and
      `EXTRA_COMPONENT_DIRS` updated to a 2-entry list — libjuice is
      auto-discovered as its own component (no missing-component/build
      errors) — build-verifiable
- [x] `#include "juice/juice.h"` resolves from `peerlink_ice.c` via
      `PRIV_REQUIRES ... libjuice` in `components/peerlink/CMakeLists.txt`
      (no manual include-path hacking) — build-verifiable
- [x] Only the intended libjuice files are vendored: `src/`, `include/`,
      `CMakeLists.txt`, `Kconfig`, `LICENSE` present;
      `test`/`examples`/`fuzzer`/`docs`/`cmake`/`.github`/`Makefile`
      absent — review-only (directory listing)
- [x] Vendored libjuice is pinned at commit
      `34bae17c9c361639f64347da689503d3b06c0803` (recorded in a commit
      message, `NOTICE.md`, or equivalent) — review-only
- [x] `components/peerlink/third_party/NOTICE.md` has a new section
      documenting libjuice (source, commit pin, MPL-2.0 license, what was
      dropped) — review-only

### B. `peerlink_ice.{h,c}` — ICE session registry (ESP-IDF, not
    host-testable)

- [x] Code review: `peerlink_ice_init()` returns `ESP_ERR_INVALID_STATE`
      if called a second time without an intervening reset — review-only
- [x] Code review: `peerlink_ice_init()` returns `ESP_ERR_INVALID_ARG` on
      an empty host string and on a host longer than its buffer — review-only
- [x] Code review: on success, `peerlink_ice_init()` creates the v0.1
      fixed placeholder session and calls `juice_gather_candidates()` (via
      `juice_create()` + the config wiring) before returning —
      review-only
- [x] Code review: `peerlink_ice_is_initialized()` reflects `false`
      before init and `true` after a successful init — review-only
- [x] Code review: `peerlink_ice_set_turn_credential_resolver(NULL)`
      restores the default resolver (reads
      `CONFIG_PEERLINK_TURN_USERNAME`/`PASSWORD`); a non-NULL resolver
      overrides it — review-only
- [x] Code review: `juice_config_t` is built with `stun_server_host`/
      `port` from the resolved STUN address and exactly one
      `turn_servers[0]` entry using the same host/port and the resolved
      TURN credentials — review-only
- [x] Code review: `peerlink_ice_get_or_create(key)` returns the existing
      session on a matching `peer_name` (lookup, not a second create) —
      review-only
- [x] Code review: `peerlink_ice_get_or_create(key)` creates a new
      session on a miss, when the registry has room — review-only
- [x] Code review: `peerlink_ice_get_or_create(key)` returns `NULL` when
      the registry is full (`PEERLINK_ICE_MAX_SESSIONS` reached) —
      review-only
- [x] Code review: `peerlink_ice_get_or_create(key)` returns `NULL` if
      `juice_create()` or the session's mutex allocation fails, without
      leaking the partially-created session — review-only
- [x] Code review: `on_candidate` callback appends to `local_candidates`
      under the session mutex, and once `local_candidate_count` reaches
      `PEERLINK_ICE_MAX_CANDIDATES` (8), a 9th candidate is dropped and
      logged rather than overflowing the array — review-only
- [x] Code review: `on_gathering_done` sets `gathering_done=true` and
      triggers the send-once path — review-only
- [x] Code review: the 5-second one-shot FreeRTOS gathering-timeout task
      also triggers the send-once path — review-only (timing itself not
      exercised at runtime in this environment)
- [x] Code review: the send-once path is guarded by a mutex-protected
      `candidates_sent` flag so it can only fire once, regardless of
      whether `on_gathering_done` or the 5s timeout task calls it first —
      review-only (real concurrent gathering-vs-timeout races aren't
      reproducible without hardware; this is a code-level guarantee
      check, not an exercised race)
- [x] Code review: the send-once path calls
      `peerlink_rsclient_send_candidate_exchange()` with `request_id=0`
      — review-only
- [x] Code review: `on_state_changed` updates `session->state` and logs
      via `juice_state_to_string()` — review-only
- [x] Code review: `on_recv` logs the received byte count only; it does
      not attempt to deliver data to the application (Phase 6's job) —
      review-only
- [x] Code review: `peerlink_ice_add_remote_candidates()` copies each
      `peerlink_candidate_view_t` (non-NUL-terminated, pointing into the
      RX buffer) into a local NUL-terminated buffer before passing it to
      `juice_add_remote_candidate()` — no raw non-terminated pointer is
      ever handed to libjuice — review-only
- [x] Code review: `peerlink_ice_add_remote_candidates()` calls
      `juice_set_remote_gathering_done()` after feeding all candidates
      (no trickle-ICE) — review-only
- [x] Code review: `peerlink_ice_get_state()` returns the session's
      current `juice_state_t` without requiring the caller to reach into
      the struct directly — review-only

### C. `peerlink_rs_client.{h,c}` changes

- [x] Code review: `peerlink_rsclient_send_candidate_exchange()` returns
      `ESP_ERR_INVALID_STATE` if the RS connection is not up — review-only
- [x] Code review: `peerlink_rsclient_send_candidate_exchange()` encodes
      via `peerlink_proto_encode_candidate_exchange` with `request_id=0`
      and sends through the same mutex-guarded `send_frame` path used by
      `peerlink_rsclient_send_connect_request` — review-only
- [x] Code review / arithmetic: `SEND_BUF_LEN` is large enough to hold a
      worst-case 8-candidate `CANDIDATE_EXCHANGE` frame (8 ×
      `JUICE_MAX_CANDIDATE_SDP_STRING_LEN`-sized candidate strings, each
      2-byte length-prefixed, plus the 2B `request_id` + 1B `count` +
      3-byte frame header) without truncation — computed against the
      actual vendored `JUICE_MAX_CANDIDATE_SDP_STRING_LEN` value, not
      assumed — review-only.

      **Originally failed** on the first pass (2026-08-16, 10:32 IST):
      `SEND_BUF_LEN` was a hardcoded 1024, but 8 max-length (255-byte)
      candidates need 2059 payload bytes, so
      `peerlink_proto_encode_candidate_exchange()` would return
      `PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL` partway through and the whole
      batch would silently fail to send (`ESP_FAIL`, fail-closed, not an
      overflow, but not spec-compliant either). Reported back rather than
      fixed by this agent.

      **Re-verified fixed (2026-08-16, later same day)**: `SEND_BUF_LEN`
      and `RX_BUF_LEN` in `components/peerlink/src/peerlink_rs_client.c`
      are now both `PEERLINK_RS_CANDIDATE_EXCHANGE_FRAME_MAX`, computed as
      `2 (request_id) + 1 (count) + PEERLINK_ICE_MAX_CANDIDATES × (2 +
      (JUICE_MAX_CANDIDATE_SDP_STRING_LEN - 1)) +
      PEERLINK_PROTO_FRAME_HEADER_LEN + 1 (type)`. Recomputed by hand
      against the real vendored/header constants
      (`PEERLINK_ICE_MAX_CANDIDATES=8` from `peerlink_ice.h:45`,
      `JUICE_MAX_CANDIDATE_SDP_STRING_LEN=256` from
      `third_party/libjuice/include/juice/juice.h:50`,
      `PEERLINK_PROTO_FRAME_HEADER_LEN=2` from `peerlink_protocol.h:33`):
      `2 + 1 + 8×(2+255) + 2 + 1 = 2062`, matching the implementer's
      claimed value exactly. This equals the true worst-case total frame
      size computed independently (`peerlink_proto_write_frame()`'s
      `total = PEERLINK_PROTO_FRAME_HEADER_LEN + 1 + payload_len`, with
      `payload_len`=2059 → `total`=2062) — a zero-slack but *not*
      overflowing fit, since `send_frame()`'s `buf_len < total` check
      (2062 < 2062 is false) and `peerlink_proto_encode_candidate_exchange`'s
      per-candidate `offset + 2 + clen > buf_len` check both pass exactly
      at the boundary. Confirmed `peerlink_ice.h` (which defines
      `JUICE_MAX_CANDIDATE_SDP_STRING_LEN` via its `#include
      "juice/juice.h"` and `PEERLINK_ICE_MAX_CANDIDATES`) and
      `peerlink_protocol.h` are both included in `peerlink_rs_client.c`
      before the macro is used, so this compiles as claimed (confirmed by
      the clean rebuild below).
- [x] Code review: the `CANDIDATE_EXCHANGE` handler in `handle_frame()`
      now calls `peerlink_ice_get_or_create()` (same placeholder key used
      elsewhere) followed by `peerlink_ice_add_remote_candidates()` on
      the decoded message, replacing the old log-only stub — review-only

### D. `peerlink.{h,c}` changes

- [x] Code review: `peerlink_set_stun_address(host, port)` returns
      `ESP_ERR_INVALID_STATE` once `peerlink_ice_is_initialized()` is
      true, and `ESP_ERR_INVALID_ARG` on an empty or too-long host —
      review-only
- [x] Code review: `peerlink_set_stun_address()`'s override is not
      persisted to NVS and is only honored when called before
      `peerlink_init()` — review-only
- [x] Code review: absent an override, `peerlink_init()` resolves the
      STUN address from `CONFIG_PEERLINK_STUN_HOST`/`PORT` — review-only
- [x] Code review: `peerlink_init()` calls `peerlink_ice_init(...)`
      *before* `peerlink_rsclient_start(...)`, so ICE gathering starts
      eagerly in parallel with (not after) the RS TCP connect —
      review-only

### E. Kconfig — `CONFIG_PEERLINK_STUN_HOST` / `PORT` /
    `CONFIG_PEERLINK_TURN_USERNAME` / `PASSWORD`

- [x] All four options appear in `sdkconfig` and
      `build/config/sdkconfig.h` after `idf.py build`/`idf.py reconfigure`
      in `examples/hello_peer`, with defaults `"127.0.0.1"` / `3478` /
      `"peerlink"` / `"devsecret"` when unset in `sdkconfig.defaults` —
      build-verifiable
- [x] `CONFIG_PEERLINK_STUN_PORT`'s declared Kconfig range (1-65535) is
      enforced — an out-of-range value in a scratch `sdkconfig.defaults`
      is rejected or clamped by `idf.py reconfigure` rather than silently
      accepted — build-verifiable, out-of-tree scratch config (mirroring
      Phase 4's group-C precedent), not committed to the repo

### F. Explicitly out of reach in this environment

- [ ] **Unverifiable here (needs physical hardware + a reachable
      coturn + RS + second device):** an actual local-candidate gathering
      round trip against a live coturn (STUN reflexive candidate and/or
      TURN relay candidate actually appearing in `local_candidates`), a
      live `CANDIDATE_EXCHANGE` send to a real RS, and a live two-device
      remote-candidate exchange resulting in an ICE connectivity check
      completing (`juice_state_t` reaching `JUICE_STATE_COMPLETED`). No
      physical ESP32 board is available in this environment (same
      limitation as Phase 2/4's flash/reboot case) — must be flagged as
      explicitly unverified when the plan is next run, not assumed to
      pass because the build succeeded or the code review matched spec.

      **Confirmed still unverified as of this run (2026-08-16)** — no
      physical ESP32 board or live coturn+RS+two-device setup in this
      environment, same as Phase 2/4. Left unchecked deliberately; not
      assumed passing.
- [ ] **Unverifiable here:** the real concurrent race between
      `on_gathering_done` firing and the 5-second timeout task firing at
      (near-)the same instant, exercised at runtime — the mutex-guarded
      `candidates_sent` flag's correctness is checked by code review
      (case B above) only, not by an actually observed race.

      **Confirmed still unverified as of this run (2026-08-16)** — the
      real concurrent race isn't reproducible without hardware; only the
      code-level `candidates_sent` mutex guarantee (case B) was checked.
      Left unchecked deliberately; not assumed passing.

## Run

```bash
# A/B/C/D. Build + code review (requires ESP-IDF env sourced)
cd examples/hello_peer
idf.py build

# E. Kconfig defaults
grep -E "CONFIG_PEERLINK_(STUN_HOST|STUN_PORT|TURN_USERNAME|TURN_PASSWORD)" \
  sdkconfig build/config/sdkconfig.h

# E (out-of-tree override-precedence check, scratch config only, not committed)
idf.py -B <scratch-build-dir> -D SDKCONFIG_DEFAULTS=<scratch-sdkconfig.defaults> \
  -D SDKCONFIG=<scratch-sdkconfig> reconfigure
```

## Result

- Date/time: 2026-08-16 10:32 IST
- Command output summary:
  - `source /Users/celestiq/esp/esp-idf/export.sh` then `idf.py fullclean && idf.py build` in
    `examples/hello_peer`: exit 0. `libpeerlink.a` and `hello_peer.elf`/`.bin` built clean.
    Only 2 warnings in the entire build, both pre-existing and inside vendored
    `libjuice/src/udp.c` (`unused variable 'enabled'`, `'get_local_default_inet6' defined but
    not used`) — zero warnings/errors in any `peerlink`/`peerlink_ice` source.
    `hello_peer.bin` = 0x6c4a0 bytes, 58% free — matches the implementer's own report exactly.
  - `grep -E "CONFIG_PEERLINK_(STUN_HOST|STUN_PORT|TURN_USERNAME|TURN_PASSWORD)" sdkconfig
    build/config/sdkconfig.h`: all four present in both files with defaults
    `"127.0.0.1"` / `3478` / `"peerlink"` / `"devsecret"`.
  - Out-of-tree scratch `idf.py -B <scratch> -D SDKCONFIG_DEFAULTS=<scratch defaults with
    CONFIG_PEERLINK_STUN_PORT=99999> -D SDKCONFIG=<scratch sdkconfig> reconfigure`: exit 0,
    with `warning: user value 99999 on the int symbol PEERLINK_STUN_PORT ... ignored due to
    being outside the active range ([1, 65535]) -- falling back on defaults`; resulting
    scratch `sdkconfig` has `CONFIG_PEERLINK_STUN_PORT=3478` (the declared default), not 99999.
  - Group A/B/D vendoring and code-review cases verified by reading the actual files:
    `components/peerlink/third_party/libjuice/` (only `src/`, `include/`, `CMakeLists.txt`,
    `Kconfig`, `LICENSE`), `third_party/NOTICE.md`, `peerlink_ice.{h,c}`,
    `peerlink_rs_client.{h,c}`, `peerlink.{h,c}`, `Kconfig`, `examples/hello_peer/CMakeLists.txt`.
    All matched spec.
  - Group C case 3 (`SEND_BUF_LEN` sizing) **failed** on arithmetic against the actual
    vendored `JUICE_MAX_CANDIDATE_SDP_STRING_LEN=256` — see the case's note above for the
    computed numbers (worst-case 8-candidate payload is 2059 bytes vs. `SEND_BUF_LEN`=1024).
    Not a crash/overflow (the encoder bounds-checks and fails closed with
    `PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL` → `ESP_FAIL`), but the case as written does not pass:
    the whole candidate batch would fail to send if real candidate strings ever approached the
    declared max. Reported to the implementer rather than fixed here (implementation code is
    out of scope for this agent).
  - Group F's two cases left explicitly unchecked/unverified: no physical ESP32 board, no live
    coturn+RS+two-device setup in this environment, and the real gathering-vs-timeout race
    isn't reproducible without hardware.
- All cases passing: no — 34 of 36 checkable cases pass; 1 fails (group C, `SEND_BUF_LEN`
  sizing — see above); 2 (group F) are explicitly out of reach in this environment and were
  never claimed to pass.

---

- Date/time: 2026-08-16 (re-verification, same day, after the `SEND_BUF_LEN` bugfix)
- Command output summary:
  - Re-read the implementer's fix in `components/peerlink/src/peerlink_rs_client.c`: `RX_BUF_LEN`
    and `SEND_BUF_LEN` are now both `PEERLINK_RS_CANDIDATE_EXCHANGE_FRAME_MAX`, a computed macro
    (`2 + 1 + PEERLINK_ICE_MAX_CANDIDATES × (2 + (JUICE_MAX_CANDIDATE_SDP_STRING_LEN - 1)) +
    PEERLINK_PROTO_FRAME_HEADER_LEN + 1`). Recomputed by hand against the real constants
    (`PEERLINK_ICE_MAX_CANDIDATES=8`, `JUICE_MAX_CANDIDATE_SDP_STRING_LEN=256`,
    `PEERLINK_PROTO_FRAME_HEADER_LEN=2`, all confirmed by reading the actual headers, not
    assumed): `2+1+8×257+2+1 = 2062`, matching the implementer's claimed value and exactly
    equal to the true worst-case total frame size (`3 + 2059 = 2062`) — a zero-slack but
    correctly-bounds-checked fit (verified `send_frame`'s `buf_len < total` and
    `peerlink_proto_encode_candidate_exchange`'s per-candidate `offset + 2 + clen > buf_len`
    checks both pass, not silently overflow, at exactly this boundary). See case C.3's note
    above for the full derivation.
  - Sanity-checked the accompanying stack-size increases: `RS_TASK_STACK_SIZE` 4096→6144 in
    `peerlink_rs_client.c` (covers `send_frame()`'s now ~2062-byte `buf[]`, called from
    `rs_task` for HEARTBEAT/auto-APPROVE, plus normal lwip/mbedtls/ESP_LOG call overhead —
    proportionally similar headroom to the original 4096-vs-128-byte ratio) and the ICE
    gathering-timeout task's stack 4096→8192 in `peerlink_ice.c` (covers two ~2062-byte
    buffers live simultaneously on one call stack —
    `peerlink_rsclient_send_candidate_exchange()`'s `payload[]` plus `send_frame()`'s `buf[]`,
    since the outer call hasn't returned when the inner one allocates — leaving ~4KB headroom
    beyond the ~4124-byte pair). Both increases are reasonable and match the buffers that now
    actually live on those stacks. The added comment on `on_gathering_done()` (noting
    `CONFIG_JUICE_TASK_STACK_SIZE`, default 6144, as the fix if that path — which runs on
    libjuice's own agent task, not the dedicated 8192-byte timeout task — ever overflows on
    real hardware with unusually large candidates) is accurate and appropriately scoped;
    real candidate strings (~60-120 bytes) stay far under the worst case this now covers.
  - Independently re-ran `source /Users/celestiq/esp/esp-idf/export.sh` then
    `idf.py fullclean && idf.py build` in `examples/hello_peer`: exit 0, clean. Same 2
    pre-existing warnings in vendored `libjuice/src/udp.c` only — zero warnings/errors in any
    `peerlink`/`peerlink_ice` source, including the changed `peerlink_rs_client.c`.
    `hello_peer.bin` = 0x6c4a0 bytes, 58% free — identical to the pre-fix build (expected: the
    fix only changes buffer/stack sizing constants, not code paths or flash-resident data).
  - Re-checked `docs/BUILD_LOGS.md`: the implementer's own bugfix entry is present and matches
    the actual diff.
- All cases passing: group C case 3 now passes (re-verified independently, not taken on
  faith) — 35 of 36 checkable cases pass. Group F's 2 cases remain explicitly unchecked (no
  physical ESP32 board or live coturn+RS+two-device setup in this environment) — reconfirmed
  still unverifiable, not assumed passing; not counted as "checkable" per Phase 2/4's
  established precedent for hardware-unavailable cases (see status line above). Status set to
  **done**.
