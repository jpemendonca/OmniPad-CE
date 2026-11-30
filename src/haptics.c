#include "haptics.h"
#include "shellui_inject.h"   /* elevate_privileges, find_process_by_name */
#include "log.h"
#include "util.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>

#ifdef __PROSPERO__
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <unistd.h>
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

/* The live window is NOT a time-ordered 48 kHz ring. Offline A/B dumps + live diffs (see
 * research notes, 2026-11-30) show a POOL of fixed buffers: the first 0xC00 bytes are always
 * zero, then each 0xC00-byte buffer holds 3 grains of 256 float samples. The mixer rotates
 * through a buffer's 3 grains (grain = 256 samples = 5.3 ms at 48 kHz), overwriting the oldest.
 * Many buffers are duplicate copies of the same signal at different mixer stages. Reading a
 * window straight across the pool splices unrelated 16 ms fragments -> the chop. Instead we
 * FOLLOW ONE buffer, detect its newly-written grain per tick, and emit grains in order. */
#define GRAIN_SAMP     256u
#define BUF_GRAINS     3u
#define BUF_SAMP       (GRAIN_SAMP * BUF_GRAINS)   /* 768 floats per buffer */
#define BUF_BYTES      (BUF_SAMP * 4u)             /* 0xC00 */
#define POOL_FIRST_OFF 0xC00u                      /* first real buffer (skip the zero head) */

static int      g_pid      = -1;
static uint64_t g_live_va  = 0;              /* VA of the live PCM window */
static int      g_found    = 0;
static int      g_enabled  = 1;              /* the dashboard switches it off */
static float    g_env      = 0.0f;           /* smoothed output envelope */
static float    g_base     = 0.0f;           /* slow baseline, for transient mode */
static volatile uint8_t  g_level     = 0;
static volatile long     g_polled_at = 0;    /* when haptics_poll last ran */
static volatile uint16_t g_rms_milli = 0;    /* raw rms * 1000, for the dashboard/tuning */

/* Runtime-tunable (dashboard /api/haptics), so we can tune feel without re-pairing the pad.
 * DualSense haptics are a continuous textured audio signal; a rumble motor can only buzz, so by
 * default we fire on transients (rms above its own slow baseline), not the steady hum. */
static float g_gain      = 6000.0f;          /* signal -> 0..255 */
static float g_gate      = 0.008f;           /* below this, silence (tuned: 0.004 felt too busy) */
static float g_decay     = 0.65f;            /* envelope release (lower = punchier) */
static int   g_mode      = 1;                /* 1 = transient (feel hits), 0 = mean (continuous) */
static float g_base_rate = 0.03f;            /* baseline tracking speed (~0.03 => ~0.7 s) */
static int   g_audio_lag_ms = 30;            /* jack-audio read lag behind the wall clock (ms) */
static int   g_follow_buf    = -1;           /* jack-audio: which pool buffer to follow (-1 = auto/loudest) */

static int read_dword(pid_t pid, uint64_t va, uint32_t *out)
{
    uint32_t v = 0;
    if (mdbg_copyout(pid, (intptr_t)va, &v, sizeof(v)) != 0) return -1;
    *out = v;
    return 0;
}

/* Says why the buffer was not found, once per reason, so a console where it fails can be told
 * apart from one that is only slow to start its audio daemon. */
static void locate_failed(const char *why, int a, int b)
{
    static char last[96];
    char msg[96];
    snprintf(msg, sizeof(msg), why, a, b);
    if (strcmp(msg, last) == 0) return;
    snprintf(last, sizeof(last), "%s", msg);
    log_line("haptics: buffer not found: %s", msg);
}

