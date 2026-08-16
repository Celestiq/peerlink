package rs

import (
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net"
	"reflect"
	"sync"
	"testing"
	"time"

	"peerlink/rendezvous/internal/protocol"
)

const testTimeout = 2 * time.Second

// --- test harness ---

// startServer spins up a *Server on an ephemeral TCP port and returns its
// address. The listener is closed on test cleanup.
func startServer(t *testing.T) string {
	t.Helper()
	logger := slog.New(slog.NewTextHandler(io.Discard, nil))
	srv := NewServer(logger, NewMemoryDirectory(), NewMemorySessionStore())

	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("net.Listen: %v", err)
	}
	go func() {
		_ = srv.Serve(ln)
	}()
	t.Cleanup(func() { ln.Close() })
	return ln.Addr().String()
}

func dial(t *testing.T, addr string) net.Conn {
	t.Helper()
	conn, err := net.Dial("tcp", addr)
	if err != nil {
		t.Fatalf("net.Dial: %v", err)
	}
	t.Cleanup(func() { conn.Close() })
	return conn
}

// register dials a fresh connection, sends a valid REGISTER for (id, name),
// and blocks until the registration is confirmed to have landed server-side
// (see confirmRegistered) before returning — REGISTER itself has no ack, and
// the server processes each connection on its own goroutine, so without this
// a CONNECT_REQUEST from a different, already-returned connection could
// otherwise race ahead of this REGISTER being applied to the Directory /
// SessionStore.
func register(t *testing.T, addr string, id [protocol.DeviceIDLen]byte, name string) net.Conn {
	t.Helper()
	conn := dial(t, addr)
	payload, err := protocol.Register{DeviceID: id, Name: name}.Encode()
	if err != nil {
		t.Fatalf("Register.Encode: %v", err)
	}
	writeFrame(t, conn, protocol.TypeRegister, payload)
	confirmRegistered(t, conn, name)
	return conn
}

// confirmRegistered blocks until name's REGISTER (just sent on conn) has
// been fully applied server-side. It works by sending a CONNECT_REQUEST
// targeting the connection's own just-registered name and waiting for the
// resulting (self-addressed) NOTIFY: because frames on a single connection
// are handled strictly in the order the server reads them, that NOTIFY can
// only arrive after REGISTER's Directory/SessionStore writes have been
// applied — unlike a fixed sleep, this is a hard guarantee, not a
// probabilistic one. The self-NOTIFY (and the pending request it creates)
// is discarded; it has no effect on anything the test cares about.
func confirmRegistered(t *testing.T, conn net.Conn, name string) {
	t.Helper()
	writeFrame(t, conn, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: name}))
	typ, _ := readFrame(t, conn)
	if typ != protocol.TypeNotify {
		t.Fatalf("confirmRegistered(%q): got frame type 0x%02x, want self-addressed TypeNotify", name, byte(typ))
	}
}

// mustEncode calls Encode() on any message type sharing that
// ([]byte, error) signature and fails the test on error.
func mustEncode(t *testing.T, m interface{ Encode() ([]byte, error) }) []byte {
	t.Helper()
	b, err := m.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	return b
}

func writeFrame(t *testing.T, conn net.Conn, typ protocol.Type, payload []byte) {
	t.Helper()
	frame, err := protocol.EncodeFrame(typ, payload)
	if err != nil {
		t.Fatalf("EncodeFrame: %v", err)
	}
	conn.SetWriteDeadline(time.Now().Add(testTimeout))
	if _, err := conn.Write(frame); err != nil {
		t.Fatalf("Write: %v", err)
	}
}

// readFrame reads exactly one frame off conn, per the wire's own length
// prefix, with a deadline so a server bug can't hang the test suite.
func readFrame(t *testing.T, conn net.Conn) (protocol.Type, []byte) {
	t.Helper()
	conn.SetReadDeadline(time.Now().Add(testTimeout))
	header := make([]byte, 2)
	if _, err := io.ReadFull(conn, header); err != nil {
		t.Fatalf("read frame header: %v", err)
	}
	msgLen := binary.BigEndian.Uint16(header)
	body := make([]byte, msgLen)
	if _, err := io.ReadFull(conn, body); err != nil {
		t.Fatalf("read frame body: %v", err)
	}
	return protocol.Type(body[0]), body[1:]
}

