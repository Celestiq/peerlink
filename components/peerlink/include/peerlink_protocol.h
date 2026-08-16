#pragma once

/*
 * PeerLink v0.1 wire protocol — framing and message encode/decode.
 *
 * See docs/WIRE_PROTOCOL.md for the spec. This is the C mirror of the
 * authoritative Go implementation in
 * rendezvous/internal/protocol/protocol.go — the two must agree on the
 * byte layout.
 *
 * Deliberately free of ESP-IDF dependencies (only <stdint.h>/<stddef.h>)
 * so it can be unit tested on the host; see components/peerlink/test_host.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PEERLINK_PROTO_DEVICE_ID_LEN 32
#define PEERLINK_PROTO_MIN_NAME_LEN 1
#define PEERLINK_PROTO_MAX_NAME_LEN 32
#define PEERLINK_PROTO_MAX_CANDIDATES 255
/* Unlike name fields, an ERROR message may be empty (length 0 is valid). */
#define PEERLINK_PROTO_MAX_ERROR_MESSAGE_LEN 255
/* CANDIDATE_EXCHANGE's ice_ufrag/ice_pwd fields -- 1-byte length prefix,
 * 0 is valid (same "empty allowed" style as ERROR's message), bounded to
 * 64 rather than 255 since real libjuice-generated values are 4/22 bytes. */
#define PEERLINK_PROTO_MAX_ICE_CRED_LEN 64

/* type + payload, the full range of the uint16 frame length field. */
#define PEERLINK_PROTO_MAX_MESSAGE_SIZE 65535
#define PEERLINK_PROTO_MAX_PAYLOAD_SIZE (PEERLINK_PROTO_MAX_MESSAGE_SIZE - 1)
/* 2-byte length prefix on the wire, ahead of type+payload. */
#define PEERLINK_PROTO_FRAME_HEADER_LEN 2

typedef enum {
    PEERLINK_PROTO_OK = 0,
    PEERLINK_PROTO_ERR_TRUNCATED = -1,      /* buffer shorter than needed */
    PEERLINK_PROTO_ERR_TOO_LARGE = -2,      /* payload exceeds max size */
    PEERLINK_PROTO_ERR_EMPTY_FRAME = -3,    /* frame length field is zero */
    PEERLINK_PROTO_ERR_NAME_LEN = -4,       /* name length outside 1..32 */
    PEERLINK_PROTO_ERR_TRAILING_BYTES = -5, /* unconsumed bytes after decode */
    PEERLINK_PROTO_ERR_INVALID_HEARTBEAT = -6, /* payload not 0 or 4 bytes */
    PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL = -7,  /* output buffer too small */
    PEERLINK_PROTO_ERR_TOO_MANY_CANDIDATES = -8,
    PEERLINK_PROTO_ERR_ICE_CRED_LEN = -9, /* ice_ufrag/ice_pwd length outside 0..64 */
} peerlink_proto_err_t;

typedef enum {
    PEERLINK_MSG_REGISTER = 0x01,
    PEERLINK_MSG_CONNECT_REQUEST = 0x02,
    PEERLINK_MSG_NOTIFY = 0x03,
    PEERLINK_MSG_APPROVE = 0x04,
    PEERLINK_MSG_DENY = 0x05,
    PEERLINK_MSG_CANDIDATE_EXCHANGE = 0x06,
    PEERLINK_MSG_HEARTBEAT = 0x07,
    PEERLINK_MSG_ERROR = 0x08,
} peerlink_msg_type_t;

/* 1-byte error_code enum carried in an ERROR payload. Mirrors
 * rendezvous/internal/protocol's ErrorCode. */
typedef enum {
    PEERLINK_PROTO_ERRCODE_UNKNOWN_TYPE = 0x01,
    PEERLINK_PROTO_ERRCODE_MALFORMED_PAYLOAD = 0x02,
    PEERLINK_PROTO_ERRCODE_NAME_TOO_LONG = 0x03,
    PEERLINK_PROTO_ERRCODE_UNKNOWN_REQUEST_ID = 0x04,
    PEERLINK_PROTO_ERRCODE_TARGET_NOT_FOUND = 0x05,
} peerlink_proto_error_code_t;

/* --- Framing ---
 *
 * Wire layout: [2B length, big-endian][1B type][payload].
 * length = 1 + len(payload) (counts type+payload, not itself).
 */

/*
 * Encodes a frame into buf. Returns the number of bytes written
 * (2 + 1 + payload_len), or a negative peerlink_proto_err_t on failure.
 */
int peerlink_proto_write_frame(uint8_t *buf, size_t buf_len,
                                peerlink_msg_type_t type,
                                const uint8_t *payload, size_t payload_len);

/*
 * Parses a single frame from the front of buf. On success, sets *type,
 * *payload to point into buf (no copy), *payload_len, and returns the
 * total number of bytes consumed. Returns a negative peerlink_proto_err_t
 * on failure (including truncated input — caller should read more and
 * retry).
 */
