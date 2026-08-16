package rs

import (
	"net"
	"reflect"
	"testing"
)

func TestMemorySessionStore_PutAndGet(t *testing.T) {
	store := NewMemorySessionStore()
	id := testDeviceID(1)
	conn, peer := net.Pipe()
	defer conn.Close()
	defer peer.Close()

	sess := NewSession(id, "alice", conn)
	sess.AddCandidates([]string{"cand1", "cand2"})
	store.Put(id, sess)

	got, ok := store.Get(id)
	if !ok {
		t.Fatalf("Get: not found")
	}
	if got.Conn != conn {
		t.Errorf("Get: Conn mismatch")
	}
	want := []string{"cand1", "cand2"}
	if !reflect.DeepEqual(got.Candidates(), want) {
		t.Errorf("Candidates() = %v, want %v", got.Candidates(), want)
	}
}

func TestMemorySessionStore_GetMiss(t *testing.T) {
	store := NewMemorySessionStore()
	if _, ok := store.Get(testDeviceID(9)); ok {
		t.Errorf("Get: expected miss, got hit")
	}
}

func TestSession_AddCandidatesAccumulates(t *testing.T) {
	conn, peer := net.Pipe()
	defer conn.Close()
	defer peer.Close()

	sess := NewSession(testDeviceID(1), "alice", conn)
	sess.AddCandidates([]string{"a"})
	sess.AddCandidates([]string{"b", "c"})

	got := sess.Candidates()
	want := []string{"a", "b", "c"}
	if !reflect.DeepEqual(got, want) {
		t.Errorf("Candidates() = %v, want %v (batches should accumulate, not overwrite)", got, want)
	}
}

func TestSession_IceCredentials_RoundTrip(t *testing.T) {
	conn, peer := net.Pipe()
	defer conn.Close()
	defer peer.Close()

	sess := NewSession(testDeviceID(1), "alice", conn)
	sess.SetIceCredentials("ufrag1", "pwd1")

	gotUfrag, gotPwd := sess.IceCredentials()
	if gotUfrag != "ufrag1" || gotPwd != "pwd1" {
		t.Errorf("IceCredentials() = (%q, %q), want (%q, %q)", gotUfrag, gotPwd, "ufrag1", "pwd1")
	}
}

func TestSession_IceCredentials_SecondCallReplaces(t *testing.T) {
	conn, peer := net.Pipe()
	defer conn.Close()
	defer peer.Close()

	sess := NewSession(testDeviceID(1), "alice", conn)
	sess.SetIceCredentials("ufrag1", "pwd1")
	sess.SetIceCredentials("ufrag2", "pwd2")

	gotUfrag, gotPwd := sess.IceCredentials()
	if gotUfrag != "ufrag2" || gotPwd != "pwd2" {
		t.Errorf("IceCredentials() = (%q, %q), want (%q, %q) (should replace, not accumulate)", gotUfrag, gotPwd, "ufrag2", "pwd2")
	}
}

func TestSession_IceCredentials_EmptyBeforeAnyCall(t *testing.T) {
	conn, peer := net.Pipe()
	defer conn.Close()
	defer peer.Close()

	sess := NewSession(testDeviceID(1), "alice", conn)
	gotUfrag, gotPwd := sess.IceCredentials()
	if gotUfrag != "" || gotPwd != "" {
		t.Errorf("IceCredentials() before any SetIceCredentials = (%q, %q), want (\"\", \"\")", gotUfrag, gotPwd)
	}
}

func TestMemorySessionStore_ReplaceReflectedInLookup(t *testing.T) {
	store := NewMemorySessionStore()
	id := testDeviceID(1)
	conn1, peer1 := net.Pipe()
	defer conn1.Close()
	defer peer1.Close()
	conn2, peer2 := net.Pipe()
	defer conn2.Close()
	defer peer2.Close()

	store.Put(id, NewSession(id, "alice", conn1))
	store.Put(id, NewSession(id, "alice-reconnected", conn2)) // e.g. reconnect

	got, ok := store.Get(id)
	if !ok {
		t.Fatalf("Get: not found after replace")
	}
	if got.Conn != conn2 {
		t.Errorf("Get: returned stale session after replace, want the second Put's connection")
	}
}

func TestMemorySessionStore_DeleteReflectedInLookup(t *testing.T) {
	store := NewMemorySessionStore()
	id := testDeviceID(1)
	conn, peer := net.Pipe()
	defer conn.Close()
	defer peer.Close()

	store.Put(id, NewSession(id, "alice", conn))
	store.Delete(id) // e.g. disconnect

	if _, ok := store.Get(id); ok {
		t.Errorf("Get: expected miss after Delete, got hit")
	}
}
