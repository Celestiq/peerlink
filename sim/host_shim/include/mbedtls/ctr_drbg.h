#pragma once

#include <stddef.h>

#include "mbedtls/entropy.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int unused_;
} mbedtls_ctr_drbg_context;

void mbedtls_ctr_drbg_init(mbedtls_ctr_drbg_context *ctx);
void mbedtls_ctr_drbg_free(mbedtls_ctr_drbg_context *ctx);

int mbedtls_ctr_drbg_seed(mbedtls_ctr_drbg_context *ctx,
                           int (*f_entropy)(void *, unsigned char *, size_t), void *p_entropy,
                           const unsigned char *custom, size_t len);

/* Real mbedTLS takes a generic void* first arg (a mbedtls_ctr_drbg_context*
 * in practice, typed loosely so it's usable as an f_rng callback
 * elsewhere) -- matches how peerlink.c calls it with &drbg. */
int mbedtls_ctr_drbg_random(void *p_rng, unsigned char *output, size_t output_len);

#ifdef __cplusplus
}
#endif
