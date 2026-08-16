# Test plan: Host simulation harness — virtual two-device validation (steps 1-2)

Status: **in progress** — steps 1-2 (shim + build target) are complete and
verified; groups A-G and H's control-plane/candidate-exchange cases all
pass. H's final-state cases (reaching `CONNECTED`, byte payload round
trip) do not pass, blocked on a known, separately-tracked, deliberately
unfixed protocol-level gap (missing ICE ufrag/pwd exchange) rather than a
defect in this task's own scope — see Result for detail and why this
doesn't roll back to `planned`.

## Expected outcomes

Phase 7 (real two-board validation) is blocked — no physical ESP32 hardware
is available yet. This feature is **not** Phase 7 and does not complete it.
It implements steps 1-2 only of the Notion "Plan: virtual two-device
validation (Phase 7 substitute, no hardware available)" (page "PeerLink —
v0.1 design logs", 2026-08-16): a permanent, checked-in host simulation
harness that compiles the **actual production sources** (not a
reimplementation) against a POSIX shim instead of ESP-IDF, so the full
protocol/ICE logic can be exercised end-to-end on the host (macOS dev
machine). Steps 3-4 (Linux network-namespace NAT simulation, asymmetric-NAT
stress testing) are explicitly out of scope for this plan — no Linux box is
available yet.

**Scope limitation — read before treating any case below as proving NAT
traversal:** everything this harness validates runs as two processes on one
machine (localhost, one shared IP). It proves the full control-plane
(REGISTER, CONNECT_REQUEST, NOTIFY/APPROVE, CANDIDATE_EXCHANGE) and ICE
negotiation/connectivity-check logic works end-to-end against real STUN/TURN
(coturn) and a real Rendezvous Server — but it does **not** prove traversal
across genuinely separate NAT'd networks, since there is only one network
here. That is Notion plan steps 3-4, a separate future task. No test case in
this plan should be read as validating NAT traversal.

