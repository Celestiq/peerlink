package protocol

import (
	"bytes"
	"errors"
	"strings"
	"testing"
)

func deviceID(b byte) [DeviceIDLen]byte {
	var id [DeviceIDLen]byte
	for i := range id {
		id[i] = b
	}
	return id
}

// --- Framing ---

func TestEncodeDecodeFrame_RoundTrip(t *testing.T) {
	cases := []struct {
		name    string
		typ     Type
		payload []byte
	}{
		{"empty payload", TypeHeartbeat, nil},
		{"small payload", TypeApprove, []byte{0x00, 0x01}},
		{"max payload", TypeCandidateExchange, bytes.Repeat([]byte{0xAB}, MaxPayloadSize)},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			frame, err := EncodeFrame(tc.typ, tc.payload)
			if err != nil {
				t.Fatalf("EncodeFrame: %v", err)
			}
			typ, payload, consumed, err := DecodeFrame(frame)
			if err != nil {
				t.Fatalf("DecodeFrame: %v", err)
			}
			if typ != tc.typ {
				t.Errorf("type = %v, want %v", typ, tc.typ)
			}
			if !bytes.Equal(payload, tc.payload) {
				t.Errorf("payload mismatch: got %d bytes, want %d bytes", len(payload), len(tc.payload))
			}
			if consumed != len(frame) {
				t.Errorf("consumed = %d, want %d", consumed, len(frame))
			}
		})
	}
}

func TestEncodeFrame_TooLarge(t *testing.T) {
	_, err := EncodeFrame(TypeHeartbeat, bytes.Repeat([]byte{0}, MaxPayloadSize+1))
	if !errors.Is(err, ErrMessageTooLarge) {
		t.Fatalf("err = %v, want ErrMessageTooLarge", err)
	}
}

func TestDecodeFrame_Truncated(t *testing.T) {
	cases := [][]byte{
		nil,
		{0x00},
		{0x00, 0x05, 0x01}, // declares 5 bytes, only has 1
	}
	for _, buf := range cases {
		_, _, _, err := DecodeFrame(buf)
		if !errors.Is(err, ErrTruncated) {
			t.Errorf("buf=%v: err = %v, want ErrTruncated", buf, err)
		}
	}
}

func TestDecodeFrame_Empty(t *testing.T) {
	_, _, _, err := DecodeFrame([]byte{0x00, 0x00})
	if !errors.Is(err, ErrEmptyFrame) {
		t.Fatalf("err = %v, want ErrEmptyFrame", err)
	}
}

func TestDecodeFrame_MultipleFramesInBuffer(t *testing.T) {
	f1, _ := EncodeFrame(TypeApprove, encodeRequestID(1))
	f2, _ := EncodeFrame(TypeDeny, encodeRequestID(2))
	buf := append(append([]byte{}, f1...), f2...)

	typ, payload, n, err := DecodeFrame(buf)
	if err != nil || typ != TypeApprove {
		t.Fatalf("first frame: typ=%v err=%v", typ, err)
	}
	buf = buf[n:]
	typ, payload, _, err = DecodeFrame(buf)
	if err != nil || typ != TypeDeny {
		t.Fatalf("second frame: typ=%v err=%v", typ, err)
	}
	if id, _ := decodeRequestID(payload); id != 2 {
		t.Fatalf("second frame request id = %d, want 2", id)
	}
}

// --- REGISTER ---

func TestRegister_RoundTrip(t *testing.T) {
	m := Register{DeviceID: deviceID(0x42), Name: "device-a"}
	payload, err := m.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	got, err := DecodeRegister(payload)
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got != m {
		t.Errorf("got %+v, want %+v", got, m)
	}
}

func TestRegister_NameTooLong(t *testing.T) {
	m := Register{DeviceID: deviceID(1), Name: strings.Repeat("x", MaxNameLen+1)}
	if _, err := m.Encode(); !errors.Is(err, ErrNameLen) {
		t.Fatalf("err = %v, want ErrNameLen", err)
	}
}

func TestRegister_NameEmpty(t *testing.T) {
	m := Register{DeviceID: deviceID(1), Name: ""}
	if _, err := m.Encode(); !errors.Is(err, ErrNameLen) {
		t.Fatalf("err = %v, want ErrNameLen", err)
	}
}

func TestDecodeRegister_TruncatedDeviceID(t *testing.T) {
	_, err := DecodeRegister(make([]byte, DeviceIDLen-1))
	if !errors.Is(err, ErrTruncated) {
		t.Fatalf("err = %v, want ErrTruncated", err)
	}
}

