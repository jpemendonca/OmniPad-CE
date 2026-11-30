#include "gip_host.h"
#include "xbox_dongle.h"
#include "p256-m.h"
#include "log.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

#define GIP_AUD_SUB_FORMAT  0x02        /* GIP_AUDIO_CTRL subcommand: set format {in,out} */
#define GIP_AUD_SUB_VOLUME  0x03        /* GIP_AUDIO_CTRL subcommand: set volume + mute byte */
#define GIP_AUD_UNMUTED     0x04        /* mute byte that opens the jack */
#define GIP_PKT_MAX         58          /* longest GIP packet_length before chunking is required */
#define AUTH_GIVE_UP        3           /* handshakes failed in a row before no more are started */
#define AUTH_TIMEOUT_MS     4000        /* a handshake that got no further than this is dropped */
#define HS_PROBE_ID         1           /* the client id a pad gives the headset on its jack */

static volatile int g_auth_fails;       /* handshakes failed in a row, over every pad */
static volatile int g_hs_detected;
static volatile int g_hs_streaming;

void gip_host_auth_retry(void) { g_auth_fails = 0; }
int gip_host_headset_detected(void) { return g_hs_detected; }
int gip_host_headset_streaming(void) { return g_hs_streaming; }
void gip_host_headset_clear(int detected_too)
{
    g_hs_streaming = 0;
    if (detected_too) g_hs_detected = 0;
}

void gip_link_init(gip_link_t *l, const char *name, gip_send_fn send, void *ctx)
{
    memset(l, 0, sizeof(*l));
    snprintf(l->name, sizeof(l->name), "%s", name);
    l->send = send;
    l->ctx = ctx;
}

uint8_t gip_link_next_seq(gip_link_t *l)
{
    if (l->seq == 0) l->seq = 1;
    return l->seq++;
}

void gip_link_closed(gip_link_t *l)
{
    if (l->auth_active && !l->auth_done && g_auth_fails < 100) g_auth_fails++;
}

static int link_send(gip_link_t *l, const uint8_t *gip, int len)
{
    return l->send ? l->send(l->ctx, gip, len) : 0;
}

/* ------------------------------------------------------------------ *
 * Headset: when something is plugged into a pad's jack, the pad spawns a second GIP client
 * (non-zero low-nibble id, GIP_OPT_INTERNAL set). The host asks what it is, agrees on a format,
 * powers it on and unmutes it. From then on the transport feeds it one buffer every 8 ms.
 * ------------------------------------------------------------------ */
static uint8_t hs_next_seq(gip_link_t *l)
{
    if (l->hs_seq == 0) l->hs_seq = 1;
    return l->hs_seq++;
}

/* Derive rate/channels and the bytes carried in one 8 ms buffer from the out-format byte. */
static void hs_set_format(gip_link_t *l, uint8_t out_fmt)
{
    switch (out_fmt) {
    case GIP_AUD_FMT_16K_MONO: l->hs_rate = 16000; l->hs_ch = 1; break;
    case GIP_AUD_FMT_24K_MONO: l->hs_rate = 24000; l->hs_ch = 1; break;
    default: out_fmt = GIP_AUD_FMT_48K_STEREO; l->hs_rate = 48000; l->hs_ch = 2; break;
    }
    l->hs_out = out_fmt;
    l->hs_frame = l->hs_rate * l->hs_ch * 2 * GIP_AUDIO_MS / 1000;   /* S16 = 2 bytes/sample */
}

static void hs_send_identify(gip_link_t *l)
{
    uint8_t p[4] = { GIP_IDENTIFY, (uint8_t)(GIP_OPT_INTERNAL | l->hs_id), hs_next_seq(l), 0 };
    link_send(l, p, sizeof(p));
}

static void hs_send_format(gip_link_t *l)
{
    uint8_t p[7] = { GIP_AUDIO_CTRL, (uint8_t)(GIP_OPT_INTERNAL | l->hs_id), hs_next_seq(l),
                     3, GIP_AUD_SUB_FORMAT, l->hs_in, l->hs_out };
    link_send(l, p, sizeof(p));
}

