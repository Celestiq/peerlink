# Test plan: ICE ufrag/pwd exchange (CANDIDATE_EXCHANGE credential fields)

Status: **done**

## Expected outcomes

Closes the "KNOWN GAP, not fixed" documented in `docs/WIRE_PROTOCOL.md` and
`sim/README.md`: today `CANDIDATE_EXCHANGE` never carries either side's ICE
short-term credentials (ufrag/pwd), so libjuice's
`agent_unfreeze_candidate_pair` (`third_party/libjuice/src/agent.c`) never
fires and no candidate pair is ever actually checked — the sim harness's
live two-device round trip sits in `CONNECTING` and times out to `FAILED`
after 30s instead of reaching `CONNECTED`. This is exactly the gap
`tests/plans/sim-harness-two-device-steps1-2.md`'s group H2 left unchecked;
closing that plan's own status is not this plan's job, but its H2 cases are
expected to become passable once this feature lands (a re-run of that plan
is a separate, later step).

The feature, per the design already decided (not this plan's to
second-guess):

- **Wire protocol**: `CANDIDATE_EXCHANGE` gains two new fields inserted
  after `request_id` and before `count`: `ice_ufrag` and `ice_pwd`, each a
  1-byte-length-prefixed string, valid length range `0..64`
  (`MaxIceCredentialLen` / `PEERLINK_PROTO_MAX_ICE_CRED_LEN = 64`; `0` is
  valid, matching `ERROR`'s message-field style, not the `1..32` name
  style). An oversized length is a new decode/encode error (`ErrIceCredentialLen`
  / `PEERLINK_PROTO_ERR_ICE_CRED_LEN`). Existing candidate-array encoding is
  otherwise unchanged.
- **RS relay**: a `Session` gains `SetIceCredentials`/`IceCredentials`
  (mirrors `SetPeer`/`Peer`). `handleCandidateExchange`'s live relay and
  `resolveRequest`'s APPROVE-time snapshot relay (`relayCandidates`) both
  now include the sender's ice credentials. The RS never validates or
  interprets ufrag/pwd content — purely opaque relay, same as candidates.
  An oversized ufrag/pwd on the wire is a protocol violation mapped to the
  existing `MALFORMED_PAYLOAD` wire error code (no new wire-level
  `error_code` value).
- **Device-side ICE**: local ufrag/pwd are captured synchronously right
  after `juice_create()` succeeds (before `juice_gather_candidates()`), via
  `juice_get_local_description()` parsed for `a=ice-ufrag:`/`a=ice-pwd:`.
  They're sent out on the one real `CANDIDATE_EXCHANGE` batch
  (`try_send_candidates_once()`). On receive,
  `peerlink_ice_add_remote_candidates()` calls
  `juice_set_remote_description()` (built from the received ufrag/pwd)
  *before* the per-candidate `juice_add_remote_candidate()` loop, but only
  on the real non-empty batch (`ce->count > 0`) with both credentials
  present — the `ce->count == 0` APPROVE-time-snapshot early return is
  unchanged.
- **End-to-end**: the sim harness's live two-device round trip should now
  reach `PEERLINK_CONN_STATE_CONNECTED` on both sides (previously always
  `FAILED` after the 30s timeout), and a `peerlink_send()`/
  `peerlink_receive()` payload round trip should work in both directions.

## Test cases

All cases below passed on the run recorded in Result.

### A. Go protocol — `CandidateExchange` ufrag/pwd (`rendezvous/internal/protocol/protocol_test.go`)

Mirrors that file's existing `CANDIDATE_EXCHANGE`/`ERROR` test style
(table-driven round trip, one test per error path).

- [x] `CandidateExchange{IceUfrag, IcePwd}` round-trips through
      `Encode()`/`DecodeCandidateExchange()` unchanged, across a table
      combining candidate-count cases (`nil`, one, three — as in the
      existing `TestCandidateExchange_RoundTrip`) with credential-value
      cases (both empty, short ASCII values, values at exactly
      `MaxIceCredentialLen`)