func TestDecodeRegister_TrailingBytes(t *testing.T) {
	m := Register{DeviceID: deviceID(1), Name: "a"}
	payload, _ := m.Encode()
	payload = append(payload, 0xFF)
	if _, err := DecodeRegister(payload); !errors.Is(err, ErrTrailingBytes) {
		t.Fatalf("err = %v, want ErrTrailingBytes", err)
	}
}

func TestDecodeRegister_NameLenExceedsMax(t *testing.T) {
	payload := append(make([]byte, DeviceIDLen), 200) // name length byte = 200
	if _, err := DecodeRegister(payload); !errors.Is(err, ErrNameLen) {
		t.Fatalf("err = %v, want ErrNameLen", err)
	}
}

// --- CONNECT_REQUEST ---

func TestConnectRequest_RoundTrip(t *testing.T) {
	m := ConnectRequest{TargetName: "device-b"}
	payload, err := m.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	got, err := DecodeConnectRequest(payload)
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got != m {
		t.Errorf("got %+v, want %+v", got, m)
	}
}

// --- NOTIFY ---

func TestNotify_RoundTrip(t *testing.T) {
	m := Notify{RequestID: 0xBEEF, RequesterName: "device-a", RequesterDeviceID: deviceID(7)}
	payload, err := m.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	got, err := DecodeNotify(payload)
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got != m {
		t.Errorf("got %+v, want %+v", got, m)
	}
}

func TestDecodeNotify_TruncatedDeviceID(t *testing.T) {
	m := Notify{RequestID: 1, RequesterName: "a", RequesterDeviceID: deviceID(1)}
	payload, _ := m.Encode()
	payload = payload[:len(payload)-1] // chop last byte of device id
	if _, err := DecodeNotify(payload); !errors.Is(err, ErrTruncated) {
		t.Fatalf("err = %v, want ErrTruncated", err)
	}
}

// --- APPROVE / DENY ---

func TestApproveDeny_RoundTrip(t *testing.T) {
	a, err := DecodeApprove(Approve{RequestID: 42}.Encode())
	if err != nil || a.RequestID != 42 {
		t.Fatalf("approve: got %+v, err %v", a, err)
	}
	d, err := DecodeDeny(Deny{RequestID: 99}.Encode())
	if err != nil || d.RequestID != 99 {
		t.Fatalf("deny: got %+v, err %v", d, err)
	}
}

func TestDecodeApprove_Truncated(t *testing.T) {
	if _, err := DecodeApprove([]byte{0x01}); !errors.Is(err, ErrTruncated) {
		t.Fatalf("err = %v, want ErrTruncated", err)
	}
}

func TestDecodeApprove_TrailingBytes(t *testing.T) {
	if _, err := DecodeApprove([]byte{0x00, 0x01, 0x02}); !errors.Is(err, ErrTrailingBytes) {
		t.Fatalf("err = %v, want ErrTrailingBytes", err)
	}
}

// --- CANDIDATE_EXCHANGE ---

func TestCandidateExchange_RoundTrip(t *testing.T) {
	candidateCases := [][]string{
		nil,
		{"candidate:1 1 UDP 2130706431 192.0.2.1 4000 typ host"},
		{"candidate:1 ...", "candidate:2 ...", "candidate:3 ..."},
	}
	credCases := []struct {
		name       string
		ufrag, pwd string
	}{
		{"empty", "", ""},
		{"short ascii", "abcd", "12345678901234567890"},
		{"exactly max", strings.Repeat("u", MaxIceCredentialLen), strings.Repeat("p", MaxIceCredentialLen)},
	}
	for _, candidates := range candidateCases {
		for _, cc := range credCases {
			m := CandidateExchange{RequestID: 5, IceUfrag: cc.ufrag, IcePwd: cc.pwd, Candidates: candidates}
			payload, err := m.Encode()
			if err != nil {
				t.Fatalf("candidates=%v creds=%s: Encode: %v", candidates, cc.name, err)
			}
			got, err := DecodeCandidateExchange(payload)
			if err != nil {
				t.Fatalf("candidates=%v creds=%s: Decode: %v", candidates, cc.name, err)
			}
			if got.RequestID != m.RequestID || len(got.Candidates) != len(m.Candidates) {
				t.Fatalf("candidates=%v creds=%s: got %+v, want %+v", candidates, cc.name, got, m)
			}
			if got.IceUfrag != m.IceUfrag {
				t.Errorf("creds=%s: IceUfrag got %q, want %q", cc.name, got.IceUfrag, m.IceUfrag)
			}
			if got.IcePwd != m.IcePwd {
				t.Errorf("creds=%s: IcePwd got %q, want %q", cc.name, got.IcePwd, m.IcePwd)
			}
			for i := range m.Candidates {
				if got.Candidates[i] != m.Candidates[i] {
					t.Errorf("candidate %d: got %q, want %q", i, got.Candidates[i], m.Candidates[i])
				}
			}
		}
	}
}