static void hs_send_power(gip_link_t *l)
{
    uint8_t p[5] = { GIP_POWER, (uint8_t)(GIP_OPT_INTERNAL | l->hs_id), hs_next_seq(l), 1, 0x00 };
    link_send(l, p, sizeof(p));
}

/* Set volume with the unmuted flag: this is what opens the jack. */
static void hs_send_unmute(gip_link_t *l)
{
    uint8_t p[12] = { GIP_AUDIO_CTRL, (uint8_t)(GIP_OPT_INTERNAL | l->hs_id), hs_next_seq(l),
                      8, GIP_AUD_SUB_VOLUME, GIP_AUD_UNMUTED, 100, 50, 100, 0x00, 0x00, 0x00 };
    link_send(l, p, sizeof(p));
}

int gip_audio_header(gip_link_t *l, uint8_t *buf, int payload_len)
{
    int n = 0;
    buf[n++] = GIP_AUDIO_SAMPLES;
    buf[n++] = (uint8_t)(GIP_OPT_INTERNAL | l->hs_id);
    do { l->hs_aseq++; } while (l->hs_aseq == 0);        /* 1..255, never 0 */
    buf[n++] = l->hs_aseq;
    uint32_t v = (uint32_t)payload_len;                  /* varint(packet_length) */
    for (;;) { buf[n] = (uint8_t)(v & 0x7f); if (v > 0x7f) buf[n] |= 0x80; v >>= 7; n++; if (!v) break; }
    if (n % 2) { buf[n - 1] |= 0x80; buf[n++] = 0; }     /* header length must be even */
    return n;
}

/* Any packet from a non-zero client id says a headset is there. */
static void hs_seen(gip_link_t *l, uint8_t id)
{
    if (l->hs_id) return;
    l->hs_id = id;
    g_hs_detected = 1;
    log_line("%s headset client %u is there (something is in the jack)", l->name, l->hs_id);
}

void gip_link_probe_headset(gip_link_t *l)
{
    if (l->hs_id || !xbox_dongle_audio_enabled()) return;
    /* A headset did not answer IDENTIFY here, but it answers a format with the one it takes
     * (Series pad on a cable, PS5, 1 Dec) */
    uint8_t p[7] = { GIP_AUDIO_CTRL, (uint8_t)(GIP_OPT_INTERNAL | HS_PROBE_ID), hs_next_seq(l),
                     3, GIP_AUD_SUB_FORMAT, GIP_AUD_FMT_24K_MONO, GIP_AUD_FMT_48K_STEREO };
    link_send(l, p, sizeof(p));
}

/* The headset's answer to IDENTIFY: its descriptor, which says the audio formats it takes. */
static void hs_identify(gip_link_t *l, const uint8_t *pl, int pllen)
{
    if (pllen < 22) return;
    /* descriptor: 16 unknown bytes, then 8 le16 offsets; audio_formats is the 3rd (bytes 20-21) */
    unsigned off = (unsigned)pl[20] | ((unsigned)pl[21] << 8);
    unsigned upllen = (unsigned)pllen;
    if (!off || off + 1u >= upllen) return;
    uint8_t count = pl[off];
    if (!count || off + 1u + (unsigned)count * 2u > upllen) return;
    l->hs_in = pl[off + 1];
    hs_set_format(l, pl[off + 2]);
    log_line("%s headset formats=%u in=%02x out=%02x (%d Hz, %d ch)",
             l->name, count, l->hs_in, l->hs_out, l->hs_rate, l->hs_ch);
    if (xbox_dongle_audio_enabled() && l->hs_state <= GIP_HS_IDENTIFY) {
        hs_send_format(l); l->hs_state = GIP_HS_FORMAT; l->hs_at = now_ms();
    }
}

