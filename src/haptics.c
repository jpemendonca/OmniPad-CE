#include "haptics.h"
#include "shellui_inject.h"   /* elevate_privileges, find_process_by_name */
#include "log.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#ifdef __PROSPERO__
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <ps5/mdbg.h>

/* Where the haptic PCM lives inside orbis_audiod, found by A/B capture (driving vs menu).
 * See research/rpdis_out/haptic_buffer_found.txt. The region is anonymous, type 11, ~400 KB,
 * with a static header at +0x25000 and the live vibration PCM (float32) at +0x46000. Addresses
 * are ASLR'd per boot, so we locate the region by its type+size and a header signature, never a
 * hardcoded base. */
#define AUD_REGION_TYPE    11
#define AUD_REGION_SIZE    0x64000u          /* exact size seen; others are smaller/larger */
#define AUD_REGION_MIN     0x40000u          /* accept a range in case the size shifts */
#define AUD_REGION_MAX     0x100000u
#define AUD_SIG_OFF        0x25000u          /* header signature */
#define AUD_SIG0           0xffffffffu       /* dword at +0x25000 */
#define AUD_SIG1           0x3f800000u       /* dword at +0x25010 == 1.0f */
#define AUD_LIVE_OFF       0x46000u          /* live haptic PCM start */
#define AUD_LIVE_LEN       0xe000u           /* ~56 KB span that fills while vibrating */
#define COPY_CHUNK         0x4000u

static int      g_pid      = -1;
static uint64_t g_live_va  = 0;              /* VA of the live PCM window */
static int      g_found    = 0;
static int      g_enabled  = 0;              /* off by default; enable from the dashboard */
static float    g_env      = 0.0f;           /* smoothed output envelope */
static float    g_base     = 0.0f;           /* slow baseline, for transient mode */
static volatile uint8_t  g_level     = 0;
static volatile uint16_t g_rms_milli = 0;    /* raw rms * 1000, for the dashboard/tuning */

/* Runtime-tunable (dashboard /api/haptics), so we can tune feel without re-pairing the pad.
 * DualSense haptics are a continuous textured audio signal; a rumble motor can only buzz, so by
 * default we fire on transients (rms above its own slow baseline), not the steady hum. */
static float g_gain      = 6000.0f;          /* signal -> 0..255 */
static float g_gate      = 0.008f;           /* below this, silence (tuned: 0.004 felt too busy) */
static float g_decay     = 0.65f;            /* envelope release (lower = punchier) */
static int   g_mode      = 1;                /* 1 = transient (feel hits), 0 = mean (continuous) */
static float g_base_rate = 0.03f;            /* baseline tracking speed (~0.03 => ~0.7 s) */

static int read_dword(pid_t pid, uint64_t va, uint32_t *out)
{
    uint32_t v = 0;
    if (mdbg_copyout(pid, (intptr_t)va, &v, sizeof(v)) != 0) return -1;
    *out = v;
    return 0;
}

/* Scan orbis_audiod's VM map for the haptic region; set g_pid and g_live_va. */
static int locate(void)
{
    pid_t pid = find_process_by_name("orbis_audiod.elf");
    if (pid <= 0) pid = find_process_by_name("orbis_audiod");
    if (pid <= 0) return 0;

    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid };
    size_t size = 0;
    if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0 || size == 0) return 0;
    size = size * 2 + 16384;
    uint8_t *buf = malloc(size);
    if (!buf) return 0;
    if (sysctl(mib, 4, buf, &size, NULL, 0) != 0) { free(buf); return 0; }

    uint64_t best = 0;
    int best_exact = 0;
    for (uint8_t *p = buf; p + 16 <= buf + size;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)p;
        if (kv->kve_structsize <= 0) break;
        uint64_t rsz = (uint64_t)kv->kve_end - (uint64_t)kv->kve_start;
        int pr = kv->kve_protection;
        int ok = kv->kve_type == AUD_REGION_TYPE
                 && (pr & KVME_PROT_READ) && (pr & KVME_PROT_WRITE)
                 && rsz >= AUD_REGION_MIN && rsz <= AUD_REGION_MAX;
        if (ok) {
            uint32_t s0 = 0, s1 = 0;
            uint64_t base = (uint64_t)kv->kve_start;
            if (read_dword(pid, base + AUD_SIG_OFF, &s0) == 0
                && read_dword(pid, base + AUD_SIG_OFF + 0x10, &s1) == 0
                && s0 == AUD_SIG0 && s1 == AUD_SIG1) {
                int exact = (rsz == AUD_REGION_SIZE);
                if (!best || (exact && !best_exact)) { best = base; best_exact = exact; }
            }
        }
        p += kv->kve_structsize;
    }
    free(buf);
    if (!best) return 0;

    g_pid = pid;
    g_live_va = best + AUD_LIVE_OFF;
    log_line("haptics: located orbis_audiod pid %d, haptic buffer at 0x%lx%s",
             pid, (unsigned long)g_live_va, best_exact ? "" : " (size differs)");
    return 1;
}

int haptics_init(void)
{
    if (g_found) return 1;
    elevate_privileges();            /* idempotent; needed for mdbg into a system daemon */
    g_found = locate();
    return g_found;
}

