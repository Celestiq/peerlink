package rs

import (
	"errors"
	"fmt"
	"log/slog"
	"net"
	"sync"

	"peerlink/rendezvous/internal/protocol"
)

// pendingRequest tracks a CONNECT_REQUEST awaiting the target's
// APPROVE/DENY.
type pendingRequest struct {
	requesterDeviceID [protocol.DeviceIDLen]byte
	requesterName     string
	targetDeviceID    [protocol.DeviceIDLen]byte
	targetName        string
}

// Server is the PeerLink Rendezvous Server core: TCP connection handling,
// message dispatch, and the Directory/SessionStore-backed
// register/connect-request/approve/deny flow. See docs/WIRE_PROTOCOL.md
// for the wire format and the Phase 3 design log for the behavior this
// implements.
type Server struct {
	logger   *slog.Logger
	dir      Directory
	sessions SessionStore

	mu            sync.Mutex
	requests      map[uint16]*pendingRequest
	nextRequestID uint16
}

// NewServer builds a Server around the given Directory/SessionStore.
func NewServer(logger *slog.Logger, dir Directory, sessions SessionStore) *Server {
	return &Server{
		logger:   logger,
		dir:      dir,
		sessions: sessions,
		requests: make(map[uint16]*pendingRequest),
	}
}

// Serve accepts connections from ln, handling each on its own goroutine,
// until ln is closed.
func (s *Server) Serve(ln net.Listener) error {
	for {
		conn, err := ln.Accept()
		if err != nil {
			if errors.Is(err, net.ErrClosed) {
				return nil
			}
			return err
		}
		go s.handleConn(conn)
	}
}

func (s *Server) newRequestID() uint16 {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.nextRequestID++
	return s.nextRequestID
}

func (s *Server) putRequest(id uint16, r *pendingRequest) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.requests[id] = r
}

func (s *Server) getRequest(id uint16) (*pendingRequest, bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	r, ok := s.requests[id]
	return r, ok
}

func (s *Server) deleteRequest(id uint16) {
	s.mu.Lock()
	defer s.mu.Unlock()
	delete(s.requests, id)
}

// connHandler owns the per-connection read loop, dispatch, and the
// connection's own registration state (once REGISTER has been handled).
type connHandler struct {
	srv  *Server
	conn net.Conn

	registered bool
	deviceID   [protocol.DeviceIDLen]byte
	name       string
}

func (s *Server) handleConn(conn net.Conn) {
	c := &connHandler{srv: s, conn: conn}
	s.logger.Info("connection accepted", "remote", conn.RemoteAddr().String())
	defer c.cleanup()

	buf := make([]byte, 0, 4096)
	tmp := make([]byte, 4096)
	for {
		n, err := conn.Read(tmp)
		if n > 0 {
			buf = append(buf, tmp[:n]...)
		}
		for {
			typ, payload, consumed, derr := protocol.DecodeFrame(buf)
			if derr != nil {
				if !errors.Is(derr, protocol.ErrTruncated) {
					c.closeWithError(protocol.ErrCodeMalformedPayload, derr.Error())
					return
				}
				break // need more bytes before the next frame can decode
			}
			buf = buf[consumed:]
			if !c.dispatch(typ, payload) {
				return
			}
		}
		if err != nil {
			return // EOF or read error: nothing more to do
		}
	}
}

func (c *connHandler) cleanup() {
	c.conn.Close()
	c.srv.logger.Info("connection closed", "remote", c.conn.RemoteAddr().String(), "name", c.name)
	if c.registered {
		// Only remove the session if it's still ours — a later REGISTER
		// on a different connection may have already replaced it.
		if sess, ok := c.srv.sessions.Get(c.deviceID); ok && sess.Conn == c.conn {
			c.srv.sessions.Delete(c.deviceID)
		}
	}
}

type handlerFunc func(c *connHandler, payload []byte) bool

// handlers is the MessageType -> handler dispatch table. Adding a new
// message type (e.g. a v0.1.1 auth challenge) means adding a new handler
// function and one entry here — existing handlers are untouched.
var handlers = map[protocol.Type]handlerFunc{
	protocol.TypeRegister:          (*connHandler).handleRegister,
	protocol.TypeConnectRequest:    (*connHandler).handleConnectRequest,
	protocol.TypeApprove:           (*connHandler).handleApprove,
	protocol.TypeDeny:              (*connHandler).handleDeny,
	protocol.TypeCandidateExchange: (*connHandler).handleCandidateExchange,
	protocol.TypeHeartbeat:         (*connHandler).handleHeartbeat,
}

