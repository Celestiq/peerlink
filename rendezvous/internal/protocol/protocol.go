// Package protocol implements the PeerLink v0.1 wire protocol: framing and
// message encode/decode for the RS<->device control channel.
//
// See docs/WIRE_PROTOCOL.md for the full spec. This package is the
// authoritative Go implementation of that spec; the C mirror lives in
// components/peerlink/{include,src}/peerlink_protocol.{h,c}.
package protocol

import (
	"encoding/binary"
	"errors"
	"fmt"
)

// Type is the 1-byte message type enum.
type Type byte

const (
	TypeRegister          Type = 0x01
	TypeConnectRequest    Type = 0x02
	TypeNotify            Type = 0x03
	TypeApprove           Type = 0x04
	TypeDeny              Type = 0x05
	TypeCandidateExchange Type = 0x06
	TypeHeartbeat         Type = 0x07
	TypeError             Type = 0x08
)

// ErrorCode is the 1-byte error_code enum carried in an ERROR payload.
type ErrorCode byte

const (
	ErrCodeUnknownType      ErrorCode = 0x01
	ErrCodeMalformedPayload ErrorCode = 0x02
	ErrCodeNameTooLong      ErrorCode = 0x03
	ErrCodeUnknownRequestID ErrorCode = 0x04
	ErrCodeTargetNotFound   ErrorCode = 0x05
)

const (
	// MaxMessageSize is the max byte count of type+payload combined —
	// the full range of the uint16 frame length field.
	MaxMessageSize = 65535
	// MaxPayloadSize is MaxMessageSize minus the 1-byte type field.
	MaxPayloadSize = MaxMessageSize - 1

	DeviceIDLen = 32

	MinNameLen = 1
	MaxNameLen = 32

	// MaxErrorMessageLen is the max length of an ERROR message string —
	// 1-byte length prefix, but (unlike names) 0 is a valid length.
	MaxErrorMessageLen = 255

	// MaxIceCredentialLen is the max length of CANDIDATE_EXCHANGE's
	// ice_ufrag/ice_pwd fields — 1-byte length prefix, 0 is valid (same
	// "empty allowed" style as MaxErrorMessageLen), bounded to 64 rather
	// than 255 since real libjuice-generated values are 4/22 bytes.
	MaxIceCredentialLen = 64
)

var (
	ErrEmptyFrame        = errors.New("protocol: frame length is zero")
	ErrMessageTooLarge   = errors.New("protocol: message exceeds max size")
	ErrTruncated         = errors.New("protocol: buffer shorter than declared length")
	ErrTrailingBytes     = errors.New("protocol: unconsumed bytes after decoding payload")
	ErrNameLen           = errors.New("protocol: name length out of range 1..32")
	ErrInvalidHeartbeat  = errors.New("protocol: heartbeat payload must be 0 or 4 bytes")
	ErrTooManyCandidates = errors.New("protocol: candidate count exceeds byte 0..255 range or payload")
	ErrMessageLen        = errors.New("protocol: error message exceeds 255 bytes")
	ErrIceCredentialLen  = errors.New("protocol: ice_ufrag/ice_pwd exceeds 64 bytes")
)

// --- Framing ---

// EncodeFrame returns the wire bytes for a frame: 2B length + type + payload.
func EncodeFrame(typ Type, payload []byte) ([]byte, error) {
	if len(payload) > MaxPayloadSize {
		return nil, fmt.Errorf("%w: payload %d bytes, max %d", ErrMessageTooLarge, len(payload), MaxPayloadSize)
	}
	msgLen := 1 + len(payload)

	buf := make([]byte, 2+msgLen)
	binary.BigEndian.PutUint16(buf[0:2], uint16(msgLen))
	buf[2] = byte(typ)
	copy(buf[3:], payload)
	return buf, nil
}