/* Scan orbis_audiod's VM map for the haptic region; set g_pid and g_live_va. */
static int locate(void)
{
    pid_t pid = find_process_by_name("orbis_audiod.elf");
    if (pid <= 0) pid = find_process_by_name("orbis_audiod");
    if (pid <= 0) { locate_failed("no orbis_audiod process", 0, 0); return 0; }

    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid };
    size_t size = 0;
    if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0 || size == 0) { locate_failed("no memory map for pid %d", pid, 0); return 0; }
    size = size * 2 + 16384;
    uint8_t *buf = malloc(size);
    if (!buf) return 0;
    if (sysctl(mib, 4, buf, &size, NULL, 0) != 0) { free(buf); return 0; }

    uint64_t best = 0;
    int best_exact = 0, candidates = 0, unread = 0;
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
            candidates++;
            if (read_dword(pid, base + AUD_SIG_OFF, &s0) != 0 || read_dword(pid, base + AUD_SIG_OFF + 0x10, &s1) != 0) {
                unread++;
            } else if (s0 == AUD_SIG0 && s1 == AUD_SIG1) {
                int exact = (rsz == AUD_REGION_SIZE);
                if (!best || (exact && !best_exact)) { best = base; best_exact = exact; }
            }
        }
        p += kv->kve_structsize;
    }
    free(buf);
    if (!best) { locate_failed("%d regions of the right kind, %d of them unreadable, none with the signature", candidates, unread); return 0; }

    g_pid = pid;
    g_live_va = best + AUD_LIVE_OFF;
    log_line("haptics: located orbis_audiod pid %d, haptic buffer at 0x%lx%s",
             pid, (unsigned long)g_live_va, best_exact ? "" : " (size differs)");
    return 1;
}

static int init_locked(void)
{
    if (g_found) return 1;
    elevate_privileges();            /* idempotent; needed for mdbg into a system daemon */
    g_found = locate();
    return g_found;
}

static void poll_locked(void)
{
    g_polled_at = now_ms();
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

/* A level nobody refreshed is not played: the polling thread can be busy starting an adapter, and
 * a pad would hold its last buzz for those seconds. */
#define LEVEL_STALE_MS 200
uint8_t haptics_level(void) { return now_ms() - g_polled_at > LEVEL_STALE_MS ? 0 : g_level; }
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

/* The haptics choices survive a restart, like the jack-audio ones. */
#define HAPTICS_CFG_PATH "/data/anypad/haptics.cfg"

void haptics_save(void)
{
    FILE *f = fopen(HAPTICS_CFG_PATH ".tmp", "w");
    if (!f) { log_line("haptics: cannot write %s", HAPTICS_CFG_PATH); return; }
    int gain, gate, mode, decay;
    haptics_get_params(&gain, &gate, &mode, &decay);
    fprintf(f, "enabled=%d\ngain=%d\ngate=%d\nmode=%d\ndecay=%d\n", g_enabled, gain, gate, mode, decay);
    if (fclose(f) != 0 || rename(HAPTICS_CFG_PATH ".tmp", HAPTICS_CFG_PATH) != 0)
        log_line("haptics: cannot save %s", HAPTICS_CFG_PATH);
}

void haptics_load(void)
{
    FILE *f = fopen(HAPTICS_CFG_PATH, "r");
    if (!f) return;                              /* first run: keep the defaults */
    char line[64];
    int gain = 0, gate = -1, mode = -1, decay = -1;
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "enabled=%d", &v) == 1) haptics_set_enabled(v);
        else if (sscanf(line, "gain=%d", &v) == 1) gain = v;
        else if (sscanf(line, "gate=%d", &v) == 1) gate = v;
        else if (sscanf(line, "mode=%d", &v) == 1) mode = v;
        else if (sscanf(line, "decay=%d", &v) == 1) decay = v;
    }
    fclose(f);
    haptics_set_params(gain, gate, mode, decay);
    haptics_get_params(&gain, &gate, &mode, &decay);
    log_line("haptics: restored: %s, gate %d, gain %d, mode %d, decay %d", g_enabled ? "on" : "off", gate, gain, mode, decay);
}

void haptics_set_audio_lag(int ms) { g_audio_lag_ms = ms < 0 ? 0 : ms > 290 ? 290 : ms; }
int haptics_audio_lag(void) { return g_audio_lag_ms; }

/* Which pool buffer the jack-audio read follows: <0 = auto (loudest), else a fixed buffer index. */
void haptics_set_follow_buf(int idx) { g_follow_buf = idx < 0 ? -1 : idx; }
int  haptics_follow_buf(void) { return g_follow_buf; }


