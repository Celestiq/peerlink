#pragma once

/*
 * Thin stand-in for mbedTLS's entropy API -- peerlink.c's generate_seed()
 * only uses this to seed mbedtls_ctr_drbg_seed(); the host shim sources
 * randomness directly from the OS CSPRNG (arc4random_buf) in
 * mbedtls_shim.c instead of real entropy-pool plumbing, so this context
 * type carries no real state.
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int unused_;
} mbedtls_entropy_context;

void mbedtls_entropy_init(mbedtls_entropy_context *ctx);
void mbedtls_entropy_free(mbedtls_entropy_context *ctx);

/* Matches mbedtls's f_entropy callback signature -- passed by pointer to
 * mbedtls_ctr_drbg_seed() in peerlink.c, never called directly there. */
int mbedtls_entropy_func(void *data, unsigned char *output, size_t len);

#ifdef __cplusplus
}
#endif