// DecodeFrame parses a single frame from the front of buf.
// Returns the message type, the payload slice (a sub-slice of buf, not
// copied), and the total number of bytes consumed from buf.
func DecodeFrame(buf []byte) (typ Type, payload []byte, consumed int, err error) {
	if len(buf) < 2 {
		return 0, nil, 0, ErrTruncated
	}
	msgLen := binary.BigEndian.Uint16(buf[0:2])
	if msgLen == 0 {
		return 0, nil, 0, ErrEmptyFrame
	}
	total := 2 + int(msgLen)
	if len(buf) < total {
		return 0, nil, 0, ErrTruncated
	}
	typ = Type(buf[2])
	payload = buf[3:total]
	return typ, payload, total, nil
}

// --- Length-prefixed strings ---

// putName appends a 1-byte-length-prefixed name to buf. Caller validates
// len(name) is in range first.
func putName(buf []byte, name string) []byte {
	buf = append(buf, byte(len(name)))
	buf = append(buf, name...)
	return buf
}

func validateName(name string) error {
	if len(name) < MinNameLen || len(name) > MaxNameLen {
		return fmt.Errorf("%w: got %d", ErrNameLen, len(name))
	}
	return nil
}

// getName reads a 1-byte-length-prefixed name from the front of buf.
// Returns the name and the number of bytes consumed.
func getName(buf []byte) (name string, consumed int, err error) {
	if len(buf) < 1 {
		return "", 0, ErrTruncated
	}
	n := int(buf[0])
	if n < MinNameLen || n > MaxNameLen {
		return "", 0, fmt.Errorf("%w: got %d", ErrNameLen, n)
	}
	if len(buf) < 1+n {
		return "", 0, ErrTruncated
	}
	return string(buf[1 : 1+n]), 1 + n, nil
}

// --- REGISTER ---

type Register struct {
	DeviceID [DeviceIDLen]byte
	Name     string
}

func (m Register) Encode() ([]byte, error) {
	if err := validateName(m.Name); err != nil {
		return nil, err
	}
	buf := make([]byte, 0, DeviceIDLen+1+len(m.Name))
	buf = append(buf, m.DeviceID[:]...)
	buf = putName(buf, m.Name)
	return buf, nil
}

func DecodeRegister(payload []byte) (Register, error) {
	if len(payload) < DeviceIDLen {
		return Register{}, ErrTruncated
	}
	var m Register
	copy(m.DeviceID[:], payload[:DeviceIDLen])
	name, n, err := getName(payload[DeviceIDLen:])
	if err != nil {
		return Register{}, err
	}
	if DeviceIDLen+n != len(payload) {
		return Register{}, ErrTrailingBytes
	}
	m.Name = name
	return m, nil
}

// --- CONNECT_REQUEST ---

type ConnectRequest struct {
	TargetName string
}

func (m ConnectRequest) Encode() ([]byte, error) {
	if err := validateName(m.TargetName); err != nil {
		return nil, err
	}
	return putName(nil, m.TargetName), nil
}

func DecodeConnectRequest(payload []byte) (ConnectRequest, error) {
	name, n, err := getName(payload)
	if err != nil {
		return ConnectRequest{}, err
	}
	if n != len(payload) {
		return ConnectRequest{}, ErrTrailingBytes
	}
	return ConnectRequest{TargetName: name}, nil
}

// --- NOTIFY ---

type Notify struct {
	RequestID         uint16
	RequesterName     string
	RequesterDeviceID [DeviceIDLen]byte
}

func (m Notify) Encode() ([]byte, error) {
	if err := validateName(m.RequesterName); err != nil {
		return nil, err
	}
	buf := make([]byte, 2, 2+1+len(m.RequesterName)+DeviceIDLen)
	binary.BigEndian.PutUint16(buf[0:2], m.RequestID)
	buf = putName(buf, m.RequesterName)
	buf = append(buf, m.RequesterDeviceID[:]...)
	return buf, nil
}

