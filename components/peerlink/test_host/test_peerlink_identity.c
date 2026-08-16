/*
 * Host-only unit tests for peerlink_identity.c. No ESP-IDF dependency —
 * compiles and runs with plain gcc/clang, mirroring
 * test_peerlink_protocol.c's harness/style.
 *
 * Ed25519 known-answer vectors below are copied verbatim (seed and public
 * key hex, byte-for-byte) from RFC 8032 section 7.1, Test 1 and Test 2
 * (https://www.rfc-editor.org/rfc/rfc8032.html#section-7.1). The expected
 * device_id for each vector is SHA-256 of that vector's 32-byte public key,
 * independently computed (Python hashlib.sha256), not hand-derived.
 *
 * Run with:
 *   cc -std=c99 -Wall -Wextra -Wpedantic \
 *      -I../include -I../third_party/monocypher -I../third_party/sha256 \
 *      ../src/peerlink_identity.c \
 *      ../third_party/monocypher/monocypher.c \
 *      ../third_party/sha256/sha256.c \
 *      test_peerlink_identity.c \
 *      -o /tmp/test_peerlink_identity && /tmp/test_peerlink_identity
 */

#include "peerlink_identity.h"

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

/* RFC 8032 section 7.1, Test 1 and Test 2 — seed (SECRET KEY) and PUBLIC KEY,
 * copied verbatim from the RFC text. */
#define VEC1_SEED "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"
#define VEC1_PUB  "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
/* SHA-256(VEC1_PUB bytes), independently computed. */
#define VEC1_DEV  "21fe31dfa154a261626bf854046fd2271b7bed4b6abe45aa58877ef47f9721b9"

#define VEC2_SEED "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb"
#define VEC2_PUB  "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c"
/* SHA-256(VEC2_PUB bytes), independently computed. */
#define VEC2_DEV  "39f713d0a644253f04529421b9f51b9b08979d08295959c4f3990ee617f5139f"

static void hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
    for (size_t i = 0; i < out_len; i++) {
        unsigned int byte = 0;
        sscanf(hex + i * 2, "%2x", &byte);
        out[i] = (uint8_t)byte;
    }
}

/* --- RFC 8032 known-answer tests --- */