// dispatch routes a decoded frame to its handler. Returns false if the
// connection has been (or should be) closed.
func (c *connHandler) dispatch(typ protocol.Type, payload []byte) bool {
	h, ok := handlers[typ]
	if !ok {
		c.closeWithError(protocol.ErrCodeUnknownType, fmt.Sprintf("unknown message type 0x%02x", byte(typ)))
		return false
	}
	if typ != protocol.TypeRegister && !c.registered {
		c.closeWithError(protocol.ErrCodeMalformedPayload, "message sent before REGISTER")
		return false
	}
	return h(c, payload)
}

// sendError sends an ERROR frame without closing the connection.
func (c *connHandler) sendError(code protocol.ErrorCode, message string) {
	c.srv.logger.Info("sending error", "remote", c.conn.RemoteAddr().String(), "name", c.name, "code", code, "message", message)
	payload, err := protocol.Error{Code: code, Message: message}.Encode()
	if err != nil {
		return
	}
	_, _ = c.conn.Write(mustFrame(protocol.TypeError, payload))
}

// closeWithError sends an ERROR frame and closes the connection — the
// v0.1 behavior for every protocol violation.
func (c *connHandler) closeWithError(code protocol.ErrorCode, message string) {
	c.srv.logger.Warn("protocol violation, closing connection",
		"remote", c.conn.RemoteAddr().String(), "name", c.name, "code", code, "message", message)
	c.sendError(code, message)
	c.conn.Close()
}

// protocolError classifies a protocol-package decode error into the
// matching ERROR code, sends it, and closes the connection. Always
// returns false so handlers can `return c.protocolError(err)`.
func (c *connHandler) protocolError(err error) bool {
	code := protocol.ErrCodeMalformedPayload
	if errors.Is(err, protocol.ErrNameLen) {
		code = protocol.ErrCodeNameTooLong
	}
	c.closeWithError(code, err.Error())
	return false
}

func mustFrame(typ protocol.Type, payload []byte) []byte {
	frame, err := protocol.EncodeFrame(typ, payload)
	if err != nil {
		// payload here is always RS-constructed and well within
		// MaxPayloadSize; a failure would be a programming error.
		panic(err)
	}
	return frame
}

// --- REGISTER ---

func (c *connHandler) handleRegister(payload []byte) bool {
	msg, err := protocol.DecodeRegister(payload)
	if err != nil {
		return c.protocolError(err)
	}

	if c.registered && c.name != msg.Name {
		c.srv.dir.Unregister(c.name)
	}
	if existing, ok := c.srv.sessions.Get(msg.DeviceID); ok && existing.Conn != c.conn {
		existing.Conn.Close()
	}

	c.srv.dir.Register(msg.Name, msg.DeviceID)
	c.srv.sessions.Put(msg.DeviceID, NewSession(msg.DeviceID, msg.Name, c.conn))

	c.registered = true
	c.deviceID = msg.DeviceID
	c.name = msg.Name
	c.srv.logger.Info("device registered", "name", c.name, "remote", c.conn.RemoteAddr().String())
	return true
}

// --- CONNECT_REQUEST ---

func (c *connHandler) handleConnectRequest(payload []byte) bool {
	msg, err := protocol.DecodeConnectRequest(payload)
	if err != nil {
		return c.protocolError(err)
	}

	targetID, ok := c.srv.dir.Lookup(msg.TargetName)
	if !ok {
		c.sendError(protocol.ErrCodeTargetNotFound, "target not registered")
		return true
	}
	targetSess, ok := c.srv.sessions.Get(targetID)
	if !ok {
		c.sendError(protocol.ErrCodeTargetNotFound, "target not connected")
		return true
	}

	reqID := c.srv.newRequestID()
	c.srv.putRequest(reqID, &pendingRequest{
		requesterDeviceID: c.deviceID,
		requesterName:     c.name,
		targetDeviceID:    targetID,
		targetName:        msg.TargetName,
	})

	notifyPayload, err := protocol.Notify{
		RequestID:         reqID,
		RequesterName:     c.name,
		RequesterDeviceID: c.deviceID,
	}.Encode()
	if err != nil {
		c.srv.deleteRequest(reqID)
		c.sendError(protocol.ErrCodeMalformedPayload, "internal error building NOTIFY")
		return true
	}
	if err := targetSess.Send(protocol.TypeNotify, notifyPayload); err != nil {
		c.srv.deleteRequest(reqID)
		c.sendError(protocol.ErrCodeTargetNotFound, "target unreachable")
		return true
	}
	c.srv.logger.Info("connect request", "request_id", reqID, "requester", c.name, "target", msg.TargetName)
	return true
}