// expectError reads one frame, asserts it's an ERROR with wantCode, and
// returns the decoded Error.
func expectError(t *testing.T, conn net.Conn, wantCode protocol.ErrorCode) protocol.Error {
	t.Helper()
	typ, payload := readFrame(t, conn)
	if typ != protocol.TypeError {
		t.Fatalf("got frame type 0x%02x, want TypeError", byte(typ))
	}
	got, err := protocol.DecodeError(payload)
	if err != nil {
		t.Fatalf("DecodeError: %v", err)
	}
	if got.Code != wantCode {
		t.Fatalf("error code = %v, want %v (message: %q)", got.Code, wantCode, got.Message)
	}
	return got
}

// expectClosed asserts that reading from conn fails (EOF or a
// connection-reset error) rather than blocking or succeeding — the
// expected state after the RS closes a connection.
func expectClosed(t *testing.T, conn net.Conn) {
	t.Helper()
	conn.SetReadDeadline(time.Now().Add(testTimeout))
	buf := make([]byte, 1)
	if _, err := conn.Read(buf); err == nil {
		t.Fatalf("expected connection to be closed, but Read succeeded")
	}
}

// expectNoFrame asserts nothing arrives on conn within wait — used to
// confirm a business-level no-op (e.g. a denied request, a heartbeat)
// produced no frame and did not close the connection.
func expectNoFrame(t *testing.T, conn net.Conn, wait time.Duration) {
	t.Helper()
	conn.SetReadDeadline(time.Now().Add(wait))
	buf := make([]byte, 1)
	_, err := conn.Read(buf)
	if err == nil {
		t.Fatalf("expected no data within %v, but Read succeeded", wait)
	}
	var netErr net.Error
	if !errors.As(err, &netErr) || !netErr.Timeout() {
		t.Fatalf("expected a read timeout (no data), got %v", err)
	}
}

// --- REGISTER ---

func TestRegister_ConnectRequestSucceedsAfterRegister(t *testing.T) {
	addr := startServer(t)
	connB := register(t, addr, testDeviceID(2), "bob")
	connA := register(t, addr, testDeviceID(1), "alice")

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))

	typ, payload := readFrame(t, connB)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify", byte(typ))
	}
	notify, err := protocol.DecodeNotify(payload)
	if err != nil {
		t.Fatalf("DecodeNotify: %v", err)
	}
	if notify.RequesterName != "alice" || notify.RequesterDeviceID != testDeviceID(1) {
		t.Errorf("notify = %+v, want requester alice/%v", notify, testDeviceID(1))
	}
}

func TestRegister_ReRegisterOverwritesName(t *testing.T) {
	addr := startServer(t)
	id := testDeviceID(1)
	connA := register(t, addr, id, "alice")

	// Re-register the same connection under a new name.
	writeFrame(t, connA, protocol.TypeRegister, mustEncode(t, protocol.Register{DeviceID: id, Name: "alice2"}))
	confirmRegistered(t, connA, "alice2")

	connC := register(t, addr, testDeviceID(3), "carol")

	// The old name no longer resolves.
	writeFrame(t, connC, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "alice"}))
	expectError(t, connC, protocol.ErrCodeTargetNotFound)

	// The new name resolves to the same (still-live) connection.
	writeFrame(t, connC, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "alice2"}))
	typ, _ := readFrame(t, connA)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify on the renamed connection", byte(typ))
	}
}