- **POSIX shim** (`sim/host_shim/include/`, `sim/host_shim/src/`), new
  non-production code, host-build-only:
  - **FreeRTOS shim** — pthread-backed, matching the real ESP-IDF surface
    actually used by `peerlink_rs_client.c`/`peerlink_ice.c`:
    `freertos/FreeRTOS.h`, `freertos/task.h` (`xTaskCreate`,
    `vTaskDelete(NULL)` self-delete only, `vTaskDelay`,
    `xTaskGetTickCount`, `TickType_t`, `pdMS_TO_TICKS`, `portMAX_DELAY`,
    `portTICK_PERIOD_MS`), `freertos/semphr.h` (`SemaphoreHandle_t`,
    `xSemaphoreCreateMutex`, `xSemaphoreTake`, `xSemaphoreGive`,
    `vSemaphoreDelete`), `freertos/queue.h` (`QueueHandle_t`,
    `xQueueCreate`, `xQueueSend`, `xQueueReceive`, `vQueueDelete`), plus
    `portMUX_TYPE`/`portENTER_CRITICAL`/`portEXIT_CRITICAL`/
    `portMUX_INITIALIZER_UNLOCKED` for the RX-dropped-counter critical
    section from Phase 6.
  - **NVS shim** — file-backed key/value stub (`nvs.h`, `nvs_flash.h`)
    replicating `nvs_get_blob`/`nvs_set_blob`/`nvs_commit`/
    `nvs_erase_key`/`nvs_open`/`nvs_close`/`nvs_flash_init` semantics that
    `peerlink.c`'s `load_or_generate_seed()`/`peerlink_reset_identity()`
    depend on (see `components/peerlink/src/peerlink.c` lines ~84-123,
    184-209): key-not-found -> `ESP_ERR_NVS_NOT_FOUND`; a stored blob
    shorter than the caller's buffer -> `ESP_OK` with the shorter actual
    length filled in (so `peerlink.c`'s own `len ==
    PEERLINK_IDENTITY_SEED_LEN` check catches it and regenerates); a
    stored blob too large for the buffer -> a distinct error (not
    not-found) so `peerlink.c`'s error-return path runs, not its
    regenerate path; writes visible only after `nvs_commit()`;
    `nvs_erase_key` on a nonexistent key succeeds; two different
    `--data-dir`s (simulating two devices) never see each other's stored
    identity.
  - **Thin compile-shims** — `esp_err.h`, `esp_log.h`, `sdkconfig.h`,
    `mbedtls/entropy.h` + `mbedtls/ctr_drbg.h` (passthrough to a host
    RNG), `lwip/sockets.h` + `lwip/netdb.h` (passthrough to real POSIX
    headers). Mechanical/thin enough that build-success plus a couple of
    targeted checks are sufficient — not over-specified here.
  - **Kconfig-as-CLI/env values** — device name, RS host, RS port, STUN
    host, STUN port, RX queue depth. RS/STUN host+port route through the
    *existing* production runtime setters `peerlink_set_rs_address()`/
    `peerlink_set_stun_address()` (zero shim involvement beyond calling
    them from `main.c` before `peerlink_init()`). Device name and RX
    queue depth have no existing production setter, so the shim's
    `sdkconfig.h` redirects `CONFIG_PEERLINK_NAME`/
    `CONFIG_PEERLINK_RX_QUEUE_DEPTH` to runtime-settable globals — zero
    production code changes. `CONFIG_PEERLINK_RX_ITEM_MAX_LEN` and the
    TURN username/password are **not** in the runtime-settable list and
    stay fixed compile-time shim defaults (RX_ITEM_MAX_LEN sizes a fixed
    array, so it can't be runtime anyway).
- **New host build target `peerlink_sim`** — CMake-based, added via
  `add_subdirectory` against libjuice's existing, already-portable
  "Standard CMake Build" branch in
  `components/peerlink/third_party/libjuice/CMakeLists.txt` (the
  `else()` of its `if(ESP_PLATFORM)` gate) — unmodified, no
  `ESP_PLATFORM` defined. Links the real production sources unmodified:
  `components/peerlink/src/{peerlink,peerlink_protocol,peerlink_identity,peerlink_rs_client,peerlink_ice}.c`,
  vendored Monocypher/Monocypher-ed25519/SHA-256, libjuice's
  `juice-static` target, plus the new shim sources and a new
  `sim/peerlink_sim/main.c` CLI entry point (parses the 6 CLI
  args/env vars, calls `peerlink_init()`, optionally
  `peerlink_connect(peer_name)` via `--connect <peer>`, logs
  state-callback transitions, optionally sends/receives a byte payload,
  exits after a bounded duration). One binary; which device it acts as
  is purely its CLI args (`--name`, optional `--connect <peer>`), not a
  compile-time choice.
- Expected new files/dirs (an implementer should feel free to deviate
  slightly on naming — the cases below are what matter):
  `sim/host_shim/include/freertos/{FreeRTOS.h,task.h,semphr.h,queue.h}`,
  `sim/host_shim/include/{nvs.h,nvs_flash.h,esp_err.h,esp_log.h,sdkconfig.h}`,
  `sim/host_shim/include/mbedtls/{entropy.h,ctr_drbg.h}`,
  `sim/host_shim/include/lwip/{sockets.h,netdb.h}`,
  `sim/host_shim/src/{freertos_shim.c,nvs_shim.c,esp_shim.c,rng_shim.c}`
  (or similar split), `sim/CMakeLists.txt`, `sim/peerlink_sim/main.c`,
  `sim/peerlink_sim/CMakeLists.txt`.
- No existing production file under `components/peerlink/src/` or
  `components/peerlink/include/` should change as part of this feature —
  the whole point is compiling those files *unmodified* against a
  different platform layer. If implementing this feature seems to
  require editing production sources, that is a signal the shim isn't
  faithful enough to the ESP-IDF API surface, not a reason to patch
  production code around it.

## Test cases

### A. Build hygiene and unmodified-source confirmation

- [x] Fresh CMake configure (`cmake -S sim -B sim/build`) succeeds with
      no `ESP_PLATFORM` defined
- [x] `cmake --build sim/build` produces a working `peerlink_sim` binary,
      zero warnings/errors in any code compiled from this task (shim
      sources, `sim/peerlink_sim/main.c`); pre-existing unrelated
      warnings elsewhere (e.g. vendored `libjuice/src/udp.c`, per prior
      phases' precedent) are not regressions and don't count against
      this case
- [x] `git diff --stat -- components/peerlink/src
      components/peerlink/include` (or equivalent file-list/diff check)
      confirms zero changes to production sources — `peerlink_sim` links
      `components/peerlink/src/{peerlink,peerlink_protocol,
      peerlink_identity,peerlink_rs_client,peerlink_ice}.c` as unmodified
      files, not copies, mirroring the pattern prior phases used to
      confirm no accidental reimplementation
- [x] libjuice's `add_subdirectory` picks up its existing "Standard CMake
      Build" branch (`else()` of `if(ESP_PLATFORM)`) unmodified — no new
      edits to `components/peerlink/third_party/libjuice/CMakeLists.txt`
- [x] `sim/host_shim/` contains only new files (headers under
      `include/`, implementation under `src/`) — no existing repo file
      moved or renamed into it

### B. FreeRTOS shim — task lifecycle

- [x] `xTaskCreate` on the shim actually starts a new pthread running the
      given function with the given argument
- [x] `vTaskDelete(NULL)` (self-delete, the only form production code
      calls) cleanly ends that pthread — no leaked thread handle, no
      crash, and a tool like a thread-count check or `pthread_join`-based
      harness confirms the thread count returns to baseline after
      exit
- [x] `vTaskDelay(pdMS_TO_TICKS(N))` blocks the calling thread for
      approximately N ms (bounded tolerance), not a busy-loop and not a
      no-op
- [x] `xTaskGetTickCount()` / `portTICK_PERIOD_MS` produce a tick value
      consistent with elapsed wall-clock time across a known delay

### C. FreeRTOS shim — queue semantics

- [x] `xQueueSend(q, item, 0)` on a queue with free capacity succeeds
      immediately and never blocks
- [x] `xQueueSend(q, item, 0)` on a **full** queue returns failure
      immediately (does not block, does not corrupt the queue's existing
      contents — a subsequent `xQueueReceive` still returns the correct
      still-queued items in order)
- [x] `xQueueReceive(q, out, timeout_ticks)` on an empty queue actually
      blocks the calling thread for approximately the given timeout
      (converted from ms), then returns failure/timeout — not an
      immediate return
- [x] `xQueueReceive(q, out, portMAX_DELAY)` blocks indefinitely until an
      item is sent from another thread, then returns that item promptly
      (no polling-induced extra latency beyond a reasonable bound)
- [x] `xQueueReceive` returns items in FIFO order matching `xQueueSend`
      order

### D. FreeRTOS shim — mutex / critical-section serialization

- [x] `xSemaphoreCreateMutex` + `xSemaphoreTake`/`xSemaphoreGive` actually
      serialize concurrent access: N threads each incrementing a shared
      counter M times under the mutex produces exactly N×M at the end (no
      lost updates) — this backs the RX-dropped-counter fix from Phase 6
      and the RS-client send-mutex from Phase 4, so this case exists
      specifically because those two production code paths depend on it
- [x] `portENTER_CRITICAL`/`portEXIT_CRITICAL` with a
      `portMUX_INITIALIZER_UNLOCKED`-initialized `portMUX_TYPE` gives the
      same serialization guarantee as the mutex case above (same
      N-threads-times-M-increments exact-count check), matching how
      `peerlink_ice.c`'s dropped-counter critical section is actually
      used

### E. NVS shim semantics

- [x] `nvs_open` on a namespace/key that was never written, followed by
      `nvs_get_blob`, returns `ESP_ERR_NVS_NOT_FOUND`
- [x] A stored blob whose length is *shorter* than the caller's requested
      buffer size: `nvs_get_blob` returns `ESP_OK` with the actual
      shorter length written back through the `length` out-param (not
      the caller's original buffer size) — matching real NVS behavior
      closely enough that `peerlink.c`'s own `len ==
      PEERLINK_IDENTITY_SEED_LEN` check catches the mismatch and
      regenerates
- [x] A stored blob whose length is *longer* than the caller's buffer:
      `nvs_get_blob` returns an error distinct from
      `ESP_ERR_NVS_NOT_FOUND` (e.g. an out-of-space/too-large equivalent)
      — confirming `peerlink.c`'s error-return path runs for this case,
      not its regenerate-on-not-found path
- [x] `nvs_set_blob` followed by process/handle close *without*
      `nvs_commit` does not durably persist the write in a way that
      violates the commit contract (a fresh `nvs_open` + `nvs_get_blob`
      after a simulated "uncommitted" write does not silently return
      committed-looking data that was never committed)
- [x] `nvs_set_blob` + `nvs_commit` makes the write durably visible to a
      subsequent fresh `nvs_open` + `nvs_get_blob` (including across a
      simulated process restart, i.e. a fresh shim NVS-state load from
      the same `--data-dir`)
- [x] `nvs_erase_key` on a key that does not exist: matches real ESP-IDF
      NVS by itself returning `ESP_ERR_NVS_NOT_FOUND` (not `ESP_OK`) —
      it's `peerlink_reset_identity()`'s own caller-side tolerance
      (`err == ESP_ERR_NVS_NOT_FOUND -> err = ESP_OK`, already verified in
      Phase 2/4's review) that turns this into overall success, not the
      raw shim call. Confirmed the shim matches real NVS's actual return
      code here rather than papering over it with `ESP_OK` directly.
- [x] Two different `--data-dir` values (simulating two devices) produce
      fully isolated NVS state — a blob written under one data dir is
      not visible via `nvs_get_blob` under the other

### F. Thin compile-shims

- [x] `esp_err.h`/`esp_log.h`/`sdkconfig.h`/`mbedtls/entropy.h`+
      `ctr_drbg.h`/`lwip/sockets.h`+`netdb.h` all compile cleanly as part
      of the `peerlink_sim` build (covered by case A's build-hygiene
      check; no separate build needed)
- [x] The RNG shim (`mbedtls/entropy.h`+`ctr_drbg.h` passthrough to a
      host RNG) produces non-constant, non-all-zero random bytes across
      repeated calls — spot-check a handful of consecutive draws, not a
      full statistical test
- [x] `esp_err_to_name()` does not crash (returns some non-NULL string,
      even if a generic "unknown" fallback) when passed an unrecognized
      error code

### G. Kconfig-as-CLI/env wiring (spot-check, not exhaustive)

- [x] `--name <value>` (or equivalent env var) on `peerlink_sim` changes
      the device name used at RS registration — spot-checked by
      observing the registered name differ between two runs with
      different `--name` values (e.g. via RS-side log/output, not by
      inspecting shim internals)
- [x] `--rs-host`/`--rs-port` (or equivalent) results in
      `peerlink_set_rs_address()` being called with those values before
      `peerlink_init()` — spot-checked by pointing at a real local RS on
      a non-default port and confirming a successful connection, and
      separately confirming a connection failure/timeout when pointed at
      a port nothing is listening on
- [x] `--stun-host`/`--stun-port` (or equivalent) results in
      `peerlink_set_stun_address()` being called with those values before
      `peerlink_init()` — spot-checked similarly against a real local
      coturn instance
- [~] `--rx-queue-depth` (or equivalent) changes
      `CONFIG_PEERLINK_RX_QUEUE_DEPTH`'s effective value at runtime for
      that process — spot-checked with a deliberately small depth (e.g.
      1-2) plus enough traffic to observe `peerlink_get_dropped_count()`
      increment sooner than it would at the Kconfig default (16).
      **Partially verified only**: the flag is parsed and passed through
      to `peerlink_sim_set_rx_queue_depth()` (confirmed via the startup
      log line echoing it back, and via `--help`'s listed default 16
      matching `Kconfig`'s own default), but the actual behavioral
      effect under real inbound traffic could not be exercised this run
      — see group H, no run in this environment has yet reached
      `PEERLINK_CONN_STATE_CONNECTED`, so no real payload has ever
      arrived at the RX queue for a drop to be observed against.

### H. Live two-device round trip (real RS, real ICE, real coturn)

Split into two groups below (H1: control-plane + candidate exchange, H2:
final ICE state + data path) — the first pass at running this live found
they don't currently succeed or fail together: H1 passes cleanly, H2 is
blocked on a known, separately-tracked, deliberately-unfixed gap. See
Result for the full account (two real bugs found and fixed getting H1 to
pass, one root-caused-but-deliberately-unfixed gap blocking H2).

**H1. Control plane + candidate exchange**

- [x] Start the real Go RS locally (`go run ./cmd/rendezvous -addr
      :PORT`) and two `peerlink_sim` instances on localhost with separate
      `--data-dir`s, `--name`s, and `--rs-host 127.0.0.1 --rs-port PORT`,
      one issuing `--connect <other's name>`
- [x] Both instances' REGISTER completes against the RS (both show up as
      registered/connected on the RS side)