func DecodeNotify(payload []byte) (Notify, error) {
	if len(payload) < 2 {
		return Notify{}, ErrTruncated
	}
	var m Notify
	m.RequestID = binary.BigEndian.Uint16(payload[0:2])
	name, n, err := getName(payload[2:])
	if err != nil {
		return Notify{}, err
	}
	rest := payload[2+n:]
	if len(rest) != DeviceIDLen {
		if len(rest) < DeviceIDLen {
			return Notify{}, ErrTruncated
		}
		return Notify{}, ErrTrailingBytes
	}
	m.RequesterName = name
	copy(m.RequesterDeviceID[:], rest)
	return m, nil
}

// --- APPROVE / DENY ---
//
// Both share the same payload shape (just request_id); only the frame's
// type byte distinguishes them.

func encodeRequestID(id uint16) []byte {
	buf := make([]byte, 2)
	binary.BigEndian.PutUint16(buf, id)
	return buf
}

func decodeRequestID(payload []byte) (uint16, error) {
	if len(payload) < 2 {
		return 0, ErrTruncated
	}
	if len(payload) > 2 {
		return 0, ErrTrailingBytes
	}
	return binary.BigEndian.Uint16(payload), nil
}

type Approve struct {
	RequestID uint16
}

func (m Approve) Encode() []byte { return encodeRequestID(m.RequestID) }

func DecodeApprove(payload []byte) (Approve, error) {
	id, err := decodeRequestID(payload)
	if err != nil {
		return Approve{}, err
	}
	return Approve{RequestID: id}, nil
}

type Deny struct {
	RequestID uint16
}

func (m Deny) Encode() []byte { return encodeRequestID(m.RequestID) }

func DecodeDeny(payload []byte) (Deny, error) {
	id, err := decodeRequestID(payload)
	if err != nil {
		return Deny{}, err
	}
	return Deny{RequestID: id}, nil
}

// --- CANDIDATE_EXCHANGE ---

type CandidateExchange struct {
	RequestID uint16
	// IceUfrag/IcePwd are the sender's ICE short-term credentials
	// (libjuice's local.ice_ufrag/ice_pwd) — needed by the receiver to
	// call juice_set_remote_description() and actually unfreeze candidate
	// pairs for connectivity checking. Empty is valid (e.g. the RS's
	// APPROVE-time snapshot relay before a sender has gathered anything
	// yet), matching Error.Message's "0 is a valid length" style, not
	// name fields' 1..32 style.
	IceUfrag   string
	IcePwd     string
	Candidates []string
}

func (m CandidateExchange) Encode() ([]byte, error) {
	if len(m.Candidates) > 255 {
		return nil, ErrTooManyCandidates
	}
	if len(m.IceUfrag) > MaxIceCredentialLen || len(m.IcePwd) > MaxIceCredentialLen {
		return nil, ErrIceCredentialLen
	}
	buf := make([]byte, 2, 2+1+len(m.IceUfrag)+1+len(m.IcePwd)+1)
	binary.BigEndian.PutUint16(buf[0:2], m.RequestID)
	var err error
	if buf, err = putMsg(buf, m.IceUfrag); err != nil {
		return nil, err
	}
	if buf, err = putMsg(buf, m.IcePwd); err != nil {
		return nil, err
	}
	buf = append(buf, byte(len(m.Candidates)))
	for _, c := range m.Candidates {
		if len(c) > 65535 {
			return nil, fmt.Errorf("%w: candidate string %d bytes", ErrMessageTooLarge, len(c))
		}
		lenBuf := make([]byte, 2)
		binary.BigEndian.PutUint16(lenBuf, uint16(len(c)))
		buf = append(buf, lenBuf...)
		buf = append(buf, c...)
	}
	return buf, nil
}

// getIceCred reads a 1-byte-length-prefixed ice_ufrag/ice_pwd string from
// the front of buf. Like getName (not getMsg), the length is range-checked
// (0..MaxIceCredentialLen) before checking whether the bytes are actually
// present, so an oversized declared length is reported as
// ErrIceCredentialLen even against a short/truncated buffer.
func getIceCred(buf []byte) (val string, consumed int, err error) {
	if len(buf) < 1 {
		return "", 0, ErrTruncated
	}
	n := int(buf[0])
	if n > MaxIceCredentialLen {
		return "", 0, ErrIceCredentialLen
	}
	if len(buf) < 1+n {
		return "", 0, ErrTruncated
	}
	return string(buf[1 : 1+n]), 1 + n, nil
}

