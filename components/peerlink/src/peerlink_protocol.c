#include "peerlink_protocol.h"

#include <string.h>

/* --- byte-order helpers (explicit, no reliance on host endianness) --- */

static void put_u16_be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
}

static uint16_t get_u16_be(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void put_u32_be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFF);
}

static uint32_t get_u32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* --- length-prefixed error message strings (1-byte prefix, 0..255) ---
 * Unlike names, a zero-length message is valid, so this can't reuse
 * put_name/get_name's 1..32 range check. */

static int put_msg(uint8_t *buf, size_t buf_len, size_t *offset,
                    const char *msg, uint8_t msg_len)
{
    if (*offset + 1u + msg_len > buf_len) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    buf[*offset] = msg_len;
    if (msg_len > 0) {
        memcpy(buf + *offset + 1, msg, msg_len);
    }
    *offset += 1u + msg_len;
    return PEERLINK_PROTO_OK;
}

static int get_msg(const uint8_t *buf, size_t buf_len, size_t *offset,
                    char *out_msg, uint8_t *out_len)
{
    if (*offset + 1u > buf_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    uint8_t n = buf[*offset];
    if (*offset + 1u + n > buf_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    if (n > 0) {
        memcpy(out_msg, buf + *offset + 1, n);
    }
    *out_len = n;
    *offset += 1u + n;
    return PEERLINK_PROTO_OK;
}

/* --- length-prefixed name strings (1-byte prefix, 1..32) --- */

static int put_name(uint8_t *buf, size_t buf_len, size_t *offset,
                     const char *name, uint8_t name_len)
{
    if (name_len < PEERLINK_PROTO_MIN_NAME_LEN ||
        name_len > PEERLINK_PROTO_MAX_NAME_LEN) {
        return PEERLINK_PROTO_ERR_NAME_LEN;
    }
    if (*offset + 1u + name_len > buf_len) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    buf[*offset] = name_len;
    memcpy(buf + *offset + 1, name, name_len);
    *offset += 1u + name_len;
    return PEERLINK_PROTO_OK;
}

static int get_name(const uint8_t *buf, size_t buf_len, size_t *offset,
                     char *out_name, uint8_t *out_len)
{
    if (*offset + 1u > buf_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    uint8_t n = buf[*offset];
    if (n < PEERLINK_PROTO_MIN_NAME_LEN || n > PEERLINK_PROTO_MAX_NAME_LEN) {
        return PEERLINK_PROTO_ERR_NAME_LEN;
    }
    if (*offset + 1u + n > buf_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    memcpy(out_name, buf + *offset + 1, n);
    *out_len = n;
    *offset += 1u + n;
    return PEERLINK_PROTO_OK;
}

/* --- Framing --- */

int peerlink_proto_write_frame(uint8_t *buf, size_t buf_len,
                                peerlink_msg_type_t type,
                                const uint8_t *payload, size_t payload_len)
{
    if (payload_len > PEERLINK_PROTO_MAX_PAYLOAD_SIZE) {
        return PEERLINK_PROTO_ERR_TOO_LARGE;
    }
    size_t msg_len = 1u + payload_len;
    size_t total = PEERLINK_PROTO_FRAME_HEADER_LEN + msg_len;
    if (buf_len < total) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    put_u16_be(buf, (uint16_t)msg_len);
    buf[2] = (uint8_t)type;
    if (payload_len > 0) {
        memcpy(buf + 3, payload, payload_len);
    }
    return (int)total;
}

int peerlink_proto_read_frame(const uint8_t *buf, size_t buf_len,
                               peerlink_msg_type_t *type,
                               const uint8_t **payload, size_t *payload_len)
{
    if (buf_len < PEERLINK_PROTO_FRAME_HEADER_LEN) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    uint16_t msg_len = get_u16_be(buf);
    if (msg_len == 0) {
        return PEERLINK_PROTO_ERR_EMPTY_FRAME;
    }
    size_t total = PEERLINK_PROTO_FRAME_HEADER_LEN + (size_t)msg_len;
    if (buf_len < total) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    *type = (peerlink_msg_type_t)buf[2];
    *payload = buf + 3;
    *payload_len = total - 3;
    return (int)total;
}

/* --- REGISTER --- */

int peerlink_proto_encode_register(uint8_t *buf, size_t buf_len,
                                    const peerlink_msg_register_t *msg)
{
    if (buf_len < PEERLINK_PROTO_DEVICE_ID_LEN) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(buf, msg->device_id, PEERLINK_PROTO_DEVICE_ID_LEN);
    size_t offset = PEERLINK_PROTO_DEVICE_ID_LEN;
    int err = put_name(buf, buf_len, &offset, msg->name, msg->name_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    return (int)offset;
}

int peerlink_proto_decode_register(const uint8_t *payload, size_t payload_len,
                                    peerlink_msg_register_t *out)
{
    if (payload_len < PEERLINK_PROTO_DEVICE_ID_LEN) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    memcpy(out->device_id, payload, PEERLINK_PROTO_DEVICE_ID_LEN);
    size_t offset = PEERLINK_PROTO_DEVICE_ID_LEN;
    int err = get_name(payload, payload_len, &offset, out->name, &out->name_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    if (offset != payload_len) {
        return PEERLINK_PROTO_ERR_TRAILING_BYTES;
    }
    return PEERLINK_PROTO_OK;
}

/* --- CONNECT_REQUEST --- */

int peerlink_proto_encode_connect_request(
    uint8_t *buf, size_t buf_len, const peerlink_msg_connect_request_t *msg)
{
    size_t offset = 0;
    int err = put_name(buf, buf_len, &offset, msg->target_name,
                        msg->target_name_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    return (int)offset;
}

int peerlink_proto_decode_connect_request(
    const uint8_t *payload, size_t payload_len,
    peerlink_msg_connect_request_t *out)
{
    size_t offset = 0;
    int err = get_name(payload, payload_len, &offset, out->target_name,
                        &out->target_name_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    if (offset != payload_len) {
        return PEERLINK_PROTO_ERR_TRAILING_BYTES;
    }
    return PEERLINK_PROTO_OK;
}

/* --- NOTIFY --- */

int peerlink_proto_encode_notify(uint8_t *buf, size_t buf_len,
                                  const peerlink_msg_notify_t *msg)
{
    if (buf_len < 2) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    put_u16_be(buf, msg->request_id);
    size_t offset = 2;
    int err = put_name(buf, buf_len, &offset, msg->requester_name,
                        msg->requester_name_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    if (offset + PEERLINK_PROTO_DEVICE_ID_LEN > buf_len) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(buf + offset, msg->requester_device_id, PEERLINK_PROTO_DEVICE_ID_LEN);
    offset += PEERLINK_PROTO_DEVICE_ID_LEN;
    return (int)offset;
}

int peerlink_proto_decode_notify(const uint8_t *payload, size_t payload_len,
                                  peerlink_msg_notify_t *out)
{
    if (payload_len < 2) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    out->request_id = get_u16_be(payload);
    size_t offset = 2;
    int err = get_name(payload, payload_len, &offset, out->requester_name,
                        &out->requester_name_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    if (offset + PEERLINK_PROTO_DEVICE_ID_LEN > payload_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    memcpy(out->requester_device_id, payload + offset, PEERLINK_PROTO_DEVICE_ID_LEN);
    offset += PEERLINK_PROTO_DEVICE_ID_LEN;
    if (offset != payload_len) {
        return PEERLINK_PROTO_ERR_TRAILING_BYTES;
    }
    return PEERLINK_PROTO_OK;
}

/* --- APPROVE / DENY --- */

int peerlink_proto_encode_request_id(uint8_t *buf, size_t buf_len,
                                      uint16_t request_id)
{
    if (buf_len < 2) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    put_u16_be(buf, request_id);
    return 2;
}

int peerlink_proto_decode_request_id(const uint8_t *payload,
                                      size_t payload_len,
                                      uint16_t *out_request_id)
{
    if (payload_len < 2) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    if (payload_len > 2) {
        return PEERLINK_PROTO_ERR_TRAILING_BYTES;
    }
    *out_request_id = get_u16_be(payload);
    return PEERLINK_PROTO_OK;
}

/* --- CANDIDATE_EXCHANGE --- */

/* --- length-prefixed ice_ufrag/ice_pwd strings (1-byte prefix, 0..64) ---
 * Like put_name/get_name (not put_msg/get_msg), the length is range-checked
 * against PEERLINK_PROTO_MAX_ICE_CRED_LEN, but unlike names 0 is a valid
 * length (an empty credential is legitimate, e.g. before a sender has
 * gathered anything yet). */

static int put_ice_cred(uint8_t *buf, size_t buf_len, size_t *offset,
                         const char *cred, uint8_t cred_len)
{
    if (cred_len > PEERLINK_PROTO_MAX_ICE_CRED_LEN) {
        return PEERLINK_PROTO_ERR_ICE_CRED_LEN;
    }
    if (*offset + 1u + cred_len > buf_len) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    buf[*offset] = cred_len;
    if (cred_len > 0) {
        memcpy(buf + *offset + 1, cred, cred_len);
    }
    *offset += 1u + cred_len;
    return PEERLINK_PROTO_OK;
}

static int get_ice_cred(const uint8_t *buf, size_t buf_len, size_t *offset,
                         char *out_cred, uint8_t *out_len)
{
    if (*offset + 1u > buf_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    uint8_t n = buf[*offset];
    if (n > PEERLINK_PROTO_MAX_ICE_CRED_LEN) {
        return PEERLINK_PROTO_ERR_ICE_CRED_LEN;
    }
    if (*offset + 1u + n > buf_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    if (n > 0) {
        memcpy(out_cred, buf + *offset + 1, n);
    }
    *out_len = n;
    *offset += 1u + n;
    return PEERLINK_PROTO_OK;
}

int peerlink_proto_encode_candidate_exchange(
    uint8_t *buf, size_t buf_len, uint16_t request_id,
    const char *ice_ufrag, uint8_t ice_ufrag_len,
    const char *ice_pwd, uint8_t ice_pwd_len,
    uint8_t count, const uint8_t *const *candidates, const uint16_t *candidate_lens)
{
    if (buf_len < 2) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    put_u16_be(buf, request_id);
    size_t offset = 2;
    int err = put_ice_cred(buf, buf_len, &offset, ice_ufrag, ice_ufrag_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    err = put_ice_cred(buf, buf_len, &offset, ice_pwd, ice_pwd_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    if (offset + 1u > buf_len) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    buf[offset] = count;
    offset += 1;
    for (uint8_t i = 0; i < count; i++) {
        uint16_t clen = candidate_lens[i];
        if (offset + 2u + clen > buf_len) {
            return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
        }
        put_u16_be(buf + offset, clen);
        offset += 2;
        if (clen > 0) {
            memcpy(buf + offset, candidates[i], clen);
        }
        offset += clen;
    }
    return (int)offset;
}

int peerlink_proto_decode_candidate_exchange(
    const uint8_t *payload, size_t payload_len,
    peerlink_msg_candidate_exchange_t *out)
{
    if (payload_len < 2) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    out->request_id = get_u16_be(payload);
    size_t offset = 2;
    int err = get_ice_cred(payload, payload_len, &offset, out->ice_ufrag, &out->ice_ufrag_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    err = get_ice_cred(payload, payload_len, &offset, out->ice_pwd, &out->ice_pwd_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    if (offset + 1u > payload_len) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    uint8_t count = payload[offset];
    offset += 1;
    for (uint8_t i = 0; i < count; i++) {
        if (offset + 2u > payload_len) {
            return PEERLINK_PROTO_ERR_TRUNCATED;
        }
        uint16_t clen = get_u16_be(payload + offset);
        offset += 2;
        if (offset + clen > payload_len) {
            return PEERLINK_PROTO_ERR_TRUNCATED;
        }
        out->candidates[i].data = payload + offset;
        out->candidates[i].len = clen;
        offset += clen;
    }
    out->count = count;
    if (offset != payload_len) {
        return PEERLINK_PROTO_ERR_TRAILING_BYTES;
    }
    return PEERLINK_PROTO_OK;
}

/* --- HEARTBEAT --- */

int peerlink_proto_encode_heartbeat(uint8_t *buf, size_t buf_len,
                                     const peerlink_msg_heartbeat_t *msg)
{
    if (!msg->has_nonce) {
        return 0;
    }
    if (buf_len < 4) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    put_u32_be(buf, msg->nonce);
    return 4;
}

int peerlink_proto_decode_heartbeat(const uint8_t *payload,
                                     size_t payload_len,
                                     peerlink_msg_heartbeat_t *out)
{
    if (payload_len == 0) {
        out->has_nonce = 0;
        out->nonce = 0;
        return PEERLINK_PROTO_OK;
    }
    if (payload_len == 4) {
        out->has_nonce = 1;
        out->nonce = get_u32_be(payload);
        return PEERLINK_PROTO_OK;
    }
    return PEERLINK_PROTO_ERR_INVALID_HEARTBEAT;
}

/* --- ERROR --- */

int peerlink_proto_encode_error(uint8_t *buf, size_t buf_len,
                                 const peerlink_msg_error_t *msg)
{
    if (buf_len < 1) {
        return PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL;
    }
    buf[0] = msg->error_code;
    size_t offset = 1;
    int err = put_msg(buf, buf_len, &offset, msg->message, msg->message_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    return (int)offset;
}

int peerlink_proto_decode_error(const uint8_t *payload, size_t payload_len,
                                 peerlink_msg_error_t *out)
{
    if (payload_len < 1) {
        return PEERLINK_PROTO_ERR_TRUNCATED;
    }
    out->error_code = payload[0];
    size_t offset = 1;
    int err = get_msg(payload, payload_len, &offset, out->message, &out->message_len);
    if (err != PEERLINK_PROTO_OK) {
        return err;
    }
    if (offset != payload_len) {
        return PEERLINK_PROTO_ERR_TRAILING_BYTES;
    }
    return PEERLINK_PROTO_OK;
}