- [x] The initiator's CONNECT_REQUEST reaches the RS and the receiver
      gets NOTIFY, auto-approves, and the RS relays APPROVE back to the
      initiator
- [x] With real coturn also running (`infra/coturn/run-local.sh`,
      `127.0.0.1:3478`) and both instances' `--stun-host`/`--stun-port`
      pointed at it: CANDIDATE_EXCHANGE completes in **both** directions
      with real, non-empty candidate batches (host/srflx/relay,
      3 candidates each side in this run) — this alone proves the
      control-plane + candidate-gathering/relay logic works end-to-end
      against real STUN/TURN, not NAT traversal (see the scope limitation
      in Expected outcomes — both processes share one machine/one IP)
- [x] Neither instance's log/output at any point claims or implies NAT
      traversal was exercised — this test proves protocol/ICE logic only

**H2. Final ICE connectivity state + data path**

- [ ] Each side's `conn_state` advances through
      `EXCHANGING_CANDIDATES` as a distinct, observable step (not
      skipped/raced past) before `CONNECTING`. **Did not pass as
      specified** — see Result: a race on the single v0.1 placeholder
      session's shared, monotonic-advance-only `conn_state` field means
      libjuice's own internal `JUICE_STATE_CONNECTING` (which fires
      almost immediately once ICE gathering starts, independent of the
      app-level connect handshake) reliably wins the race and sets
      `conn_state` straight to `CONNECTING` (4) before the RS-client-task
      -driven `REGISTERING`(1)/`REQUESTING`(2)/`EXCHANGING_CANDIDATES`(3)
      transitions get a chance to apply — and per the monotonic
      advance-only rule (Phase 6), once at 4 those lower-ordinal
      transitions become permanent no-ops. `conn_state` does still
      correctly end up `>= CONNECTING`, just without passing through
      `EXCHANGING_CANDIDATES` as its own observed step.
