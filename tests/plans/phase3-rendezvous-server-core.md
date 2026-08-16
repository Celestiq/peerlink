# Test plan: Phase 3 — rendezvous server core

Status: **done**

## Expected outcomes

Phase 3 builds the RS's in-memory core (`rendezvous/`, Go) on top of the
Phase 1 wire protocol (`rendezvous/internal/protocol`) and Phase 2 device
identity (Ed25519 `device_id`, 32 raw bytes). The RS is a TCP server on port
9000; each device holds one persistent TCP connection to it.

- **Data model**: a `Directory` interface (`name → device_id`) and a
  `SessionStore` interface (`device_id → {live connection, candidates}`),
  each with an in-memory implementation for v0.1. `SessionStore` entries are
  ephemeral — they exist only while a device holds an open connection.
- **Concurrency**: goroutine-per-connection; shared maps are mutex-guarded.
  Message dispatch goes through a `MessageType → handler` lookup table, not
  a `switch`.
- **New `ERROR` message type** added to the wire protocol this phase: type
  byte `0x08`, payload = `error_code` (1B) + `message` (1-byte
  length-prefixed string, length `0..255` — unlike name fields, an empty
  message is valid here). Starter codes: `UNKNOWN_TYPE`,
  `MALFORMED_PAYLOAD`, `NAME_TOO_LONG`, `UNKNOWN_REQUEST_ID`,
  `TARGET_NOT_FOUND`.
- **Error semantics**:
  - Protocol violations (unknown message type; oversized/invalid name;
    malformed/truncated/trailing-byte payload; an APPROVE/DENY whose
    `request_id` doesn't match a pending request; a REGISTER-requiring
    message arriving before REGISTER) → RS sends `ERROR` with the matching
    code, then closes the connection.
  - `TARGET_NOT_FOUND` (CONNECT_REQUEST naming a device not in the
    Directory, or in the Directory but with no live session) is a
    business-level failure: RS sends `ERROR TARGET_NOT_FOUND` but does
    **not** close the connection.
- **Handler behavior**:
  - `REGISTER`: upserts `Directory[name] = device_id` and
    `SessionStore[device_id] = {this conn, empty candidates}`.
    Re-registering on the same connection overwrites. If a live session
    already exists for that `device_id` (reconnect), the old connection is
    closed before the new one takes over.
  - `CONNECT_REQUEST` (target_name, from A): Directory lookup then
    SessionStore lookup for a live session; either miss →
    `ERROR TARGET_NOT_FOUND`, connection stays open. On success: RS
    allocates a new monotonically-assigned `request_id`, records a pending
    request (requester + target), and sends `NOTIFY` (request_id,
    requester_name, requester_device_id) to the target's live connection.
  - `CANDIDATE_EXCHANGE` (request_id + candidates, from either side):
    unconditionally appends the candidates into the *sending device's own*
    SessionStore entry (a device may send multiple batches). Not gated on
    an in-flight pending request; `request_id` is otherwise unused in v0.1
    per `docs/WIRE_PROTOCOL.md` Decision 2.
  - `APPROVE` (request_id, from B): looks up the pending request; not
    found, or B isn't its target → `ERROR UNKNOWN_REQUEST_ID` + close.
    Otherwise relays each side's *currently stored* SessionStore candidates
    to the other side as `CANDIDATE_EXCHANGE` (A's → B, B's → A), then
    removes the pending request.
  - `DENY` (request_id, from B): same lookup/error behavior as APPROVE; no
    candidates relayed; pending request removed; requester A is not
    otherwise notified in v0.1.
  - The approve/deny decision function is hardcoded to always approve in
    v0.1 — not exercised here since the RS only relays whatever
    APPROVE/DENY it actually receives.
  - `HEARTBEAT`: no-op (no ack, no timeout enforcement in v0.1).
- **Out of scope** (no test cases for these): persistent/durable storage,
  real auth/challenge-response, multiple concurrent spokes per hub,
  ICE/libjuice integration, the on-device client (Phase 4).

Tests drive the RS by dialing real TCP connections against a `net.Listener`
on an ephemeral port and encoding/decoding frames with the existing
`rendezvous/internal/protocol` package — no mocked transport.

## Test cases

### `ERROR` message type (`rendezvous/internal/protocol`)