/* A GIP packet from a pad's headset client (non-zero id): drive the negotiation. */
static void hs_handle_gip(gip_link_t *l, const uint8_t *g, int len)
{
    uint8_t cmd = g[0];
    int hlen = (g[3] & 0x80) ? 6 : 4;           /* even-padded GIP header */
    const uint8_t *pl = g + hlen;
    int pllen = len - hlen;
    if (pllen < 0) return;

    if (cmd == GIP_IDENTIFY) {
        hs_identify(l, pl, pllen);
    } else if (cmd == GIP_AUDIO_CTRL && pllen >= 1) {
        if (pl[0] == GIP_AUD_SUB_FORMAT && pllen >= 3 && l->hs_state == GIP_HS_FORMAT) {
            if (pl[2] != l->hs_out) {           /* the pad proposes another format: adopt and resend */
                l->hs_in = pl[1]; hs_set_format(l, pl[2]); hs_send_format(l); l->hs_at = now_ms();
            } else {                            /* accepted */
                l->hs_state = GIP_HS_POWER; l->hs_at = now_ms();
            }
        } else if (pl[0] == GIP_AUD_SUB_VOLUME && l->hs_state == GIP_HS_VOLUME) {
            hs_send_unmute(l);
            l->hs_state = GIP_HS_STREAM; l->hs_pump_at = now_ms(); g_hs_streaming = 1;
            log_line("%s headset streaming", l->name);
        }
    }
}