int peerlink_proto_read_frame(const uint8_t *buf, size_t buf_len,
                               peerlink_msg_type_t *type,
                               const uint8_t **payload, size_t *payload_len);

/* --- REGISTER --- */

typedef struct {
    uint8_t device_id[PEERLINK_PROTO_DEVICE_ID_LEN];
    char name[PEERLINK_PROTO_MAX_NAME_LEN]; /* not NUL-terminated */
    uint8_t name_len;
} peerlink_msg_register_t;

int peerlink_proto_encode_register(uint8_t *buf, size_t buf_len,
                                    const peerlink_msg_register_t *msg);
int peerlink_proto_decode_register(const uint8_t *payload, size_t payload_len,
                                    peerlink_msg_register_t *out);

/* --- CONNECT_REQUEST --- */

typedef struct {
    char target_name[PEERLINK_PROTO_MAX_NAME_LEN];
    uint8_t target_name_len;
} peerlink_msg_connect_request_t;

int peerlink_proto_encode_connect_request(
    uint8_t *buf, size_t buf_len, const peerlink_msg_connect_request_t *msg);
int peerlink_proto_decode_connect_request(
    const uint8_t *payload, size_t payload_len,
    peerlink_msg_connect_request_t *out);

/* --- NOTIFY --- */

typedef struct {
    uint16_t request_id;
    char requester_name[PEERLINK_PROTO_MAX_NAME_LEN];
    uint8_t requester_name_len;
    uint8_t requester_device_id[PEERLINK_PROTO_DEVICE_ID_LEN];
} peerlink_msg_notify_t;

int peerlink_proto_encode_notify(uint8_t *buf, size_t buf_len,
                                  const peerlink_msg_notify_t *msg);
int peerlink_proto_decode_notify(const uint8_t *payload, size_t payload_len,
                                  peerlink_msg_notify_t *out);

/* --- APPROVE / DENY ---
 * Same payload shape; the caller picks PEERLINK_MSG_APPROVE or
 * PEERLINK_MSG_DENY when framing.
 */

int peerlink_proto_encode_request_id(uint8_t *buf, size_t buf_len,
                                      uint16_t request_id);
int peerlink_proto_decode_request_id(const uint8_t *payload,
                                      size_t payload_len,
                                      uint16_t *out_request_id);

/* --- CANDIDATE_EXCHANGE --- */

/* Points into the decode source buffer; not independently owned. */
typedef struct {
    const uint8_t *data;
    uint16_t len;
} peerlink_candidate_view_t;

typedef struct {
    uint16_t request_id;
    /* Sender's ICE short-term credentials (libjuice's local.ice_ufrag/
     * ice_pwd) -- not NUL-terminated, use the _len fields. Needed by the
     * receiver to call juice_set_remote_description() and unfreeze
     * candidate pairs; may be empty (_len == 0), e.g. the RS's
     * APPROVE-time snapshot relay before the sender has gathered
     * anything yet. */
    char ice_ufrag[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    uint8_t ice_ufrag_len;
    char ice_pwd[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    uint8_t ice_pwd_len;
    uint8_t count;
    peerlink_candidate_view_t candidates[PEERLINK_PROTO_MAX_CANDIDATES];
} peerlink_msg_candidate_exchange_t;

/* candidates/candidate_lens are parallel arrays of length count.
 * ice_ufrag_len/ice_pwd_len must each be <= PEERLINK_PROTO_MAX_ICE_CRED_LEN. */
int peerlink_proto_encode_candidate_exchange(
    uint8_t *buf, size_t buf_len, uint16_t request_id,
    const char *ice_ufrag, uint8_t ice_ufrag_len,
    const char *ice_pwd, uint8_t ice_pwd_len,
    uint8_t count, const uint8_t *const *candidates, const uint16_t *candidate_lens);
int peerlink_proto_decode_candidate_exchange(
    const uint8_t *payload, size_t payload_len,
    peerlink_msg_candidate_exchange_t *out);

/* --- HEARTBEAT --- */

/* has_nonce = 0 encodes/decodes the empty (no-op) heartbeat. */
typedef struct {
    uint32_t nonce;
    int has_nonce;
} peerlink_msg_heartbeat_t;

int peerlink_proto_encode_heartbeat(uint8_t *buf, size_t buf_len,
                                     const peerlink_msg_heartbeat_t *msg);
int peerlink_proto_decode_heartbeat(const uint8_t *payload,
                                     size_t payload_len,
                                     peerlink_msg_heartbeat_t *out);

/* --- ERROR --- */

typedef struct {
    uint8_t error_code;
    char message[PEERLINK_PROTO_MAX_ERROR_MESSAGE_LEN]; /* not NUL-terminated */
    uint8_t message_len; /* 0..255; unlike name fields, 0 is valid */
} peerlink_msg_error_t;

int peerlink_proto_encode_error(uint8_t *buf, size_t buf_len,
                                 const peerlink_msg_error_t *msg);
int peerlink_proto_decode_error(const uint8_t *payload, size_t payload_len,
                                 peerlink_msg_error_t *out);

#ifdef __cplusplus
}
#endif