- [x] Empty `IceUfrag`/`IcePwd` (`""`, `""`) is valid on encode and decode
      — unlike `MaxNameLen`'s `1..32` style, `0` is an accepted length here
      (mirrors `TestError_RoundTrip_EmptyMessage`'s "empty allowed" case)
- [x] `IceUfrag`/`IcePwd` at exactly `MaxIceCredentialLen` (64 bytes) round
      trips exactly, byte for byte
- [x] `IceUfrag` one byte over `MaxIceCredentialLen` (65 bytes) →
      `Encode()` returns `ErrIceCredentialLen`
- [x] `IcePwd` one byte over `MaxIceCredentialLen` (65 bytes) →
      `Encode()` returns `ErrIceCredentialLen`
- [x] Hand-built payload with the `ice_ufrag` length-prefix byte set to a
      value `> 64` → `DecodeCandidateExchange` returns `ErrIceCredentialLen`
      (mirrors `TestDecodeRegister_NameLenExceedsMax`'s hand-built-payload
      style)
- [x] Same as above for the `ice_pwd` length-prefix byte
- [x] Hand-built payload declaring an `ice_ufrag` length that exceeds the
      bytes actually present → `ErrTruncated` (mirrors
      `TestDecodeCandidateExchange_CountExceedsPayload`'s style, applied to
      the new field instead of `count`)
- [x] Same as above for `ice_pwd` (with a valid, fully-present `ice_ufrag`
      ahead of it, to isolate the truncation to the `ice_pwd` field
      specifically)
- [x] Field ordering is `request_id` → `ice_ufrag` → `ice_pwd` → `count` →
      candidates on the wire — confirmed by a hand-built payload where
      swapping the intended field boundaries would produce a different
      (wrong) decode result if the decoder read fields in any other order
- [x] `TestDecodeCandidateExchange_TrailingBytes`-equivalent still holds
      for the new, longer payload shape (encode a message with non-empty
      `IceUfrag`/`IcePwd` and candidates, append one extra byte, confirm
      `ErrTrailingBytes`)

### B. C protocol — mirrors group A (`components/peerlink/test_host/test_peerlink_protocol.c`)

Same cases as group A, translated to this file's existing style (`CHECK()`
macro, `peerlink_msg_candidate_exchange_t` fixed buffers +
`_len` fields, `peerlink_proto_encode_candidate_exchange()`'s expanded
signature).

- [x] `peerlink_msg_candidate_exchange_t.ice_ufrag`/`ice_ufrag_len` and
      `.ice_pwd`/`.ice_pwd_len` round-trip through
      `peerlink_proto_encode_candidate_exchange()`/
      `peerlink_proto_decode_candidate_exchange()` unchanged, across the
      same count × credential-value combinations as group A
- [x] Empty `ice_ufrag_len`/`ice_pwd_len` (`0`) is valid on encode and
      decode
- [x] `ice_ufrag_len`/`ice_pwd_len` at exactly `PEERLINK_PROTO_MAX_ICE_CRED_LEN`
      (64) round-trips exactly
- [x] `ice_ufrag_len` = `PEERLINK_PROTO_MAX_ICE_CRED_LEN + 1` passed to the
      encoder → returns `PEERLINK_PROTO_ERR_ICE_CRED_LEN`
- [x] Same as above for `ice_pwd_len`
- [x] Hand-built payload with the `ice_ufrag` length-prefix byte `> 64` →
      `peerlink_proto_decode_candidate_exchange` returns
      `PEERLINK_PROTO_ERR_ICE_CRED_LEN`
- [x] Same as above for the `ice_pwd` length-prefix byte
- [x] Hand-built payload declaring an `ice_ufrag` length exceeding bytes
      present → `PEERLINK_PROTO_ERR_TRUNCATED`
- [x] Same as above for `ice_pwd` (with a valid `ice_ufrag` ahead of it)
- [x] `test_decode_candidate_exchange_trailing_bytes`-equivalent still
      holds for the new payload shape → `PEERLINK_PROTO_ERR_TRAILING_BYTES`

### C. RS relay — `Session` ice credentials + both relay paths

Go, real-TCP style (`rendezvous/internal/rs/server_test.go`'s harness:
`startServer`/`register`/`writeFrame`/`readFrame`/`expectError`), plus a
`sessionstore_test.go`-style unit test for the `Session` accessor itself.

- [x] `Session.SetIceCredentials(ufrag, pwd)` + `Session.IceCredentials()`
      round-trip (mirrors `TestSession_AddCandidatesAccumulates`'s
      structure, but for a mirror-of-`SetPeer`/`Peer` accessor rather than
      an accumulating one)