void gip_link_tick(gip_link_t *l, long now)
{
    /* A pad that was authenticated before OmniPad started does not answer a second handshake. That
     * is not a pad that failed one. */
    if (l->auth_active && now - l->auth_at > AUTH_TIMEOUT_MS) {
        l->auth_active = 0;
        log_line("%s no answer to the auth handshake: it may be authenticated already", l->name);
    }
    if (!xbox_dongle_audio_enabled()) { if (l->hs_state != GIP_HS_NONE) l->hs_state = GIP_HS_NONE; return; }
    if (!l->hs_id) return;

    switch (l->hs_state) {
    case GIP_HS_NONE:
        hs_send_identify(l); l->hs_state = GIP_HS_IDENTIFY; l->hs_at = now;
        break;
    case GIP_HS_IDENTIFY:
        if (now - l->hs_at > 1200) {            /* no descriptor: assume a stereo headset and push on */
            if (!l->hs_out) { l->hs_in = GIP_AUD_FMT_24K_MONO; hs_set_format(l, GIP_AUD_FMT_48K_STEREO); }
            hs_send_format(l); l->hs_state = GIP_HS_FORMAT; l->hs_at = now;
            log_line("%s headset identify timed out, assuming 48 kHz stereo", l->name);
        }
        break;
    case GIP_HS_FORMAT:
        if (now - l->hs_at > 1200) { l->hs_state = GIP_HS_POWER; l->hs_at = now; }  /* assume accepted */
        break;
    case GIP_HS_POWER:
        if (now - l->hs_at > 1000) { hs_send_power(l); l->hs_state = GIP_HS_VOLUME; l->hs_at = now; }
        break;
    case GIP_HS_VOLUME:
        if (now - l->hs_at > 1500) {            /* no volume report: unmute anyway */
            hs_send_unmute(l);
            l->hs_state = GIP_HS_STREAM; l->hs_pump_at = now; g_hs_streaming = 1;
            log_line("%s headset streaming (unmuted without a volume report)", l->name);
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ *
 * Authentication. A TLS-1.2-style handshake where the pad holds the secret key: the host needs
 * no Microsoft secret, only public crypto (SHA-256/HMAC/PRF and ephemeral ECDH on P-256). A pad
 * runs in a reduced mode until it completes, and that is what gates headset audio. This is the v2
 * (ECDH) path; the pad upgrades to it from the v1 start. All multi-byte lengths are big-endian;
 * P-256 keys and the secret are raw big-endian, as in the Linux ecdh xone used.
 * ------------------------------------------------------------------ */
enum {
    GA_HOST_HELLO_V1 = 0x01, GA_CLIENT_HELLO_V1 = 0x02,
    GA2_HOST_HELLO = 0x21, GA2_CLIENT_HELLO = 0x22, GA2_CLIENT_CERT = 0x23,
    GA2_CLIENT_PUBKEY = 0x24, GA2_HOST_PUBKEY = 0x25, GA2_HOST_FINISH = 0x26, GA2_CLIENT_FINISH = 0x27,
};

static int varlen(uint32_t v) { int n = 1; while (v > 0x7f) { v >>= 7; n++; } return n; }

/* Encode a GIP header (command, options, sequence, packet_length varint, optional chunk_offset
 * varint), padding the whole header to an even length. Returns the header length. */
static int gip_enc_hdr(uint8_t *b, uint8_t cmd, uint8_t opt, uint8_t seq, uint32_t plen, uint32_t choff)
{
    int n = 0;
    b[n++] = cmd; b[n++] = opt; b[n++] = seq;
    uint32_t v = plen;
    for (;;) { b[n] = (uint8_t)(v & 0x7f); if (v > 0x7f) b[n] |= 0x80; v >>= 7; n++; if (!v) break; }
    int actual = n + ((opt & 0x80) ? varlen(choff) : 0);
    if (actual & 1) { b[n - 1] |= 0x80; b[n++] = 0; }   /* pad to even */
    if (opt & 0x80) { v = choff; for (;;) { b[n] = (uint8_t)(v & 0x7f); if (v > 0x7f) b[n] |= 0x80; v >>= 7; n++; if (!v) break; } }
    return n;
}

/* Send a single auth GIP chunk or packet: header and optional payload. */
static void auth_tx_raw(gip_link_t *l, uint8_t opt, uint32_t plen, uint32_t choff, const uint8_t *data)
{
    uint8_t p[12 + GIP_PKT_MAX];
    int n = gip_enc_hdr(p, GIP_AUTHENTICATE, (uint8_t)(GIP_OPT_INTERNAL | opt), gip_link_next_seq(l), plen, choff);
    if (plen) memcpy(p + n, data, plen);
    link_send(l, p, n + (int)plen);
}

/* Wrap an auth payload in GIP 0x06 packet(s). Up to 58 bytes goes whole; larger payloads are
 * chunked (first chunk now, the rest driven by the pad's acks in auth_tx_on_ack). */
static void auth_gip_send(gip_link_t *l, const uint8_t *payload, int plen, int ack)
{
    if (plen <= GIP_PKT_MAX) {
        auth_tx_raw(l, (uint8_t)(ack ? GIP_OPT_ACK_REQ : 0), (uint32_t)plen, 0, payload);
        return;
    }
    if (plen > (int)sizeof(l->tx_buf)) return;
    memcpy(l->tx_buf, payload, (size_t)plen);
    l->tx_total = (uint32_t)plen; l->tx_active = 1;
    /* first chunk: CHUNK_START | CHUNK | ACK, chunk_offset carries the total length */
    auth_tx_raw(l, GIP_OPT_CHUNK_START | GIP_OPT_CHUNK | GIP_OPT_ACK_REQ, GIP_PKT_MAX, (uint32_t)plen, l->tx_buf);
}

/* The pad acked one of our chunks: send the remaining chunks, then the empty completion. */
static void auth_tx_on_ack(gip_link_t *l, const uint8_t *g, int len)
{
    if (!l->tx_active || len < 4 + 5) return;
    const uint8_t *pl = g + 4;                  /* ack payload: unknown,command,options,length(le16),... */
    if (pl[1] != GIP_AUTHENTICATE) return;      /* an ack for some other command */
    unsigned acklen = (unsigned)pl[3] | ((unsigned)pl[4] << 8);
    if (acklen < l->tx_total) {                 /* send the rest */
        uint32_t o = GIP_PKT_MAX;
        while (o < l->tx_total) {
            uint32_t m = l->tx_total - o; if (m > GIP_PKT_MAX) m = GIP_PKT_MAX;
            int last = (o + m >= l->tx_total);
            auth_tx_raw(l, (uint8_t)(GIP_OPT_CHUNK | (last ? GIP_OPT_ACK_REQ : 0)), m, o, l->tx_buf + o);
            o += m;
        }
    } else {                                    /* all received: empty completion chunk */
        auth_tx_raw(l, GIP_OPT_CHUNK, 0, l->tx_total, NULL);
        l->tx_active = 0;
    }
}

/* Fill the auth headers of a data packet (handshake[6] + data[4] + payload + trailer[8]), hash the
 * data portion into the transcript, and send it (acknowledged). `len` is the whole struct length. */
static void auth_send(gip_link_t *l, uint8_t cmd, uint8_t *pkt, int len)
{
    int data_len = len - 6 - 8;                 /* exclude handshake header and trailer */
    pkt[0] = 0x00; pkt[1] = 0x41; pkt[2] = 0x00; pkt[3] = cmd;   /* ACKNOWLEDGE|FROM_HOST */
    pkt[4] = (uint8_t)(data_len >> 8); pkt[5] = (uint8_t)data_len;
    pkt[6] = cmd; pkt[7] = (uint8_t)(cmd >= GA2_HOST_HELLO ? 0x02 : 0x01);
    pkt[8] = (uint8_t)((data_len - 4) >> 8); pkt[9] = (uint8_t)(data_len - 4);
    l->auth_last = cmd;
    sha256_update(&l->auth_ts, pkt + 6, (size_t)data_len);
    auth_gip_send(l, pkt, len, 1);
}

/* Ask the pad to send a data packet of command `cmd` (expected payload `expect` bytes). */
static void auth_request(gip_link_t *l, uint8_t cmd, int expect)
{
    uint8_t pkt[14];
    memset(pkt, 0, sizeof(pkt));
    int data_len = expect + 4;                  /* + data header */
    pkt[0] = 0x00; pkt[1] = 0x42; pkt[2] = 0x00; pkt[3] = cmd;   /* REQUEST|FROM_HOST */
    pkt[4] = (uint8_t)(data_len >> 8); pkt[5] = (uint8_t)data_len;
    auth_gip_send(l, pkt, 14, 1);
}

static void auth2_send_hello(gip_link_t *l)
{
    uint8_t pkt[54];                            /* header10 + random32 + unknown4 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    p256_generate_random(l->auth_rh, 32);
    memcpy(pkt + 10, l->auth_rh, 32);
    auth_send(l, GA2_HOST_HELLO, pkt, 54);
}

/* Start: init the transcript and send a v1 HOST_HELLO; the pad upgrades us to v2. */
void gip_link_auth_start(gip_link_t *l)
{
    if (!xbox_dongle_audio_enabled() || g_auth_fails >= AUTH_GIVE_UP) return;
    sha256_init(&l->auth_ts);
    l->auth_active = 1; l->auth_done = 0; l->auth_tried = 1;
    l->auth_at = now_ms();
    l->auth_do_ecdh = 0; l->auth_do_complete = 0;
    p256_generate_random(l->auth_rh, 32);
    uint8_t pkt[58];                            /* header10 + random32 + unknown4 + unknown4 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    memcpy(pkt + 10, l->auth_rh, 32);
    auth_send(l, GA_HOST_HELLO_V1, pkt, 58);
    log_line("%s auth handshake started", l->name);
}

/* Abort the handshake and count the failure, so a pad that cannot be authenticated does not loop. */
static void auth_fail(gip_link_t *l)
{
    if (l->auth_active && g_auth_fails < 100) g_auth_fails++;
    l->auth_active = 0;
}

/* ECDH: our ephemeral keypair, shared secret = SHA-256(ECDH X), master = PRF(secret, "Master
 * Secret", rh||rc); then send HOST_PUBKEY. Called after the transcript has the pad's public key. */
static void auth_do_ecdh(gip_link_t *l)
{
    uint8_t our_pub[64], shared[32], secret[32], rnd[64];
    if (p256_gen_keypair(l->auth_priv, our_pub) != 0) { auth_fail(l); return; }
    if (p256_ecdh_shared_secret(shared, l->auth_priv, l->auth_cpub) != 0) { auth_fail(l); return; }
    sha256(shared, 32, secret);
    memcpy(rnd, l->auth_rh, 32); memcpy(rnd + 32, l->auth_rc, 32);
    gip_prf(secret, 32, "Master Secret", rnd, 64, l->auth_master, 48);
    uint8_t pkt[82];                            /* header10 + pubkey64 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    memcpy(pkt + 10, our_pub, 64);
    auth_send(l, GA2_HOST_PUBKEY, pkt, 82);
}

static void auth_send_finish(gip_link_t *l)
{
    uint8_t ts[32], fin[32];
    sha256_peek(&l->auth_ts, ts);
    gip_prf(l->auth_master, 48, "Host Finished", ts, 32, fin, 32);
    uint8_t pkt[50];                            /* header10 + transcript32 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    memcpy(pkt + 10, fin, 32);
    auth_send(l, GA2_HOST_FINISH, pkt, 50);
}

static void auth_send_complete(gip_link_t *l)
{
    uint8_t pl[2] = { 0x01, 0x00 };             /* context=CONTROL, control=COMPLETE; no ack */
    auth_gip_send(l, pl, 2, 0);
    l->auth_done = 1; l->auth_active = 0;
    g_auth_fails = 0;
    log_line("%s authenticated (headset audio available)", l->name);
}

/* The pad's ACK (inner command 0x01): advance based on what was sent last. */
static void auth_on_ack(gip_link_t *l)
{
    switch (l->auth_last) {
    case GA_HOST_HELLO_V1: auth_request(l, GA_CLIENT_HELLO_V1, 80); break;
    case GA2_HOST_HELLO:   auth_request(l, GA2_CLIENT_HELLO, 172); break;
    case GA2_HOST_PUBKEY:  auth_send_finish(l); break;
    case GA2_HOST_FINISH:  auth_request(l, GA2_CLIENT_FINISH, 64); break;
    default: break;
    }
}

/* A data packet from the pad (dcmd). Handlers that only request the next packet send now; those
 * that must be ordered in the transcript (pubkey, finish) defer their send via the auth_do_* flags. */
static void auth_dispatch(gip_link_t *l, uint8_t dcmd, const uint8_t *body, int blen)
{
    switch (dcmd) {
    case GA2_CLIENT_HELLO:
        if (blen >= 32) { memcpy(l->auth_rc, body, 32); auth_request(l, GA2_CLIENT_CERT, 768); }
        break;
    case GA2_CLIENT_CERT:
        auth_request(l, GA2_CLIENT_PUBKEY, 128);
        break;
    case GA2_CLIENT_PUBKEY:
        if (blen >= 64) { memcpy(l->auth_cpub, body, 64); l->auth_do_ecdh = 1; }
        break;
    case GA2_CLIENT_FINISH:
        if (blen >= 32) {
            uint8_t ts[32], expect[32];
            sha256_peek(&l->auth_ts, ts);
            gip_prf(l->auth_master, 48, "Device Finished", ts, 32, expect, 32);
            if (memcmp(body, expect, 32) == 0) { l->auth_do_complete = 1; }
            else { log_line("%s auth finish mismatch", l->name); auth_fail(l); }
        }
        break;
    default: break;
    }
}

/* Process an auth payload (the GIP 0x06 packet body, already put together if it arrived chunked). */
static void auth_process_payload(gip_link_t *l, const uint8_t *pl, int pllen)
{
    if (!l->auth_active) return;
    if (pllen < 6) return;
    uint8_t ctx = pl[0], iopts = pl[1], ierr = pl[2], hcmd = pl[3];
    if (ctx != 0x00) return;                    /* handshake context only */
    if (ierr != 0x00) { log_line("%s auth error 0x%02x", l->name, ierr); auth_fail(l); return; }
    if (iopts & 0x01) {                         /* ACKNOWLEDGE */
        if (hcmd == 0x01) auth_on_ack(l);
        else { log_line("%s auth rejected (cmd 0x%02x)", l->name, hcmd); auth_fail(l); }
        return;
    }
    if (pllen < 10) return;
    uint8_t dcmd = pl[6];
    if (hcmd != dcmd) {                          /* protocol upgrade -> v2 */
        sha256_init(&l->auth_ts);
        auth2_send_hello(l);
        return;
    }
    auth_dispatch(l, dcmd, pl + 10, pllen - 10);
    sha256_update(&l->auth_ts, pl + 6, (size_t)(pllen - 6));   /* hash data header + payload */
    if (l->auth_do_ecdh)     { l->auth_do_ecdh = 0;     auth_do_ecdh(l); }
    if (l->auth_do_complete) { l->auth_do_complete = 0; auth_send_complete(l); }
}

/* Acknowledge a received chunk (xone gip_acknowledge_pkt): length = bytes so far, remaining = rest. */
static void send_chunk_ack(gip_link_t *l, uint8_t seq, uint8_t cmd, unsigned received, unsigned total)
{
    unsigned rem = total > received ? total - received : 0;
    uint8_t ack[13] = { GIP_ACK, GIP_OPT_INTERNAL, seq, 9,
                        0x00, cmd, GIP_OPT_INTERNAL,
                        (uint8_t)received, (uint8_t)(received >> 8), 0x00, 0x00,
                        (uint8_t)rem, (uint8_t)(rem >> 8) };
    link_send(l, ack, sizeof(ack));
}

/* One packet of a chunked GIP transfer (opt has GIP_OPT_CHUNK). */
static void gip_reassemble(gip_link_t *l, const uint8_t *g, int len)
{
    uint8_t cmd = g[0], opt = g[1], seq = g[2];
    int p = 3;
    unsigned plen = 0; int sh = 0;
    do { plen |= (unsigned)(g[p] & 0x7f) << sh; sh += 7; } while ((g[p++] & 0x80) && p < len);
    unsigned choff = 0; sh = 0;
    do { choff |= (unsigned)(g[p] & 0x7f) << sh; sh += 7; } while ((g[p++] & 0x80) && p < len);
    int hl = p;
    const uint8_t *data = g + hl;
    if (opt & GIP_OPT_CHUNK_START) {            /* choff carries the total length */
        l->chunk_on = (choff <= sizeof(l->chunk_buf));
        l->chunk_cmd = cmd;
        l->chunk_total = choff;
        choff = 0;
    }
    if (l->chunk_on && cmd == l->chunk_cmd) {
        if (plen > 0 && (uint64_t)choff + plen <= l->chunk_total && hl + (int)plen <= len)
            memcpy(l->chunk_buf + choff, data, plen);
        if (opt & GIP_OPT_ACK_REQ) send_chunk_ack(l, seq, cmd, choff + plen, l->chunk_total);
        if (plen == 0) {                        /* empty chunk: transfer complete */
            if (cmd == GIP_AUTHENTICATE && l->auth_active)
                auth_process_payload(l, l->chunk_buf, (int)l->chunk_total);
            else if (cmd == GIP_IDENTIFY && (opt & 0x0f))   /* the headset's descriptor is too long for one packet */
                hs_identify(l, l->chunk_buf, (int)l->chunk_total);
            l->chunk_on = 0;
        }
    }
}

int gip_link_rx(gip_link_t *l, const uint8_t *g, int len)
{
    if (len < 4) return 0;
    uint8_t cmd = g[0], opt = g[1];
    if (opt & 0x0f) hs_seen(l, opt & 0x0f);                        /* an accessory: the headset */
    if (opt & GIP_OPT_CHUNK) { gip_reassemble(l, g, len); return 1; }
    if (opt & 0x0f) { hs_handle_gip(l, g, len); return 1; }
    if (cmd == GIP_AUTHENTICATE) {
        if (l->auth_active) {
            int hl = (g[3] & 0x80) ? 5 : 4;
            auth_process_payload(l, g + hl, len - hl);
        }
        return 1;
    }
    if (cmd == GIP_ACK) {
        if (l->tx_active) auth_tx_on_ack(l, g, len);
        return 1;
    }
    return 0;
}