// --- APPROVE / DENY ---

func (c *connHandler) handleApprove(payload []byte) bool {
	msg, err := protocol.DecodeApprove(payload)
	if err != nil {
		return c.protocolError(err)
	}
	return c.resolveRequest(msg.RequestID, true)
}

func (c *connHandler) handleDeny(payload []byte) bool {
	msg, err := protocol.DecodeDeny(payload)
	if err != nil {
		return c.protocolError(err)
	}
	return c.resolveRequest(msg.RequestID, false)
}

// resolveRequest looks up a pending request by id, verifying this
// connection is its target, then either relays candidates (approve) or
// simply drops it (deny). request_id must match a pending request the
// caller is the target of, or it's a protocol violation.
func (c *connHandler) resolveRequest(id uint16, approve bool) bool {
	req, ok := c.srv.getRequest(id)
	if !ok || req.targetDeviceID != c.deviceID {
		c.closeWithError(protocol.ErrCodeUnknownRequestID, "no matching pending request")
		return false
	}
	c.srv.deleteRequest(id)
	c.srv.logger.Info("connect request resolved", "request_id", id, "requester", req.requesterName, "target", req.targetName, "approved", approve)

	if !approve {
		return true
	}

	requesterSess, reqOK := c.srv.sessions.Get(req.requesterDeviceID)
	targetSess, tgtOK := c.srv.sessions.Get(req.targetDeviceID)
	if reqOK && tgtOK {
		// Recorded beyond this func's lifetime (the pending request itself
		// is deleted above) so handleCandidateExchange can still relay a
		// batch that arrives later in the connection, once each side's
		// pendingRequest-less session can no longer resolve who its peer
		// is any other way.
		requesterSess.SetPeer(req.targetDeviceID)
		targetSess.SetPeer(req.requesterDeviceID)
		relayCandidates(id, requesterSess, targetSess) // A's candidates -> B
		relayCandidates(id, targetSess, requesterSess) // B's candidates -> A
	}
	return true
}

func relayCandidates(requestID uint16, from, to *Session) {
	ufrag, pwd := from.IceCredentials()
	payload, err := protocol.CandidateExchange{
		RequestID:  requestID,
		IceUfrag:   ufrag,
		IcePwd:     pwd,
		Candidates: from.Candidates(),
	}.Encode()
	if err != nil {
		return
	}
	_ = to.Send(protocol.TypeCandidateExchange, payload)
}

// --- CANDIDATE_EXCHANGE ---

func (c *connHandler) handleCandidateExchange(payload []byte) bool {
	msg, err := protocol.DecodeCandidateExchange(payload)
	if err != nil {
		return c.protocolError(err)
	}
	// request_id is otherwise unused in v0.1 (docs/WIRE_PROTOCOL.md
	// Decision 2) — the requester has no message that ever tells it the
	// RS-assigned id, so it cannot be validated here. Candidates are
	// simply stored against the sender's own session.
	sess, ok := c.srv.sessions.Get(c.deviceID)
	if !ok {
		return true // registered connections always have a session; defensive no-op
	}
	sess.AddCandidates(msg.Candidates)
	sess.SetIceCredentials(msg.IceUfrag, msg.IcePwd)

	// resolveRequest's relay only captures a snapshot at APPROVE time —
	// typically empty, since the target auto-approves before either side
	// has finished ICE candidate gathering (up to 5s). Relay this batch
	// straight to the paired peer too (if the pairing is known and that
	// peer is still connected), so candidates gathered after approval
	// actually reach the other side instead of only ever being stored
	// server-side. ice_ufrag/ice_pwd ride along the same way, since the
	// receiver needs them to unfreeze candidate pairs
	// (juice_set_remote_description()) regardless of which relay path
	// delivers them.
	if peerID, ok := sess.Peer(); ok {
		if peerSess, ok := c.srv.sessions.Get(peerID); ok {
			relayPayload, err := protocol.CandidateExchange{
				RequestID:  msg.RequestID,
				IceUfrag:   msg.IceUfrag,
				IcePwd:     msg.IcePwd,
				Candidates: msg.Candidates,
			}.Encode()
			if err == nil {
				_ = peerSess.Send(protocol.TypeCandidateExchange, relayPayload)
			}
		}
	}
	return true
}

// --- HEARTBEAT ---

func (c *connHandler) handleHeartbeat(payload []byte) bool {
	if _, err := protocol.DecodeHeartbeat(payload); err != nil {
		return c.protocolError(err)
	}
	return true // no-op in v0.1: no ack, no timeout enforcement
}
