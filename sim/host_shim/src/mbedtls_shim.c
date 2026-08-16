/*
 * Host RNG stand-in for the two mbedTLS entry points
 * components/peerlink/src/peerlink.c's generate_seed() calls. Sources
 * randomness directly from the OS CSPRNG (arc4random_buf, macOS/BSD) --
 * no real entropy-pool/DRBG state is modeled, so the context structs
 * carry no meaningful fields and init/free are no-ops.
 */

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"

#include <stdlib.h>

void mbedtls_entropy_init(mbedtls_entropy_context *ctx)
{
    (void)ctx;
}

void mbedtls_entropy_free(mbedtls_entropy_context *ctx)
{
    (void)ctx;
}

int mbedtls_entropy_func(void *data, unsigned char *output, size_t len)
{
    (void)data;
    if (output != NULL && len > 0) {
        arc4random_buf(output, len);
    }
    return 0;
}

void mbedtls_ctr_drbg_init(mbedtls_ctr_drbg_context *ctx)
{
    (void)ctx;
}

void mbedtls_ctr_drbg_free(mbedtls_ctr_drbg_context *ctx)
{
    (void)ctx;
}

int mbedtls_ctr_drbg_seed(mbedtls_ctr_drbg_context *ctx,
                           int (*f_entropy)(void *, unsigned char *, size_t), void *p_entropy,
                           const unsigned char *custom, size_t len)
{
    (void)ctx;
    (void)f_entropy;
    (void)p_entropy;
    (void)custom;
    (void)len;
    return 0;
}

int mbedtls_ctr_drbg_random(void *p_rng, unsigned char *output, size_t output_len)
{
    (void)p_rng;
    if (output != NULL && output_len > 0) {
        arc4random_buf(output, output_len);
    }
    return 0;
}