func TestRegister_ReconnectClosesOldConnection(t *testing.T) {
	addr := startServer(t)
	id := testDeviceID(1)
	connOld := register(t, addr, id, "alice")
	connNew := register(t, addr, id, "alice") // second connection, same device_id

	expectClosed(t, connOld)

	// A third party's CONNECT_REQUEST for "alice" now reaches the new
	// connection.
	connC := register(t, addr, testDeviceID(3), "carol")
	writeFrame(t, connC, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "alice"}))
	typ, _ := readFrame(t, connNew)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify on the new connection", byte(typ))
	}
}

// --- End-to-end happy path ---

func TestE2E_HappyPath(t *testing.T) {
	addr := startServer(t)
	idA, idB := testDeviceID(1), testDeviceID(2)
	connA := register(t, addr, idA, "alice")
	connB := register(t, addr, idB, "bob")

	// A sends candidates before CONNECT_REQUEST is even issued — must
	// still be accumulated in A's session and show up in the later relay.
	writeFrame(t, connA, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{
		RequestID: 0, Candidates: []string{"a-cand-early"},
	}))

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))

	typ, payload := readFrame(t, connB)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify", byte(typ))
	}
	notify, err := protocol.DecodeNotify(payload)
	if err != nil {
		t.Fatalf("DecodeNotify: %v", err)
	}
	if notify.RequesterName != "alice" || notify.RequesterDeviceID != idA {
		t.Fatalf("notify = %+v, want requester alice/%v", notify, idA)
	}
	reqID := notify.RequestID

	// A second batch from A, plus B's own candidates.
	writeFrame(t, connA, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{
		RequestID: reqID, Candidates: []string{"a-cand-2"},
	}))
	// Barrier: B's upcoming APPROVE triggers the server to relay A's
	// *currently stored* candidates, read from a different connection's
	// goroutine than the one that just wrote them — without a
	// synchronization point, that relay could race ahead of A's
	// CANDIDATE_EXCHANGE actually being applied server-side. Reuse the
	// same same-connection-ordering trick as confirmRegistered to force a
	// happens-before edge: this self-NOTIFY can only arrive after A's
	// CANDIDATE_EXCHANGE above has been fully processed.
	confirmRegistered(t, connA, "alice")
	writeFrame(t, connB, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{
		RequestID: reqID, Candidates: []string{"b-cand-1", "b-cand-2"},
	}))

	writeFrame(t, connB, protocol.TypeApprove, protocol.Approve{RequestID: reqID}.Encode())

	// A receives exactly B's stored candidates.
	typ, payload = readFrame(t, connA)
	if typ != protocol.TypeCandidateExchange {
		t.Fatalf("A got frame type 0x%02x, want TypeCandidateExchange", byte(typ))
	}
	ceA, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("DecodeCandidateExchange: %v", err)
	}
	wantB := []string{"b-cand-1", "b-cand-2"}
	if !reflect.DeepEqual(ceA.Candidates, wantB) {
		t.Errorf("A's relayed candidates = %v, want %v", ceA.Candidates, wantB)
	}

	// B receives exactly A's stored candidates (both batches, in order).
	typ, payload = readFrame(t, connB)
	if typ != protocol.TypeCandidateExchange {
		t.Fatalf("B got frame type 0x%02x, want TypeCandidateExchange", byte(typ))
	}
	ceB, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("DecodeCandidateExchange: %v", err)
	}
	wantA := []string{"a-cand-early", "a-cand-2"}
	if !reflect.DeepEqual(ceB.Candidates, wantA) {
		t.Errorf("B's relayed candidates = %v, want %v", ceB.Candidates, wantA)
	}

	// The pending request is no longer resolvable.
	writeFrame(t, connB, protocol.TypeApprove, protocol.Approve{RequestID: reqID}.Encode())
	expectError(t, connB, protocol.ErrCodeUnknownRequestID)
	expectClosed(t, connB)
}

