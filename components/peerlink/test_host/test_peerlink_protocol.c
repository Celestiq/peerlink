/*
 * Host-only unit tests for peerlink_protocol.c. No ESP-IDF dependency —
 * compiles and runs with plain gcc/clang, mirroring
 * rendezvous/internal/protocol/protocol_test.go test-for-test where the two
 * implementations share behavior.
 *
 * Run with:
 *   cc -std=c99 -Wall -Wextra -I../include \
 *      ../src/peerlink_protocol.c test_peerlink_protocol.c \
 *      -o /tmp/test_peerlink_protocol && /tmp/test_peerlink_protocol
 */

#include "peerlink_protocol.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                  \
    } while (0)

static void fill_device_id(uint8_t *id, uint8_t b)
{
    memset(id, b, PEERLINK_PROTO_DEVICE_ID_LEN);
}

/* --- Framing --- */

static void test_frame_round_trip_small(void)
{
    uint8_t payload[2] = {0x00, 0x2A};
    uint8_t buf[16];
    int n = peerlink_proto_write_frame(buf, sizeof(buf), PEERLINK_MSG_APPROVE,
                                        payload, sizeof(payload));
    CHECK(n == 2 /*len*/ + 1 /*type*/ + 2 /*payload*/);

    peerlink_msg_type_t type;
    const uint8_t *out_payload;
    size_t out_len;
    int consumed = peerlink_proto_read_frame(buf, (size_t)n, &type,
                                              &out_payload, &out_len);
    CHECK(consumed == n);
    CHECK(type == PEERLINK_MSG_APPROVE);
    CHECK(out_len == sizeof(payload));
    CHECK(memcmp(out_payload, payload, sizeof(payload)) == 0);
}

static void test_frame_round_trip_empty_payload(void)
{
    uint8_t buf[16];
    int n = peerlink_proto_write_frame(buf, sizeof(buf), PEERLINK_MSG_HEARTBEAT,
                                        NULL, 0);
    CHECK(n == 3);

    peerlink_msg_type_t type;
    const uint8_t *out_payload;
    size_t out_len;
    int consumed =
        peerlink_proto_read_frame(buf, (size_t)n, &type, &out_payload, &out_len);
    CHECK(consumed == 3);
    CHECK(type == PEERLINK_MSG_HEARTBEAT);
    CHECK(out_len == 0);
}

static void test_frame_max_payload(void)
{
    static uint8_t payload[PEERLINK_PROTO_MAX_PAYLOAD_SIZE];
    memset(payload, 0xAB, sizeof(payload));
    static uint8_t buf[PEERLINK_PROTO_FRAME_HEADER_LEN + 1 + sizeof(payload)];

    int n = peerlink_proto_write_frame(
        buf, sizeof(buf), PEERLINK_MSG_CANDIDATE_EXCHANGE, payload, sizeof(payload));
    CHECK(n == (int)sizeof(buf));

    peerlink_msg_type_t type;
    const uint8_t *out_payload;
    size_t out_len;
    int consumed =
        peerlink_proto_read_frame(buf, (size_t)n, &type, &out_payload, &out_len);
    CHECK(consumed == n);
    CHECK(out_len == sizeof(payload));
    CHECK(memcmp(out_payload, payload, sizeof(payload)) == 0);
}

static void test_frame_too_large(void)
{
    static uint8_t payload[PEERLINK_PROTO_MAX_PAYLOAD_SIZE + 1];
    static uint8_t buf[PEERLINK_PROTO_MAX_MESSAGE_SIZE + 16];
    int n = peerlink_proto_write_frame(buf, sizeof(buf), PEERLINK_MSG_HEARTBEAT,
                                        payload, sizeof(payload));
    CHECK(n == PEERLINK_PROTO_ERR_TOO_LARGE);
}

static void test_frame_buffer_too_small(void)
{
    uint8_t payload[10] = {0};
    uint8_t buf[5]; /* needs 2+1+10 = 13 */
    int n = peerlink_proto_write_frame(buf, sizeof(buf), PEERLINK_MSG_HEARTBEAT,
                                        payload, sizeof(payload));
    CHECK(n == PEERLINK_PROTO_ERR_BUFFER_TOO_SMALL);
}