void haptics_poll(void)
{
    if (!g_enabled || !g_found) {
        g_env = 0.0f;
        g_level = 0;
        return;
    }

    static uint8_t raw[AUD_LIVE_LEN];
    for (uint32_t off = 0; off < AUD_LIVE_LEN; off += COPY_CHUNK) {
        uint32_t chunk = AUD_LIVE_LEN - off;        /* clamp so the last (partial) chunk fits raw[] */
        if (chunk > COPY_CHUNK) chunk = COPY_CHUNK;
        if (mdbg_copyout(g_pid, (intptr_t)(g_live_va + off), raw + off, chunk) != 0) {
            /* The daemon restarted or the mapping moved: drop and re-locate next time. */
            g_found = 0;
            g_env = 0.0f;
            g_level = 0;
            log_line("haptics: read failed, will re-locate");
            return;
        }
    }

    const float *f = (const float *)raw;
    uint32_t n = AUD_LIVE_LEN / 4;
    double sumsq = 0.0;
    uint32_t cnt = 0;
    for (uint32_t i = 0; i < n; i++) {
        float v = f[i];
        if (v == v && v > -1.0f && v < 1.0f) { sumsq += (double)v * v; cnt++; }
    }
    float rms = cnt ? (float)sqrt(sumsq / cnt) : 0.0f;
    g_rms_milli = (uint16_t)(rms * 1000.0f + 0.5f);

    /* Track a slow baseline; in transient mode the motor sees only what rises above it, so the
     * steady engine/footstep hum fades out and bumps/impacts/crashes punch through. */
    g_base += g_base_rate * (rms - g_base);
    float sig = rms;
    if (g_mode) { sig = rms - g_base; if (sig < 0.0f) sig = 0.0f; }
    if (sig < g_gate) sig = 0.0f;

    /* Attack instantly, release at g_decay, so hits feel sharp and don't chatter. */
    if (sig > g_env) g_env = sig;
    else g_env = g_env * g_decay + sig * (1.0f - g_decay);

    float lvl = g_env * g_gain;
    if (lvl < 0.0f) lvl = 0.0f;
    if (lvl > 255.0f) lvl = 255.0f;
    g_level = (uint8_t)lvl;
}

uint8_t haptics_level(void) { return g_level; }
uint16_t haptics_rms_milli(void) { return g_rms_milli; }
int haptics_found(void) { return g_found; }
void haptics_set_enabled(int on) { g_enabled = on ? 1 : 0; if (!on) { g_env = 0.0f; g_level = 0; } }
int haptics_enabled(void) { return g_enabled; }

void haptics_set_params(int gain, int gate_milli, int mode, int decay_pct)
{
    if (gain > 0)        g_gain  = (float)gain;
    if (gate_milli >= 0) g_gate  = (float)gate_milli / 1000.0f;
    if (mode >= 0)       g_mode  = mode ? 1 : 0;
    if (decay_pct >= 0 && decay_pct < 100) g_decay = (float)decay_pct / 100.0f;
}

void haptics_get_params(int *gain, int *gate_milli, int *mode, int *decay_pct)
{
    if (gain)       *gain       = (int)g_gain;
    if (gate_milli) *gate_milli = (int)(g_gate * 1000.0f + 0.5f);
    if (mode)       *mode       = g_mode;
    if (decay_pct)  *decay_pct  = (int)(g_decay * 100.0f + 0.5f);
}

int haptics_audio_pull(int16_t *dst, int frames)
{
    if (!g_found) { haptics_init(); return 0; }
    if (frames <= 0) return 0;
    if (frames > 1024) frames = 1024;

    /* Replay the live haptic waveform (the detailed version — voices, tyres, impacts) with a
     * seamless ring wrap and a lift so it is audible; the master volume scales it down. */
    static uint32_t rd = 0;
    static float fb[1024];
    uint32_t need = (uint32_t)frames * 4;               /* float32 */
    uint32_t first = AUD_LIVE_LEN - rd;
    if (first > need) first = need;
    if (mdbg_copyout(g_pid, (intptr_t)(g_live_va + rd), fb, first) != 0) { g_found = 0; return 0; }
    if (first < need && mdbg_copyout(g_pid, (intptr_t)g_live_va, (uint8_t *)fb + first, need - first) != 0) { g_found = 0; return 0; }
    rd = (rd + need) % AUD_LIVE_LEN;

    const float gain = 8.0f;
    for (int i = 0; i < frames; i++) {
        float f = fb[i];
        if (f != f) f = 0.0f;
        f *= gain;
        if (f > 1.0f) f = 1.0f; else if (f < -1.0f) f = -1.0f;
        dst[i] = (int16_t)(f * 32767.0f);
    }
    return frames;
}

#else  /* host build: no PS5 memory to read */

int haptics_init(void) { return 0; }
void haptics_poll(void) {}
uint8_t haptics_level(void) { return 0; }
uint16_t haptics_rms_milli(void) { return 0; }
int haptics_found(void) { return 0; }
void haptics_set_enabled(int on) { (void)on; }
int haptics_enabled(void) { return 0; }
void haptics_set_params(int gain, int gate_milli, int mode, int decay_pct)
{ (void)gain; (void)gate_milli; (void)mode; (void)decay_pct; }
void haptics_get_params(int *gain, int *gate_milli, int *mode, int *decay_pct)
{ if (gain) *gain = 0; if (gate_milli) *gate_milli = 0; if (mode) *mode = 0; if (decay_pct) *decay_pct = 0; }
int haptics_audio_pull(int16_t *dst, int frames) { (void)dst; (void)frames; return 0; }

#endif