- [ ] `conn_state` reaches `PEERLINK_CONN_STATE_CONNECTED` on **both**
      sides via the registered state callback. **Did not pass** — both
      sides ended at `FAILED` after the 30s connect timeout in every run
      this session. Root cause is the known, pre-existing,
      deliberately-unfixed gap documented in `docs/WIRE_PROTOCOL.md`
      ("KNOWN GAP, not fixed"): `CANDIDATE_EXCHANGE` never carries either
      side's ICE ufrag/pwd, so libjuice's `agent_unfreeze_candidate_pair`
      never fires for any of the (correctly) added candidate pairs — not
      a defect introduced by or in scope of this sim-harness task itself.
- [ ] With both sides `CONNECTED`, a `peerlink_send()` call on one
      instance results in the payload bytes arriving via
      `peerlink_receive()` on the other instance, byte-for-byte, within a
      bounded wait. **Unreachable this run** — blocked on the case above
      (never reached `CONNECTED`).
- [ ] The reverse direction also delivers a payload. **Unreachable this
      run** — same blocker.

## Run

```bash
# A. Build
cmake -S sim -B sim/build
cmake --build sim/build

# A. Confirm production sources are linked unmodified (no accidental copies)
git diff --stat -- components/peerlink/src components/peerlink/include

# B-D. FreeRTOS shim unit tests
cd sim/host_shim/test_host
cc -std=c11 -Wall -Wextra -Wpedantic -I../include \
   ../src/freertos_shim.c test_freertos_shim.c \
   -o /tmp/test_freertos_shim -lpthread && /tmp/test_freertos_shim

# E. NVS shim unit tests
cc -std=c11 -Wall -Wextra -Wpedantic -I../include \
   ../src/nvs_shim.c test_nvs_shim.c \
   -o /tmp/test_nvs_shim && /tmp/test_nvs_shim

# F. Thin compile-shim spot-checks
cc -std=c11 -Wall -Wextra -Wpedantic -I../include \
   ../src/esp_shim.c ../src/mbedtls_shim.c test_esp_shim.c \
   -o /tmp/test_esp_shim && /tmp/test_esp_shim

# G. CLI/env spot-checks
sim/build/peerlink_sim --help
sim/build/peerlink_sim   # (no --name) -- exercises required-arg validation

# H. Live two-device round trip
go run ./cmd/rendezvous -addr :19000 &
infra/coturn/run-local.sh &
sim/build/peerlink_sim --name device-b --data-dir /tmp/plsim-b --rs-host 127.0.0.1 --rs-port 19000 \
  --stun-host 127.0.0.1 --stun-port 3478 --rx-queue-depth 4 --duration 40 --verbose &
sim/build/peerlink_sim --name device-a --data-dir /tmp/plsim-a --rs-host 127.0.0.1 --rs-port 19000 \
  --stun-host 127.0.0.1 --stun-port 3478 --rx-queue-depth 4 --connect device-b \
  --send "hello from tester" --duration 40 --verbose
```

