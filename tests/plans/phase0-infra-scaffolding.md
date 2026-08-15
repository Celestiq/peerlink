# Test plan: Phase 0 — infra scaffolding

Status: **done** (retroactive — this plan was written after Phase 0 shipped and was
committed at `b7139cb`; the tests/ plan-first convention didn't exist yet when
this phase was built. Backfilled 2026-08-15 to keep a durable record, and
re-verified fresh rather than just copying historical numbers.)

## Expected outcomes

Three independent deliverables, per `docs/BUILD_LOGS.md` and the phase0-status
project memory:

1. **RS Go module** (`rendezvous/`) — builds, passes `go vet`/`gofmt`, and a
   TCP listener with structured logging starts and shuts down cleanly on
   SIGINT/SIGTERM. No protocol logic yet (that's Phase 1+).
2. **coturn (STUN+TURN)** — a locally-run coturn instance answers STUN
   binding requests and can complete a TURN allocation, using the loopback
   config in `infra/coturn/`.
3. **ESP-IDF project skeleton** — `components/peerlink` (stubbed
   `peerlink_init/connect/send` API) links into `examples/hello_peer`, and
   `idf.py build` for target `esp32` succeeds end-to-end.

## Test cases

- [x] `rendezvous`: `go build ./...` succeeds
- [x] `rendezvous`: `go vet ./...` reports nothing
- [x] `rendezvous`: `gofmt -l .` reports no unformatted files
- [x] coturn: `run-local.sh` starts a turnserver listening on `127.0.0.1:3478`
- [x] coturn: `verify.sh` (`turnutils_stunclient 127.0.0.1`) gets back a UDP
      reflexive address
- [x] ESP-IDF: `idf.py set-target esp32` configures successfully with the
      `peerlink` component on the component path
- [x] ESP-IDF: `idf.py build` succeeds and produces `hello_peer.bin`

Not covered by an automated case (out of scope for Phase 0, deferred to later
phases): TURN allocation from a non-loopback network path, flashing to real
hardware, and coturn's `channel bind` behavior on a real network (its
`error 403` on loopback is the server's expected self-relay guard, not a
failure — see phase0-status memory).

## Run

```bash
# Go
cd rendezvous && go build ./... && go vet ./... && gofmt -l .

# coturn (loopback)
cd infra/coturn
./run-local.sh &            # backgrounded; foreground blocks
sleep 1
./verify.sh
kill %1                     # stop the backgrounded server

# ESP-IDF
source ~/esp/esp-idf/export.sh
cd examples/hello_peer
idf.py set-target esp32
idf.py build
```

## Result

- **Date/time:** 2026-08-15 22:51–22:52 IST (fresh re-run for this backfill,
  not the original Phase 0 session)
- **Go:** `go build ./...`, `go vet ./...`, `gofmt -l .` all clean (no output).
- **coturn:** `run-local.sh` started `Coturn-4.17.2 'Gorst'` on
  `127.0.0.1:3478`; `verify.sh` returned `IPv4. UDP reflexive addr:
  127.0.0.1:50742` (exit 0); server stopped cleanly afterward. Re-run
  end-to-end in this environment — matches the historical result in
  `docs/BUILD_LOGS.md`.
- **ESP-IDF:** sourced `~/esp/esp-idf/export.sh` (IDF v5.5, toolchain already
  installed from Phase 0's original session), `idf.py set-target esp32` and
  `idf.py build` both exited 0, produced
  `examples/hello_peer/build/hello_peer.bin` (162208 bytes, 85% of the
  smallest app partition free). Re-run end-to-end in this environment.
- **All cases passing: yes** — all four sub-systems were actually re-executed
  now (not just cited from history) and all passed.
