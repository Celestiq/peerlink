# Tests

This folder holds the **test plan** for every feature — decided *before* the
feature is coded — not the test code itself. Test code stays next to the
source it tests, per each language's own convention:

- Go: `*_test.go` beside the package (e.g. `rendezvous/internal/protocol/protocol_test.go`), run with `go test ./...`
- C / firmware: host-compiled tests under `components/<component>/test_host/` (no ESP-IDF dependency, run with plain gcc/clang), mirroring the Go tests test-for-test where an implementation exists on both sides

## Workflow

1. **Before coding a feature:** have the `peerlink-tester` subagent (`.claude/agents/peerlink-tester.md`) draft a plan in `tests/plans/<phase-or-feature-slug>.md` (from `plans/TEMPLATE.md`) describing the expected outcomes and the concrete test cases the feature must pass. Commit this alongside — or just ahead of — the implementation.
2. **Implement the feature.**
3. **Write the tests** described in the plan, in the language-appropriate location above, and run them. This step is always delegated to the `peerlink-tester` subagent rather than done inline — never write or run tests directly in the main conversation.
4. **Check off each case** in the plan file as it passes. A feature is only done once every case in its plan passes — the subagent records the run command and result in the plan file.
5. The subagent logs the change (with test result) in `docs/BUILD_LOGS.md`, per the root `CLAUDE.md` rule.

Both steps 1 and 3 are jobs of the same `peerlink-tester` subagent — see its definition for exactly what it does and won't do (it never touches non-test/implementation code).

## Index

| Plan | Status |
|---|---|
| [Phase 0 — infra scaffolding](plans/phase0-infra-scaffolding.md) | done |
| [Phase 1 — wire protocol](plans/phase1-wire-protocol.md) | done |
| [Phase 2 — device identity](plans/phase2-device-identity.md) | done |
| [Phase 3 — rendezvous server core](plans/phase3-rendezvous-server-core.md) | done |
| [Phase 4 — RS client (on-device)](plans/phase4-rs-client-ondevice.md) | done |
| [Phase 5 — ICE orchestration](plans/phase5-ice-orchestration.md) | done |
| [Phase 6 — PeerLink public API](plans/phase6-public-api.md) | done |
| [Sim harness — virtual two-device validation (steps 1-2)](plans/sim-harness-two-device-steps1-2.md) | in progress |
| [ICE ufrag/pwd exchange](plans/ice-ufrag-pwd-exchange.md) | done |