func TestE2E_CandidateExchangeUnmatchedRequestIDAccepted(t *testing.T) {
	addr := startServer(t)
	idA := testDeviceID(1)
	connA := register(t, addr, idA, "alice")

	// request_id 0xFFFF was never issued by the RS. Per docs/WIRE_PROTOCOL.md
	// Decision 2, request_id is unused for CANDIDATE_EXCHANGE in v0.1 — it
	// must still be accepted and stored, not rejected.
	writeFrame(t, connA, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{
		RequestID: 0xFFFF, Candidates: []string{"cand-x"},
	}))

	// Connection stays open and usable.
	writeFrame(t, connA, protocol.TypeHeartbeat, nil)

	// Confirm the candidate was actually stored (not silently dropped) by
	// having B connect to A and approve, then checking the relayed batch.
	idB := testDeviceID(2)
	connB := register(t, addr, idB, "bob")
	writeFrame(t, connB, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "alice"}))

	typ, payload := readFrame(t, connA)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify", byte(typ))
	}
	notify, err := protocol.DecodeNotify(payload)
	if err != nil {
		t.Fatalf("DecodeNotify: %v", err)
	}
	writeFrame(t, connA, protocol.TypeApprove, protocol.Approve{RequestID: notify.RequestID}.Encode())

	typ, payload = readFrame(t, connB)
	if typ != protocol.TypeCandidateExchange {
		t.Fatalf("got frame type 0x%02x, want TypeCandidateExchange", byte(typ))
	}
	ce, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("DecodeCandidateExchange: %v", err)
	}
	want := []string{"cand-x"}
	if !reflect.DeepEqual(ce.Candidates, want) {
		t.Errorf("relayed candidates = %v, want %v", ce.Candidates, want)
	}
}

// --- ICE ufrag/pwd credential relay ---

func TestE2E_IceCredentialsRelayed(t *testing.T) {
	addr := startServer(t)
	idA, idB := testDeviceID(1), testDeviceID(2)
	connA := register(t, addr, idA, "alice")
	connB := register(t, addr, idB, "bob")

	// A sends its ICE credentials before CONNECT_REQUEST is even issued --
	// mirrors TestE2E_HappyPath's early-candidates setup, but for
	// ice_ufrag/ice_pwd instead of candidates.
	writeFrame(t, connA, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{
		RequestID: 0, IceUfrag: "a-ufrag-1", IcePwd: "a-pwd-1",
	}))

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))
	typ, payload := readFrame(t, connB)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify", byte(typ))
	}
	notify, err := protocol.DecodeNotify(payload)
	if err != nil {
		t.Fatalf("DecodeNotify: %v", err)
	}
	reqID := notify.RequestID

	writeFrame(t, connB, protocol.TypeApprove, protocol.Approve{RequestID: reqID}.Encode())

	// B receives A's APPROVE-time snapshot, carrying A's stored credentials
	// (not empty strings).
	typ, payload = readFrame(t, connB)
	if typ != protocol.TypeCandidateExchange {
		t.Fatalf("B got frame type 0x%02x, want TypeCandidateExchange", byte(typ))
	}
	ceB, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("DecodeCandidateExchange: %v", err)
	}
	if ceB.IceUfrag != "a-ufrag-1" || ceB.IcePwd != "a-pwd-1" {
		t.Errorf("B's relayed creds = (%q, %q), want (%q, %q)", ceB.IceUfrag, ceB.IcePwd, "a-ufrag-1", "a-pwd-1")
	}

	// A receives B's APPROVE-time snapshot; B never called SetIceCredentials,
	// so its relayed credentials are empty.
	typ, payload = readFrame(t, connA)
	if typ != protocol.TypeCandidateExchange {
		t.Fatalf("A got frame type 0x%02x, want TypeCandidateExchange", byte(typ))
	}
	ceA, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("DecodeCandidateExchange: %v", err)
	}
	if ceA.IceUfrag != "" || ceA.IcePwd != "" {
		t.Errorf("A's relayed creds = (%q, %q), want empty (B never sent any)", ceA.IceUfrag, ceA.IcePwd)
	}

	// After approval, A sends a further CANDIDATE_EXCHANGE with a *different*
	// ice_ufrag/ice_pwd -- the live relay path (handleCandidateExchange),
	// not just the APPROVE-time snapshot, must thread these through too.
	writeFrame(t, connA, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{
		RequestID: reqID, IceUfrag: "a-ufrag-2", IcePwd: "a-pwd-2",
	}))
	typ, payload = readFrame(t, connB)
	if typ != protocol.TypeCandidateExchange {
		t.Fatalf("B got frame type 0x%02x, want TypeCandidateExchange (live relay)", byte(typ))
	}
	ceB2, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("DecodeCandidateExchange: %v", err)
	}
	if ceB2.IceUfrag != "a-ufrag-2" || ceB2.IcePwd != "a-pwd-2" {
		t.Errorf("B's live-relayed creds = (%q, %q), want (%q, %q)", ceB2.IceUfrag, ceB2.IcePwd, "a-ufrag-2", "a-pwd-2")
	}
}