/* Ordered FIFO of decoded haptic samples (grains appended in write order, drained by the pump). */
#define HFIFO_SAMP 4096u
static float    g_hfifo[HFIFO_SAMP];
static uint32_t g_hf_w = 0, g_hf_r = 0, g_hf_n = 0;
static int      g_hf_primed = 0;
static float    g_prev_grains[BUF_SAMP];     /* last snapshot of the followed buffer */
static int      g_last_grain = -1;           /* last grain index we consumed (-1 = not locked) */
static int      g_seeded = 0;
static uint32_t g_follow_off = 0;            /* byte offset of the followed buffer (0 = not chosen) */
static int      g_silent_ticks = 0;
static float    g_declick = 0.0f;            /* 0..1 fade envelope across silence<->audio edges */
static float    g_declick_hold = 0.0f;       /* last emitted sample, decayed into underflow (fade-out tail) */

static void hfifo_push(const float *s, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        g_hfifo[g_hf_w] = s[i];
        g_hf_w = (g_hf_w + 1) % HFIFO_SAMP;
        if (g_hf_n < HFIFO_SAMP) g_hf_n++;
        else g_hf_r = (g_hf_r + 1) % HFIFO_SAMP;   /* overflow: drop oldest */
    }
}

/* Pick the loudest buffer in the known-safe window as the one to follow (final-stage haptics is
 * among the loudest; a duplicate/inverted twin of it still sounds identical). One bounded read. */
static uint32_t pick_follow_off(void)
{
    static float win[AUD_LIVE_LEN / 4];
    if (mdbg_copyout(g_pid, (intptr_t)g_live_va, win, AUD_LIVE_LEN) != 0) { g_found = 0; return POOL_FIRST_OFF; }
    uint32_t best_off = POOL_FIRST_OFF; float best = -1.0f;
    for (uint32_t off = POOL_FIRST_OFF; off + BUF_BYTES <= AUD_LIVE_LEN; off += BUF_BYTES) {
        const float *b = win + off / 4;
        float e = 0.0f;
        for (uint32_t i = 0; i < BUF_SAMP; i++) e += b[i] * b[i];
        if (e > best) { best = e; best_off = off; }
    }
    return best_off;
}

