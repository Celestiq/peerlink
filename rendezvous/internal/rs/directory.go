// Package rs implements the PeerLink v0.1 Rendezvous Server core: the
// Directory/SessionStore data model, TCP connection handling, and message
// dispatch described in docs/WIRE_PROTOCOL.md and the project's Phase 3
// design decisions.
package rs

import (
	"sync"

	"peerlink/rendezvous/internal/protocol"
)

// Directory maps a registered device name to its device_id. Durable in
// shape — entries are independent of any live connection — even though
// the v0.1 implementation below is in-memory only. Behind an interface so
// a persistent implementation can replace it later without touching the
// rest of the RS.
type Directory interface {
	// Register upserts name -> deviceID, overwriting any prior mapping
	// for name.
	Register(name string, deviceID [protocol.DeviceIDLen]byte)
	// Lookup returns the device_id registered for name, if any.
	Lookup(name string) (deviceID [protocol.DeviceIDLen]byte, ok bool)
	// Unregister removes name's mapping, if present.
	Unregister(name string)
}

type memoryDirectory struct {
	mu      sync.RWMutex
	entries map[string][protocol.DeviceIDLen]byte
}

// NewMemoryDirectory returns an in-memory Directory implementation.
func NewMemoryDirectory() Directory {
	return &memoryDirectory{entries: make(map[string][protocol.DeviceIDLen]byte)}
}

func (d *memoryDirectory) Register(name string, deviceID [protocol.DeviceIDLen]byte) {
	d.mu.Lock()
	defer d.mu.Unlock()
	d.entries[name] = deviceID
}

func (d *memoryDirectory) Lookup(name string) ([protocol.DeviceIDLen]byte, bool) {
	d.mu.RLock()
	defer d.mu.RUnlock()
	id, ok := d.entries[name]
	return id, ok
}

func (d *memoryDirectory) Unregister(name string) {
	d.mu.Lock()
	defer d.mu.Unlock()
	delete(d.entries, name)
}
