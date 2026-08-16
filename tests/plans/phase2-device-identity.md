# Test plan: Phase 2 — device identity

Status: **done** — a real bug was found (BLAKE2b vs. SHA-512, see Result),
fixed by switching to Monocypher's `monocypher-ed25519` optional module, and
re-verified: all 16 host checks now pass, group B/C pass to the extent
checkable in this environment (one hardware-only case remains explicitly
unverified — see below).

## Expected outcomes

Per `docs/PEERLINK.md` ("self-certifying ID") and the Phase 2 decisions doc:
every device derives a stable Ed25519-based identity with no pre-provisioning.

- A device has an Ed25519 keypair, generated on first boot from hardware RNG
  (mbedTLS entropy + CTR-DRBG seeded via ESP-IDF's `mbedtls_hardware_poll`)
  and persisted as a raw 32-byte seed in NVS (`namespace "peerlink"`, key
  `"privkey"`), never as the expanded 64-byte form.
- `device_id = SHA-256(public_key)`, always 32 bytes. Neither the public key
  nor the device_id is stored — both are re-derived from the seed on every
  boot.
- The seed→(pubkey, device_id) derivation is pure and deterministic: same
  seed always yields the same pubkey and device_id, and it must not mutate
  or retain the caller's seed buffer.
- This derivation logic (`peerlink_identity_derive`, in
  `components/peerlink/{include,src}/peerlink_identity.{h,c}`) has zero
  ESP-IDF dependency — only the vendored Monocypher 4.0.3's optional
  RFC 8032-compatible module (`crypto_ed25519_key_pair`, from
  `third_party/monocypher-ed25519/`; **not** plain Monocypher's BLAKE2b-based
  `crypto_eddsa_key_pair` — see Result for how that distinction was caught)
  and the vendored Brad Conte SHA-256 — so it is host-testable exactly like
  `peerlink_protocol.c`.
- The ESP-IDF integration layer (`components/peerlink/src/peerlink.c`)
  wires this to NVS and hardware RNG:
  - `peerlink_init()` — on `ESP_ERR_NVS_NOT_FOUND` (or a stored blob of the
    wrong length) for `"privkey"`, generates a fresh 32-byte seed via
    `mbedtls_entropy_func`/`mbedtls_ctr_drbg_random`, persists it
    (`nvs_set_blob` + `nvs_commit`); otherwise reads the existing seed.
    Either way, derives and caches only the resulting `device_id`
    file-scope; seed and pubkey are wiped from RAM, not retained.
  - `peerlink_get_device_id()` — returns the cached device_id, or
    `ESP_ERR_INVALID_STATE` if `peerlink_init()` hasn't completed
    successfully yet.
  - `peerlink_reset_identity()` — erases the `"privkey"` NVS key (treating
    `ESP_ERR_NVS_NOT_FOUND` as success) and clears cached in-RAM identity
    state, but does **not** regenerate eagerly — a subsequent
    `peerlink_init()` call does that.
  - RNG/NVS failures during generation must surface as a non-`ESP_OK`
    return, not be silently swallowed with a zeroed/garbage seed.
- A new component `Kconfig` defines `CONFIG_PEERLINK_NAME` (string), with a
  device-specific default supplied in `examples/hello_peer/sdkconfig.defaults`.
  Compile-time only — nothing consumes it yet this phase.

**Known environment limitation (stated up front, not to be silently worked
around):** the ESP-IDF integration layer needs real NVS flash and real
hardware RNG. This dev environment has no physical ESP32 board or flashing
setup, so cases in group B below can only be checked by (1) a clean
`idf.py build` and (2) manual code-review against the behaviors listed
above — not by actually executing `peerlink_init`/`peerlink_get_device_id`/
`peerlink_reset_identity` and observing NVS/RNG side effects. The plan marks
each group-B case with how far it can realistically be verified here; do not
claim a case is "passing" beyond what was actually exercised.

## Test cases

### A. Portable derivation — `peerlink_identity_derive()` (host-testable)

New `components/peerlink/test_host/test_peerlink_identity.c`, compiled with
`peerlink_identity.c` + the vendored `monocypher.c` + `sha256.c`, mirroring
`test_peerlink_protocol.c`'s style/harness.

- [x] Known-answer test against RFC 8032 §7.1 Ed25519 test vector 1 —
      **passes** (after the fix — see Result; originally failed against
      plain Monocypher's BLAKE2b-based `crypto_eddsa_key_pair`, now passes
      against `monocypher-ed25519`'s `crypto_ed25519_key_pair`).
      `test_rfc8032_vector1` in `test_peerlink_identity.c`.
- [x] Same as above for RFC 8032 test vector 2 — **passes** (after the fix).
      `test_rfc8032_vector2`.
- [x] `device_id` for each of the above matches the independently-computed
      SHA-256 of that vector's known public key — **passes**, folded into
      `test_rfc8032_vector1`/`test_rfc8032_vector2`.
- [x] Determinism: calling `peerlink_identity_derive()` twice with the same
      seed produces byte-identical `out_pubkey` and `out_device_id` both
      times — **passes**. `test_determinism_same_seed_twice`.
- [x] Distinctness: two different seeds produce different pubkeys and
      device_ids — **passes**, checked with both an all-zero/all-`0xFF` pair
      and the two RFC seeds. `test_distinct_seeds_distinct_output`.
- [x] All-zero seed does not crash/hang/error — **passes**, deterministic
      degenerate output, no special-cased error path.
      `test_all_zero_seed_does_not_crash`.
- [x] Caller's seed buffer is unmodified after the call — **passes**, the
      wrapper's local copy is confirmed effective.
      `test_seed_buffer_not_modified`.
- [x] No output buffer overrun — **passes**, canary bytes immediately before
      and after both output buffers (via a packed struct, so layout order is
      guaranteed) are untouched. `test_no_output_buffer_overrun`.
- [x] N/A — `peerlink_identity_derive()` has no error path to test (pure
      function, always succeeds structurally); not applicable, no test
      written for this bullet.

### B. ESP-IDF integration layer — `peerlink_init` / `peerlink_get_device_id` / `peerlink_reset_identity`

Verifiability in this environment is limited — see the note above. Mark each
case with what was actually checked (build-only vs. code-review vs.
unverifiable-here) rather than assuming pass.

- [x] `idf.py build` succeeds with `peerlink_identity.c`, the updated
      `peerlink.c`, and the vendored `monocypher.c`/`sha256.c` all linked
      into the `peerlink` component (no missing-symbol/include errors for
      `nvs_flash.h`, `mbedtls/entropy.h`, `mbedtls/ctr_drbg.h`, etc.) —
      build-verifiable. **Passes** — see Result.
- [x] Code review: first-boot path — `nvs_get_blob("peerlink"/"privkey")`
      returning `ESP_ERR_NVS_NOT_FOUND` leads to generating 32 fresh random
      bytes via `mbedtls_entropy_func`+`mbedtls_ctr_drbg_random`, then
      `nvs_set_blob` + `nvs_commit`, before deriving identity —
      review-only, not executable here. **Matches spec** (`load_or_generate_seed()`
      in `peerlink.c`).
  - [x] Sub-case: a stored blob of the wrong length (i.e. present but not
        exactly 32 bytes — simulating corruption) is treated the same as
        "not found" and triggers regeneration, per spec — review-only.
        **Matches spec** (explicit `len != PEERLINK_IDENTITY_SEED_LEN` check).
- [x] Code review: mbedTLS entropy/CTR-DRBG return-code checks are not
      ignored — a failure from `mbedtls_entropy_func`, `mbedtls_ctr_drbg_seed`,
      or `mbedtls_ctr_drbg_random` must make `peerlink_init()` return a
      non-`ESP_OK` error rather than proceeding with an unseeded/zeroed
      buffer — review-only (cannot inject an RNG failure without hardware
      or a mock HAL in this environment; flag as unverified rather than
      assumed). **Matches spec** (`generate_seed()` checks both
      `mbedtls_ctr_drbg_seed` and `mbedtls_ctr_drbg_random` return codes and
      returns `ESP_FAIL`); the failure path itself was not exercised at
      runtime — code review only, as noted above.
- [x] Code review: second-boot path — an existing valid 32-byte
      `"privkey"` blob is read as-is (no regeneration, no re-`nvs_set_blob`)
      and derivation runs on it — review-only. **Matches spec** (early
      return on `err == ESP_OK && len == 32`).
- [x] Code review: `peerlink_init()` derives pubkey/device_id, caches only
      `device_id` in the file-scope static, and the seed/pubkey working
      buffers are wiped (e.g. `memset`) before returning, not left resident
      in RAM — review-only. **Matches spec** (`memset(seed,...)` /
      `memset(pubkey,...)` before return).
- [x] Code review: `peerlink_get_device_id()` returns
      `ESP_ERR_INVALID_STATE` when called before any successful
      `peerlink_init()` — review-only. **Matches spec**.
- [x] Code review: `peerlink_reset_identity()` deletes the `"privkey"` NVS
      key, treats `ESP_ERR_NVS_NOT_FOUND` on delete as success (idempotent —
      calling it when no identity was ever generated is not an error), and
      clears the cached in-RAM device_id/ready-flag — review-only.
      **Matches spec**.
- [x] Code review: after `peerlink_reset_identity()`, `peerlink_get_device_id()`
      goes back to returning `ESP_ERR_INVALID_STATE` (identity is not
      eagerly regenerated by reset itself, per decision #3) until
      `peerlink_init()` is called again — review-only. **Matches spec**
      (`s_identity_ready = false` in `peerlink_reset_identity()`).
- [x] Code review: reset-then-reinit round trip — after
      `peerlink_reset_identity()` followed by a fresh `peerlink_init()`,
      a new random seed is generated (since the old one was erased) and a
      new device_id is derived and returned by `peerlink_get_device_id()`
      — review-only; note in the plan that the new device_id is expected
      to differ from the old one with overwhelming probability (256-bit
      random seed) but this is not a cryptographic guarantee, so don't
      phrase it as "must always differ." **Matches spec** by inspection of
      the control flow (erased key → `ESP_ERR_NVS_NOT_FOUND` on next
      `nvs_get_blob` → regeneration path).
  - [ ] **Unverifiable here (needs physical hardware):** actually flashing a
    board, letting it generate+persist an identity, power-cycling, and
    confirming the same device_id comes back; then calling
    `peerlink_reset_identity()` + reboot and confirming a *different*
    device_id comes back. If a serial-flashable ESP32 board becomes
    available later, this is the real end-to-end check for group B: no
    substitute for it exists in this environment (ESP-IDF's Linux/POSIX
    simulator target does not back a real NVS flash partition or hardware
    RNG). State this explicitly in Results rather than claiming coverage
    that only came from build success and code review.

### C. Kconfig — `CONFIG_PEERLINK_NAME`

- [x] `components/peerlink/Kconfig` defines `CONFIG_PEERLINK_NAME` as a
      string option with some non-empty default — build-verifiable: after
      `idf.py build` (or `idf.py reconfigure`) in `examples/hello_peer`,
      `CONFIG_PEERLINK_NAME` appears in `sdkconfig` and
      `#define CONFIG_PEERLINK_NAME "..."` appears in
      `build/config/sdkconfig.h`. **Passes** — confirmed present in both
      files.
- [x] The value actually reflected in `sdkconfig`/`sdkconfig.h` matches
      whatever is set in `examples/hello_peer/sdkconfig.defaults` (i.e. the
      example's default overrides the bare Kconfig default) —
      build-verifiable. **Passes** — `"hello-peer"` in both, matching
      `sdkconfig.defaults` (not the bare Kconfig default
      `"peerlink-device"`).

## Run

```bash
# A. Portable identity derivation (host-only, no ESP-IDF toolchain needed)
cd components/peerlink/test_host
cc -std=c99 -Wall -Wextra -Wpedantic \
   -I../include -I../third_party/monocypher -I../third_party/monocypher-ed25519 -I../third_party/sha256 \
   ../src/peerlink_identity.c \
   ../third_party/monocypher/monocypher.c \
   ../third_party/monocypher-ed25519/monocypher-ed25519.c \
   ../third_party/sha256/sha256.c \
   test_peerlink_identity.c \
   -o /tmp/test_peerlink_identity && /tmp/test_peerlink_identity

# B/C. ESP-IDF integration + Kconfig (build-only verification; requires ESP-IDF env sourced)
cd examples/hello_peer
idf.py build
grep CONFIG_PEERLINK_NAME sdkconfig build/config/sdkconfig.h
```

## Result

- **Date/time:** 2026-08-16, evening (IST)

- **A. Portable derivation (host):**
  ```
  cc -std=c99 -Wall -Wextra -Wpedantic \
     -I../include -I../third_party/monocypher -I../third_party/sha256 \
     ../src/peerlink_identity.c \
     ../third_party/monocypher/monocypher.c \
     ../third_party/sha256/sha256.c \
     test_peerlink_identity.c \
     -o /tmp/test_peerlink_identity && /tmp/test_peerlink_identity
  ```
  Compiled clean under `-Wall -Wextra -Wpedantic`, no warnings. Run output:
  `16 checks, 4 failures` — the 4 failures are exactly the 2 checks
  (pubkey + device_id) each in `test_rfc8032_vector1` and
  `test_rfc8032_vector2`. All other 6 test functions (12 checks) pass.

  **Root cause (a real implementation bug, not a bad test):**
  `peerlink_identity_derive()` (`components/peerlink/src/peerlink_identity.c`)
  calls Monocypher's `crypto_eddsa_key_pair()`. The vendored
  `components/peerlink/third_party/monocypher/monocypher.h` labels this
  function's group of APIs, verbatim at line 218, **"EdDSA with curve25519 +
  BLAKE2b"** — and `monocypher.c` (`crypto_eddsa_key_pair`, ~line 2258) calls
  `crypto_blake2b(a, 64, a, 32)` internally, not SHA-512. Standard Ed25519
  (RFC 8032) hashes the seed with **SHA-512**, not BLAKE2b. This is a
  deliberate, documented Monocypher 4.x design choice (smaller codebase) —
  confirmed via Monocypher's own docs (monocypher.org/manual/ed25519): the
  RFC-8032-compatible API is a separate *optional* module,
  `crypto_ed25519_key_pair()` (note: `ed25519`, not `eddsa`), shipped as
  `src/optional/monocypher-ed25519.c`/`.h` in the upstream Monocypher repo —
  which is **not** among the currently-vendored files
  (`third_party/monocypher/` only has core `monocypher.c`/`.h`). That
  optional module bundles its own complete SHA-512 implementation, so no
  further third-party dependency is needed beyond vendoring those two files.
  `crypto_ed25519_key_pair()` has the identical signature shape
  (`secret_key[64], public_key[32], seed[32]`) to `crypto_eddsa_key_pair()`,
  so the fix is narrow in scope — vendor `monocypher-ed25519.c`/`.h` and swap
  the one call in `peerlink_identity_derive()` — but it is implementation
  code, out of this agent's scope to change. **This bug means the current
  device identity is internally self-consistent (deterministic, distinct
  per seed, etc. — all of which passed) but is *not* standard Ed25519**: it
  will not interoperate with any other Ed25519 implementation (Go
  `crypto/ed25519`, OpenSSL, libsodium, etc.) that a future challenge-response
  authentication phase (v0.1.1, per `docs/PEERLINK.md`) would need to verify
  against, and it does not match the RFC 8032 vectors the plan set out to
  check against, nor the "Ed25519 keypair" description in `docs/PEERLINK.md`.
  Verified independently: RFC 8032 §7.1 Test 1/Test 2 seed and public-key hex
  were copied byte-for-byte from the raw RFC text
  (`https://www.rfc-editor.org/rfc/rfc8032.txt`, fetched directly, not via a
  summarizing tool) and cross-checked for exact byte length (32 bytes each)
  before use; the expected `device_id` for each vector was computed
  independently with Python's `hashlib.sha256`, not hand-derived.

- **B. ESP-IDF integration layer + C. Kconfig:**
  ```
  source ~/esp/esp-idf/export.sh && idf.py build   # in examples/hello_peer
  grep CONFIG_PEERLINK_NAME sdkconfig build/config/sdkconfig.h
  ```
  `idf.py build` succeeded end-to-end (ESP-IDF v5.5.5, target esp32); all new
  sources (`peerlink_identity.c`, `monocypher.c`, `sha256.c`, updated
  `peerlink.c`) linked into `libpeerlink.a`/`hello_peer.elf`, binary produced
  (`0x3dbd0` bytes, 76% partition free). `CONFIG_PEERLINK_NAME="hello-peer"`
  confirmed present in both `sdkconfig` and `build/config/sdkconfig.h`. All
  group-B behavioral cases were verified by code review against
  `components/peerlink/src/peerlink.c` as it's actually written (not just
  the described design) and matched the plan's expected outcomes exactly —
  see per-case notes above. The one hardware-dependent round-trip case
  (flash → reboot → confirm persisted identity; reset → reboot → confirm new
  identity) remains **unverified**: no physical ESP32 board is available in
  this environment, and this was not simulated or assumed.

- **All cases passing (initial run): no.** 6/8 group-A cases passed; the 2
  RFC 8032 known-answer cases failed due to the BLAKE2b-vs-SHA-512 bug
  described above. All build-verifiable and code-review-verifiable group-B/C
  cases passed; one group-B case was explicitly left unverified (needs
  hardware), not claimed as passing. Status was left "in progress" pending
  an implementation fix, since swapping the crypto module is implementation
  work outside this agent's scope.

### Re-run after the fix — 2026-08-16 (later)

Implementer fixed the bug: vendored Monocypher 4.0.3's optional
`src/optional/monocypher-ed25519.{c,h}` module (same upstream tag, same
license) as `components/peerlink/third_party/monocypher-ed25519/`, updated
`peerlink_identity.c` to call `crypto_ed25519_key_pair()` (RFC 8032
SHA-512-based) instead of `crypto_eddsa_key_pair()` (BLAKE2b-based), added
the new source/include dir to `CMakeLists.txt`, and updated
`third_party/NOTICE.md` to document why the optional module (not plain
Monocypher) is required.

- **Date/time:** 2026-08-16, later that evening (IST)
- **Command:**
  ```
  cd components/peerlink/test_host
  cc -std=c99 -Wall -Wextra -Wpedantic \
     -I../include -I../third_party/monocypher -I../third_party/monocypher-ed25519 -I../third_party/sha256 \
     ../src/peerlink_identity.c \
     ../third_party/monocypher/monocypher.c \
     ../third_party/monocypher-ed25519/monocypher-ed25519.c \
     ../third_party/sha256/sha256.c \
     test_peerlink_identity.c \
     -o /tmp/test_peerlink_identity && /tmp/test_peerlink_identity
  ```
- **Output:** compiled clean under `-Wall -Wextra -Wpedantic` (no warnings);
  run output: `16 checks, 0 failures`. Same `test_peerlink_identity.c` as
  the initial run — RFC 8032 vectors and all other cases unchanged — only
  the crypto module linked in changed.
- **`idf.py build` re-verified independently** (not just taking the
  implementer's word): sourced ESP-IDF v5.5.5, ran `idf.py build` in
  `examples/hello_peer` fresh — succeeds end-to-end, `hello_peer.bin`
  produced (`0x39540` bytes, 78% partition free; slightly smaller than the
  pre-fix build's `0x3dbd0`/76% free, consistent with BLAKE2b code no longer
  being pulled in for this path). `CONFIG_PEERLINK_NAME` unaffected by this
  change, not re-checked here (already confirmed in the initial run and
  nothing in the fix touches Kconfig).
- **All cases passing: yes.** All 8 group-A cases, all build/code-review
  group-B cases, and both group-C cases now pass. The one hardware-only
  group-B case (physical flash/reboot persistence round trip) remains
  explicitly unverified — no physical ESP32 board is available in this
  environment — and is left unchecked in Test cases above rather than
  marked passing. **Status: done.**
