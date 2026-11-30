/* Random bytes for p256-m (p256_generate_random). The controller authenticates itself to us, so
 * this randomness only needs to produce a valid ephemeral key the controller will accept; still, we
 * prefer a real entropy source. Try /dev/urandom, else a SHA-256 DRBG seeded from the clock. */

#include "gip_crypto.h"
#include "p256-m.h"

#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

int p256_generate_random(uint8_t *output, unsigned output_size)
{
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        unsigned got = 0;
        while (got < output_size) {
            ssize_t r = read(fd, output + got, output_size - got);
            if (r <= 0) break;
            got += (unsigned)r;
        }
        close(fd);
        if (got == output_size) return 0;
    }

    /* Fallback DRBG: SHA-256(seed || counter). Seed from two clocks + a stack/heap address so it
     * differs per boot and per call site. */
    static uint8_t seed[32];
    static uint64_t counter = 0;
    static int seeded = 0;
    if (!seeded) {
        struct timespec a = {0}, b = {0};
        clock_gettime(CLOCK_MONOTONIC, &a);
        clock_gettime(CLOCK_REALTIME, &b);
        uintptr_t sp = (uintptr_t)&a;
        uint8_t mix[40];
        memcpy(mix +  0, &a.tv_sec,  8);
        memcpy(mix +  8, &a.tv_nsec, 8);
        memcpy(mix + 16, &b.tv_sec,  8);
        memcpy(mix + 24, &b.tv_nsec, 8);
        memcpy(mix + 32, &sp,        8);
        sha256(mix, sizeof(mix), seed);
        seeded = 1;
    }
    unsigned off = 0;
    while (off < output_size) {
        struct timespec now = {0};
        clock_gettime(CLOCK_MONOTONIC, &now);
        uint8_t blk[32], buf[48];
        memcpy(buf +  0, seed, 32);
        memcpy(buf + 32, &counter, 8);
        memcpy(buf + 40, &now.tv_nsec, 8);
        counter++;
        sha256(buf, sizeof(buf), blk);
        unsigned n = output_size - off < 32 ? output_size - off : 32;
        memcpy(output + off, blk, n);
        off += n;
    }
    return 0;
}
