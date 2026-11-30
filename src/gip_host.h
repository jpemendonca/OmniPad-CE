#ifndef GIP_HOST_H
#define GIP_HOST_H

/* The host side of an Xbox pad's GIP link that does not depend on how the packets travel: the
 * authentication handshake, the reassembly of chunked packets, and the negotiation with the headset
 * client a pad spawns when something is plugged into its 3.5 mm jack. Ported from xone
 * (auth/auth.c, bus/protocol.c, driver/headset.c). The Xbox Wireless Adapter and the USB readers
 * each give a link a way to send a packet, feed it what they receive, and send the audio samples
 * themselves once the headset streams. */

#include "gip_crypto.h"

#include <stdint.h>

enum { GIP_ACK = 0x01, GIP_ANNOUNCE = 0x02, GIP_STATUS = 0x03, GIP_IDENTIFY = 0x04, GIP_POWER = 0x05,
       GIP_AUTHENTICATE = 0x06, GIP_GUIDE = 0x07, GIP_AUDIO_CTRL = 0x08, GIP_RUMBLE = 0x09, GIP_LED = 0x0a,
       GIP_INPUT = 0x20, GIP_AUDIO_SAMPLES = 0x60 };
#define GIP_OPT_ACK_REQ     0x10
#define GIP_OPT_INTERNAL    0x20
#define GIP_OPT_CHUNK_START 0x40
#define GIP_OPT_CHUNK       0x80

#define GIP_AUD_FMT_16K_MONO   0x05
#define GIP_AUD_FMT_24K_MONO   0x09
#define GIP_AUD_FMT_48K_STEREO 0x10
#define GIP_AUDIO_MS        8           /* one audio buffer every 8 ms */
#define GIP_AUDIO_HDR_MAX   6           /* longest audio-samples header */

/* Headset negotiation, in order */
enum { GIP_HS_NONE = 0, GIP_HS_IDENTIFY, GIP_HS_FORMAT, GIP_HS_POWER, GIP_HS_VOLUME, GIP_HS_STREAM };

/* Sends one GIP packet to the pad; nonzero if it went out */
typedef int (*gip_send_fn)(void *ctx, const uint8_t *gip, int len);

typedef struct {
    char        name[40];       /* how the log names this pad, such as "xbox: pad 1" */
    gip_send_fn send;
    void       *ctx;
    uint8_t     seq;            /* sequence of the pad's own packets, see gip_link_next_seq */

    uint8_t     hs_id;          /* headset GIP client id (low nibble); 0 = no headset seen */
    uint8_t     hs_seq;         /* sequence for headset control packets */
    uint8_t     hs_aseq;        /* sequence for audio-sample packets (1..255, skips 0) */
    int         hs_state;       /* GIP_HS_* */
    long        hs_at;          /* time of the last state change, for the staged delays */
    long        hs_pump_at;     /* next audio buffer due (ms): for the transport's own pacing */
    uint8_t     hs_in, hs_out;  /* negotiated audio format bytes */
    int         hs_rate, hs_ch, hs_frame; /* derived from hs_out: rate, channels, bytes per 8 ms */
    double      hs_phase;       /* test-tone phase */

    uint8_t     auth_active;    /* a handshake is in progress */
    uint8_t     auth_done;      /* handshake completed (COMPLETE sent) */
    uint8_t     auth_tried;     /* a handshake was already attempted on this connection */
    uint8_t     auth_last;      /* last handshake command sent */
    long        auth_at;        /* when the handshake started */
    uint8_t     auth_do_ecdh;   /* deferred: compute ECDH and send HOST_PUBKEY after the transcript update */
    uint8_t     auth_do_complete; /* deferred: send CONTROL/COMPLETE after the transcript update */
    sha256_ctx  auth_ts;        /* running handshake transcript (SHA-256) */
    uint8_t     auth_rh[32];    /* random_host */
    uint8_t     auth_rc[32];    /* random_client */
    uint8_t     auth_priv[32];  /* our ephemeral P-256 private key */
    uint8_t     auth_cpub[64];  /* the pad's P-256 public key (raw X||Y, big-endian) */
    uint8_t     auth_master[48];/* master secret */

    uint8_t     chunk_on;       /* a chunked transfer from the pad is in progress */
    uint8_t     chunk_cmd;      /* its GIP command */
    uint32_t    chunk_total;    /* expected total length */
    uint8_t     chunk_buf[1024];
    uint8_t     tx_active;      /* a chunked send to the pad is awaiting acks */
    uint32_t    tx_total;       /* payload length being sent */
    uint8_t     tx_buf[120];
} gip_link_t;

/* Start a link from zero. Call when a pad connects. */
void gip_link_init(gip_link_t *l, const char *name, gip_send_fn send, void *ctx);

/* Next sequence number for a packet to the pad itself (1..255) */
uint8_t gip_link_next_seq(gip_link_t *l);

/* Start the authentication handshake, if jack audio is wanted and this pad was not tried yet. A pad
 * shows its headset client only once it is authenticated. */
void gip_link_auth_start(gip_link_t *l);

/* Give the link one received GIP packet. Returns 1 if it was the link's business (authentication,
 * a chunked packet, an ack of a chunk, or a packet of the headset client), 0 if the caller should
 * handle it. The caller acknowledges plain packets that ask for it; the link acknowledges chunks. */
int gip_link_rx(gip_link_t *l, const uint8_t *g, int len);

/* Advance the headset negotiation on its timers. Call every few ms. Once hs_state is
 * GIP_HS_STREAM the caller sends the audio. */
void gip_link_tick(gip_link_t *l, long now);

/* Ask whether a headset is there. A pad announces its headset once: after OmniPad restarts, or
 * when the pad was authenticated before, nothing says that something is in the jack. A headset
 * that answers is taken up as if it had just appeared. */
void gip_link_probe_headset(gip_link_t *l);

/* The pad is gone. A pad that left in the middle of the handshake counts as a failed one. */
void gip_link_closed(gip_link_t *l);

/* Write the header of an audio-samples packet carrying `payload_len` bytes. Returns its length. */
int gip_audio_header(gip_link_t *l, uint8_t *buf, int payload_len);

/* Handshakes failed three times in a row are not tried again until this is called (the feature is
 * switched on again, or the test sound is asked for). */
void gip_host_auth_retry(void);

/* For the dashboard: a headset client was seen on some pad; some headset is streaming */
int gip_host_headset_detected(void);
int gip_host_headset_streaming(void);
void gip_host_headset_clear(int detected_too);

#endif /* GIP_HOST_H */