static int audio_pull_locked(int16_t *dst, int frames)
{
    if (!g_found) { init_locked(); return 0; }
    if (frames <= 0) return 0;
    if (frames > 1024) frames = 1024;

    /* Decide which buffer to follow: a fixed index if the dashboard pinned one, else the loudest. */
    if (g_follow_buf >= 0) {
        uint32_t off = POOL_FIRST_OFF + (uint32_t)g_follow_buf * BUF_BYTES;
        if (off + BUF_BYTES > AUD_LIVE_LEN) off = POOL_FIRST_OFF;
        if (off != g_follow_off) { g_follow_off = off; g_last_grain = -1; g_seeded = 0; }
    } else if (g_follow_off == 0 || g_silent_ticks > 250) {
        g_follow_off = pick_follow_off();
        g_last_grain = -1; g_seeded = 0; g_silent_ticks = 0;
    }

    /* Read just the one followed buffer (3 KB) — a small steady read, lighter than the old window. */
    float cur[BUF_SAMP];
    if (mdbg_copyout(g_pid, (intptr_t)(g_live_va + g_follow_off), cur, BUF_BYTES) != 0) { g_found = 0; return 0; }

    /* Detect newly-written grain(s) and append them in rotation order (0->1->2->0...). */
    if (!g_seeded) {
        memcpy(g_prev_grains, cur, sizeof(cur));
        g_seeded = 1; g_last_grain = -1;
    } else if (g_last_grain < 0) {
        /* Not yet locked: whichever grain changed is the current write position. */
        for (uint32_t g = 0; g < BUF_GRAINS; g++) {
            if (memcmp(cur + g * GRAIN_SAMP, g_prev_grains + g * GRAIN_SAMP, GRAIN_SAMP * 4) != 0) {
                hfifo_push(cur + g * GRAIN_SAMP, GRAIN_SAMP);
                memcpy(g_prev_grains + g * GRAIN_SAMP, cur + g * GRAIN_SAMP, GRAIN_SAMP * 4);
                g_last_grain = (int)g;
            }
        }
    } else {
        int expected = (g_last_grain + 1) % (int)BUF_GRAINS;
        int appended = 0;
        for (int guard = 0; guard < (int)BUF_GRAINS; guard++) {
            if (memcmp(cur + expected * GRAIN_SAMP, g_prev_grains + expected * GRAIN_SAMP, GRAIN_SAMP * 4) == 0)
                break;
            hfifo_push(cur + (uint32_t)expected * GRAIN_SAMP, GRAIN_SAMP);
            memcpy(g_prev_grains + expected * GRAIN_SAMP, cur + (uint32_t)expected * GRAIN_SAMP, GRAIN_SAMP * 4);
            g_last_grain = expected;
            expected = (g_last_grain + 1) % (int)BUF_GRAINS;
            appended = 1;
        }
        /* Re-sync: the expected slot was stale but a *different* slot got fresh data — e.g. after a
         * silent gap the mixer resumed at another rotation slot. Jump to the changed slot instead of
         * waiting (which would splice a soon-overwritten grain). This kills the onset pops. */
        if (!appended) {
            for (uint32_t g = 0; g < BUF_GRAINS; g++) {
                if (memcmp(cur + g * GRAIN_SAMP, g_prev_grains + g * GRAIN_SAMP, GRAIN_SAMP * 4) != 0) {
                    hfifo_push(cur + g * GRAIN_SAMP, GRAIN_SAMP);
                    memcpy(g_prev_grains + g * GRAIN_SAMP, cur + g * GRAIN_SAMP, GRAIN_SAMP * 4);
                    g_last_grain = (int)g;
                }
            }
        }
    }

    /* Prime with ~2 grains of cushion so the pump never underflows on grain-rate jitter. */
    if (!g_hf_primed && g_hf_n >= 2 * GRAIN_SAMP) g_hf_primed = 1;

    int out = 0, had_real = 0;
    if (g_hf_primed) {
        for (; out < frames; out++) {
            int have = (g_hf_n > 0);
            float raw;
            if (have) {
                raw = tanhf(g_hfifo[g_hf_r] * 8.0f);   /* soft clip: no harsh distortion on loud hits */
                g_hf_r = (g_hf_r + 1) % HFIFO_SAMP;
                g_hf_n--;
                g_declick_hold = raw;                  /* remember, for a smooth fade-out tail */
                had_real = 1;
            } else {
                raw = g_declick_hold;                  /* underflow: hold last value and let it decay */
                g_declick_hold *= 0.985f;
            }
            /* One-pole fade toward 1 while we have data, toward 0 on underflow (~0.3 ms edge). Kills
             * the click at every silence<->audio boundary; in steady state it rides at ~1.0 (no-op). */
            float target = have ? 1.0f : 0.0f;
            g_declick += (target - g_declick) * 0.06f;
            dst[out] = (int16_t)(raw * g_declick * 32767.0f);
            if (!have && g_declick < 0.002f) { out++; break; }   /* faded fully out: stop, pad rest */
        }
        if (g_hf_n == 0) g_hf_primed = 0;        /* ran dry: re-prime before resuming */
    }
    for (int i = out; i < frames; i++) dst[i] = 0;   /* pad underflow / pre-prime with silence */

    g_silent_ticks = had_real ? 0 : g_silent_ticks + 1;
    return frames;
}

/* ---- Game audio: orbis_audiod's output-bus rings -------------------------------------------
 * Found offline in the same dumps (research/dumps/audiod_*): seven anonymous rw regions of exactly
 * 128 KB, each one a ring with a 16-byte header { u32 size = 0x20000, u32 write_off, u32 time_us,
 * u32 write_off } followed by interleaved stereo float32 at 48 kHz. write_off counts from the
 * region start and wraps inside the data area (size - header). The mixer appends 256 frames at a
 * time. Unlike the haptic pool this is a true ring with its write head published, so we just
 * follow it a fixed cushion behind. Reads are one 16-byte header plus one small block per tick,
 * always from the dongle thread (never mdbg-read orbis_audiod from a second thread). */