- [x] Round-trip encode/decode of `ERROR` with a non-empty message string
- [x] Round-trip encode/decode of `ERROR` with an empty (0-length) message
      string — confirms 0 is valid here, unlike name fields
- [x] Each starter error code (`UNKNOWN_TYPE`, `MALFORMED_PAYLOAD`,
      `NAME_TOO_LONG`, `UNKNOWN_REQUEST_ID`, `TARGET_NOT_FOUND`) round-trips
      correctly
- [x] Truncated payload (missing/partial `error_code` or length-prefixed
      message) is rejected on decode
- [x] Trailing bytes after a valid `ERROR` payload are rejected on decode

### `Directory` interface (unit-level, in-memory implementation)

- [x] Register a name → device_id mapping, then look it up successfully
- [x] Looking up a name that was never registered fails/misses
- [x] Re-registering the same name with a different device_id overwrites
      the mapping (last write wins)

### `SessionStore` interface (unit-level, in-memory implementation)

- [x] Insert a session for a device_id, then look it up and get back its
      connection/candidates
- [x] Looking up a device_id with no session misses
- [x] Appending candidates to a device_id's session accumulates across
      multiple calls (does not overwrite previous batches)
- [x] Removing/replacing a session for a device_id (e.g. on reconnect or
      disconnect) is reflected in subsequent lookups

### `REGISTER`

- [x] A device sends REGISTER; a subsequent CONNECT_REQUEST from another
      connection naming it succeeds (confirms Directory + SessionStore were
      both populated)
- [x] Re-registering (same connection, same or different name) overwrites
      the prior Directory entry; the old name (if changed) no longer
      resolves
- [x] A second connection registering the same device_id while the first
      connection's session is still live: the RS closes the first
      connection, and the second becomes the live session for that
      device_id (verified via a subsequent CONNECT_REQUEST reaching the new
      connection, and the old connection observed closed)

### End-to-end happy path (real TCP, two dialed connections)

- [x] Full flow: device A and device B each REGISTER; A sends
      CONNECT_REQUEST for B's name; B receives NOTIFY with a request_id,
      A's name, and A's device_id; A sends CANDIDATE_EXCHANGE (one or more
      batches); B sends CANDIDATE_EXCHANGE (one or more batches); B sends
      APPROVE with the request_id; A receives a CANDIDATE_EXCHANGE
      containing exactly B's stored candidates, and B receives a
      CANDIDATE_EXCHANGE containing exactly A's stored candidates; the
      pending request is no longer resolvable (a second APPROVE/DENY with
      the same request_id now yields `UNKNOWN_REQUEST_ID`)
- [x] CANDIDATE_EXCHANGE sent by A *before* CONNECT_REQUEST's NOTIFY has
      been approved is still accumulated in A's SessionStore session (not
      dropped), and shows up in the relay above
- [x] CANDIDATE_EXCHANGE with an arbitrary/unmatched `request_id` (e.g. `0`,
      or a value that was never issued by the RS) is still accepted and
      stored against the sender's own SessionStore session — not rejected,
      connection not closed. This is expected: per `docs/WIRE_PROTOCOL.md`
      Decision 2, `request_id` is unused for v0.1's single-spoke case, and
      device A structurally has no message that ever tells it the
      RS-generated `request_id` (only NOTIFY carries it, and NOTIFY goes to
      B, not A) — so CANDIDATE_EXCHANGE cannot validate it against a
      pending request the way APPROVE/DENY do

### DENY path

- [x] A sends CONNECT_REQUEST for B; B receives NOTIFY; B sends DENY with
      the request_id: no CANDIDATE_EXCHANGE is relayed to either side, both
      connections stay open, and the pending request is removed (a
      follow-up APPROVE/DENY with the same request_id yields
      `UNKNOWN_REQUEST_ID`)

### `TARGET_NOT_FOUND`

- [x] CONNECT_REQUEST naming a target_name that was never registered →
      `ERROR TARGET_NOT_FOUND`, requester's connection stays open (verified
      by sending a further valid message on the same connection afterward)
- [x] CONNECT_REQUEST naming a target_name that is registered in the
      Directory but currently has no live SessionStore session (e.g. that
      device registered then disconnected) → `ERROR TARGET_NOT_FOUND`,
      requester's connection stays open

### Protocol violations (each: `ERROR` with matching code, then connection closed)