func DecodeCandidateExchange(payload []byte) (CandidateExchange, error) {
	if len(payload) < 2 {
		return CandidateExchange{}, ErrTruncated
	}
	var m CandidateExchange
	m.RequestID = binary.BigEndian.Uint16(payload[0:2])
	rest := payload[2:]

	ufrag, n, err := getIceCred(rest)
	if err != nil {
		return CandidateExchange{}, err
	}
	rest = rest[n:]

	pwd, n, err := getIceCred(rest)
	if err != nil {
		return CandidateExchange{}, err
	}
	rest = rest[n:]

	m.IceUfrag = ufrag
	m.IcePwd = pwd

	if len(rest) < 1 {
		return CandidateExchange{}, ErrTruncated
	}
	count := int(rest[0])
	rest = rest[1:]
	m.Candidates = make([]string, 0, count)
	for i := 0; i < count; i++ {
		if len(rest) < 2 {
			return CandidateExchange{}, ErrTruncated
		}
		clen := int(binary.BigEndian.Uint16(rest[0:2]))
		rest = rest[2:]
		if len(rest) < clen {
			return CandidateExchange{}, ErrTruncated
		}
		m.Candidates = append(m.Candidates, string(rest[:clen]))
		rest = rest[clen:]
	}
	if len(rest) != 0 {
		return CandidateExchange{}, ErrTrailingBytes
	}
	return m, nil
}

// --- HEARTBEAT ---

// Heartbeat is empty (Nonce == nil) or carries a 4-byte nonce.
type Heartbeat struct {
	Nonce *uint32
}

func (m Heartbeat) Encode() []byte {
	if m.Nonce == nil {
		return nil
	}
	buf := make([]byte, 4)
	binary.BigEndian.PutUint32(buf, *m.Nonce)
	return buf
}

func DecodeHeartbeat(payload []byte) (Heartbeat, error) {
	switch len(payload) {
	case 0:
		return Heartbeat{}, nil
	case 4:
		n := binary.BigEndian.Uint32(payload)
		return Heartbeat{Nonce: &n}, nil
	default:
		return Heartbeat{}, ErrInvalidHeartbeat
	}
}

// --- ERROR ---

// putMsg appends a 1-byte-length-prefixed string to buf. Unlike putName,
// a zero-length message is valid (an ERROR message may be empty).
func putMsg(buf []byte, msg string) ([]byte, error) {
	if len(msg) > MaxErrorMessageLen {
		return nil, fmt.Errorf("%w: got %d", ErrMessageLen, len(msg))
	}
	buf = append(buf, byte(len(msg)))
	buf = append(buf, msg...)
	return buf, nil
}

// getMsg reads a 1-byte-length-prefixed string from the front of buf.
// Unlike getName, any length 0..255 is accepted.
func getMsg(buf []byte) (msg string, consumed int, err error) {
	if len(buf) < 1 {
		return "", 0, ErrTruncated
	}
	n := int(buf[0])
	if len(buf) < 1+n {
		return "", 0, ErrTruncated
	}
	return string(buf[1 : 1+n]), 1 + n, nil
}

type Error struct {
	Code    ErrorCode
	Message string
}

func (m Error) Encode() ([]byte, error) {
	buf := make([]byte, 0, 1+1+len(m.Message))
	buf = append(buf, byte(m.Code))
	buf, err := putMsg(buf, m.Message)
	if err != nil {
		return nil, err
	}
	return buf, nil
}

func DecodeError(payload []byte) (Error, error) {
	if len(payload) < 1 {
		return Error{}, ErrTruncated
	}
	code := ErrorCode(payload[0])
	msg, n, err := getMsg(payload[1:])
	if err != nil {
		return Error{}, err
	}
	if 1+n != len(payload) {
		return Error{}, ErrTrailingBytes
	}
	return Error{Code: code, Message: msg}, nil
}