static void check_known_vector(const char *seed_hex, const char *pub_hex,
                                const char *dev_hex)
{
    uint8_t seed[PEERLINK_IDENTITY_SEED_LEN];
    uint8_t expect_pub[PEERLINK_IDENTITY_PUBKEY_LEN];
    uint8_t expect_dev[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    hex_to_bytes(seed_hex, seed, sizeof(seed));
    hex_to_bytes(pub_hex, expect_pub, sizeof(expect_pub));
    hex_to_bytes(dev_hex, expect_dev, sizeof(expect_dev));

    uint8_t out_pub[PEERLINK_IDENTITY_PUBKEY_LEN];
    uint8_t out_dev[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    peerlink_identity_derive(seed, out_pub, out_dev);

    CHECK(memcmp(out_pub, expect_pub, sizeof(expect_pub)) == 0);
    CHECK(memcmp(out_dev, expect_dev, sizeof(expect_dev)) == 0);
}

static void test_rfc8032_vector1(void)
{
    check_known_vector(VEC1_SEED, VEC1_PUB, VEC1_DEV);
}

static void test_rfc8032_vector2(void)
{
    check_known_vector(VEC2_SEED, VEC2_PUB, VEC2_DEV);
}

/* --- Determinism / distinctness --- */

static void test_determinism_same_seed_twice(void)
{
    uint8_t seed[PEERLINK_IDENTITY_SEED_LEN];
    hex_to_bytes(VEC1_SEED, seed, sizeof(seed));

    uint8_t pub1[PEERLINK_IDENTITY_PUBKEY_LEN], dev1[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    uint8_t pub2[PEERLINK_IDENTITY_PUBKEY_LEN], dev2[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    peerlink_identity_derive(seed, pub1, dev1);
    peerlink_identity_derive(seed, pub2, dev2);

    CHECK(memcmp(pub1, pub2, sizeof(pub1)) == 0);
    CHECK(memcmp(dev1, dev2, sizeof(dev1)) == 0);
}

static void test_distinct_seeds_distinct_output(void)
{
    uint8_t seed_a[PEERLINK_IDENTITY_SEED_LEN];
    uint8_t seed_b[PEERLINK_IDENTITY_SEED_LEN];
    memset(seed_a, 0x00, sizeof(seed_a));
    memset(seed_b, 0xFF, sizeof(seed_b));

    uint8_t pub_a[PEERLINK_IDENTITY_PUBKEY_LEN], dev_a[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    uint8_t pub_b[PEERLINK_IDENTITY_PUBKEY_LEN], dev_b[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    peerlink_identity_derive(seed_a, pub_a, dev_a);
    peerlink_identity_derive(seed_b, pub_b, dev_b);

    CHECK(memcmp(pub_a, pub_b, sizeof(pub_a)) != 0);
    CHECK(memcmp(dev_a, dev_b, sizeof(dev_a)) != 0);

    /* Also confirm the two RFC vectors (different seeds) give different
     * output, not just the degenerate all-0x00/all-0xFF pair. */
    uint8_t seed1[PEERLINK_IDENTITY_SEED_LEN], seed2[PEERLINK_IDENTITY_SEED_LEN];
    hex_to_bytes(VEC1_SEED, seed1, sizeof(seed1));
    hex_to_bytes(VEC2_SEED, seed2, sizeof(seed2));
    uint8_t pub1[PEERLINK_IDENTITY_PUBKEY_LEN], dev1[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    uint8_t pub2[PEERLINK_IDENTITY_PUBKEY_LEN], dev2[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    peerlink_identity_derive(seed1, pub1, dev1);
    peerlink_identity_derive(seed2, pub2, dev2);
    CHECK(memcmp(pub1, pub2, sizeof(pub1)) != 0);
    CHECK(memcmp(dev1, dev2, sizeof(dev1)) != 0);
}

/* --- Edge case: all-zero seed --- */

static void test_all_zero_seed_does_not_crash(void)
{
    uint8_t seed[PEERLINK_IDENTITY_SEED_LEN];
    memset(seed, 0x00, sizeof(seed));

    uint8_t pub1[PEERLINK_IDENTITY_PUBKEY_LEN], dev1[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    uint8_t pub2[PEERLINK_IDENTITY_PUBKEY_LEN], dev2[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    peerlink_identity_derive(seed, pub1, dev1);
    peerlink_identity_derive(seed, pub2, dev2);

    /* Still deterministic for this degenerate input — no crash/hang,
     * no special-cased error path (Ed25519 keygen has no "invalid seed"
     * rejection). */
    CHECK(memcmp(pub1, pub2, sizeof(pub1)) == 0);
    CHECK(memcmp(dev1, dev2, sizeof(dev1)) == 0);
}

/* --- Caller's seed buffer must be left untouched --- */

static void test_seed_buffer_not_modified(void)
{
    uint8_t seed[PEERLINK_IDENTITY_SEED_LEN];
    hex_to_bytes(VEC1_SEED, seed, sizeof(seed));
    uint8_t seed_before[PEERLINK_IDENTITY_SEED_LEN];
    memcpy(seed_before, seed, sizeof(seed));

    uint8_t out_pub[PEERLINK_IDENTITY_PUBKEY_LEN];
    uint8_t out_dev[PEERLINK_IDENTITY_DEVICE_ID_LEN];
    peerlink_identity_derive(seed, out_pub, out_dev);

    CHECK(memcmp(seed, seed_before, sizeof(seed)) == 0);
}

/* --- No overrun into memory adjacent to the output buffers --- */

static void test_no_output_buffer_overrun(void)
{
    struct {
        uint8_t canary_before[8];
        uint8_t out_pubkey[PEERLINK_IDENTITY_PUBKEY_LEN];
        uint8_t canary_mid[8];
        uint8_t out_device_id[PEERLINK_IDENTITY_DEVICE_ID_LEN];
        uint8_t canary_after[8];
    } buf;
    memset(buf.canary_before, 0xAA, sizeof(buf.canary_before));
    memset(buf.canary_mid, 0xBB, sizeof(buf.canary_mid));
    memset(buf.canary_after, 0xCC, sizeof(buf.canary_after));

    uint8_t seed[PEERLINK_IDENTITY_SEED_LEN];
    memset(seed, 0x42, sizeof(seed));

    peerlink_identity_derive(seed, buf.out_pubkey, buf.out_device_id);

    uint8_t expect_before[8], expect_mid[8], expect_after[8];
    memset(expect_before, 0xAA, sizeof(expect_before));
    memset(expect_mid, 0xBB, sizeof(expect_mid));
    memset(expect_after, 0xCC, sizeof(expect_after));

    CHECK(memcmp(buf.canary_before, expect_before, sizeof(expect_before)) == 0);
    CHECK(memcmp(buf.canary_mid, expect_mid, sizeof(expect_mid)) == 0);
    CHECK(memcmp(buf.canary_after, expect_after, sizeof(expect_after)) == 0);
}

int main(void)
{
    test_rfc8032_vector1();
    test_rfc8032_vector2();

    test_determinism_same_seed_twice();
    test_distinct_seeds_distinct_output();

    test_all_zero_seed_does_not_crash();

    test_seed_buffer_not_modified();

    test_no_output_buffer_overrun();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
