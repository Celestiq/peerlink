package rs

import (
	"testing"

	"peerlink/rendezvous/internal/protocol"
)

// testDeviceID builds a [DeviceIDLen]byte filled with b, for readable
// fixtures across this package's test files.
func testDeviceID(b byte) [protocol.DeviceIDLen]byte {
	var id [protocol.DeviceIDLen]byte
	for i := range id {
		id[i] = b
	}
	return id
}

func TestMemoryDirectory_RegisterAndLookup(t *testing.T) {
	d := NewMemoryDirectory()
	id := testDeviceID(1)
	d.Register("alice", id)

	got, ok := d.Lookup("alice")
	if !ok {
		t.Fatalf("Lookup(%q): not found", "alice")
	}
	if got != id {
		t.Errorf("Lookup(%q) = %v, want %v", "alice", got, id)
	}
}

func TestMemoryDirectory_LookupMiss(t *testing.T) {
	d := NewMemoryDirectory()
	if _, ok := d.Lookup("nobody"); ok {
		t.Errorf("Lookup(%q): expected miss, got hit", "nobody")
	}
}

func TestMemoryDirectory_ReRegisterOverwrites(t *testing.T) {
	d := NewMemoryDirectory()
	const name = "alice"
	d.Register(name, testDeviceID(1))
	d.Register(name, testDeviceID(2))

	got, ok := d.Lookup(name)
	if !ok {
		t.Fatalf("Lookup(%q): not found", name)
	}
	if want := testDeviceID(2); got != want {
		t.Errorf("Lookup(%q) = %v, want %v (last write should win)", name, got, want)
	}
}