- [x] Unknown message type byte → `ERROR UNKNOWN_TYPE`, connection closed
- [x] REGISTER with an oversized/invalid name (per protocol.go's existing
      name-length validation) → `ERROR NAME_TOO_LONG`, connection closed
- [x] Truncated payload for a known message type (e.g. REGISTER missing
      trailing bytes) → `ERROR MALFORMED_PAYLOAD`, connection closed
- [x] Malformed payload with trailing/extra bytes beyond what the message
      type expects → `ERROR MALFORMED_PAYLOAD`, connection closed
- [x] APPROVE with a `request_id` that doesn't match any pending request →
      `ERROR UNKNOWN_REQUEST_ID`, connection closed
- [x] DENY with a `request_id` that doesn't match any pending request →
      `ERROR UNKNOWN_REQUEST_ID`, connection closed
- [x] APPROVE with a `request_id` that matches a pending request but for
      which the sending connection is not the target (B) →
      `ERROR UNKNOWN_REQUEST_ID`, connection closed
- [x] CONNECT_REQUEST sent before REGISTER on the same connection →
      `ERROR MALFORMED_PAYLOAD`, connection closed
- [x] APPROVE sent before REGISTER on the same connection →
      `ERROR MALFORMED_PAYLOAD`, connection closed
- [x] DENY sent before REGISTER on the same connection →
      `ERROR MALFORMED_PAYLOAD`, connection closed
- [x] CANDIDATE_EXCHANGE sent before REGISTER on the same connection →
      `ERROR MALFORMED_PAYLOAD`, connection closed

### `HEARTBEAT`

- [x] Sending HEARTBEAT (empty payload and with a 4-byte nonce) produces no
      response and does not close the connection; a subsequent valid
      message on the same connection still works

### Concurrency / shared-state safety

- [x] Many goroutines dialing concurrent connections, each REGISTERing a
      distinct name/device_id and then issuing CONNECT_REQUESTs against
      each other concurrently, run clean under `go test -race` with no data
      races reported and no crashes
- [x] Concurrent REGISTERs of distinct device_ids/names do not corrupt the
      Directory or SessionStore (all expected entries are present and
      correctly resolvable afterward)

## Run

```bash
cd rendezvous && go test ./... -v -race && go vet ./... && gofmt -l .
```

## Result

- Date/time: 2026-08-16, 08:31 IST
- Command: `cd rendezvous && go test ./... -v -race && go vet ./... && gofmt -l .`
- Command output summary: `go test ./... -v -race` — 58 `--- PASS` lines
  across `internal/protocol` (31, incl. 3 subtests: the pre-existing 26 plus
  5 new `ERROR`-type tests) and `internal/rs` (30, all new: 3 `Directory`, 5
  `SessionStore`/`Session`, 22 `Server` end-to-end/integration), 0 failures,
  `-race` reported no data races. `go vet ./...` — clean, no output.
  `gofmt -l .` — clean, no output (no files need formatting).
  Test files written: `rendezvous/internal/protocol/protocol_test.go`
  (appended), `rendezvous/internal/rs/directory_test.go`,
  `rendezvous/internal/rs/sessionstore_test.go`,
  `rendezvous/internal/rs/server_test.go` (all new).
- Note: two server-level tests (`TestE2E_HappyPath`,
  `TestDeny_NoRelayConnectionsStayOpen`) initially failed intermittently —
  not an RS implementation bug, but a test-harness race: writing REGISTER
  (or CANDIDATE_EXCHANGE) on one TCP connection and immediately relying on
  its effect from a *different* connection has no ordering guarantee, since
  each connection is handled by its own goroutine on the server, and
  REGISTER/CANDIDATE_EXCHANGE produce no ack the test could otherwise wait
  on. Fixed by adding a `confirmRegistered` helper that forces a
  happens-before edge using a self-addressed CONNECT_REQUEST/NOTIFY
  round-trip on the *same* connection (same-connection frame processing is
  strictly ordered, so the returning NOTIFY proves the preceding write was
  already applied) — used in `register()` and as an explicit barrier before
  `TestE2E_HappyPath`'s cross-connection APPROVE. Re-verified with 5 full
  `-race` suite runs and 20 repetitions of the previously-flaky tests
  (`-count=20`), all clean.
- All cases passing: yes (35/35)
