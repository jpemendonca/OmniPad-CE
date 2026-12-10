#ifndef SHA256_H
#define SHA256_H

#include <stddef.h>
#include <stdint.h>

/* SHA-256 (FIPS 180-4), to check a downloaded update against the sum GitHub gives */
typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t block[64];
    size_t used;
} sha256_t;

/* Starts a new sum. */
void sha256_init(sha256_t *s);

/* Adds n bytes. */
void sha256_update(sha256_t *s, const void *data, size_t n);

/* Writes the 32-byte sum. */
void sha256_final(sha256_t *s, uint8_t out[32]);

#endif /* SHA256_H */