#define GA_RING_SIZE   0x20000u
#define GA_HDR         0x10u
#define GA_DATA        (GA_RING_SIZE - GA_HDR)
#define GA_REGION_TYPE 1
#define GA_MAX_RINGS   8
#define GA_FRAME_BYTES 8u                        /* stereo float32 */
#define GA_CUSHION     768u                      /* frames kept between us and the write head */
#define GA_MAX_LAG     4096u                     /* further behind than this: jump forward */
#define GA_MAX_FRAMES  512
#define GA_FADE_FRAMES 256

static uint64_t g_ga_va[GA_MAX_RINGS];
static int      g_ga_n = 0;                      /* rings located (0 = not located) */
static int      g_ga_pid = -1;
static int      g_ga_retry = 0;                  /* ticks until the next locate attempt */
static int      g_ga_bus = 0;                    /* which ring to play (dashboard bus=) */
static int      g_ga_cur_bus = -1;
static int      g_ga_gain_pct = 400;             /* the mix sits around -15 dBFS; lift it */
static uint32_t g_ga_cur = 0;                    /* our read offset inside the data area */
static int      g_ga_synced = 0;
static int      g_ga_waiting = 0;                /* ran dry: wait for the cushion to refill */
static int      g_ga_fade = 0;                   /* fade-in frames left after a (re)sync */

static int ga_header(pid_t pid, uint64_t va, uint32_t *write_off)
{
    uint32_t h[4];
    if (mdbg_copyout(pid, (intptr_t)va, h, sizeof(h)) != 0) return -1;
    if (h[0] != GA_RING_SIZE || h[1] < GA_HDR || h[1] >= GA_RING_SIZE) return -1;
    *write_off = (h[1] - GA_HDR) & ~(GA_FRAME_BYTES - 1);
    return 0;
}

static int ga_locate(void)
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

    int n = 0;
    for (uint8_t *p = buf; p + 16 <= buf + size && n < GA_MAX_RINGS;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)p;
        if (kv->kve_structsize <= 0) break;
        uint64_t rsz = (uint64_t)kv->kve_end - (uint64_t)kv->kve_start;
        int pr = kv->kve_protection;
        uint32_t w;
        if (kv->kve_type == GA_REGION_TYPE && rsz == GA_RING_SIZE
            && (pr & KVME_PROT_READ) && (pr & KVME_PROT_WRITE)
            && ga_header(pid, (uint64_t)kv->kve_start, &w) == 0)
            g_ga_va[n++] = (uint64_t)kv->kve_start;
        p += kv->kve_structsize;
    }
    free(buf);
    if (!n) return 0;
    g_ga_pid = pid;
    g_ga_n = n;
    g_ga_synced = 0;
    log_line("gameaudio: located %d bus rings in orbis_audiod pid %d, first at 0x%lx",
             n, pid, (unsigned long)g_ga_va[0]);
    return 1;
}

/* Linear up to 0.7, then a soft knee to 1.0: music stays clean, peaks don't wrap or crackle. */
static float ga_limit(float x)
{
    float a = fabsf(x);
    if (a <= 0.7f) return x;
    a = 0.7f + 0.3f * tanhf((a - 0.7f) / 0.3f);
    return x < 0.0f ? -a : a;
}

void gameaudio_reset(void) { g_ga_synced = 0; g_ga_waiting = 0; }
void gameaudio_set_bus(int idx) { g_ga_bus = idx < 0 ? 0 : idx >= GA_MAX_RINGS ? GA_MAX_RINGS - 1 : idx; }
int  gameaudio_bus(void) { return g_ga_bus; }
int  gameaudio_buses(void) { return g_ga_n; }
void gameaudio_set_gain(int pct) { g_ga_gain_pct = pct < 0 ? 0 : pct > 1600 ? 1600 : pct; }
int  gameaudio_gain(void) { return g_ga_gain_pct; }

