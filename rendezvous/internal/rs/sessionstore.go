package rs

import (
	"net"
	"sync"

	"peerlink/rendezvous/internal/protocol"
)

// Session is a device's live connection to the RS, plus whatever ICE
// candidates it has submitted (via CANDIDATE_EXCHANGE) during this
// connection's lifetime. Ephemeral: it exists only as long as the
// connection is open.
type Session struct {
	DeviceID [protocol.DeviceIDLen]byte
	Name     string
	Conn     net.Conn

	mu         sync.Mutex
	candidates []string
}

// NewSession wraps a live connection as a Session with no candidates yet.
func NewSession(deviceID [protocol.DeviceIDLen]byte, name string, conn net.Conn) *Session {
	return &Session{DeviceID: deviceID, Name: name, Conn: conn}
}

// AddCandidates appends a batch to the session's accumulated candidates.
func (s *Session) AddCandidates(candidates []string) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.candidates = append(s.candidates, candidates...)
}

// Candidates returns a snapshot of everything accumulated so far.
func (s *Session) Candidates() []string {
	s.mu.Lock()
	defer s.mu.Unlock()
	out := make([]string, len(s.candidates))
	copy(out, s.candidates)
	return out
}

// Send frames and writes typ/payload to this session's connection. Safe
// for concurrent use — e.g. one goroutine relaying to this session's peer
// while another is actively reading/handling this session's own conn.
func (s *Session) Send(typ protocol.Type, payload []byte) error {
	frame, err := protocol.EncodeFrame(typ, payload)
	if err != nil {
		return err
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	_, err = s.Conn.Write(frame)
	return err
}

// SessionStore maps a device_id to its live Session. Entries are
// ephemeral — present only while that device holds an open connection.
// Behind an interface so a persistent implementation can replace it later
// without touching the rest of the RS.
type SessionStore interface {
	// Put inserts or replaces the session for deviceID.
	Put(deviceID [protocol.DeviceIDLen]byte, sess *Session)
	// Get returns the live session for deviceID, if any.
	Get(deviceID [protocol.DeviceIDLen]byte) (*Session, bool)
	// Delete removes deviceID's session, if present.
	Delete(deviceID [protocol.DeviceIDLen]byte)
}

type memorySessionStore struct {
	mu       sync.RWMutex
	sessions map[[protocol.DeviceIDLen]byte]*Session
}

// NewMemorySessionStore returns an in-memory SessionStore implementation.
func NewMemorySessionStore() SessionStore {
	return &memorySessionStore{sessions: make(map[[protocol.DeviceIDLen]byte]*Session)}
}

func (s *memorySessionStore) Put(deviceID [protocol.DeviceIDLen]byte, sess *Session) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.sessions[deviceID] = sess
}

func (s *memorySessionStore) Get(deviceID [protocol.DeviceIDLen]byte) (*Session, bool) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	sess, ok := s.sessions[deviceID]
	return sess, ok
}

func (s *memorySessionStore) Delete(deviceID [protocol.DeviceIDLen]byte) {
	s.mu.Lock()
	defer s.mu.Unlock()
	delete(s.sessions, deviceID)
}