func TestE2E_IceCredentialsOpaqueContent(t *testing.T) {
	addr := startServer(t)
	idA, idB := testDeviceID(1), testDeviceID(2)
	connA := register(t, addr, idA, "alice")
	connB := register(t, addr, idB, "bob")

	// Arbitrary opaque bytes, not necessarily SDP-legal-looking -- the RS
	// must relay them unmodified and uninterpreted, same as candidates.
	opaqueUfrag := string([]byte{0x00, 0x01, 0x02, 0xFF, 0xFE, 'a', 'B', '\n', '\r'})
	opaquePwd := string([]byte{0x7F, 0x80, 0x81, 0x00, 'z'})

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))
	typ, payload := readFrame(t, connB)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify", byte(typ))
	}
	notify, err := protocol.DecodeNotify(payload)
	if err != nil {
		t.Fatalf("DecodeNotify: %v", err)
	}
	reqID := notify.RequestID

	writeFrame(t, connA, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{
		RequestID: reqID, IceUfrag: opaqueUfrag, IcePwd: opaquePwd,
	}))
	// Barrier so the CANDIDATE_EXCHANGE above is applied before APPROVE
	// triggers the snapshot relay -- same trick as TestE2E_HappyPath.
	confirmRegistered(t, connA, "alice")

	writeFrame(t, connB, protocol.TypeApprove, protocol.Approve{RequestID: reqID}.Encode())

	typ, payload = readFrame(t, connB)
	if typ != protocol.TypeCandidateExchange {
		t.Fatalf("B got frame type 0x%02x, want TypeCandidateExchange", byte(typ))
	}
	ce, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("DecodeCandidateExchange: %v", err)
	}
	if ce.IceUfrag != opaqueUfrag || ce.IcePwd != opaquePwd {
		t.Errorf("relayed opaque creds = (%q, %q), want (%q, %q) unmodified", ce.IceUfrag, ce.IcePwd, opaqueUfrag, opaquePwd)
	}
}

// --- DENY path ---

func TestDeny_NoRelayConnectionsStayOpen(t *testing.T) {
	addr := startServer(t)
	idA, idB := testDeviceID(1), testDeviceID(2)
	connA := register(t, addr, idA, "alice")
	connB := register(t, addr, idB, "bob")

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))
	typ, payload := readFrame(t, connB)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify", byte(typ))
	}
	notify, err := protocol.DecodeNotify(payload)
	if err != nil {
		t.Fatalf("DecodeNotify: %v", err)
	}

	writeFrame(t, connB, protocol.TypeDeny, protocol.Deny{RequestID: notify.RequestID}.Encode())

	// No CANDIDATE_EXCHANGE relayed to either side.
	expectNoFrame(t, connA, 200*time.Millisecond)
	expectNoFrame(t, connB, 200*time.Millisecond)

	// connA is still open and usable.
	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "nobody"}))
	expectError(t, connA, protocol.ErrCodeTargetNotFound)

	// The pending request was removed: a follow-up DENY on the same
	// request_id now fails.
	writeFrame(t, connB, protocol.TypeDeny, protocol.Deny{RequestID: notify.RequestID}.Encode())
	expectError(t, connB, protocol.ErrCodeUnknownRequestID)
	expectClosed(t, connB)
}

