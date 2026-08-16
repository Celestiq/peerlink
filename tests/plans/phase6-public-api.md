# Test plan: Phase 6 — PeerLink public API

Status: **done**

## Expected outcomes

Phase 6 turns Phase 4/5's plumbing (RS client NOTIFY/CANDIDATE_EXCHANGE
handling, libjuice callbacks) into the actual app-facing connect/send/receive
surface. It adds no new wire-protocol message types and no new source
files — only changes to `peerlink.h`/`peerlink.c`, `peerlink_ice.h`/
`peerlink_ice.c`, `peerlink_rs_client.c` (NOTIFY handler only), and
`Kconfig`. `examples/hello_peer/main.c` is not touched (Phase 7's job).

- **Connection state machine** (`peerlink_conn_state_t`, new in
  `peerlink.h`): `IDLE(0) -> REGISTERING(1) -> REQUESTING(2) ->
  EXCHANGING_CANDIDATES(3) -> CONNECTING(4) -> CONNECTED(5) -> FAILED(6)`.
  Lives on `peerlink_ice_session_t` (`peerlink_ice.h`), guarded by that
  session's existing mutex — not a new global. Transitions are
  monotonic-advance-only (`new > current`); FAILED's ordinal (6) is
  highest, so it always wins and is terminal (no reconnection/reset to
  IDLE in v0.1). A registered `peerlink_state_cb_t` (via
  `peerlink_set_state_callback(cb, ctx)`) fires exactly once per actual
  advance, from whichever internal task drove it (RS client task or
  libjuice's per-agent task) — never from the app's own task, and never
  on a rejected (non-advancing) transition attempt.
- **Transition trigger points** (both initiator and receiver device run
  the same firmware and go through this):
  - `peerlink_connect(peer_name)` (initiator): sets REGISTERING; if
    `peerlink_rsclient_is_connected()` is false, sets FAILED and returns
    `ESP_ERR_INVALID_STATE` without sending anything. Otherwise sends
    CONNECT_REQUEST via `peerlink_rsclient_send_connect_request()`; on
    send failure sets FAILED and returns that error. On success, sets
    REQUESTING, arms a 30s one-shot FreeRTOS connect-timeout task (same
    pattern as the existing 5s gathering-timeout task) that sets FAILED
    if the session hasn't reached CONNECTED by then, and returns
    `ESP_OK` immediately (does not block on the connection completing).
  - Receiving NOTIFY (receiver side) — `peerlink_rs_client.c`'s existing
    NOTIFY handler, after the existing auto-approve APPROVE send: looks
    up/creates the ICE session, sets REGISTERING then REQUESTING, and
    arms the same 30s connect timeout.
  - Receiving CANDIDATE_EXCHANGE (both sides) —
    `peerlink_ice_add_remote_candidates()` sets EXCHANGING_CANDIDATES
    after feeding remote candidates into libjuice. Deliberately *not* set
    when a device sends its own local candidates (eager, unconditional
    send at boot, not a meaningful in-progress-attempt signal).
  - libjuice's `on_state_changed` callback maps `juice_state_t` to conn
    state: `JUICE_STATE_CONNECTING` -> CONNECTING;
    `JUICE_STATE_CONNECTED`/`JUICE_STATE_COMPLETED` -> CONNECTED;
    `JUICE_STATE_FAILED`/`JUICE_STATE_DISCONNECTED` -> FAILED.
    `JUICE_STATE_GATHERING` has no mapping (ignored).
- **`peerlink_send(data, len)`**: looks up the v0.1 placeholder-keyed ICE
  session, returns `ESP_ERR_INVALID_STATE` if its conn_state isn't
  CONNECTED, else wraps `juice_send()`. New internal helper
  `peerlink_ice_send(session, data, len)` in `peerlink_ice.{h,c}` does the
  state check + `juice_send()` call; `peerlink_send()` just forwards.
- **Receive path — one shared queue, not per-connection**:
  - `peerlink_rx_item_t { data[CONFIG_PEERLINK_RX_ITEM_MAX_LEN], len,
    peer_name[PEERLINK_RX_PEER_NAME_MAX_LEN + 1] }` (32-byte peer_name
    buffer), `peerlink_receive(out_item, timeout_ms)`,
    `peerlink_get_dropped_count(void)` — all new in `peerlink.h`.
  - One `xQueueCreate` queue (depth `CONFIG_PEERLINK_RX_QUEUE_DEPTH`,
    default 16, new Kconfig int), created once in `peerlink_ice_init()`,
    shared across every ICE session — not one queue per session/device.
  - libjuice's `on_recv` copies received bytes into a
    `peerlink_rx_item_t` (tagging `peer_name` from the session) and does
    a non-blocking `xQueueSend(..., 0)` — never blocks the producer. An
    item whose size exceeds `CONFIG_PEERLINK_RX_ITEM_MAX_LEN` (new
    Kconfig int, default 512, range 64..1500) is dropped without
    attempting to queue it. Both "too large" and "queue full" increment
    the same dropped counter, read via `peerlink_get_dropped_count()`.
  - `peerlink_receive()` blocks up to `timeout_ms` ms
    (`UINT32_MAX` -> `portMAX_DELAY`, blocks forever); returns
    `ESP_ERR_TIMEOUT` if nothing arrived in time, `ESP_ERR_INVALID_STATE`
    if called before the queue exists (before
    `peerlink_ice_init()`/`peerlink_init()`), else `ESP_OK` with the item
    filled in. Internal forwarding via `peerlink_ice_receive()` /
    `peerlink_ice_get_dropped_count()` in `peerlink_ice.{h,c}`.
- **New Kconfig options**: `CONFIG_PEERLINK_RX_QUEUE_DEPTH` (default 16),
  `CONFIG_PEERLINK_RX_ITEM_MAX_LEN` (default 512, range 64-1500).
- Expected changed files only: `components/peerlink/include/peerlink.h`,
  `src/peerlink.c`, `include/peerlink_ice.h`, `src/peerlink_ice.c`,
  `src/peerlink_rs_client.c` (NOTIFY handler only), `Kconfig`.

**No new host-testable pure-C logic this phase** — same situation as
Phase 5. Every new mechanism here (session state field, FreeRTOS timeout
tasks, libjuice callback wiring, FreeRTOS queue) requires
ESP-IDF/FreeRTOS/libjuice to compile or exercise, so verification is
`idf.py build` (clean, zero warnings on peerlink sources) + an
independent code-review pass against the spec above, matching Phase
2/4/5's precedent. A live two-device connect/send/receive round trip
(state reaching CONNECTED against a real peer, `peerlink_send`/
`peerlink_receive` actually moving bytes end-to-end, the 30s timeout
actually firing on a stalled connect) stays explicitly unverified in this
environment — no physical ESP32 boards — consistent with every prior
phase's hardware-dependent cases; it must not be assumed to pass because
the build and review look right.

## Test cases

Concrete, checkable cases derived from the outcomes above. All are
review-only (code review against `idf.py build` output) unless noted
otherwise — there is no host-compiled unit for this phase.

### A. `peerlink_conn_state_t` type and storage

- [x] `peerlink_conn_state_t` is defined in `peerlink.h` with exactly the
      7 values in the given order and ordinals
      (`IDLE=0, REGISTERING=1, REQUESTING=2, EXCHANGING_CANDIDATES=3,
      CONNECTING=4, CONNECTED=5, FAILED=6`)
- [x] The state field lives on `peerlink_ice_session_t` in
      `peerlink_ice.h` (not a new standalone global), and every read/write
      of it is performed while holding that session's existing `mutex`
- [x] `peerlink_set_state_callback(cb, ctx)` and the `peerlink_state_cb_t`
      typedef exist in `peerlink.h`; a stored callback pointer + ctx are
      process-global (mirrors `peerlink_ice_set_turn_credential_resolver`'s
      shape), not per-session

### B. Monotonic advance-only transition rule

- [x] The internal "set state" helper only applies a new state and fires
      the callback when `new_state > session->state` (strict, ordinal
      comparison) — a call with `new_state <= session->state` is a no-op:
      state unchanged, callback not invoked
- [x] FAILED(6) overrides any prior state including CONNECTED(5) — i.e.
      an ICE disconnect/failure after a successful connect is representable
      and does take effect
- [x] No code path ever sets a session's state back to IDLE after it has
      advanced past IDLE (v0.1 has no reconnection/second-attempt reset —
      confirm this isn't accidentally implemented, not just undocumented)
- [x] The registered callback fires from the task that drove the
      transition (RS client task for REGISTERING/REQUESTING/
      EXCHANGING_CANDIDATES transitions, libjuice's per-agent task for
      CONNECTING/CONNECTED/FAILED transitions from `on_state_changed`) —
      confirm no cross-task dispatch/queueing is introduced that would
      change this

### C. `peerlink_connect()` — initiator path (`peerlink.c`)

- [x] Sets REGISTERING as its first state transition, unconditionally
- [x] If `peerlink_rsclient_is_connected()` is false: sets FAILED, returns
      `ESP_ERR_INVALID_STATE`, and does not call
      `peerlink_rsclient_send_connect_request()`
- [x] If `peerlink_rsclient_send_connect_request()` fails: sets FAILED and
      returns that same error code (not a swallowed/generic one)
- [x] On successful send: sets REQUESTING, then arms the 30s connect-
      timeout one-shot FreeRTOS task before returning
- [x] Returns `ESP_OK` immediately after arming the timeout — does not
      block waiting for CONNECTED (i.e. no loop/semaphore-wait on the
      session state before returning)

### D. NOTIFY handler — receiver path (`peerlink_rs_client.c`)

- [x] After the existing auto-approve APPROVE send, the handler looks up
      or creates the ICE session (same placeholder key used elsewhere:
      `peerlink_ice_get_or_create(PEERLINK_ICE_V01_PLACEHOLDER_KEY)`)
- [x] Sets REGISTERING then REQUESTING on that session (in that order,
      both applied — not skipped because APPROVE already sent)
- [x] Arms the same 30s connect-timeout task as the initiator path (same
      timeout constant/behavior, not a separate reimplementation)
- [x] The auto-approve APPROVE send itself is unchanged/still happens
      even if session lookup/creation fails (state-machine wiring must not
      regress the existing Phase 4 auto-approve behavior)

### E. CANDIDATE_EXCHANGE — `peerlink_ice_add_remote_candidates()`

- [x] Sets EXCHANGING_CANDIDATES *after* feeding all remote candidates
      into libjuice (i.e. after the `juice_add_remote_candidate()` loop
      and `juice_set_remote_gathering_done()` call), not before
- [x] Local candidate gathering/send (`try_send_candidates_once()`/
      `on_candidate`/`on_gathering_done`/the 5s gathering-timeout task)
      does **not** set EXCHANGING_CANDIDATES or any other new conn_state —
      confirm no new transition was added to that eager, unconditional
      local-gathering path

### F. libjuice `on_state_changed` -> conn_state mapping

- [x] `JUICE_STATE_CONNECTING` maps to CONNECTING
- [x] `JUICE_STATE_CONNECTED` and `JUICE_STATE_COMPLETED` both map to
      CONNECTED
- [x] `JUICE_STATE_FAILED` and `JUICE_STATE_DISCONNECTED` both map to
      FAILED
- [x] `JUICE_STATE_GATHERING` has no mapping — the existing
      `session->state` (raw `juice_state_t`, unchanged from Phase 5) is
      still updated for logging, but no `peerlink_conn_state_t` transition
      is attempted for it
- [x] The mapped conn_state transition goes through the same
      monotonic-advance-only setter as every other trigger point (not a
      direct/unchecked field write)

### G. 30-second connect timeout

- [x] The timeout task sleeps 30000ms then attempts to set FAILED via the
      normal advance-only setter — i.e. it does *not* unconditionally
      overwrite state; if the session already reached CONNECTED (or any
      state >= what FAILED would represent were FAILED not always-highest)
      the advance-only rule is what actually protects CONNECTED from being
      clobbered by a stale timeout firing late — confirm the code relies on
      the shared setter rather than a separate ad hoc check, since FAILED's
      ordinal being highest means the setter alone can't protect
      CONNECTED and the case above (already CONNECTED) must special-case or
      otherwise not fire FAILED once CONNECTED has been reached
- [x] Both `peerlink_connect()`'s and the NOTIFY handler's timeout arm
      calls use the same underlying timeout task/constant (one
      implementation, two call sites) — mirrors the existing gathering-
      timeout task pattern in `peerlink_ice.c`

### H. `peerlink_send()` / `peerlink_ice_send()`

- [x] `peerlink_ice_send(session, data, len)` in `peerlink_ice.{h,c}`
      returns `ESP_ERR_INVALID_STATE` if `session->state` (the new
      conn_state field) is not CONNECTED, without calling `juice_send()`
- [x] When CONNECTED, `peerlink_ice_send()` calls `juice_send()` and
      propagates its result (mapped to an `esp_err_t`, not silently
      discarded)
- [x] `peerlink_send(data, len)` in `peerlink.c` looks up the v0.1
      placeholder-keyed session and forwards to `peerlink_ice_send()` — no
      duplicated state-check logic in `peerlink.c` itself
- [x] `peerlink_send()` returns a sensible error (not a crash/undefined
      value) if the session doesn't exist yet (e.g. called before
      `peerlink_init()`/ICE init)

### I. RX queue — producer side (`on_recv` in `peerlink_ice.c`)

- [x] The shared RX queue is created exactly once, inside
      `peerlink_ice_init()`, with depth `CONFIG_PEERLINK_RX_QUEUE_DEPTH` —
      not one queue per session/`peerlink_ice_get_or_create()` call
- [x] `on_recv` copies received bytes into a `peerlink_rx_item_t`
      (`data`, `len`, `peer_name` tagged from `session->peer_name`) before
      queueing — no pointer into libjuice's own buffer is queued
- [x] `on_recv` uses `xQueueSend(..., 0)` (non-blocking, zero timeout) —
      confirm no blocking timeout value is used, since blocking here would
      stall libjuice's own task
- [x] An item whose `size` exceeds `CONFIG_PEERLINK_RX_ITEM_MAX_LEN` is
      dropped before any `xQueueSend()` attempt (not attempted-then-
      failed) and increments the dropped counter
- [x] A `xQueueSend()` failure (queue full) also increments the dropped
      counter
- [x] Both drop cases increment the *same* counter/variable — confirm
      there isn't a separate "too-large" vs "queue-full" counter that
      would make `peerlink_get_dropped_count()` incomplete
- [x] The dropped counter is updated under a lock/atomically-safe
      method given it's written from libjuice's task and read from the app's
      task (matches this module's existing mutex-per-shared-state
      discipline). **Fixed** since the first pass: `s_dropped_count` is now
      a plain `uint32_t` guarded by a new `static portMUX_TYPE
      s_dropped_count_mux = portMUX_INITIALIZER_UNLOCKED`; a new
      `increment_dropped_count()` static helper wraps the increment in
      `portENTER_CRITICAL`/`portEXIT_CRITICAL`, called from both drop sites
      in `on_recv()` (oversized-item and `xQueueSend()`-failure), and
      `peerlink_ice_get_dropped_count()` reads it through the same
      critical section. Verified by reading the actual diff in
      `components/peerlink/src/peerlink_ice.c` (lines ~126-149, 279, 295) —
      only this file changed, no other file touched.

### J. RX queue — consumer side (`peerlink_receive()`)

- [x] `peerlink_receive()` returns `ESP_ERR_INVALID_STATE` if called
      before the RX queue exists (i.e. before `peerlink_ice_init()`/
      `peerlink_init()` has run)
- [x] `peerlink_receive(out_item, timeout_ms)` with a finite `timeout_ms`
      blocks up to that many milliseconds via `xQueueReceive` with the
      ticks-converted timeout, returning `ESP_ERR_TIMEOUT` if nothing
      arrived
- [x] `timeout_ms == UINT32_MAX` is special-cased to `portMAX_DELAY`
      (block forever), not passed through a lossy ms->ticks conversion
      that could wrap/overflow
- [x] On success, `*out_item` is fully populated (`data`, `len`,
      `peer_name`) from the dequeued `peerlink_rx_item_t`, and the
      function returns `ESP_OK`
- [x] `peerlink_ice_receive()` / `peerlink_ice_get_dropped_count()` exist
      in `peerlink_ice.{h,c}` and `peerlink.c`'s `peerlink_receive()` /
      `peerlink_get_dropped_count()` are thin forwarders with no
      duplicated queue logic

### K. Kconfig — new options

- [x] `CONFIG_PEERLINK_RX_QUEUE_DEPTH` is an `int` option, default `16`
- [x] `CONFIG_PEERLINK_RX_ITEM_MAX_LEN` is an `int` option, default `512`,
      declared `range 64 1500`
- [x] Both appear in `sdkconfig` and `build/config/sdkconfig.h` after
      `idf.py build`/`idf.py reconfigure` in `examples/hello_peer` —
      build-verifiable
- [x] `CONFIG_PEERLINK_RX_ITEM_MAX_LEN`'s declared range (64-1500) is
      enforced — an out-of-range value in a scratch `sdkconfig.defaults`
      is rejected/clamped by `idf.py reconfigure` — build-verifiable,
      out-of-tree scratch config only (mirrors Phase 4/5's precedent), not
      committed to the repo

### L. Build hygiene

- [x] `idf.py build` succeeds cleanly in `examples/hello_peer` with the
      Phase 6 changes — zero new warnings/errors in any `peerlink`/
      `peerlink_ice` source (pre-existing vendored-`libjuice` warnings from
      Phase 5, if still present, are not regressions and don't count
      against this case) — build-verifiable
- [x] No new source files were added beyond the ones listed in "Expected
      outcomes" above (`peerlink.h`, `peerlink.c`, `peerlink_ice.h`,
      `peerlink_ice.c`, `peerlink_rs_client.c`, `Kconfig`) — and
      `examples/hello_peer/main.c` is confirmed untouched — review-only

### M. Explicitly out of reach in this environment

- [ ] **Unverifiable here (needs physical hardware + a reachable
      coturn + RS + second device):** an actual two-device
      `peerlink_connect()` -> NOTIFY -> CANDIDATE_EXCHANGE -> ICE
      connectivity check round trip with conn_state genuinely reaching
      CONNECTED on both ends, a live `peerlink_send()`/`peerlink_receive()`
      byte round trip, the registered state callback actually observed
      firing in the right order end-to-end, and the 30s connect timeout
      actually firing (and setting FAILED) on a stalled/unreachable peer.
      No physical ESP32 board is available in this environment (same
      limitation as every prior phase) — must be flagged as explicitly
      unverified when this plan is run, not assumed to pass because the
      build and code review matched spec.
- [ ] **Unverifiable here:** the RX queue's producer/consumer behavior
      under real concurrent load (queue-full drop actually observed,
      oversized-item drop actually observed against real libjuice `on_recv`
      byte sizes, the dropped counter incrementing correctly under a real
      race between the producer task and `peerlink_get_dropped_count()`
      reads) — code-reviewed only (cases I/J above), not exercised at
      runtime without hardware.

## Run

```bash
# A-L. Build + code review (requires ESP-IDF env sourced)
cd examples/hello_peer
idf.py build

# K. Kconfig defaults
grep -E "CONFIG_PEERLINK_(RX_QUEUE_DEPTH|RX_ITEM_MAX_LEN)" \
  sdkconfig build/config/sdkconfig.h

# K (out-of-tree range-enforcement check, scratch config only, not committed)
idf.py -B <scratch-build-dir> -D SDKCONFIG_DEFAULTS=<scratch-sdkconfig.defaults> \
  -D SDKCONFIG=<scratch-sdkconfig> reconfigure
```

## Result

- Date/time: 2026-08-16, ~17:30-17:40 IST
- Commands run (independently, this session):
  - `source /Users/celestiq/esp/esp-idf/export.sh` (ESP-IDF v5.5.5)
  - `cd examples/hello_peer && rm -rf build/esp-idf/peerlink build/esp-idf/peerlink_ice && idf.py build`
  - `grep -E "CONFIG_PEERLINK_(RX_QUEUE_DEPTH|RX_ITEM_MAX_LEN)" sdkconfig build/config/sdkconfig.h`
  - Scratch Kconfig range-enforcement check (out-of-tree, not committed):
    `idf.py -B <scratch>/build -D SDKCONFIG_DEFAULTS=<scratch>/sdkconfig.defaults -D SDKCONFIG=<scratch>/sdkconfig reconfigure`
    with `<scratch>/sdkconfig.defaults` containing `CONFIG_PEERLINK_RX_ITEM_MAX_LEN=99999`
- Command output summary:
  - Targeted rebuild of the `peerlink` component (all other components
    were already built/cached) succeeded: `[100%] Built target app`,
    `hello_peer.bin` = 0x6c8a0 bytes, 58% free. Zero warnings or errors on
    any `peerlink_*.c`/`peerlink_ice.c` compile line (checked via
    `grep -iE "warning|error"` over the full build log — no matches).
    Vendored `libjuice/src/udp.c` was not recompiled in this incremental
    build (already cached from Phase 5), so its 2 known pre-existing
    warnings weren't independently re-observed this run, but nothing in
    `peerlink`/`peerlink_ice` regressed.
  - `sdkconfig` and `build/config/sdkconfig.h` both show
    `CONFIG_PEERLINK_RX_QUEUE_DEPTH=16` and
    `CONFIG_PEERLINK_RX_ITEM_MAX_LEN=512` (Kconfig defaults, unmodified).
  - Scratch reconfigure with `CONFIG_PEERLINK_RX_ITEM_MAX_LEN=99999`
    produced: `warning: user value 99999 on the int symbol
    PEERLINK_RX_ITEM_MAX_LEN (defined at .../Kconfig:83) ignored due to
    being outside the active range ([64, 1500]) -- falling back on
    defaults`; resulting scratch `sdkconfig` has
    `CONFIG_PEERLINK_RX_ITEM_MAX_LEN=512` (default), confirming the range
    is enforced. Scratch config/build dirs were kept entirely outside the
    repo (`/private/tmp/.../scratchpad`); `git status --porcelain` after
    this check shows no repo files touched by it.
  - `git diff --stat -- examples/hello_peer/main/main.c` is empty —
    confirmed untouched. `git diff --name-only` shows exactly the 6
    expected files changed (`Kconfig`, `peerlink.h`, `peerlink_ice.h`,
    `peerlink.c`, `peerlink_ice.c`, `peerlink_rs_client.c`) plus
    `docs/BUILD_LOGS.md` — no new source files.
  - Every other case (A-H, J, K, L, and 6/7 of I) was verified by reading
    the actual diffed code in `peerlink.h`, `peerlink_ice.h`,
    `peerlink.c`, `peerlink_ice.c`, and `peerlink_rs_client.c` against the
    plan's spec line by line; see checkboxes above.
- **One real bug found (case I, last bullet), since fixed:** `peerlink_ice.c`'s
  shared RX-drop counter was not lock/atomic-protected, contradicting this
  plan's explicit requirement. `static volatile uint32_t s_dropped_count = 0;`
  was incremented with a bare `s_dropped_count++` (not atomic) at both drop
  sites in `on_recv()` (oversized item, and `xQueueSend()` failure), and
  read without synchronization in `peerlink_ice_get_dropped_count()`.
  Reported back to the implementer rather than fixed inline (out of scope
  for this agent).
- All cases passing (first pass): **no** — 46/47 checkable cases (sections
  A-L) passed; case I's last bullet failed as described above.

### Re-verification, 2026-08-16 ~17:40 IST (after the dropped-counter fix)

- Commands run (independently, this session):
  - `source /Users/celestiq/esp/esp-idf/export.sh` (ESP-IDF v5.5.5)
  - `cd examples/hello_peer && rm -rf build/esp-idf/peerlink && idf.py build`
  - `git diff --stat -- components/` (confirm scope of the fix)
- Command output summary:
  - Re-read `components/peerlink/src/peerlink_ice.c` directly: `s_dropped_count`
    is now a plain `uint32_t` guarded by `static portMUX_TYPE
    s_dropped_count_mux = portMUX_INITIALIZER_UNLOCKED`; a new
    `increment_dropped_count()` static helper wraps the increment in
    `portENTER_CRITICAL`/`portEXIT_CRITICAL`, called from both drop sites in
    `on_recv()` (line 279, oversized item; line 295, `xQueueSend()`
    failure); `peerlink_ice_get_dropped_count()` reads it through the same
    critical section. Both drop sites still increment the same single
    counter.
  - `git diff --stat -- components/` shows only `peerlink_ice.c` grew
    (184→196 insertions, a clean +12 lines matching the mutex/helper
    addition) — every other file's diff stat is byte-identical to the
    first pass. No file outside `peerlink_ice.c` changed.
  - Targeted rebuild of the `peerlink` component succeeded clean:
    `[100%] Built target app`, `hello_peer.bin` = 0x6c8a0 bytes, 58% free —
    same binary size as the first-pass build. Zero warnings/errors on any
    recompiled `peerlink`/`peerlink_ice` source (`grep -iE
    "warning|error"` over the full build log — no matches).
- All cases passing: **yes** — 47/47 checkable cases (sections A-L) now
  pass. Section M's 2 cases remain explicitly unverified (no physical
  ESP32 board, live coturn/RS, or second device in this environment),
  consistent with every prior phase's hardware-dependent-case precedent —
  per Phase 2/4/5 precedent this does not block `done`.
- Status updated to **done**.
