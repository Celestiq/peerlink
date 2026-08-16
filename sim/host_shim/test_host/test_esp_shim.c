/*
 * Host-only spot-checks for the thin compile-shims (esp_err.h's
 * esp_err_to_name, mbedtls entropy/ctr_drbg -> host RNG passthrough). No
 * ESP-IDF dependency -- compiles and runs with plain cc/clang, mirroring
 * this repo's existing test_host style.
 *
 * Covers tests/plans/sim-harness-two-device-steps1-2.md group F. Per the
 * plan, these are deliberately light spot-checks, not exhaustive
 * coverage -- the shims are mechanical/thin enough that build success
 * (group A) plus these two targeted checks are sufficient.
 *
 * Run with:
 *   cc -std=c11 -Wall -Wextra -I../include \
 *      ../src/esp_shim.c ../src/mbedtls_shim.c test_esp_shim.c \
 *      -o /tmp/test_esp_shim && /tmp/test_esp_shim
 */

#include "esp_err.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"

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

/* esp_err_to_name doesn't crash and returns a non-NULL string for both
 * known and unrecognized codes. */
static void test_esp_err_to_name_does_not_crash(void)
{
    CHECK(esp_err_to_name(ESP_OK) != NULL);
    CHECK(strcmp(esp_err_to_name(ESP_OK), "ESP_OK") == 0);
    CHECK(esp_err_to_name(ESP_ERR_INVALID_ARG) != NULL);

    const char *unknown = esp_err_to_name((esp_err_t)0x7fffbeef);
    CHECK(unknown != NULL);
    CHECK(strlen(unknown) > 0);
}

/* The RNG shim (mbedtls entropy/ctr_drbg -> host CSPRNG) produces
 * non-constant, non-all-zero bytes across repeated calls. Not a
 * statistical test -- just confirming it isn't a stub returning zeros or
 * a fixed pattern. */
static void test_rng_produces_varying_nonzero_bytes(void)
{
    unsigned char a[16], b[16], c[16];
    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    memset(c, 0, sizeof(c));

    CHECK(mbedtls_entropy_func(NULL, a, sizeof(a)) == 0);
    CHECK(mbedtls_entropy_func(NULL, b, sizeof(b)) == 0);

    mbedtls_ctr_drbg_context ctx;
    mbedtls_ctr_drbg_init(&ctx);
    CHECK(mbedtls_ctr_drbg_seed(&ctx, mbedtls_entropy_func, NULL, NULL, 0) == 0);
    CHECK(mbedtls_ctr_drbg_random(&ctx, c, sizeof(c)) == 0);
    mbedtls_ctr_drbg_free(&ctx);

    static const unsigned char zeros[16] = {0};
    CHECK(memcmp(a, zeros, sizeof(a)) != 0);
    CHECK(memcmp(b, zeros, sizeof(b)) != 0);
    CHECK(memcmp(c, zeros, sizeof(c)) != 0);

    /* Two consecutive draws must differ -- not a fixed/constant pattern. */
    CHECK(memcmp(a, b, sizeof(a)) != 0);
    CHECK(memcmp(a, c, sizeof(a)) != 0);
}

int main(void)
{
    test_esp_err_to_name_does_not_crash();
    test_rng_produces_varying_nonzero_bytes();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}