// --- TARGET_NOT_FOUND ---

func TestConnectRequest_TargetNeverRegistered(t *testing.T) {
	addr := startServer(t)
	connA := register(t, addr, testDeviceID(1), "alice")

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "ghost"}))
	expectError(t, connA, protocol.ErrCodeTargetNotFound)

	// Connection stays open: a further valid message still works.
	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "ghost2"}))
	expectError(t, connA, protocol.ErrCodeTargetNotFound)
}

func TestConnectRequest_TargetRegisteredNoLiveSession(t *testing.T) {
	addr := startServer(t)
	connB := register(t, addr, testDeviceID(2), "bob")
	connB.Close() // Directory entry for "bob" remains; its live session does not.

	connA := register(t, addr, testDeviceID(1), "alice")

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))
	expectError(t, connA, protocol.ErrCodeTargetNotFound)

	// connA stays open.
	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "someone-else"}))
	expectError(t, connA, protocol.ErrCodeTargetNotFound)
}

// --- Protocol violations ---

func TestProtocolViolation_UnknownMessageType(t *testing.T) {
	addr := startServer(t)
	conn := register(t, addr, testDeviceID(1), "alice")

	writeFrame(t, conn, protocol.Type(0x99), nil)
	expectError(t, conn, protocol.ErrCodeUnknownType)
	expectClosed(t, conn)
}

func TestProtocolViolation_RegisterNameTooLong(t *testing.T) {
	addr := startServer(t)
	conn := dial(t, addr)

	// device_id (32 bytes) + a name-length byte of 200, out of the 1..32
	// valid range — mirrors protocol_test.go's TestDecodeRegister_NameLenExceedsMax.
	payload := append(make([]byte, protocol.DeviceIDLen), 200)
	writeFrame(t, conn, protocol.TypeRegister, payload)
	expectError(t, conn, protocol.ErrCodeNameTooLong)
	expectClosed(t, conn)
}

func TestProtocolViolation_TruncatedPayload(t *testing.T) {
	addr := startServer(t)
	conn := dial(t, addr)

	// REGISTER payload shorter than the fixed 32-byte device_id.
	payload := make([]byte, protocol.DeviceIDLen-1)
	writeFrame(t, conn, protocol.TypeRegister, payload)
	expectError(t, conn, protocol.ErrCodeMalformedPayload)
	expectClosed(t, conn)
}

func TestProtocolViolation_TrailingBytes(t *testing.T) {
	addr := startServer(t)
	conn := dial(t, addr)

	payload, err := protocol.Register{DeviceID: testDeviceID(1), Name: "alice"}.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	payload = append(payload, 0xFF) // extra byte beyond what REGISTER expects
	writeFrame(t, conn, protocol.TypeRegister, payload)
	expectError(t, conn, protocol.ErrCodeMalformedPayload)
	expectClosed(t, conn)
}

func TestProtocolViolation_ApproveUnknownRequestID(t *testing.T) {
	addr := startServer(t)
	conn := register(t, addr, testDeviceID(1), "alice")

	writeFrame(t, conn, protocol.TypeApprove, protocol.Approve{RequestID: 12345}.Encode())
	expectError(t, conn, protocol.ErrCodeUnknownRequestID)
	expectClosed(t, conn)
}

func TestProtocolViolation_DenyUnknownRequestID(t *testing.T) {
	addr := startServer(t)
	conn := register(t, addr, testDeviceID(1), "alice")

	writeFrame(t, conn, protocol.TypeDeny, protocol.Deny{RequestID: 12345}.Encode())
	expectError(t, conn, protocol.ErrCodeUnknownRequestID)
	expectClosed(t, conn)
}