- [x] A second `SetIceCredentials` call **replaces** the previously stored
      credentials rather than accumulating them (unlike
      `AddCandidates`/`Candidates` — this pairing mirrors `SetPeer`/`Peer`'s
      replace semantics, not the candidate list's append semantics)
- [x] Before any `SetIceCredentials` call, `IceCredentials()` returns
      `("", "")`
- [x] Real-TCP: A sends a `CANDIDATE_EXCHANGE` carrying non-empty
      `ice_ufrag`/`ice_pwd` (plus a candidate) *before* B approves —
      mirrors `TestE2E_HappyPath`'s early-candidates setup. B's
      auto-approve triggers `resolveRequest`'s APPROVE-time snapshot relay
      (`relayCandidates`); the resulting `CANDIDATE_EXCHANGE` A→B carries
      A's stored `ice_ufrag`/`ice_pwd`, not empty strings
- [x] Real-TCP: after APPROVE, A sends a further `CANDIDATE_EXCHANGE` with
      a *different* `ice_ufrag`/`ice_pwd` value than the pre-approval one
      — the live relay path (`handleCandidateExchange`) delivers this
      later batch to B carrying the new credential values, confirming the
      live-relay path (not just the APPROVE-time snapshot) threads
      `ice_ufrag`/`ice_pwd` through, mirroring the existing
      "second batch, plus B's own candidates" section of
      `TestE2E_HappyPath`
- [x] Arbitrary opaque byte content in `ice_ufrag`/`ice_pwd` (not
      necessarily SDP-legal-looking, up to 64 bytes) passes through the RS
      relay unmodified and uninterpreted — mirrors
      `TestE2E_CandidateExchangeUnmatchedRequestIDAccepted`'s "RS doesn't
      interpret content" style
- [x] A wire-level `CANDIDATE_EXCHANGE` with the `ice_ufrag` length-prefix
      byte `> 64` (hand-built payload, same technique as
      `TestProtocolViolation_RegisterNameTooLong`) → RS sends `ERROR` with
      `ErrCodeMalformedPayload` and closes the connection (confirms the
      encode/decode error maps to the existing wire-level
      `MALFORMED_PAYLOAD` code, per the design — no new wire `error_code`
      value)

### D. Device-side ICE / RS-client changes — code review only

Not host-unit-testable in isolation (libjuice/FreeRTOS/ESP-IDF-dependent,
same as `tests/plans/phase5-ice-orchestration.md`'s groups B/C) — verified
by reading the actual diff against the design, not by a standalone host
test. The sim harness (group E below) is what actually *exercises* this
code path at runtime.

- [x] Code review: `peerlink_ice_session_t` gains
      `local_ice_ufrag`/`local_ice_ufrag_len`/`local_ice_pwd`/
      `local_ice_pwd_len`
- [x] Code review: these are populated synchronously right after
      `juice_create()` succeeds and *before* `juice_gather_candidates()` is
      called, via `juice_get_local_description()` parsed for
      `a=ice-ufrag:`/`a=ice-pwd:` lines — public libjuice API only, no
      reach into `agent.h` internals
- [x] Code review: `try_send_candidates_once()` passes the local
      ufrag/pwd through to `peerlink_rsclient_send_candidate_exchange()`,
      whose signature gains matching `ice_ufrag`/`ice_ufrag_len`/
      `ice_pwd`/`ice_pwd_len` parameters
- [x] Code review: `peerlink_ice_add_remote_candidates()` — on the real,
      non-empty batch (`ce->count > 0`, the same existing gate used for
      `juice_set_remote_gathering_done()` today) with both
      `ce->ice_ufrag_len > 0` and `ce->ice_pwd_len > 0`, builds
      `"a=ice-ufrag:%s\r\na=ice-pwd:%s\r\n"` and calls
      `juice_set_remote_description()` **before** the existing
      per-candidate `juice_add_remote_candidate()` loop runs
- [x] Code review: the `ce->count == 0` early-return path (RS's empty
      APPROVE-time snapshot) is unchanged — `juice_set_remote_description()`
      is not called on this path
- [x] Code review: on a non-empty batch where either credential is absent
      (a not-yet-upgraded peer, or a malformed relay), the existing
      per-candidate `juice_add_remote_candidate()` loop still runs;
      `juice_set_remote_description()` is simply skipped rather than
      crashing or aborting the whole batch
- [x] Code review / arithmetic: `PEERLINK_RS_CANDIDATE_EXCHANGE_FRAME_MAX`
      grows by `2 * (1 + PEERLINK_PROTO_MAX_ICE_CRED_LEN)` bytes over its
      Phase 5 value — recomputed by hand against the real vendored/header
      constants (not assumed), mirroring Phase 5 group C's sizing
      arithmetic that previously caught a real `SEND_BUF_LEN` bug; confirm
      `SEND_BUF_LEN`/`RX_BUF_LEN` (already tied to this macro) still fit a
      worst-case frame with no overflow

### E. Live two-device sim harness round trip (real RS, real ICE, real coturn)

Group-H style (`tests/plans/sim-harness-two-device-steps1-2.md`'s H1/H2),
run against the actual production sources via `sim/build/peerlink_sim`.
**Requires a real local Rendezvous Server (`go run ./cmd/rendezvous`) and
real local coturn (`infra/coturn/run-local.sh`) actually running in the
execution environment** — if either is unavailable when this plan is next
run, say so explicitly in Result rather than skipping silently or assuming
a pass.

- [x] Both instances' `CANDIDATE_EXCHANGE` wire payload (observable via
      `--verbose` logging or an added debug log line) carries non-empty
      `ice_ufrag`/`ice_pwd` alongside the real candidate batch that H1
      already confirms arrives on both sides
- [x] Both sides' logs show evidence `juice_set_remote_description()` was
      called with the peer's ufrag/pwd before/alongside the per-candidate
      `Adding remote candidate` lines (libjuice `--verbose` tracing)
- [x] Both `--verbose` logs show a higher-indexed `STUN entry N: Sending
      request` line for at least one of the added candidate pairs — i.e. an
      actual peer connectivity check fires, not just the STUN/TURN
      server-gathering entries 0/1. This is the direct, positive
      disproof of the root cause documented in `docs/WIRE_PROTOCOL.md` and
      `sim/README.md` (`agent_unfreeze_candidate_pair` never firing)
- [x] `conn_state` reaches `PEERLINK_CONN_STATE_CONNECTED` on **both**
      sides via the registered state callback, not `FAILED` after the 30s
      timeout — this is `sim-harness-two-device-steps1-2.md`'s previously
      unpassable H2 case
- [x] With both sides `CONNECTED`, a `peerlink_send()` call on one
      instance results in the payload bytes arriving via
      `peerlink_receive()` on the other instance, byte-for-byte, within a
      bounded wait
- [x] The reverse direction (the other instance sending) also delivers a
      payload correctly
- [x] Neither instance's log/output at any point claims or implies NAT
      traversal was exercised — same scope limitation as the sim-harness
      plan (both processes share one machine/one IP); this plan only
      proves the ufrag/pwd exchange unblocks ICE connectivity checks and
      the data path, not real NAT traversal

## Run

```bash
# A. Go protocol tests
cd rendezvous && go test ./internal/protocol/... -v

# C. RS relay tests (real TCP, real Session)
cd rendezvous && go test ./internal/rs/... -v

# B. C protocol host tests
cd components/peerlink/test_host
cc -std=c99 -Wall -Wextra -I../include \
   ../src/peerlink_protocol.c test_peerlink_protocol.c \
   -o /tmp/test_peerlink_protocol && /tmp/test_peerlink_protocol

# D. Device-side ICE/RS-client — code review only (no standalone build here;
# exercised at runtime via the sim harness build below)

# E. Live two-device round trip (needs a real local RS + real local coturn)
cmake -S sim -B sim/build && cmake --build sim/build

go run ./cmd/rendezvous -addr :19000 &
infra/coturn/run-local.sh &
sim/build/peerlink_sim --name device-b --data-dir /tmp/plsim-b --rs-host 127.0.0.1 --rs-port 19000 \
  --stun-host 127.0.0.1 --stun-port 3478 --duration 40 --verbose &
sim/build/peerlink_sim --name device-a --data-dir /tmp/plsim-a --rs-host 127.0.0.1 --rs-port 19000 \
  --stun-host 127.0.0.1 --stun-port 3478 --connect device-b \
  --send "hello from tester" --duration 40 --verbose
```

## Result

- Date/time: 2026-08-16 20:12 IST
- Command output summary:
  - **A.** `cd rendezvous && go test ./internal/protocol/... -v` — 36/36 tests pass, `ok peerlink/rendezvous/internal/protocol 0.005s`. Added `TestCandidateExchange_IceCredentialsEmptyValid`, `TestCandidateExchange_IceUfragTooLong`, `TestCandidateExchange_IcePwdTooLong`, `TestDecodeCandidateExchange_IceUfragLenExceedsMax`, `TestDecodeCandidateExchange_IcePwdLenExceedsMax`, `TestDecodeCandidateExchange_IceUfragTruncated`, `TestDecodeCandidateExchange_IcePwdTruncated`, `TestDecodeCandidateExchange_FieldOrdering`; extended `TestCandidateExchange_RoundTrip` (count × credential-value table) and `TestDecodeCandidateExchange_TrailingBytes`/`CountExceedsPayload` for the new field layout. All pre-existing tests still pass unmodified in behavior.
  - **C.** `cd rendezvous && go test ./internal/rs/... -v` — 36/36 tests pass, `ok peerlink/rendezvous/internal/rs 1.585s`. Added `TestSession_IceCredentials_RoundTrip`, `TestSession_IceCredentials_SecondCallReplaces`, `TestSession_IceCredentials_EmptyBeforeAnyCall` (sessionstore_test.go); `TestE2E_IceCredentialsRelayed` (APPROVE-time snapshot + live relay, both directions of the credential value), `TestE2E_IceCredentialsOpaqueContent` (arbitrary non-UTF8 byte content relayed unmodified), `TestProtocolViolation_CandidateExchangeIceUfragTooLong` (hand-built oversized length-prefix byte → `ErrCodeMalformedPayload`, connection closed) (server_test.go).
  - **B.** `cc -std=c99 -Wall -Wextra -I../include ../src/peerlink_protocol.c test_peerlink_protocol.c -o /tmp/test_peerlink_protocol && /tmp/test_peerlink_protocol` — compiles clean (no warnings), `241 checks, 0 failures`. Fixed the two pre-existing call sites broken by the encoder's new signature (`test_candidate_exchange_round_trip`, `test_decode_candidate_exchange_trailing_bytes`); added `test_candidate_exchange_ice_ufrag_too_long`, `test_candidate_exchange_ice_pwd_too_long`, `test_decode_candidate_exchange_ice_ufrag_len_exceeds_max`, `test_decode_candidate_exchange_ice_pwd_len_exceeds_max`, `test_decode_candidate_exchange_ice_ufrag_truncated`, `test_decode_candidate_exchange_ice_pwd_truncated`, `test_decode_candidate_exchange_field_ordering`; extended the round-trip test with a count × credential-value table (empty / short ascii / exactly 64 bytes).
  - **D.** Code review (no standalone host build possible; ESP-IDF/libjuice-dependent) against `components/peerlink/src/peerlink_ice.c`, `peerlink_ice.h`, `peerlink_rs_client.c` on the actual diff — every point below confirmed by reading the real code, not assumed:
    - `peerlink_ice_session_t` (peerlink_ice.h) gains `local_ice_ufrag[64]`/`local_ice_ufrag_len`/`local_ice_pwd[64]`/`local_ice_pwd_len`, documented as write-once-before-registration/read-only-after (no mutex needed) — confirmed.
    - `extract_local_ice_credentials()` is called from `peerlink_ice_get_or_create()` immediately after `juice_create()` succeeds and *before* `juice_gather_candidates()` — confirmed by reading the call order (line ~439 vs ~441). Uses only public `juice_get_local_description()`, parses via `strstr`/`strpbrk`, caps at `PEERLINK_PROTO_MAX_ICE_CRED_LEN` — confirmed, no `agent.h` internals touched.
    - `try_send_candidates_once()` snapshots `local_ice_ufrag(_len)`/`local_ice_pwd(_len)` under the session mutex and passes them into `peerlink_rsclient_send_candidate_exchange(ufrag, ufrag_len, pwd, pwd_len, candidates, lens, count)` — confirmed, and this call's argument order matches the function's declared signature exactly (checked header vs. call site side by side).
    - `peerlink_ice_add_remote_candidates()`: the `ce->count == 0` early return is the very first check (before touching ufrag/pwd or the agent) — confirmed unchanged in position/semantics. On a non-empty batch with `ice_ufrag_len > 0 && ice_pwd_len > 0`, builds `"a=ice-ufrag:%.*s\r\na=ice-pwd:%.*s\r\n"` and calls `juice_set_remote_description()` **before** the per-candidate `juice_add_remote_candidate()` loop — confirmed by line order. If credentials are absent on a non-empty batch, only a warning is logged and the candidate loop still runs (not skipped) — confirmed.
    - Frame-size arithmetic (`peerlink_rs_client.c`): `PEERLINK_RS_CANDIDATE_EXCHANGE_FRAME_MAX = 2 + 2*(1+64) + 1 + 8*(2+(256-1)) + (2+1)` recomputed by hand = `2 + 130 + 1 + 2056 + 3 = 2192` — matches the actual `#define` in the source exactly. `JUICE_MAX_CANDIDATE_SDP_STRING_LEN` (256, from `third_party/libjuice/include/juice/juice.h`) and `PEERLINK_ICE_MAX_CANDIDATES` (8) were read from source, not assumed. `SEND_BUF_LEN`/`RX_BUF_LEN` are both `#define`d directly from this macro, so both grew to 2192 automatically — confirmed by grep.
  - **E.** Live two-device round trip, run independently (not reusing the implementer's run): `cmake -S sim -B sim/build && cmake --build sim/build` — clean, zero warnings on any peerlink source. **Caveat**: the RS instance already running on `:19000` from an earlier session turned out to be a **stale `go run` binary compiled before this feature's code changes** — using it initially produced a spurious `MALFORMED_PAYLOAD`/`ErrTruncated` closure (the old binary misparsed the new wire layout, reading the `ice_ufrag` length-prefix byte as a candidate `count`). Diagnosed via a byte-capturing TCP proxy and raw payload replay (both confirmed the actual bytes the C client sends decode correctly under the *current* source) before re-running against a freshly-started `go run ./cmd/rendezvous -addr :19200` (current source tree). Real local coturn on `127.0.0.1:3478` (already running, confirmed via `ps aux`) was reused unmodified.
    - Command: `sim/build/peerlink_sim --name device-b3 --data-dir /tmp/plsim-b3 --rs-host 127.0.0.1 --rs-port 19200 --stun-host 127.0.0.1 --stun-port 3478 --duration 40 --verbose --send "hello from b3"` and, ~1.5s later, `sim/build/peerlink_sim --name device-a3 --data-dir /tmp/plsim-a3 --rs-host 127.0.0.1 --rs-port 19200 --stun-host 127.0.0.1 --stun-port 3478 --connect device-b3 --send "hello from a3" --duration 40 --verbose`.
    - Both sides' logs show `Setting remote SDP description: a=ice-ufrag:<peer's real ufrag>` immediately followed by `Parsed remote description: ufrag="...", pwd="..."`, *before* the three `Adding remote candidate:` lines — confirms `juice_set_remote_description()` fires with the peer's real credentials ahead of candidate ingestion.
    - Both `--verbose` logs show `STUN entry 2: Sending` and beyond (B3 reached entry 7) — real peer connectivity checks beyond the STUN/TURN server-gathering entries 0/1, and both logs show `Got a nominated pair` repeatedly — direct disproof of the previously-documented `agent_unfreeze_candidate_pair` gap.
    - Both sides reached `conn_state -> 5` (`PEERLINK_CONN_STATE_CONNECTED`), not `FAILED`/timeout.
    - Both directions of `peerlink_send()`/`peerlink_receive()` verified byte-for-byte: A3 sent `"hello from a3"` (13 bytes), B3's log shows `recv 13 bytes from peerlink-v0.1-hub-spoke: hello from a3`; B3 sent `"hello from b3"`, A3's log shows `recv 13 bytes from peerlink-v0.1-hub-spoke: hello from b3`. Both exited `final state=CONNECTED, dropped=0`.
    - No claim of real NAT traversal exercised anywhere in either log — both processes share one machine/one IP, same scope limitation as the sim-harness plan.
- All cases passing: yes