static void test_frame_truncated(void)
{
    peerlink_msg_type_t type;
    const uint8_t *out_payload;
    size_t out_len;

    CHECK(peerlink_proto_read_frame(NULL, 0, &type, &out_payload, &out_len) ==
          PEERLINK_PROTO_ERR_TRUNCATED);

    uint8_t one_byte[1] = {0x00};
    CHECK(peerlink_proto_read_frame(one_byte, 1, &type, &out_payload,
                                     &out_len) == PEERLINK_PROTO_ERR_TRUNCATED);

    /* declares length=5 but only 1 byte follows the header */
    uint8_t declared_5[3] = {0x00, 0x05, 0x01};
    CHECK(peerlink_proto_read_frame(declared_5, sizeof(declared_5), &type,
                                     &out_payload,
                                     &out_len) == PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_frame_empty(void)
{
    peerlink_msg_type_t type;
    const uint8_t *out_payload;
    size_t out_len;
    uint8_t buf[2] = {0x00, 0x00};
    CHECK(peerlink_proto_read_frame(buf, sizeof(buf), &type, &out_payload,
                                     &out_len) == PEERLINK_PROTO_ERR_EMPTY_FRAME);
}

static void test_frame_multiple_in_buffer(void)
{
    uint8_t buf[32];
    uint16_t id1 = 1, id2 = 2;
    uint8_t p1[2], p2[2];
    peerlink_proto_encode_request_id(p1, sizeof(p1), id1);
    peerlink_proto_encode_request_id(p2, sizeof(p2), id2);

    int n1 = peerlink_proto_write_frame(buf, sizeof(buf), PEERLINK_MSG_APPROVE,
                                         p1, sizeof(p1));
    int n2 = peerlink_proto_write_frame(buf + n1, sizeof(buf) - n1,
                                         PEERLINK_MSG_DENY, p2, sizeof(p2));

    peerlink_msg_type_t type;
    const uint8_t *payload;
    size_t payload_len;

    int c1 = peerlink_proto_read_frame(buf, sizeof(buf), &type, &payload,
                                        &payload_len);
    CHECK(c1 == n1);
    CHECK(type == PEERLINK_MSG_APPROVE);

    int c2 = peerlink_proto_read_frame(buf + c1, sizeof(buf) - (size_t)c1,
                                        &type, &payload, &payload_len);
    CHECK(c2 == n2);
    CHECK(type == PEERLINK_MSG_DENY);
    uint16_t got_id;
    CHECK(peerlink_proto_decode_request_id(payload, payload_len, &got_id) ==
          PEERLINK_PROTO_OK);
    CHECK(got_id == 2);
}

/* --- REGISTER --- */

static void test_register_round_trip(void)
{
    peerlink_msg_register_t m;
    fill_device_id(m.device_id, 0x42);
    memcpy(m.name, "device-a", 8);
    m.name_len = 8;

    uint8_t buf[64];
    int n = peerlink_proto_encode_register(buf, sizeof(buf), &m);
    CHECK(n > 0);

    peerlink_msg_register_t got;
    CHECK(peerlink_proto_decode_register(buf, (size_t)n, &got) ==
          PEERLINK_PROTO_OK);
    CHECK(memcmp(got.device_id, m.device_id, PEERLINK_PROTO_DEVICE_ID_LEN) == 0);
    CHECK(got.name_len == m.name_len);
    CHECK(memcmp(got.name, m.name, m.name_len) == 0);
}

static void test_register_name_too_long(void)
{
    peerlink_msg_register_t m;
    fill_device_id(m.device_id, 1);
    memset(m.name, 'x', PEERLINK_PROTO_MAX_NAME_LEN);
    m.name_len = PEERLINK_PROTO_MAX_NAME_LEN + 1; /* invalid on the wire */

    uint8_t buf[128];
    /* name_len itself is a uint8_t within struct bounds; the encoder must
     * still reject an out-of-range value passed in. */
    int n = peerlink_proto_encode_register(buf, sizeof(buf), &m);
    CHECK(n == PEERLINK_PROTO_ERR_NAME_LEN);
}

static void test_register_name_empty(void)
{
    peerlink_msg_register_t m;
    fill_device_id(m.device_id, 1);
    m.name_len = 0;

    uint8_t buf[64];
    int n = peerlink_proto_encode_register(buf, sizeof(buf), &m);
    CHECK(n == PEERLINK_PROTO_ERR_NAME_LEN);
}

static void test_decode_register_truncated_device_id(void)
{
    uint8_t payload[PEERLINK_PROTO_DEVICE_ID_LEN - 1] = {0};
    peerlink_msg_register_t out;
    CHECK(peerlink_proto_decode_register(payload, sizeof(payload), &out) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_decode_register_trailing_bytes(void)
{
    peerlink_msg_register_t m;
    fill_device_id(m.device_id, 1);
    memcpy(m.name, "a", 1);
    m.name_len = 1;

    uint8_t buf[64];
    int n = peerlink_proto_encode_register(buf, sizeof(buf), &m);
    buf[n] = 0xFF; /* extra trailing byte */
    peerlink_msg_register_t out;
    CHECK(peerlink_proto_decode_register(buf, (size_t)n + 1, &out) ==
          PEERLINK_PROTO_ERR_TRAILING_BYTES);
}

static void test_decode_register_name_len_exceeds_max(void)
{
    uint8_t payload[PEERLINK_PROTO_DEVICE_ID_LEN + 1];
    memset(payload, 0, PEERLINK_PROTO_DEVICE_ID_LEN);
    payload[PEERLINK_PROTO_DEVICE_ID_LEN] = 200; /* name length byte */
    peerlink_msg_register_t out;
    CHECK(peerlink_proto_decode_register(payload, sizeof(payload), &out) ==
          PEERLINK_PROTO_ERR_NAME_LEN);
}

/* --- CONNECT_REQUEST --- */

static void test_connect_request_round_trip(void)
{
    peerlink_msg_connect_request_t m;
    memcpy(m.target_name, "device-b", 8);
    m.target_name_len = 8;

    uint8_t buf[64];
    int n = peerlink_proto_encode_connect_request(buf, sizeof(buf), &m);
    CHECK(n > 0);

    peerlink_msg_connect_request_t out;
    CHECK(peerlink_proto_decode_connect_request(buf, (size_t)n, &out) ==
          PEERLINK_PROTO_OK);
    CHECK(out.target_name_len == m.target_name_len);
    CHECK(memcmp(out.target_name, m.target_name, m.target_name_len) == 0);
}

/* --- NOTIFY --- */

static void test_notify_round_trip(void)
{
    peerlink_msg_notify_t m;
    m.request_id = 0xBEEF;
    memcpy(m.requester_name, "device-a", 8);
    m.requester_name_len = 8;
    fill_device_id(m.requester_device_id, 7);

    uint8_t buf[128];
    int n = peerlink_proto_encode_notify(buf, sizeof(buf), &m);
    CHECK(n > 0);

    peerlink_msg_notify_t out;
    CHECK(peerlink_proto_decode_notify(buf, (size_t)n, &out) == PEERLINK_PROTO_OK);
    CHECK(out.request_id == m.request_id);
    CHECK(out.requester_name_len == m.requester_name_len);
    CHECK(memcmp(out.requester_name, m.requester_name, m.requester_name_len) == 0);
    CHECK(memcmp(out.requester_device_id, m.requester_device_id,
                  PEERLINK_PROTO_DEVICE_ID_LEN) == 0);
}

static void test_decode_notify_truncated_device_id(void)
{
    peerlink_msg_notify_t m;
    m.request_id = 1;
    memcpy(m.requester_name, "a", 1);
    m.requester_name_len = 1;
    fill_device_id(m.requester_device_id, 1);

    uint8_t buf[64];
    int n = peerlink_proto_encode_notify(buf, sizeof(buf), &m);
    peerlink_msg_notify_t out;
    CHECK(peerlink_proto_decode_notify(buf, (size_t)n - 1, &out) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

/* --- APPROVE / DENY --- */

static void test_approve_deny_round_trip(void)
{
    uint8_t buf[4];
    int n = peerlink_proto_encode_request_id(buf, sizeof(buf), 42);
    CHECK(n == 2);
    uint16_t id;
    CHECK(peerlink_proto_decode_request_id(buf, (size_t)n, &id) ==
          PEERLINK_PROTO_OK);
    CHECK(id == 42);
}

static void test_decode_request_id_truncated(void)
{
    uint8_t buf[1] = {0x01};
    uint16_t id;
    CHECK(peerlink_proto_decode_request_id(buf, 1, &id) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_decode_request_id_trailing_bytes(void)
{
    uint8_t buf[3] = {0x00, 0x01, 0x02};
    uint16_t id;
    CHECK(peerlink_proto_decode_request_id(buf, 3, &id) ==
          PEERLINK_PROTO_ERR_TRAILING_BYTES);
}

/* --- CANDIDATE_EXCHANGE --- */

static void test_candidate_exchange_round_trip(void)
{
    const uint8_t *cands[3] = {
        (const uint8_t *)"candidate:1 1 UDP 2130706431 192.0.2.1 4000 typ host",
        (const uint8_t *)"candidate:2 ...",
        (const uint8_t *)"candidate:3 ...",
    };
    uint16_t lens[3];
    for (int i = 0; i < 3; i++) {
        lens[i] = (uint16_t)strlen((const char *)cands[i]);
    }

    /* credential-value cases: both empty, short ascii, exactly max (64) */
    char max_ufrag[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    char max_pwd[PEERLINK_PROTO_MAX_ICE_CRED_LEN];
    memset(max_ufrag, 'u', sizeof(max_ufrag));
    memset(max_pwd, 'p', sizeof(max_pwd));

    struct {
        const char *name;
        const char *ufrag;
        uint8_t ufrag_len;
        const char *pwd;
        uint8_t pwd_len;
    } cred_cases[3] = {
        {"empty", "", 0, "", 0},
        {"short ascii", "abcd", 4, "1234567890", 10},
        {"exactly max", max_ufrag, PEERLINK_PROTO_MAX_ICE_CRED_LEN, max_pwd,
         PEERLINK_PROTO_MAX_ICE_CRED_LEN},
    };

    for (uint8_t count = 0; count <= 3; count++) {
        for (size_t ci = 0; ci < 3; ci++) {
            uint8_t buf[512];
            int n = peerlink_proto_encode_candidate_exchange(
                buf, sizeof(buf), 5, cred_cases[ci].ufrag,
                cred_cases[ci].ufrag_len, cred_cases[ci].pwd,
                cred_cases[ci].pwd_len, count, cands, lens);
            CHECK(n > 0);

            peerlink_msg_candidate_exchange_t out;
            CHECK(peerlink_proto_decode_candidate_exchange(buf, (size_t)n, &out) ==
                  PEERLINK_PROTO_OK);
            CHECK(out.request_id == 5);
            CHECK(out.count == count);
            CHECK(out.ice_ufrag_len == cred_cases[ci].ufrag_len);
            CHECK(memcmp(out.ice_ufrag, cred_cases[ci].ufrag, cred_cases[ci].ufrag_len) == 0);
            CHECK(out.ice_pwd_len == cred_cases[ci].pwd_len);
            CHECK(memcmp(out.ice_pwd, cred_cases[ci].pwd, cred_cases[ci].pwd_len) == 0);
            for (uint8_t i = 0; i < count; i++) {
                CHECK(out.candidates[i].len == lens[i]);
                CHECK(memcmp(out.candidates[i].data, cands[i], lens[i]) == 0);
            }
        }
    }
}

static void test_candidate_exchange_ice_ufrag_too_long(void)
{
    char ufrag[PEERLINK_PROTO_MAX_ICE_CRED_LEN + 1];
    memset(ufrag, 'u', sizeof(ufrag));
    uint8_t buf[512];
    int n = peerlink_proto_encode_candidate_exchange(
        buf, sizeof(buf), 1, ufrag, PEERLINK_PROTO_MAX_ICE_CRED_LEN + 1, "",
        0, 0, NULL, NULL);
    CHECK(n == PEERLINK_PROTO_ERR_ICE_CRED_LEN);
}

static void test_candidate_exchange_ice_pwd_too_long(void)
{
    char pwd[PEERLINK_PROTO_MAX_ICE_CRED_LEN + 1];
    memset(pwd, 'p', sizeof(pwd));
    uint8_t buf[512];
    int n = peerlink_proto_encode_candidate_exchange(
        buf, sizeof(buf), 1, "", 0, pwd, PEERLINK_PROTO_MAX_ICE_CRED_LEN + 1,
        0, NULL, NULL);
    CHECK(n == PEERLINK_PROTO_ERR_ICE_CRED_LEN);
}

static void test_decode_candidate_exchange_ice_ufrag_len_exceeds_max(void)
{
    /* request_id (2B) + ice_ufrag length-prefix byte = 200 (> 64) */
    uint8_t payload[3] = {0x00, 0x01, 200};
    peerlink_msg_candidate_exchange_t out;
    CHECK(peerlink_proto_decode_candidate_exchange(payload, sizeof(payload),
                                                     &out) ==
          PEERLINK_PROTO_ERR_ICE_CRED_LEN);
}

static void test_decode_candidate_exchange_ice_pwd_len_exceeds_max(void)
{
    /* request_id (2B) + ice_ufrag="" (1B len=0) + ice_pwd length-prefix
     * byte = 200 (> 64) */
    uint8_t payload[4] = {0x00, 0x01, 0x00, 200};
    peerlink_msg_candidate_exchange_t out;
    CHECK(peerlink_proto_decode_candidate_exchange(payload, sizeof(payload),
                                                     &out) ==
          PEERLINK_PROTO_ERR_ICE_CRED_LEN);
}

static void test_decode_candidate_exchange_ice_ufrag_truncated(void)
{
    /* request_id (2B) + ice_ufrag declares length 5, only 2 bytes follow */
    uint8_t payload[5] = {0x00, 0x01, 0x05, 'a', 'b'};
    peerlink_msg_candidate_exchange_t out;
    CHECK(peerlink_proto_decode_candidate_exchange(payload, sizeof(payload),
                                                     &out) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_decode_candidate_exchange_ice_pwd_truncated(void)
{
    /* request_id (2B) + valid ice_ufrag="ab" (2B), then ice_pwd declares
     * length 5 but only 1 byte follows */
    uint8_t payload[7] = {0x00, 0x01, 0x02, 'a', 'b', 0x05, 'x'};
    peerlink_msg_candidate_exchange_t out;
    CHECK(peerlink_proto_decode_candidate_exchange(payload, sizeof(payload),
                                                     &out) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_decode_candidate_exchange_field_ordering(void)
{
    /* Hand-built payload proving decode order is request_id -> ice_ufrag ->
     * ice_pwd -> count -> candidates: distinct-length ufrag/pwd strings
     * mean any other read order would misassign or misparse the fields. */
    uint8_t payload[10] = {
        0x00, 0x05,           /* request_id = 5 */
        0x02, 'a', 'b',       /* ice_ufrag = "ab" */
        0x03, 'c', 'd', 'e',  /* ice_pwd = "cde" */
        0x00,                 /* count = 0 */
    };
    peerlink_msg_candidate_exchange_t out;
    CHECK(peerlink_proto_decode_candidate_exchange(payload, sizeof(payload),
                                                     &out) == PEERLINK_PROTO_OK);
    CHECK(out.request_id == 5);
    CHECK(out.ice_ufrag_len == 2);
    CHECK(memcmp(out.ice_ufrag, "ab", 2) == 0);
    CHECK(out.ice_pwd_len == 3);
    CHECK(memcmp(out.ice_pwd, "cde", 3) == 0);
    CHECK(out.count == 0);
}

static void test_decode_candidate_exchange_count_exceeds_payload(void)
{
    /* request_id (2B) + empty ice_ufrag/ice_pwd (1B each) + count=3, but
     * zero candidates actually present */
    uint8_t payload[5] = {0x00, 0x01, 0x00, 0x00, 0x03};
    peerlink_msg_candidate_exchange_t out;
    CHECK(peerlink_proto_decode_candidate_exchange(payload, sizeof(payload),
                                                     &out) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_decode_candidate_exchange_trailing_bytes(void)
{
    const uint8_t *cands[1] = {(const uint8_t *)"a"};
    uint16_t lens[1] = {1};
    uint8_t buf[32];
    int n = peerlink_proto_encode_candidate_exchange(buf, sizeof(buf), 1, "",
                                                       0, "", 0, 1, cands,
                                                       lens);
    buf[n] = 0xFF;
    peerlink_msg_candidate_exchange_t out;
    CHECK(peerlink_proto_decode_candidate_exchange(buf, (size_t)n + 1, &out) ==
          PEERLINK_PROTO_ERR_TRAILING_BYTES);
}

/* --- HEARTBEAT --- */

static void test_heartbeat_round_trip_empty(void)
{
    peerlink_msg_heartbeat_t m = {0, 0};
    uint8_t buf[4];
    int n = peerlink_proto_encode_heartbeat(buf, sizeof(buf), &m);
    CHECK(n == 0);

    peerlink_msg_heartbeat_t out;
    CHECK(peerlink_proto_decode_heartbeat(buf, 0, &out) == PEERLINK_PROTO_OK);
    CHECK(out.has_nonce == 0);
}

static void test_heartbeat_round_trip_with_nonce(void)
{
    peerlink_msg_heartbeat_t m = {0xCAFEBABE, 1};
    uint8_t buf[4];
    int n = peerlink_proto_encode_heartbeat(buf, sizeof(buf), &m);
    CHECK(n == 4);

    peerlink_msg_heartbeat_t out;
    CHECK(peerlink_proto_decode_heartbeat(buf, 4, &out) == PEERLINK_PROTO_OK);
    CHECK(out.has_nonce == 1);
    CHECK(out.nonce == 0xCAFEBABE);
}

static void test_decode_heartbeat_invalid_length(void)
{
    uint8_t buf[8] = {0};
    peerlink_msg_heartbeat_t out;
    int bad_lens[] = {1, 2, 3, 5};
    for (size_t i = 0; i < sizeof(bad_lens) / sizeof(bad_lens[0]); i++) {
        CHECK(peerlink_proto_decode_heartbeat(buf, (size_t)bad_lens[i], &out) ==
              PEERLINK_PROTO_ERR_INVALID_HEARTBEAT);
    }
}

/* --- ERROR --- */

static void test_error_round_trip_nonempty_message(void)
{
    peerlink_msg_error_t m;
    m.error_code = PEERLINK_PROTO_ERRCODE_MALFORMED_PAYLOAD;
    memcpy(m.message, "bad payload", 11);
    m.message_len = 11;

    uint8_t buf[32];
    int n = peerlink_proto_encode_error(buf, sizeof(buf), &m);
    CHECK(n > 0);

    peerlink_msg_error_t out;
    CHECK(peerlink_proto_decode_error(buf, (size_t)n, &out) == PEERLINK_PROTO_OK);
    CHECK(out.error_code == m.error_code);
    CHECK(out.message_len == m.message_len);
    CHECK(memcmp(out.message, m.message, m.message_len) == 0);
}

static void test_error_round_trip_empty_message(void)
{
    peerlink_msg_error_t m;
    m.error_code = PEERLINK_PROTO_ERRCODE_UNKNOWN_TYPE;
    m.message_len = 0;

    uint8_t buf[8];
    int n = peerlink_proto_encode_error(buf, sizeof(buf), &m);
    CHECK(n == 2 /* error_code + 1-byte zero length prefix */);

    peerlink_msg_error_t out;
    CHECK(peerlink_proto_decode_error(buf, (size_t)n, &out) == PEERLINK_PROTO_OK);
    CHECK(out.error_code == m.error_code);
    CHECK(out.message_len == 0);
}

static void test_error_round_trip_max_length_message(void)
{
    peerlink_msg_error_t m;
    m.error_code = PEERLINK_PROTO_ERRCODE_TARGET_NOT_FOUND;
    memset(m.message, 'z', PEERLINK_PROTO_MAX_ERROR_MESSAGE_LEN);
    m.message_len = PEERLINK_PROTO_MAX_ERROR_MESSAGE_LEN;

    uint8_t buf[1 + 1 + PEERLINK_PROTO_MAX_ERROR_MESSAGE_LEN];
    int n = peerlink_proto_encode_error(buf, sizeof(buf), &m);
    CHECK(n == (int)sizeof(buf));

    peerlink_msg_error_t out;
    CHECK(peerlink_proto_decode_error(buf, (size_t)n, &out) == PEERLINK_PROTO_OK);
    CHECK(out.error_code == m.error_code);
    CHECK(out.message_len == PEERLINK_PROTO_MAX_ERROR_MESSAGE_LEN);
    CHECK(memcmp(out.message, m.message, m.message_len) == 0);
}

static void test_error_all_codes_round_trip(void)
{
    const peerlink_proto_error_code_t codes[] = {
        PEERLINK_PROTO_ERRCODE_UNKNOWN_TYPE,
        PEERLINK_PROTO_ERRCODE_MALFORMED_PAYLOAD,
        PEERLINK_PROTO_ERRCODE_NAME_TOO_LONG,
        PEERLINK_PROTO_ERRCODE_UNKNOWN_REQUEST_ID,
        PEERLINK_PROTO_ERRCODE_TARGET_NOT_FOUND,
    };
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        peerlink_msg_error_t m;
        m.error_code = (uint8_t)codes[i];
        m.message_len = 0;

        uint8_t buf[8];
        int n = peerlink_proto_encode_error(buf, sizeof(buf), &m);
        CHECK(n > 0);

        peerlink_msg_error_t out;
        CHECK(peerlink_proto_decode_error(buf, (size_t)n, &out) ==
              PEERLINK_PROTO_OK);
        CHECK(out.error_code == (uint8_t)codes[i]);
    }
}

static void test_decode_error_truncated_missing_code(void)
{
    peerlink_msg_error_t out;
    CHECK(peerlink_proto_decode_error(NULL, 0, &out) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_decode_error_truncated_message_length(void)
{
    /* error_code present, message length-prefix declares 5 bytes but none
     * actually follow. */
    uint8_t payload[2] = {(uint8_t)PEERLINK_PROTO_ERRCODE_MALFORMED_PAYLOAD,
                           0x05};
    peerlink_msg_error_t out;
    CHECK(peerlink_proto_decode_error(payload, sizeof(payload), &out) ==
          PEERLINK_PROTO_ERR_TRUNCATED);
}

static void test_decode_error_trailing_bytes(void)
{
    peerlink_msg_error_t m;
    m.error_code = PEERLINK_PROTO_ERRCODE_UNKNOWN_REQUEST_ID;
    memcpy(m.message, "x", 1);
    m.message_len = 1;

    uint8_t buf[8];
    int n = peerlink_proto_encode_error(buf, sizeof(buf), &m);
    buf[n] = 0xFF; /* extra trailing byte */
    peerlink_msg_error_t out;
    CHECK(peerlink_proto_decode_error(buf, (size_t)n + 1, &out) ==
          PEERLINK_PROTO_ERR_TRAILING_BYTES);
}

int main(void)
{
    test_frame_round_trip_small();
    test_frame_round_trip_empty_payload();
    test_frame_max_payload();
    test_frame_too_large();
    test_frame_buffer_too_small();
    test_frame_truncated();
    test_frame_empty();
    test_frame_multiple_in_buffer();

    test_register_round_trip();
    test_register_name_too_long();
    test_register_name_empty();
    test_decode_register_truncated_device_id();
    test_decode_register_trailing_bytes();
    test_decode_register_name_len_exceeds_max();

    test_connect_request_round_trip();

    test_notify_round_trip();
    test_decode_notify_truncated_device_id();

    test_approve_deny_round_trip();
    test_decode_request_id_truncated();
    test_decode_request_id_trailing_bytes();

    test_candidate_exchange_round_trip();
    test_candidate_exchange_ice_ufrag_too_long();
    test_candidate_exchange_ice_pwd_too_long();
    test_decode_candidate_exchange_ice_ufrag_len_exceeds_max();
    test_decode_candidate_exchange_ice_pwd_len_exceeds_max();
    test_decode_candidate_exchange_ice_ufrag_truncated();
    test_decode_candidate_exchange_ice_pwd_truncated();
    test_decode_candidate_exchange_field_ordering();
    test_decode_candidate_exchange_count_exceeds_payload();
    test_decode_candidate_exchange_trailing_bytes();

    test_heartbeat_round_trip_empty();
    test_heartbeat_round_trip_with_nonce();
    test_decode_heartbeat_invalid_length();

    test_error_round_trip_nonempty_message();
    test_error_round_trip_empty_message();
    test_error_round_trip_max_length_message();
    test_error_all_codes_round_trip();
    test_decode_error_truncated_missing_code();
    test_decode_error_truncated_message_length();
    test_decode_error_trailing_bytes();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