func TestProtocolViolation_ApproveWrongTarget(t *testing.T) {
	addr := startServer(t)
	connA := register(t, addr, testDeviceID(1), "alice")
	connB := register(t, addr, testDeviceID(2), "bob")
	connC := register(t, addr, testDeviceID(3), "carol")

	writeFrame(t, connA, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))
	typ, payload := readFrame(t, connB)
	if typ != protocol.TypeNotify {
		t.Fatalf("got frame type 0x%02x, want TypeNotify", byte(typ))
	}
	notify, err := protocol.DecodeNotify(payload)
	if err != nil {
		t.Fatalf("DecodeNotify: %v", err)
	}

	// Carol was never the target of this request.
	writeFrame(t, connC, protocol.TypeApprove, protocol.Approve{RequestID: notify.RequestID}.Encode())
	expectError(t, connC, protocol.ErrCodeUnknownRequestID)
	expectClosed(t, connC)
}

func TestProtocolViolation_ConnectRequestBeforeRegister(t *testing.T) {
	addr := startServer(t)
	conn := dial(t, addr)

	writeFrame(t, conn, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "bob"}))
	expectError(t, conn, protocol.ErrCodeMalformedPayload)
	expectClosed(t, conn)
}

func TestProtocolViolation_ApproveBeforeRegister(t *testing.T) {
	addr := startServer(t)
	conn := dial(t, addr)

	writeFrame(t, conn, protocol.TypeApprove, protocol.Approve{RequestID: 1}.Encode())
	expectError(t, conn, protocol.ErrCodeMalformedPayload)
	expectClosed(t, conn)
}

func TestProtocolViolation_DenyBeforeRegister(t *testing.T) {
	addr := startServer(t)
	conn := dial(t, addr)

	writeFrame(t, conn, protocol.TypeDeny, protocol.Deny{RequestID: 1}.Encode())
	expectError(t, conn, protocol.ErrCodeMalformedPayload)
	expectClosed(t, conn)
}

func TestProtocolViolation_CandidateExchangeIceUfragTooLong(t *testing.T) {
	addr := startServer(t)
	conn := register(t, addr, testDeviceID(1), "alice")

	// request_id (2B) + ice_ufrag length-prefix byte = 200, out of the
	// 0..64 valid range -- mirrors TestProtocolViolation_RegisterNameTooLong's
	// hand-built-payload style. Maps to the existing MALFORMED_PAYLOAD wire
	// error code; there is no dedicated wire-level error_code for this.
	payload := []byte{0x00, 0x01, 200}
	writeFrame(t, conn, protocol.TypeCandidateExchange, payload)
	expectError(t, conn, protocol.ErrCodeMalformedPayload)
	expectClosed(t, conn)
}

func TestProtocolViolation_CandidateExchangeBeforeRegister(t *testing.T) {
	addr := startServer(t)
	conn := dial(t, addr)

	writeFrame(t, conn, protocol.TypeCandidateExchange, mustEncode(t, protocol.CandidateExchange{RequestID: 1, Candidates: nil}))
	expectError(t, conn, protocol.ErrCodeMalformedPayload)
	expectClosed(t, conn)
}

// --- HEARTBEAT ---

func TestHeartbeat_NoOp(t *testing.T) {
	addr := startServer(t)
	conn := register(t, addr, testDeviceID(1), "alice")

	writeFrame(t, conn, protocol.TypeHeartbeat, nil) // empty payload
	nonce := uint32(0xCAFEBABE)
	writeFrame(t, conn, protocol.TypeHeartbeat, protocol.Heartbeat{Nonce: &nonce}.Encode()) // 4-byte nonce

	// No response to either heartbeat, connection stays open.
	expectNoFrame(t, conn, 200*time.Millisecond)

	// A subsequent valid message still works.
	writeFrame(t, conn, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: "nobody"}))
	expectError(t, conn, protocol.ErrCodeTargetNotFound)
}

// --- Concurrency / shared-state safety ---