func TestCandidateExchange_IceCredentialsEmptyValid(t *testing.T) {
	// Unlike a name field, zero-length ice_ufrag/ice_pwd is valid.
	m := CandidateExchange{RequestID: 1, IceUfrag: "", IcePwd: ""}
	payload, err := m.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	got, err := DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got.IceUfrag != "" || got.IcePwd != "" {
		t.Errorf("got IceUfrag=%q IcePwd=%q, want both empty", got.IceUfrag, got.IcePwd)
	}
}

func TestCandidateExchange_IceUfragTooLong(t *testing.T) {
	m := CandidateExchange{RequestID: 1, IceUfrag: strings.Repeat("u", MaxIceCredentialLen+1)}
	if _, err := m.Encode(); !errors.Is(err, ErrIceCredentialLen) {
		t.Fatalf("err = %v, want ErrIceCredentialLen", err)
	}
}

func TestCandidateExchange_IcePwdTooLong(t *testing.T) {
	m := CandidateExchange{RequestID: 1, IcePwd: strings.Repeat("p", MaxIceCredentialLen+1)}
	if _, err := m.Encode(); !errors.Is(err, ErrIceCredentialLen) {
		t.Fatalf("err = %v, want ErrIceCredentialLen", err)
	}
}

func TestDecodeCandidateExchange_IceUfragLenExceedsMax(t *testing.T) {
	// request_id (2B) + ice_ufrag length-prefix byte = 65 (> MaxIceCredentialLen).
	payload := []byte{0x00, 0x01, 65}
	if _, err := DecodeCandidateExchange(payload); !errors.Is(err, ErrIceCredentialLen) {
		t.Fatalf("err = %v, want ErrIceCredentialLen", err)
	}
}

func TestDecodeCandidateExchange_IcePwdLenExceedsMax(t *testing.T) {
	// request_id (2B) + ice_ufrag="" (1B len=0) + ice_pwd length-prefix byte = 65.
	payload := []byte{0x00, 0x01, 0x00, 65}
	if _, err := DecodeCandidateExchange(payload); !errors.Is(err, ErrIceCredentialLen) {
		t.Fatalf("err = %v, want ErrIceCredentialLen", err)
	}
}

func TestDecodeCandidateExchange_IceUfragTruncated(t *testing.T) {
	// request_id (2B) + ice_ufrag declares length 5 but only 2 bytes follow.
	payload := []byte{0x00, 0x01, 0x05, 'a', 'b'}
	if _, err := DecodeCandidateExchange(payload); !errors.Is(err, ErrTruncated) {
		t.Fatalf("err = %v, want ErrTruncated", err)
	}
}

func TestDecodeCandidateExchange_IcePwdTruncated(t *testing.T) {
	// request_id (2B) + a valid, fully-present ice_ufrag="ab" (2B), then
	// ice_pwd declares length 5 but only 1 byte follows.
	payload := []byte{0x00, 0x01, 0x02, 'a', 'b', 0x05, 'x'}
	if _, err := DecodeCandidateExchange(payload); !errors.Is(err, ErrTruncated) {
		t.Fatalf("err = %v, want ErrTruncated", err)
	}
}

func TestDecodeCandidateExchange_FieldOrdering(t *testing.T) {
	// Hand-built payload proving the decode order is request_id -> ice_ufrag
	// -> ice_pwd -> count -> candidates: distinct-length ufrag/pwd strings
	// mean any other read order would misassign or misparse the fields.
	payload := []byte{
		0x00, 0x05, // request_id = 5
		0x02, 'a', 'b', // ice_ufrag = "ab"
		0x03, 'c', 'd', 'e', // ice_pwd = "cde"
		0x00, // count = 0
	}
	got, err := DecodeCandidateExchange(payload)
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got.RequestID != 5 {
		t.Errorf("RequestID = %d, want 5", got.RequestID)
	}
	if got.IceUfrag != "ab" {
		t.Errorf("IceUfrag = %q, want %q", got.IceUfrag, "ab")
	}
	if got.IcePwd != "cde" {
		t.Errorf("IcePwd = %q, want %q", got.IcePwd, "cde")
	}
	if len(got.Candidates) != 0 {
		t.Errorf("Candidates = %v, want none", got.Candidates)
	}
}

