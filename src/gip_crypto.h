#ifndef GIP_CRYPTO_H
#define GIP_CRYPTO_H

/* SHA-256, HMAC-SHA256 and the TLS-1.2 P_SHA256 PRF used by the Xbox controller authentication
 * handshake (ported to match xone auth/crypto.c). Self-contained, no allocation, no dependencies. */

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    size_t   len;          /* bytes currently in buf */
} sha256_ctx;

void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, size_t len);
void sha256_final(sha256_ctx *c, uint8_t out[32]);
/* Digest the running state without disturbing it (clone + final), for the auth transcript. */
void sha256_peek(const sha256_ctx *c, uint8_t out[32]);

void sha256(const void *data, size_t len, uint8_t out[32]);

/* Incremental HMAC-SHA256 (keys of any length). */
typedef struct {
    sha256_ctx inner;
    uint8_t    k_opad[64];
} hmac_sha256_ctx;

void hmac_sha256_init(hmac_sha256_ctx *h, const uint8_t *key, size_t key_len);
void hmac_sha256_update(hmac_sha256_ctx *h, const void *data, size_t len);
void hmac_sha256_final(hmac_sha256_ctx *h, uint8_t out[32]);

/* TLS 1.2 PRF (P_SHA256): out = P_SHA256(key, label || seed). Matches gip_auth_compute_prf. */
void gip_prf(const uint8_t *key, size_t key_len,
             const char *label,
             const uint8_t *seed, size_t seed_len,
             uint8_t *out, size_t out_len);

/* Returns 1 if the SHA-256/HMAC/PRF self-tests pass (known-answer vectors), 0 otherwise. */
int gip_crypto_selftest(void);

#endif /* GIP_CRYPTO_H */