func TestConcurrency_ManyConnectionsRace(t *testing.T) {
	addr := startServer(t)
	const n = 20

	errs := make(chan error, n)
	var wg sync.WaitGroup
	for i := 0; i < n; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			conn, err := net.Dial("tcp", addr)
			if err != nil {
				errs <- fmt.Errorf("dial %d: %w", i, err)
				return
			}
			defer conn.Close()

			id := testDeviceID(byte(i + 1))
			name := fmt.Sprintf("device-%d", i)
			regPayload, err := protocol.Register{DeviceID: id, Name: name}.Encode()
			if err != nil {
				errs <- fmt.Errorf("register encode %d: %w", i, err)
				return
			}
			regFrame, err := protocol.EncodeFrame(protocol.TypeRegister, regPayload)
			if err != nil {
				errs <- fmt.Errorf("register frame %d: %w", i, err)
				return
			}
			if _, err := conn.Write(regFrame); err != nil {
				errs <- fmt.Errorf("register write %d: %w", i, err)
				return
			}

			hbFrame, err := protocol.EncodeFrame(protocol.TypeHeartbeat, nil)
			if err != nil {
				errs <- fmt.Errorf("heartbeat frame %d: %w", i, err)
				return
			}
			if _, err := conn.Write(hbFrame); err != nil {
				errs <- fmt.Errorf("heartbeat write %d: %w", i, err)
				return
			}

			target := fmt.Sprintf("device-%d", (i+1)%n)
			crPayload, err := protocol.ConnectRequest{TargetName: target}.Encode()
			if err != nil {
				errs <- fmt.Errorf("connect_request encode %d: %w", i, err)
				return
			}
			crFrame, err := protocol.EncodeFrame(protocol.TypeConnectRequest, crPayload)
			if err != nil {
				errs <- fmt.Errorf("connect_request frame %d: %w", i, err)
				return
			}
			if _, err := conn.Write(crFrame); err != nil {
				errs <- fmt.Errorf("connect_request write %d: %w", i, err)
				return
			}

			// Drain whatever the server sends back, if anything. Content
			// isn't asserted here — protocol semantics are covered
			// elsewhere; this test is purely about race safety.
			conn.SetReadDeadline(time.Now().Add(500 * time.Millisecond))
			buf := make([]byte, 4096)
			_, _ = conn.Read(buf)
		}(i)
	}
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Error(err)
	}
}

func TestConcurrency_RegisterIntegrity(t *testing.T) {
	addr := startServer(t)
	const n = 20

	conns := make([]net.Conn, n)
	errs := make(chan error, n)
	var wg sync.WaitGroup
	for i := 0; i < n; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			conn, err := net.Dial("tcp", addr)
			if err != nil {
				errs <- fmt.Errorf("dial %d: %w", i, err)
				return
			}
			conns[i] = conn

			id := testDeviceID(byte(i + 1))
			name := fmt.Sprintf("worker-%d", i)
			payload, err := protocol.Register{DeviceID: id, Name: name}.Encode()
			if err != nil {
				errs <- fmt.Errorf("encode %d: %w", i, err)
				return
			}
			frame, err := protocol.EncodeFrame(protocol.TypeRegister, payload)
			if err != nil {
				errs <- fmt.Errorf("frame %d: %w", i, err)
				return
			}
			if _, err := conn.Write(frame); err != nil {
				errs <- fmt.Errorf("write %d: %w", i, err)
			}
		}(i)
	}
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Fatalf("setup error: %v", err)
	}
	t.Cleanup(func() {
		for _, c := range conns {
			if c != nil {
				c.Close()
			}
		}
	})

	// Give the server a moment to process all the REGISTERs.
	time.Sleep(150 * time.Millisecond)

	checker := register(t, addr, testDeviceID(200), "checker")
	for i := 0; i < n; i++ {
		name := fmt.Sprintf("worker-%d", i)
		writeFrame(t, checker, protocol.TypeConnectRequest, mustEncode(t, protocol.ConnectRequest{TargetName: name}))
	}
	// A successful CONNECT_REQUEST produces no response to the requester;
	// if the Directory/SessionStore were corrupted by the concurrent
	// REGISTERs, at least one of the n lookups above would miss and
	// produce a TARGET_NOT_FOUND ERROR frame here instead.
	expectNoFrame(t, checker, 300*time.Millisecond)
}
