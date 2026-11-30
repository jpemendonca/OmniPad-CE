#include "gip_crypto.h"
#include <string.h>

/* ---- SHA-256 (FIPS 180-4) ------------------------------------------------ */

static const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

#define ROR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(uint32_t state[8], const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i*4] << 24 | (uint32_t)p[i*4+1] << 16 |
               (uint32_t)p[i*4+2] << 8 | (uint32_t)p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i-15],7) ^ ROR(w[i-15],18) ^ (w[i-15] >> 3);
        uint32_t s1 = ROR(w[i-2],17) ^ ROR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=state[0],b=state[1],c=state[2],d=state[3],e=state[4],f=state[5],g=state[6],h=state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROR(e,6) ^ ROR(e,11) ^ ROR(e,25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = ROR(a,2) ^ ROR(a,13) ^ ROR(a,22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

void sha256_init(sha256_ctx *c)
{
    c->state[0]=0x6a09e667; c->state[1]=0xbb67ae85; c->state[2]=0x3c6ef372; c->state[3]=0xa54ff53a;
    c->state[4]=0x510e527f; c->state[5]=0x9b05688c; c->state[6]=0x1f83d9ab; c->state[7]=0x5be0cd19;
    c->bitlen = 0; c->len = 0;
}

void sha256_update(sha256_ctx *c, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len) {
        size_t n = 64 - c->len;
        if (n > len) n = len;
        memcpy(c->buf + c->len, p, n);
        c->len += n; p += n; len -= n; c->bitlen += n * 8;
        if (c->len == 64) { sha256_block(c->state, c->buf); c->len = 0; }
    }
}

void sha256_final(sha256_ctx *c, uint8_t out[32])
{
    uint64_t bits = c->bitlen;
    uint8_t pad = 0x80;
    sha256_update(c, &pad, 1);
    uint8_t zero = 0;
    while (c->len != 56) sha256_update(c, &zero, 1);
    uint8_t lenbuf[8];
    for (int i = 0; i < 8; i++) lenbuf[i] = (uint8_t)(bits >> (56 - i*8));
    sha256_update(c, lenbuf, 8);
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (uint8_t)(c->state[i] >> 24);
        out[i*4+1] = (uint8_t)(c->state[i] >> 16);
        out[i*4+2] = (uint8_t)(c->state[i] >> 8);
        out[i*4+3] = (uint8_t)(c->state[i]);
    }
}

void sha256_peek(const sha256_ctx *c, uint8_t out[32])
{
    sha256_ctx tmp = *c;           /* clone; final() must not disturb the running hash */
    sha256_final(&tmp, out);
}

void sha256(const void *data, size_t len, uint8_t out[32])
{
    sha256_ctx c; sha256_init(&c); sha256_update(&c, data, len); sha256_final(&c, out);
}

/* ---- HMAC-SHA256 (RFC 2104) --------------------------------------------- */

void hmac_sha256_init(hmac_sha256_ctx *h, const uint8_t *key, size_t key_len)
{
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (key_len > 64) { sha256(key, key_len, k); }   /* leaves k[32..63] = 0 */
    else memcpy(k, key, key_len);

    uint8_t k_ipad[64];
    for (int i = 0; i < 64; i++) { k_ipad[i] = k[i] ^ 0x36; h->k_opad[i] = k[i] ^ 0x5c; }
    sha256_init(&h->inner);
    sha256_update(&h->inner, k_ipad, 64);
}

void hmac_sha256_update(hmac_sha256_ctx *h, const void *data, size_t len)
{
    sha256_update(&h->inner, data, len);
}

void hmac_sha256_final(hmac_sha256_ctx *h, uint8_t out[32])
{
    uint8_t ihash[32];
    sha256_final(&h->inner, ihash);
    sha256_ctx outer;
    sha256_init(&outer);
    sha256_update(&outer, h->k_opad, 64);
    sha256_update(&outer, ihash, 32);
    sha256_final(&outer, out);
}

/* ---- TLS 1.2 P_SHA256 PRF (matches xone gip_auth_compute_prf) ------------ */

void gip_prf(const uint8_t *key, size_t key_len,
             const char *label,
             const uint8_t *seed, size_t seed_len,
             uint8_t *out, size_t out_len)
{
    size_t label_len = strlen(label);
    uint8_t a[32];
    /* A(1) = HMAC(key, label || seed) */
    {
        hmac_sha256_ctx h; hmac_sha256_init(&h, key, key_len);
        hmac_sha256_update(&h, label, label_len);
        hmac_sha256_update(&h, seed, seed_len);
        hmac_sha256_final(&h, a);
    }
    while (out_len > 0) {
        uint8_t block[32];
        /* P block = HMAC(key, A(i) || label || seed) */
        hmac_sha256_ctx h; hmac_sha256_init(&h, key, key_len);
        hmac_sha256_update(&h, a, 32);
        hmac_sha256_update(&h, label, label_len);
        hmac_sha256_update(&h, seed, seed_len);
        hmac_sha256_final(&h, block);
        size_t n = out_len < 32 ? out_len : 32;
        memcpy(out, block, n);
        out += n; out_len -= n;
        /* A(i+1) = HMAC(key, A(i)) */
        hmac_sha256_ctx h2; hmac_sha256_init(&h2, key, key_len);
        hmac_sha256_update(&h2, a, 32);
        hmac_sha256_final(&h2, a);
    }
}

/* ---- self-test (NIST / RFC known answers) -------------------------------- */

static int eq(const uint8_t *a, const uint8_t *b, size_t n) { return memcmp(a, b, n) == 0; }

int gip_crypto_selftest(void)
{
    /* SHA-256("abc") */
    static const uint8_t abc[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad };
    uint8_t d[32];
    sha256("abc", 3, d);
    if (!eq(d, abc, 32)) return 0;

    /* SHA-256("") */
    static const uint8_t empty[32] = {
        0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
        0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55 };
    sha256("", 0, d);
    if (!eq(d, empty, 32)) return 0;

    /* HMAC-SHA256, RFC 4231 test case 1: key=0x0b*20, data="Hi There" */
    static const uint8_t hmac1[32] = {
        0xb0,0x34,0x4c,0x61,0xd8,0xdb,0x38,0x53,0x5c,0xa8,0xaf,0xce,0xaf,0x0b,0xf1,0x2b,
        0x88,0x1d,0xc2,0x00,0xc9,0x83,0x3d,0xa7,0x26,0xe9,0x37,0x6c,0x2e,0x32,0xcf,0xf7 };
    uint8_t key1[20]; memset(key1, 0x0b, 20);
    hmac_sha256_ctx h; hmac_sha256_init(&h, key1, 20);
    hmac_sha256_update(&h, "Hi There", 8);
    uint8_t m[32]; hmac_sha256_final(&h, m);
    if (!eq(m, hmac1, 32)) return 0;

    return 1;
}
