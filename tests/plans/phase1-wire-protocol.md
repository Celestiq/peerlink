# Test plan: Phase 1 — wire protocol

Status: **done** (retroactive — this plan was written after Phase 1 shipped and
was committed at `d907f6f`; the tests/ plan-first convention didn't exist yet
when this phase was built. Backfilled 2026-08-15 to keep a durable record, and
re-verified fresh rather than just copying historical numbers.)

## Expected outcomes

Per `docs/WIRE_PROTOCOL.md`: a length-prefixed TCP framing layer
(`[2B length][1B type][payload]`, big-endian) plus encode/decode for the 7
message types (`REGISTER`, `CONNECT_REQUEST`, `NOTIFY`, `APPROVE`, `DENY`,
`CANDIDATE_EXCHANGE`, `HEARTBEAT`), implemented twice — Go
(`rendezvous/internal/protocol`) for the RS, and plain C99
(`components/peerlink/{include,src}/peerlink_protocol.{h,c}`, no ESP-IDF
dependency) for the firmware — and the two implementations must agree
byte-for-byte on the wire format. Both implementations must reject malformed
input (truncated buffers, trailing bytes, out-of-range lengths) rather than
silently accepting it, per the spec's strict-decoding decisions.

## Test cases

Both implementations are intentionally mirrored test-for-test (see the header
comment in `test_peerlink_protocol.c`); cases are listed once per language
since they test the same behavior against each side's own implementation.

**Framing**
- [x] Round-trip encode/decode: empty payload, small payload, max-size
      (65,534-byte) payload — Go `TestEncodeDecodeFrame_RoundTrip` /
      C `test_frame_round_trip_small`, `test_frame_round_trip_empty_payload`,
      `test_frame_max_payload`
- [x] Encoding a payload over the max size is rejected — Go
      `TestEncodeFrame_TooLarge` / C `test_frame_too_large`
- [x] C only: writing into a buffer too small for the frame is rejected —
      `test_frame_buffer_too_small` (no Go equivalent; Go's `EncodeFrame`
      allocates its own buffer)
- [x] Truncated buffers (nil, 1 byte, declared-length-exceeds-actual) are
      rejected — Go `TestDecodeFrame_Truncated` / C `test_frame_truncated`
- [x] A frame with `length == 0` is rejected — Go `TestDecodeFrame_Empty` /
      C `test_frame_empty`
- [x] Two frames back-to-back in one buffer decode independently and
      correctly — Go `TestDecodeFrame_MultipleFramesInBuffer` / C
      `test_frame_multiple_in_buffer`

**REGISTER**
- [x] Round-trip — Go `TestRegister_RoundTrip` / C `test_register_round_trip`
- [x] Name over 32 bytes is rejected — Go `TestRegister_NameTooLong` / C
      `test_register_name_too_long`
- [x] Empty name is rejected — Go `TestRegister_NameEmpty` / C
      `test_register_name_empty`
- [x] Truncated device_id is rejected — Go
      `TestDecodeRegister_TruncatedDeviceID` / C
      `test_decode_register_truncated_device_id`
- [x] Trailing bytes after a valid payload are rejected — Go
      `TestDecodeRegister_TrailingBytes` / C
      `test_decode_register_trailing_bytes`
- [x] A name-length byte that exceeds the max is rejected on decode — Go
      `TestDecodeRegister_NameLenExceedsMax` / C
      `test_decode_register_name_len_exceeds_max`

**CONNECT_REQUEST**
- [x] Round-trip — Go `TestConnectRequest_RoundTrip` / C
      `test_connect_request_round_trip`

**NOTIFY**
- [x] Round-trip — Go `TestNotify_RoundTrip` / C `test_notify_round_trip`
- [x] Truncated device_id is rejected — Go
      `TestDecodeNotify_TruncatedDeviceID` / C
      `test_decode_notify_truncated_device_id`

**APPROVE / DENY**
- [x] Round-trip for both message types — Go `TestApproveDeny_RoundTrip` / C
      `test_approve_deny_round_trip`
- [x] Truncated `request_id` is rejected — Go `TestDecodeApprove_Truncated` /
      C `test_decode_request_id_truncated`
- [x] Trailing bytes after `request_id` are rejected — Go
      `TestDecodeApprove_TrailingBytes` / C
      `test_decode_request_id_trailing_bytes`

**CANDIDATE_EXCHANGE**
- [x] Round-trip with 0, 1, and 3 candidate strings — Go
      `TestCandidateExchange_RoundTrip` / C
      `test_candidate_exchange_round_trip`
- [x] Declared candidate count exceeding what's actually in the payload is
      rejected — Go `TestDecodeCandidateExchange_CountExceedsPayload` / C
      `test_decode_candidate_exchange_count_exceeds_payload`
- [x] Trailing bytes after the last candidate are rejected — Go
      `TestDecodeCandidateExchange_TrailingBytes` / C
      `test_decode_candidate_exchange_trailing_bytes`

**HEARTBEAT**
- [x] Round-trip with empty payload (no nonce) — Go
      `TestHeartbeat_RoundTripEmpty` / C `test_heartbeat_round_trip_empty`
- [x] Round-trip with a 4-byte nonce — Go
      `TestHeartbeat_RoundTripWithNonce` / C
      `test_heartbeat_round_trip_with_nonce`
- [x] Any payload length other than 0 or 4 is rejected — Go
      `TestDecodeHeartbeat_InvalidLength` / C
      `test_decode_heartbeat_invalid_length`

## Run

```bash
# Go
cd rendezvous && go test ./... -v && go vet ./... && gofmt -l .

# C (host-only, no ESP-IDF toolchain needed)
cd components/peerlink/test_host
cc -std=c99 -Wall -Wextra -Wpedantic -I../include \
   ../src/peerlink_protocol.c test_peerlink_protocol.c \
   -o /tmp/test_peerlink_protocol && /tmp/test_peerlink_protocol
```

## Result

- **Date/time:** 2026-08-15 22:4x IST (fresh re-run for this backfill, not the
  original Phase 1 session)
- **Go:** `go test ./... -v` — 20 top-level test functions (26 including
  table-driven subtests), all `PASS`; `go vet ./...` and `gofmt -l .` both
  clean. Matches the historical "26 tests" count in `docs/BUILD_LOGS.md`.
- **C:** compiled clean under `-std=c99 -Wall -Wextra -Wpedantic` with no
  warnings; run produced `92 checks, 0 failures`. Matches the historical "92
  checks" count in `docs/BUILD_LOGS.md`.
- **All cases passing: yes** — both suites were actually re-executed now (not
  just cited from history) and matched the historical pass counts exactly.