func TestDecodeCandidateExchange_CountExceedsPayload(t *testing.T) {
	// request_id (2B) + empty ice_ufrag/ice_pwd (1B each) + count=3, but zero
	// candidates actually present.
	payload := []byte{0x00, 0x01, 0x00, 0x00, 0x03}
	if _, err := DecodeCandidateExchange(payload); !errors.Is(err, ErrTruncated) {
		t.Fatalf("err = %v, want ErrTruncated", err)
	}
}

func TestDecodeCandidateExchange_TrailingBytes(t *testing.T) {
	m := CandidateExchange{RequestID: 1, IceUfrag: "ufrag1", IcePwd: "pwd1", Candidates: []string{"a"}}
	payload, _ := m.Encode()
	payload = append(payload, 0xFF)
	if _, err := DecodeCandidateExchange(payload); !errors.Is(err, ErrTrailingBytes) {
		t.Fatalf("err = %v, want ErrTrailingBytes", err)
	}
}

// --- HEARTBEAT ---

func TestHeartbeat_RoundTripEmpty(t *testing.T) {
	m := Heartbeat{}
	got, err := DecodeHeartbeat(m.Encode())
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got.Nonce != nil {
		t.Errorf("got nonce %v, want nil", got.Nonce)
	}
}

func TestHeartbeat_RoundTripWithNonce(t *testing.T) {
	n := uint32(0xCAFEBABE)
	m := Heartbeat{Nonce: &n}
	got, err := DecodeHeartbeat(m.Encode())
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got.Nonce == nil || *got.Nonce != n {
		t.Errorf("got nonce %v, want %d", got.Nonce, n)
	}
}

func TestDecodeHeartbeat_InvalidLength(t *testing.T) {
	for _, l := range []int{1, 2, 3, 5} {
		if _, err := DecodeHeartbeat(make([]byte, l)); !errors.Is(err, ErrInvalidHeartbeat) {
			t.Errorf("len=%d: err = %v, want ErrInvalidHeartbeat", l, err)
		}
	}
}

// --- ERROR ---

func TestError_RoundTrip(t *testing.T) {
	m := Error{Code: ErrCodeMalformedPayload, Message: "bad frame"}
	payload, err := m.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	got, err := DecodeError(payload)
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got != m {
		t.Errorf("got %+v, want %+v", got, m)
	}
}

func TestError_RoundTrip_EmptyMessage(t *testing.T) {
	// Unlike a name field, a zero-length message is valid for ERROR.
	m := Error{Code: ErrCodeTargetNotFound, Message: ""}
	payload, err := m.Encode()
	if err != nil {
		t.Fatalf("Encode: %v", err)
	}
	got, err := DecodeError(payload)
	if err != nil {
		t.Fatalf("Decode: %v", err)
	}
	if got != m {
		t.Errorf("got %+v, want %+v", got, m)
	}
}

func TestError_AllStarterCodesRoundTrip(t *testing.T) {
	codes := []ErrorCode{
		ErrCodeUnknownType,
		ErrCodeMalformedPayload,
		ErrCodeNameTooLong,
		ErrCodeUnknownRequestID,
		ErrCodeTargetNotFound,
	}
	for _, code := range codes {
		m := Error{Code: code, Message: "detail"}
		payload, err := m.Encode()
		if err != nil {
			t.Fatalf("code %v: Encode: %v", code, err)
		}
		got, err := DecodeError(payload)
		if err != nil {
			t.Fatalf("code %v: Decode: %v", code, err)
		}
		if got.Code != code {
			t.Errorf("code %v: got %v", code, got.Code)
		}
	}
}

func TestDecodeError_Truncated(t *testing.T) {
	cases := [][]byte{
		nil,                                     // no bytes at all
		{byte(ErrCodeUnknownType)},              // code only, missing message length byte
		{byte(ErrCodeUnknownType), 5, 'a', 'b'}, // message length says 5, only 2 bytes present
	}
	for _, payload := range cases {
		if _, err := DecodeError(payload); !errors.Is(err, ErrTruncated) {
			t.Errorf("payload=%v: err = %v, want ErrTruncated", payload, err)
		}
	}
}

func TestDecodeError_TrailingBytes(t *testing.T) {
	m := Error{Code: ErrCodeMalformedPayload, Message: "x"}
	payload, _ := m.Encode()
	payload = append(payload, 0xFF)
	if _, err := DecodeError(payload); !errors.Is(err, ErrTrailingBytes) {
		t.Fatalf("err = %v, want ErrTrailingBytes", err)
	}
}