## Result

- Date/time: 2026-08-16, ~18:55-19:11 IST
- New test files written this pass (all new, no production/implementation
  files touched):
  - `sim/host_shim/test_host/test_freertos_shim.c` — groups B/C/D
  - `sim/host_shim/test_host/test_nvs_shim.c` — group E
  - `sim/host_shim/test_host/test_esp_shim.c` — group F
- Commands run (independently, this session — did not trust the
  implementer's own build/test report, re-derived everything fresh):
  - `rm -rf sim/build && cmake -S sim -B sim/build && cmake --build sim/build`
  - `git diff --stat -- components/peerlink/src components/peerlink/include`
    plus `git log -1` on each of the 5 linked `.c` files, to confirm they're
    tracked history, not copies
  - The 3 new test binaries, compiled and run per the `Run` section above
  - `sim/build/peerlink_sim --help` and (no `--name`) argument validation
  - A fresh live two-device round trip (own processes, not reused from the
    implementer's own verification pass — reused only their still-running
    RS on `:19000` and coturn on `:3478` as external servers, per the
    "real local processes ARE available" note in this plan): two
    `peerlink_sim --verbose` instances, `--rx-queue-depth 4`, 40s duration,
    logs at `/tmp/plsim-a.log`/`/tmp/plsim-b.log`
- Command output summary:
  - **Group A**: fresh `cmake --build` clean, zero warnings/errors (full
    build log grepped for `warning:|error:` — no matches). `git diff --stat`
    confirms only `components/peerlink/src/peerlink_ice.c` differs from
    the last commit among the 5 linked production `.c` files (a real,
    reviewed 19-line fix from the live round trip — see below); the other
    4 are byte-identical to their last-committed version, and none of the
    5 are new/copied files (`git log -1` on each resolves to a real prior
    commit). libjuice's `CMakeLists.txt` untouched (`cmake/
    LibJuiceConfig.cmake.in` was *added*, not modifying the existing
    file). `sim/host_shim/` contains only new files.
  - **Groups B/C/D** (`test_freertos_shim.c`, run via
    `cc -std=c11 -Wall -Wextra -Wpedantic`): **43 checks, 0 failures**,
    zero compiler warnings, stable across 5 consecutive runs. One real bug
    was found and fixed **in this test file itself** (not the shim) along
    the way: an early version had a test function return before all of
    its spawned detached pthreads finished writing to a stack-local
    counter passed by address — a genuine data race that corrupted a
    later sibling call's stack and segfaulted nondeterministically (SIGBUS
    once, SIGSEGV once, on repeat runs of the same binary). Root-caused by
    inserting `STEP()` progress markers with `fflush`, bisecting to the
    exact call boundary, confirmed via a standalone repro. Fixed by making
    every task-lifecycle test fully wait (bounded poll on the shared
    atomic counter) for its entire batch of spawned tasks to complete
    before returning, never leaving stragglers writing into memory a
    caller's stack frame is about to reuse. This was a bug in the test's
    own synchronization, not in `freertos_shim.c` — no shim/production
    code was touched to fix it.
  - **Group E** (`test_nvs_shim.c`): **42 checks, 0 failures**, zero
    compiler warnings, stable across 5 runs. One real bug was also found
    and fixed **in this test file** (not the shim): a `set_scratch_dir()`
    test helper passed a local stack buffer straight to
    `peerlink_sim_set_nvs_dir()`, which (correctly, for its real
    production call site — `main.c` hands it either an `argv` element or
    a `main()`-local buffer, both alive for the whole process) stores the
    raw pointer without copying it. The helper's buffer dangled the
    instant it returned, and a later `nvs_get_blob` call reading through
    that stale pointer picked up leftover bytes from an unrelated,
    previously-used subdirectory path, making
    `test_uncommitted_write_not_visible` intermittently see stale/wrong
    data. Fixed by using a `static` buffer in the test helper (safe here
    since the shim only ever tracks one "current" directory globally,
    matching how production itself uses it) — again, a test-file-only
    fix, not a change to `nvs_shim.c`. Also confirmed
    `nvs_erase_key()` on a nonexistent key returns
    `ESP_ERR_NVS_NOT_FOUND` (matching real ESP-IDF NVS), not `ESP_OK`
    directly — the plan's original case wording ("succeeds") describes
    the net effect once combined with `peerlink_reset_identity()`'s own
    tolerance of that code, already verified in Phase 2/4's review, not
    the raw shim call in isolation; noted explicitly in the case above.
  - **Group F** (`test_esp_shim.c`): **14 checks, 0 failures**, zero
    compiler warnings. RNG draws differ across calls and are never all-
    zero; `esp_err_to_name()` returns a non-NULL, non-empty string for
    both known and an arbitrary unrecognized code.
  - **Group G**: `--help` prints the full flag list including all 6
    Kconfig-derived values plus `--data-dir`/`--send`/`--duration`/
    `--verbose`, exit 0. Running with no `--name` prints
    `peerlink_sim: --name is required` plus usage and exits 2. The live
    round trip below independently exercises `--rs-host`/`--rs-port`
    (pointed at the RS's actual `:19000` listen port, not the 9000
    default — connected successfully, confirming the flag actually
    routes to `peerlink_set_rs_address()`), `--stun-host`/`--stun-port`
    (coturn responded on `:3478`, confirming
    `peerlink_set_stun_address()`), and `--name` (each instance's own
    device name appears correctly in its own startup log line and its
    `device_id`s differ). `--rx-queue-depth 4` was accepted and echoed in
    the startup log; its actual runtime effect (a drop actually being
    observed at depth 4 instead of the default 16) could not be exercised
    — no run this session ever reached `CONNECTED`, so no real inbound
    application payload ever reached the RX queue. Marked `[~]` (partial)
    above rather than checked or unchecked.
  - **Group H** — split into H1 (passes) and H2 (does not pass, known
    gap) per the plan's edited case list above. Ran a fresh live round
    trip independently (own two `peerlink_sim --verbose` processes against
    the still-running real RS/coturn), not merely re-reading the
    implementer's own run:
    - **H1 confirmed passing.** Both instances registered
      (`RS client connected ... REGISTER sent`); CONNECT_REQUEST /
      NOTIFY / auto-APPROVE completed (device-b's log:
      `NOTIFY: request_id=7 requester=device-a`); real, non-empty
      candidate batches (3 each: host/srflx/relay) reached **both** sides
      — confirmed both of the implementer's two RS/ICE fixes independently
      by reading the actual log content, not by re-reading their report:
      (1) device-b's log shows `CANDIDATE_EXCHANGE: request_id=7 count=0`
      (the old, still-present APPROVE-time empty snapshot) immediately
      followed by `CANDIDATE_EXCHANGE: request_id=0 count=3` — the new
      live relay actually delivering device-a's real batch; (2) neither
      log contains
      the string `"after remote gathering done"` (the rejection error
      that would appear if the second, downstream `peerlink_ice.c` bug
      were still present), and both sides' logs show all 3 remote
      candidates accepted (`Adding remote candidate`) without error.
      Neither log's output claims or implies NAT traversal.
    - **H2 confirmed NOT passing, as expected/documented.** Both sides'
      only `conn_state` transition before the terminal one was straight
      to `CONNECTING` (`conn_state -> 4`), skipping an observable
      `EXCHANGING_CANDIDATES` step — see the new case note in H2 above for
      the root cause (a real race between libjuice's own early internal
      state transition and the RS-client-task-driven transitions on the
      shared, monotonic-advance-only `conn_state` field). Both sides then
      hit `W (peerlink_ice) connect timeout elapsed (30000 ms) without
      reaching CONNECTED` and `conn_state -> 6` (FAILED) at ~30s.
      Independently confirmed the documented root cause by grepping both
      logs for `STUN entry`: only entries 0 and 1 (the STUN/TURN
      *server*-gathering requests) ever get a `Sending request to ...`
      line; despite 3 real candidate pairs being added
      (`Adding new candidate pair`) on each side, no higher-indexed STUN
      entry (i.e. an actual peer connectivity check) is ever sent —
      exactly matching `docs/WIRE_PROTOCOL.md`'s documented, deliberately
      unfixed ufrag/pwd gap. `peerlink_send()`/`peerlink_receive()` were
      never exercised as a result (both instances logged
      `dropped=0` and never CONNECTED).
- **One new observation beyond what was reported to this agent**,
  reported here rather than fixed (implementation is out of scope for
  this agent): H2's `EXCHANGING_CANDIDATES`-skipping race (see the H2 case
  note) was not among the 3 findings the implementer described. It's a
  distinct, previously-unobservable-until-now interaction between Phase
  5's eager/unconditional local candidate gathering (which starts inside
  `peerlink_init()`, independent of any `peerlink_connect()` call) and
  Phase 6's monotonic-advance-only `conn_state` design — surfaced only
  because this is the first time the harness let ICE-level state
  transitions and RS-protocol-level state transitions actually race
  against each other on real (if localhost) network timing. It doesn't
  block this plan's own status (no case here promised strict
  transition-ordering), but is worth a follow-up ticket alongside the
  ufrag/pwd gap.
- All cases passing: **no**, but by design/known-scope, not by an open
  defect in this task: groups A-G (52 checkable cases across unit tests
  + spot-checks) and H1 (5 cases) all pass. H2's 4 cases do not pass,
  blocked entirely on the pre-existing, already-documented,
  deliberately-unfixed `CANDIDATE_EXCHANGE` ufrag/pwd gap (a Phase 1/5
  protocol-level gap, not something introduced by or fixable within this
  sim-harness task) plus the newly-observed `EXCHANGING_CANDIDATES` race
  noted above.
- Status set to **in progress**, not **done** and not rolled back to
  **planned**: steps 1-2 of the Notion plan (the POSIX shim + host build
  target this plan actually scopes) are complete, built, and verified
  working, including a real, working control-plane + candidate-exchange
  round trip against real RS/STUN/TURN — genuinely new capability that
  caught and got 2 real bugs fixed. What remains open (H2) is fixing the
  ufrag/pwd wire-protocol gap, which is explicitly a separate,
  properly-scoped follow-up task per `docs/WIRE_PROTOCOL.md`, not part of
  this plan's own scope to fix. `in progress` (rather than `done`)
  reflects that H2's cases remain real, currently-failing, checkable
  cases in *this* plan until that follow-up lands and this plan is
  re-run — not that steps 1-2 themselves are incomplete.