static int gameaudio_pull_locked(int16_t *dst, int frames)
{
    if (frames <= 0) return 0;
    if (frames > GA_MAX_FRAMES) frames = GA_MAX_FRAMES;
    if (!g_ga_n) {
        if (g_ga_retry > 0) { g_ga_retry--; return 0; }
        g_ga_retry = 250;                        /* ~2 s between attempts at the 8 ms pump rate */
        elevate_privileges();                    /* idempotent; needed for mdbg into the daemon */
        if (!ga_locate()) return 0;
    }
    int bus = g_ga_bus < g_ga_n ? g_ga_bus : 0;
    if (bus != g_ga_cur_bus) { g_ga_cur_bus = bus; g_ga_synced = 0; }
    uint64_t va = g_ga_va[bus];

    uint32_t w;
    if (ga_header(g_ga_pid, va, &w) != 0) {      /* daemon restarted or the mapping moved */
        g_ga_n = 0; g_ga_synced = 0;
        log_line("gameaudio: ring header read failed, will re-locate");
        return 0;
    }

    uint32_t need = (uint32_t)frames * GA_FRAME_BYTES;
    uint32_t avail = (w + GA_DATA - g_ga_cur) % GA_DATA;
    if (!g_ga_synced || avail > GA_MAX_LAG * GA_FRAME_BYTES) {
        g_ga_cur = (w + GA_DATA - GA_CUSHION * GA_FRAME_BYTES) % GA_DATA;
        avail = GA_CUSHION * GA_FRAME_BYTES;
        g_ga_synced = 1; g_ga_waiting = 0; g_ga_fade = GA_FADE_FRAMES;
    }
    if (g_ga_waiting && avail >= GA_CUSHION * GA_FRAME_BYTES) { g_ga_waiting = 0; g_ga_fade = GA_FADE_FRAMES; }
    if (g_ga_waiting || avail < need) {          /* ran dry: silence until the cushion is back */
        g_ga_waiting = 1;
        return 0;
    }

    static float fb[GA_MAX_FRAMES * 2];
    uint32_t first = GA_DATA - g_ga_cur;
    if (first > need) first = need;
    if (mdbg_copyout(g_ga_pid, (intptr_t)(va + GA_HDR + g_ga_cur), fb, first) != 0
        || (first < need && mdbg_copyout(g_ga_pid, (intptr_t)(va + GA_HDR), (uint8_t *)fb + first, need - first) != 0)) {
        g_ga_n = 0; g_ga_synced = 0;
        return 0;
    }
    g_ga_cur = (g_ga_cur + need) % GA_DATA;

    float gain = (float)g_ga_gain_pct / 100.0f;
    for (int i = 0; i < frames; i++) {
        float k = gain;
        if (g_ga_fade > 0) { k *= (float)(GA_FADE_FRAMES - g_ga_fade) / (float)GA_FADE_FRAMES; g_ga_fade--; }
        for (int ch = 0; ch < 2; ch++) {
            float f = fb[i * 2 + ch];
            if (f != f) f = 0.0f;
            dst[i * 2 + ch] = (int16_t)(ga_limit(f * k) * 32767.0f);
        }
    }
    return frames;
}

/* Every read of orbis_audiod goes through one of these four, and none of them overlaps a ptrace
 * session (see debug_trylock). While one runs, a round is skipped: the level goes stale and the
 * jack gets no frames, for the fraction of a second it lasts. */
int haptics_init(void)
{
    if (!debug_trylock()) return g_found;
    int r = init_locked();
    debug_unlock();
    return r;
}

void haptics_poll(void)
{
    if (!debug_trylock()) return;
    poll_locked();
    debug_unlock();
}

int haptics_audio_pull(int16_t *dst, int frames)
{
    if (!debug_trylock()) return 0;
    int n = audio_pull_locked(dst, frames);
    debug_unlock();
    return n;
}

int gameaudio_pull(int16_t *dst, int frames)
{
    if (!debug_trylock()) return 0;
    int n = gameaudio_pull_locked(dst, frames);
    debug_unlock();
    return n;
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
void haptics_set_audio_lag(int ms) { (void)ms; }
int haptics_audio_lag(void) { return 0; }
void haptics_set_follow_buf(int idx) { (void)idx; }
int haptics_follow_buf(void) { return -1; }
int gameaudio_pull(int16_t *dst, int frames) { (void)dst; (void)frames; return 0; }
void gameaudio_reset(void) {}
void gameaudio_set_bus(int idx) { (void)idx; }
int gameaudio_bus(void) { return 0; }
int gameaudio_buses(void) { return 0; }
void gameaudio_set_gain(int pct) { (void)pct; }
int gameaudio_gain(void) { return 0; }

#endif
