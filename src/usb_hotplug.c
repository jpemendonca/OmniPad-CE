#include "usb_hotplug.h"
#include "usb_controllers.h"
#include "pad_drivers.h"
#include "pad_rumble.h"
#include "gip_host.h"
#include "haptics.h"
#include "bt_adapter.h"
#include "xbox_dongle.h"
#include "ps5_vpad.h"
#include "log.h"
#include "rest.h"
#include "util.h"
#include "capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>

#ifdef __PROSPERO__
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usb_endian.h>
#include <dev/usb/usbdi.h>
#endif

typedef struct {
    int                   active;
    int                   slot;
    int                   fd;        /* /dev/ugenX.Y control device */
    char                  dev_path[32];
    uint16_t              vid, pid;
    const pad_driver_t   *drv;       /* per-model behaviour, see pad_drivers.c */
    usb_controller_type_t type;
    const char           *name;
    pad_conn_type_t       conn_type;
    pthread_t             thread;
    volatile int          stop_thread;
    volatile int          starting;     /* its reader thread is still running the handshake */
    long                  idle_release_ms;  /* free the slot after this long without input; 0 = never */

#ifdef __PROSPERO__
    struct usb_fs_endpoint endpoints[4];
    uint8_t               in_index;
    uint8_t               out_index;
    int                   has_out;
    int                   use_fs;
    void                 *fs_frame[4];
    uint32_t              fs_len[4];
    uint8_t               rx_buf[64];
    uint8_t               tx_buf[64];
    int                   in_pending;   /* an IN transfer is queued in the kernel */
    int                   in_done;      /* it completed while send_packet was polling */
    volatile int          can_rumble;   /* its driver has a rumble packet and the pad an OUT endpoint */
    long                  rumble_at;    /* when its motors were last checked */
    pad_rumble_t          rumble;       /* the levels it took last */
    uint8_t               rumble_seq;
    int                   rumble_fails; /* rumble packets it refused in a row */
    gip_link_t            link;         /* an Xbox pad's authentication and the headset on its jack */
    int                   audio_ok;     /* its audio endpoint is open: see audio_pump */
    int                   audio_busy[2];/* that transfer is queued in the kernel */
    int                   audio_fails;  /* audio transfers refused in a row */
    int                   audio_playing;
    long                  audio_probe_at;
    /* What the stream did since the last log line, while it is new */
    long                  audio_log_at, audio_since;
    unsigned              audio_sent, audio_ok_n, audio_bad_n, audio_ready, audio_asked;
    int                   audio_bad_status, audio_peak;
    uint8_t               audio_buf[2][8 * 198];
    void                 *audio_frame[2][8];
    uint32_t              audio_len[2][8];
#else
    int                   ep_fd[6];
#endif
} usb_slot_device_t;

typedef struct {
    usb_slot_device_t devices[MAX_SLOTS];
    long              last_scan_time;
    pthread_mutex_t   lock;
} usb_hotplug_state_t;

static usb_hotplug_state_t g_usb_hotplug;
static uint32_t s_last_seen[6][21] = {{0}};

#ifdef __PROSPERO__

static void find_usb_endpoints(int fd, int gip, uint8_t *in_addr, uint8_t *out_addr)
{
    *in_addr = 0;
    *out_addr = 0;
    struct usb_gen_descriptor desc;
    uint8_t raw[512];
    memset(&desc, 0, sizeof(desc));
    memset(raw, 0, sizeof(raw));
    desc.ugd_data = raw;
    desc.ugd_maxlen = sizeof(raw);
    if (ioctl(fd, USB_GET_FULL_DESC, &desc) != 0) return;
    int len = desc.ugd_actlen;
    if (len <= 0 || len > (int)sizeof(raw)) len = (int)sizeof(raw);

    uint8_t ins[8], outs[8];
    int in_cnt = 0, out_cnt = 0;
    int offset = 0;
    while (offset + 2 <= len) {
        int entry = raw[offset];
        if (entry < 2 || offset + entry > len) break;
        uint8_t bDescriptorType = raw[offset + 1];
        if (bDescriptorType == 0x05 && entry >= 5) { /* Endpoint descriptor */
            uint8_t ep_addr = raw[offset + 2];
            uint8_t ep_attr = raw[offset + 3] & 0x03;
            if (ep_attr == 0x03 || ep_attr == 0x02) { /* Interrupt or Bulk */
                if ((ep_addr & 0x80) && in_cnt < 8) ins[in_cnt++] = ep_addr;
                else if (!(ep_addr & 0x80) && out_cnt < 8) outs[out_cnt++] = ep_addr;
            }
        }
        offset += entry;
    }

    if (gip) {
        /* Only Xbox One / Series X|S (GIP) uses EP 0x82 IN and 0x02 OUT */
        for (int i = 0; i < in_cnt; i++) {
            if (ins[i] == 0x82) { *in_addr = 0x82; break; }
        }
        for (int i = 0; i < out_cnt; i++) {
            if (outs[i] == 0x02) { *out_addr = 0x02; break; }
        }
    } else {
        /* Xbox 360, Machenike G5 Pro, ShanWan, Switch, DS4, DS3 all use EP 0x81 IN */
        for (int i = 0; i < in_cnt; i++) {
            if (ins[i] == 0x81) { *in_addr = 0x81; break; }
        }
        for (int i = 0; i < out_cnt; i++) {
            if (outs[i] == 0x02) { *out_addr = 0x02; break; }
        }
        if (*out_addr == 0) {
            for (int i = 0; i < out_cnt; i++) {
                if (outs[i] == 0x01) { *out_addr = 0x01; break; }
            }
        }
    }

    if (*in_addr == 0 && in_cnt > 0) *in_addr = ins[0];
    if (*out_addr == 0 && out_cnt > 0) *out_addr = outs[0];
}

/* Jack audio on a cable. An Xbox pad carries it on USB interface 1, whose alternate setting 1 has
 * two isochronous endpoints (xone's transport/wired.c). Each transfer holds 8 packets of 1 ms, each
 * one a GIP audio-samples packet. Two transfers are kept queued so the pad never runs dry while the
 * reader is busy. Checked on the PS5 with a Series pad (FW 11.40, 1 Dec): the console takes the
 * alternate setting and the isochronous writes, and the pad keeps working as a controller. */
#define AUDIO_FRAMES    8                    /* packets per transfer, 1 ms each */
#define AUDIO_SAMPLES   48                   /* stereo frames in one packet at 48 kHz */
#define AUDIO_PAYLOAD   (AUDIO_SAMPLES * 4)
#define AUDIO_PKT       (GIP_AUDIO_HDR_MAX + AUDIO_PAYLOAD)
#define AUDIO_XFERS     2
#define AUDIO_INDEX     2                    /* usb_fs indexes 2 and 3 */
#define AUDIO_GIVE_UP   20                   /* transfers refused in a row before audio stops for this pad */
#define AUDIO_PROBE_MS  3000                 /* how often a pad is asked whether a headset is on its jack */
#define AUDIO_AUTH_MS   500                  /* let the pad settle after power-on before the handshake */

/* The one pad on a cable that plays: the mix it reads has a single reader. -1: none. */
static volatile int g_audio_slot = -1;

/* Finds the isochronous OUT endpoint of interface 1, alternate setting 1, and switches the
 * interface to it. Must run before USB_FS_INIT: changing the setting closes the open endpoints.
 * Returns the endpoint address, or 0 if the pad has none or the console refused. */
static uint8_t audio_select_interface(int fd, const char *path)
{
    struct usb_gen_descriptor desc;
    uint8_t raw[512];
    memset(&desc, 0, sizeof(desc));
    memset(raw, 0, sizeof(raw));
    desc.ugd_data = raw;
    desc.ugd_maxlen = sizeof(raw);
    if (ioctl(fd, USB_GET_FULL_DESC, &desc) != 0) return 0;
    int len = desc.ugd_actlen;
    if (len <= 0 || len > (int)sizeof(raw)) len = (int)sizeof(raw);
    int iface = -1, alt = -1, maxp = 0;
    uint8_t iso_out = 0;
    for (int off = 0; off + 2 <= len; ) {
        int entry = raw[off];
        if (entry < 2 || off + entry > len) break;
        if (raw[off + 1] == 0x04 && entry >= 9) {
            iface = raw[off + 2];
            alt = raw[off + 3];
        } else if (raw[off + 1] == 0x05 && entry >= 7 && iface == 1 && alt == 1
                   && (raw[off + 3] & 0x03) == 0x01 && !(raw[off + 2] & 0x80)) {
            iso_out = raw[off + 2];
            maxp = raw[off + 4] | raw[off + 5] << 8;
        }
        off += entry;
    }
    if (!iso_out) return 0;
    if (maxp < AUDIO_PKT) {
        log_line("usb_hotplug: %s audio endpoint 0x%02x takes %d bytes, %d needed: no jack audio", path, iso_out, maxp, AUDIO_PKT);
        return 0;
    }
    int one = 1;
    ioctl(fd, USB_CLAIM_INTERFACE, &one);
    struct usb_alt_interface ai;
    memset(&ai, 0, sizeof(ai));
    ai.uai_interface_index = 1;
    ai.uai_alt_index = 1;
    if (ioctl(fd, USB_SET_ALTINTERFACE, &ai) != 0) {
        log_line("usb_hotplug: %s audio interface not switched on (%s): no jack audio", path, strerror(errno));
        return 0;
    }
    return iso_out;
}

static int audio_open(usb_slot_device_t *sdev, uint8_t iso_out)
{
    for (int k = 0; k < AUDIO_XFERS; k++) {
        struct usb_fs_open op;
        memset(&op, 0, sizeof(op));
        op.max_bufsize = AUDIO_FRAMES * AUDIO_PKT;
        op.max_frames = AUDIO_FRAMES;
        op.ep_index = (uint8_t)(AUDIO_INDEX + k);
        op.ep_no = iso_out;
        if (ioctl(sdev->fd, USB_FS_OPEN, &op) != 0) {
            log_line("usb_hotplug: %s audio endpoint 0x%02x not opened (%s): no jack audio", sdev->dev_path, iso_out, strerror(errno));
            return 0;
        }
    }
    log_line("usb_hotplug: %s jack audio endpoint 0x%02x ready", sdev->dev_path, iso_out);
    return 1;
}

static int usb_fs_setup_device(usb_slot_device_t *sdev)
{
    int iface = 0;
    ioctl(sdev->fd, USB_CLAIM_INTERFACE, &iface);

    int config = 0;
    if (ioctl(sdev->fd, USB_GET_CONFIG, &config) == 0 && (config & 0xff) == 0xff) {
        config = 0;
        ioctl(sdev->fd, USB_SET_CONFIG, &config);
    }

    uint8_t in_addr = 0, out_addr = 0;
    int gip = (sdev->drv->flags & PADDRV_GIP) != 0;
    uint8_t iso_out = gip && xbox_dongle_audio_enabled() ? audio_select_interface(sdev->fd, sdev->dev_path) : 0;
    find_usb_endpoints(sdev->fd, gip, &in_addr, &out_addr);

    if (in_addr == 0) {
        in_addr = gip ? 0x82 : 0x81;
    }
    if (out_addr == 0 && (sdev->type == CTRL_XBOX_XINPUT)) {
        out_addr = gip ? 0x02 : 0x01;
    }

    struct usb_fs_init init;
    memset(sdev->endpoints, 0, sizeof(sdev->endpoints));
    memset(&init, 0, sizeof(init));
    init.pEndpoints = sdev->endpoints;
    init.ep_index_max = iso_out ? AUDIO_INDEX + AUDIO_XFERS : 2;

    if (ioctl(sdev->fd, USB_FS_INIT, &init) != 0) {
        if (errno != ENOTTY && errno != ENXIO && errno != EIO && errno != EBADF) {
            log_line("usb_hotplug: USB_FS_INIT failed for %s (%s)", sdev->dev_path, strerror(errno));
        }
        return 0;
    }

    sdev->in_index = 0;
    struct usb_fs_open open_in;
    int in_opened = 0;
    uint8_t try_ins[] = { in_addr, 0x81, 0x82, 0x83, 0x84 };
    for (size_t i = 0; i < sizeof(try_ins); i++) {
        if (try_ins[i] == 0) continue;
        memset(&open_in, 0, sizeof(open_in));
        open_in.max_bufsize = 64;
        open_in.max_frames = 1;
        open_in.ep_index = sdev->in_index;
        open_in.ep_no = try_ins[i];
        if (ioctl(sdev->fd, USB_FS_OPEN, &open_in) == 0) {
            in_addr = try_ins[i];
            in_opened = 1;
            break;
        }
    }
    if (!in_opened) {
        log_line("usb_hotplug: USB_FS_OPEN IN failed for %s (%s)", sdev->dev_path, strerror(errno));
        return 0;
    }

    sdev->has_out = 0;
    uint8_t try_outs[] = { out_addr, 0x02, 0x01, 0x03, 0x04 };
    for (size_t i = 0; i < sizeof(try_outs); i++) {
        if (try_outs[i] == 0) continue;
        sdev->out_index = 1;
        struct usb_fs_open open_out;
        memset(&open_out, 0, sizeof(open_out));
        open_out.max_bufsize = 64;
        open_out.max_frames = 1;
        open_out.ep_index = sdev->out_index;
        open_out.ep_no = try_outs[i];
        if (ioctl(sdev->fd, USB_FS_OPEN, &open_out) == 0) {
            out_addr = try_outs[i];
            sdev->has_out = 1;
            break;
        }
    }

    sdev->fs_frame[0] = sdev->rx_buf;
    sdev->fs_len[0] = sizeof(sdev->rx_buf);
    sdev->endpoints[0].ppBuffer = &sdev->fs_frame[0];
    sdev->endpoints[0].pLength = &sdev->fs_len[0];
    sdev->endpoints[0].nFrames = 1;
    sdev->endpoints[0].flags = USB_FS_FLAG_SINGLE_SHORT_OK;

    sdev->fs_frame[1] = sdev->tx_buf;
    sdev->fs_len[1] = sizeof(sdev->tx_buf);
    sdev->endpoints[1].ppBuffer = &sdev->fs_frame[1];
    sdev->endpoints[1].pLength = &sdev->fs_len[1];
    sdev->endpoints[1].nFrames = 1;
    sdev->endpoints[1].flags = USB_FS_FLAG_SINGLE_SHORT_OK;

    sdev->use_fs = 1;
    log_line("usb_hotplug: %s claimed via USB_FS (IN=0x%02x, OUT=0x%02x)",
             sdev->name, in_addr, out_addr);
    sdev->audio_ok = iso_out && audio_open(sdev, iso_out);
    return 1;
}

/* An audio transfer finished: its slot is free again, and how it ended is counted. */
static void audio_done(usb_slot_device_t *dev, int ep_index)
{
    const struct usb_fs_endpoint *ep = &dev->endpoints[ep_index];
    dev->audio_busy[ep_index - AUDIO_INDEX] = 0;
    if ((ep->status == USB_ERR_NORMAL_COMPLETION || ep->status == USB_ERR_SHORT_XFER) && ep->aFrames == ep->nFrames) {
        dev->audio_ok_n++;
    } else {
        dev->audio_bad_n++;
        dev->audio_bad_status = ep->status;
    }
}

static int usb_fs_recv_packet(usb_slot_device_t *dev, uint8_t *buffer, uint32_t length, int timeout_ms)
{
    if (!dev->use_fs) return -1;
    struct usb_fs_endpoint *ep = &dev->endpoints[dev->in_index];

    /* Keep one IN transfer queued with no kernel timeout and re-arm it only after it
     * completes. Letting it time out every 15ms and restarting it drops reports from
     * pads that only send on change (e.g. the 8BitDo 2.4G dongle): a press or release
     * landing in the stop/restart window is lost. */
    if (!dev->in_pending) {
        uint32_t ask_len = length > 64 ? 64 : length;
        dev->fs_len[dev->in_index] = ask_len;
        ep->timeout = 0;

        struct usb_fs_start start;
        memset(&start, 0, sizeof(start));
        start.ep_index = dev->in_index;
        if (ioctl(dev->fd, USB_FS_START, &start) != 0 && errno != EBUSY) return -1;
        dev->in_pending = 1;
    }

    int spins = timeout_ms / 4 + 1;
    while (spins-- > 0) {
        int done = dev->in_done;
        if (!done) {
            struct usb_fs_complete complete;
            memset(&complete, 0, sizeof(complete));
            if (ioctl(dev->fd, USB_FS_COMPLETE, &complete) == 0) {
                /* USB_FS_COMPLETE reports whichever endpoint finished, not the one asked for. An audio
                 * transfer that finished must be queued again at once: back to the reader. */
                if (complete.ep_index >= AUDIO_INDEX && complete.ep_index < AUDIO_INDEX + AUDIO_XFERS) {
                    audio_done(dev, complete.ep_index);
                    return 0;
                }
                if (complete.ep_index != dev->in_index) continue;
                done = 1;
            } else if (errno != EBUSY && errno != ETIMEDOUT && errno != EAGAIN && errno != EWOULDBLOCK) {
                return -1;
            }
        }
        if (done) {
            dev->in_done = 0;
            dev->in_pending = 0;
            if (ep->status == USB_ERR_NORMAL_COMPLETION || ep->status == USB_ERR_SHORT_XFER) {
                uint32_t n = dev->fs_len[dev->in_index];
                if (n > length) n = length;
                memcpy(buffer, dev->rx_buf, n);
                return (int)n;
            }
            return 0;
        }

        struct timeval wait;
        fd_set rset, wset;
        FD_ZERO(&rset);
        FD_ZERO(&wset);
        FD_SET(dev->fd, &rset);
        FD_SET(dev->fd, &wset);
        wait.tv_sec = 0;
        wait.tv_usec = 4000;
        select(dev->fd + 1, &rset, &wset, NULL, &wait);
    }
    return 0;
}

static int usb_fs_send_packet(usb_slot_device_t *dev, const uint8_t *buffer, uint32_t length, int timeout_ms)
{
    if (!dev->use_fs || !dev->has_out) return -1;
    struct usb_fs_endpoint *ep = &dev->endpoints[dev->out_index];
    uint32_t send_len = length > 64 ? 64 : length;
    memcpy(dev->tx_buf, buffer, send_len);
    dev->fs_len[dev->out_index] = send_len;
    ep->timeout = (uint16_t)timeout_ms;

    struct usb_fs_start start;
    memset(&start, 0, sizeof(start));
    start.ep_index = dev->out_index;
    if (ioctl(dev->fd, USB_FS_START, &start) != 0) {
        if (errno != EBUSY) return -1;
    }

    int spins = timeout_ms / 5 + 1;
    while (spins-- > 0) {
        struct usb_fs_complete complete;
        memset(&complete, 0, sizeof(complete));
        if (ioctl(dev->fd, USB_FS_COMPLETE, &complete) == 0) {
            if (complete.ep_index == dev->in_index) {
                /* The queued IN transfer finished first; hand it to the next recv */
                dev->in_done = 1;
                continue;
            }
            if (complete.ep_index >= AUDIO_INDEX && complete.ep_index < AUDIO_INDEX + AUDIO_XFERS) {
                audio_done(dev, complete.ep_index);
                continue;
            }
            return (ep->status == USB_ERR_NORMAL_COMPLETION || ep->status == USB_ERR_SHORT_XFER) ? (int)send_len : -1;
        }
        if (errno != EBUSY) return -1;
        usleep(4000);
    }
    return -1;
}

static void ack_gip_packet(usb_slot_device_t *dev, const uint8_t *report, int count)
{
    if (!dev->has_out || !report || count < 4) return;
    size_t offset = 0;
    while (offset + 4 <= (size_t)count) {
        const uint8_t *msg = report + offset;
        size_t payload = msg[3];
        if (msg[1] & GIP_OPT_CHUNK) break;      /* a chunk carries an offset too, and gip_host acknowledges it */
        if ((msg[3] & 0x80) || payload < 2 || payload > 60 || offset + 4 + payload > (size_t)count) break;
        offset += 4 + payload;
        if ((msg[1] & 0x10) == 0) continue;
        uint8_t client = (uint8_t)((msg[1] & 0x0f) | 0x20);
        uint8_t ack[13];
        memset(ack, 0, sizeof(ack));
        ack[0] = 0x01;
        ack[1] = client;
        ack[2] = msg[2];
        ack[3] = 0x09;
        ack[5] = msg[0];
        ack[6] = client;
        ack[7] = (uint8_t)payload;
        usb_fs_send_packet(dev, ack, sizeof(ack), 40);
    }
}

#endif /* __PROSPERO__ */

/* Raw reports are logged while a pad is new: reports showed the decoded state only on a button
 * press, so a stick that never moved left, or a PS press nobody made, could not be traced
 * (issues 9, 13, 3) */
#define RAW_LOG_FOR_MS   90000
#define RAW_LOG_EVERY_MS 250
#define RAW_LOG_BYTES    32

/* Logs one report as bytes next to what it decoded to */
static void log_raw_report(int slot, const char *why, const uint8_t *report, int n, const pad_state_t *st)
{
    char hex[RAW_LOG_BYTES * 3 + 1];
    hex_dump(report, (size_t)(n < RAW_LOG_BYTES ? n : RAW_LOG_BYTES), hex, sizeof(hex));
    log_line("usb_hotplug: slot %d %s, %d bytes: %s-> 0x%08x LX=%d LY=%d RX=%d RY=%d L2=%d R2=%d",
             slot, why, n, hex, (unsigned)st->buttons, st->lx, st->ly, st->rx, st->ry, st->l2, st->r2);
}

#ifdef __PROSPERO__
static int link_send(void *ctx, const uint8_t *gip, int len)
{
    return usb_fs_send_packet(ctx, gip, (uint32_t)len, 40) > 0;
}

/* Authenticates the pad, follows the headset on its jack and, once that streams, keeps both audio
 * transfers queued. The samples come from the mix the Xbox adapter's thread prepares. */
static void audio_pump(usb_slot_device_t *dev, long now, long started_at)
{
    gip_link_t *l = &dev->link;
    if (!dev->audio_ok) return;
    if (!l->auth_tried && now - started_at > AUDIO_AUTH_MS) gip_link_auth_start(l);
    if (!l->hs_id && !l->auth_active && l->auth_tried && now - dev->audio_probe_at > AUDIO_PROBE_MS) {
        dev->audio_probe_at = now;
        gip_link_probe_headset(l);
    }
    gip_link_tick(l, now);
    if (l->hs_state != GIP_HS_STREAM) return;
    if (l->hs_rate != 48000 || l->hs_ch != 2) {
        log_line("usb_hotplug: slot %d headset wants %d Hz, %d ch: only 48 kHz stereo is sent on a cable",
                 dev->slot, l->hs_rate, l->hs_ch);
        dev->audio_ok = 0;
        return;
    }
    if (g_audio_slot < 0) g_audio_slot = dev->slot;
    if (g_audio_slot != dev->slot) return;

    /* While the stream is new, say every 2 s what it did: transfers queued and how they ended, how
     * much of what was asked the mix had ready, and the loudest sample. A silent jack with clean
     * transfers and a zero peak has no source; with a nonzero peak the pad is not playing it. */
    if (dev->audio_playing && now - dev->audio_since < 120000 && now - dev->audio_log_at >= 2000) {
        log_line("usb_hotplug: slot %d audio: %u queued, %u done, %u failed (status %d), mix ready %u of %u frames, peak %d",
                 dev->slot, dev->audio_sent, dev->audio_ok_n, dev->audio_bad_n, dev->audio_bad_status,
                 dev->audio_ready, dev->audio_asked, dev->audio_peak);
        dev->audio_log_at = now;
        dev->audio_sent = dev->audio_ok_n = dev->audio_bad_n = dev->audio_ready = dev->audio_asked = 0;
        dev->audio_bad_status = dev->audio_peak = 0;
    }
    for (int k = 0; k < AUDIO_XFERS; k++) {
        if (dev->audio_busy[k]) continue;
        int16_t pcm[AUDIO_FRAMES * AUDIO_SAMPLES * 2];
        dev->audio_ready += (unsigned)xbox_dongle_usb_audio_read(pcm, AUDIO_FRAMES * AUDIO_SAMPLES);
        dev->audio_asked += AUDIO_FRAMES * AUDIO_SAMPLES;
        for (int i = 0; i < AUDIO_FRAMES * AUDIO_SAMPLES * 2; i++) {
            int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
            if (v > dev->audio_peak) dev->audio_peak = v;
        }
        for (int i = 0; i < AUDIO_FRAMES; i++) {
            uint8_t *p = dev->audio_buf[k] + i * AUDIO_PKT;
            int h = gip_audio_header(l, p, AUDIO_PAYLOAD);
            memcpy(p + h, pcm + i * AUDIO_SAMPLES * 2, AUDIO_PAYLOAD);   /* little-endian, as the wire is */
            dev->audio_frame[k][i] = p;
            dev->audio_len[k][i] = (uint32_t)(h + AUDIO_PAYLOAD);
        }
        struct usb_fs_endpoint *ep = &dev->endpoints[AUDIO_INDEX + k];
        ep->ppBuffer = dev->audio_frame[k];
        ep->pLength = dev->audio_len[k];
        ep->nFrames = AUDIO_FRAMES;
        ep->flags = 0;
        ep->timeout = 100;
        struct usb_fs_start start;
        memset(&start, 0, sizeof(start));
        start.ep_index = (uint8_t)(AUDIO_INDEX + k);
        if (ioctl(dev->fd, USB_FS_START, &start) == 0) {
            dev->audio_busy[k] = 1;
            dev->audio_fails = 0;
            dev->audio_sent++;
            if (!dev->audio_playing) {
                dev->audio_playing = 1;
                dev->audio_since = dev->audio_log_at = now;
                log_line("usb_hotplug: slot %d jack audio streaming", dev->slot);
            }
        } else if (++dev->audio_fails >= AUDIO_GIVE_UP) {
            log_line("usb_hotplug: slot %d refused %d audio transfers in a row (%s), jack audio is off for this pad",
                     dev->slot, dev->audio_fails, strerror(errno));
            dev->audio_ok = 0;
        }
    }
}

#define RUMBLE_EVERY_MS 20
#define RUMBLE_GIVE_UP  5      /* a pad that refuses this many in a row gets no more: each costs up to 40 ms of input */

/* Dashboard rumble test: slot, levels, end time */
static pthread_mutex_t g_test_lock = PTHREAD_MUTEX_INITIALIZER;
static int          g_test_slot = -1;
static pad_rumble_t g_test_level;
static long         g_test_until;

static int send_rumble(usb_slot_device_t *dev, const pad_rumble_t *want)
{
    uint8_t pkt[PAD_RUMBLE_MAX];
    if (++dev->rumble_seq == 0) dev->rumble_seq = 1;   /* GIP: 0 is not a sequence number */
    size_t n = pad_rumble_packet(dev->drv, want, dev->rumble_seq, pkt);
    return n > 0 && usb_fs_send_packet(dev, pkt, (uint32_t)n, 40) > 0;
}

/* Passes the game's vibration, its trigger effects and the haptics envelope on to the pad, when
 * they change. `l2` and `r2` are how far its triggers are pressed. */
static void forward_rumble(usb_slot_device_t *dev, uint8_t l2, uint8_t r2, long now)
{
    if (!dev->can_rumble || now - dev->rumble_at < RUMBLE_EVERY_MS) return;
    dev->rumble_at = now;

    pad_rumble_t want = { 0, 0, 0, 0 };
    pthread_mutex_lock(&g_test_lock);
    int testing = g_test_slot == dev->slot && now < g_test_until;
    if (testing) want = g_test_level;
    pthread_mutex_unlock(&g_test_lock);
    vpad_feedback_t fb;
    if (!testing && vpad_get_feedback(dev->slot, &fb))
        pad_rumble_mix(fb.large, fb.small, fb.l2_effect, fb.r2_effect, l2, r2, haptics_level(), &want);
    if (memcmp(&want, &dev->rumble, sizeof(want)) == 0) return;

    if (send_rumble(dev, &want)) {
        dev->rumble = want;
        dev->rumble_fails = 0;
    } else if (++dev->rumble_fails >= RUMBLE_GIVE_UP) {
        dev->can_rumble = 0;
        log_line("usb_hotplug: slot %d refused %d rumble packets in a row, rumble is off for this pad",
                 dev->slot, dev->rumble_fails);
    }
}

int usb_hotplug_rumble_pads(void)
{
    int n = 0;
    for (int i = 0; i < MAX_SLOTS; i++) n += g_usb_hotplug.devices[i].active && g_usb_hotplug.devices[i].can_rumble;
    return n;
}

int usb_hotplug_test_rumble(int slot, const pad_rumble_t *levels, int ms)
{
    if (slot < 0 || slot >= MAX_SLOTS) return PAD_RUMBLE_NONE;
    const usb_slot_device_t *dev = &g_usb_hotplug.devices[slot];
    if (!dev->active || !dev->can_rumble) return PAD_RUMBLE_NONE;
    pthread_mutex_lock(&g_test_lock);
    g_test_slot = slot;
    g_test_level = *levels;
    g_test_until = now_ms() + (ms < 0 ? 0 : ms > 5000 ? 5000 : ms);
    pthread_mutex_unlock(&g_test_lock);
    log_line("usb_hotplug: rumble test on slot %d (%d/%d, triggers %d/%d, %d ms)", slot,
             levels->large, levels->small, levels->l2, levels->r2, ms);
    /* Only GIP carries the trigger motors */
    return (dev->drv->flags & PADDRV_GIP) ? PAD_RUMBLE_TRIGGERS : PAD_RUMBLE_MOTORS;
}
#else
int usb_hotplug_rumble_pads(void) { return 0; }
int usb_hotplug_test_rumble(int slot, const pad_rumble_t *levels, int ms) { (void)slot; (void)levels; (void)ms; return PAD_RUMBLE_NONE; }
#endif

static void *usb_reader_worker(void *arg)
{
    usb_slot_device_t *dev = (usb_slot_device_t *)arg;
    uint8_t report[256];
    pad_state_t st;
    
    long last_data_time = now_ms();
    long last_led_time = 0;
    long last_log_t = 0;
    int consecutive_errors = 0;
    long started_at = now_ms(), last_raw_t = 0;
    uint8_t last_raw[RAW_LOG_BYTES];
    int last_raw_len = 0;
    uint32_t reports = 0, unparsed = 0, last_buttons = 0;

    log_line("usb_hotplug: Reader thread started for slot %d (%s on %s)",
             dev->slot, dev->name, dev->dev_path);

    if (dev->starting) {
        /* An 8BitDo adapter in Switch mode left each of these requests to time out: 15 s on the main
         * loop stopped every pad and read as rest mode (issue 11). Only this pad waits here. */
        usb_init_controller_handshake(dev->fd, dev->type);
#ifdef __PROSPERO__
        if (!usb_fs_setup_device(dev)) {
            log_line("usb_hotplug: Failed to setup usb_fs for %s, closing", dev->dev_path);
            dev->stop_thread = 1;
            dev->starting = 0;
            return NULL;
        }
#endif
        vpad_add(dev->slot, dev->conn_type, dev->name);
        dev->starting = 0;
    }

#ifdef __PROSPERO__
    int is_xbox_one = (dev->drv->flags & PADDRV_GIP) != 0;
    int is_genuine_x360 = (dev->drv->flags & PADDRV_X360_KEEPALIVE) != 0;
    if (dev->use_fs && dev->has_out && is_xbox_one) {
        static const uint8_t power_on[] = {0x05, 0x20, 0x00, 0x01, 0x00};
        static const uint8_t s_init[] = {
            0x05, 0x20, 0x00, 0x0f, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x55, 0x53, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
        };
        static const uint8_t led_on[] = {0x0a, 0x20, 0x00, 0x03, 0x00, 0x01, 0x14};
        usb_fs_send_packet(dev, power_on, sizeof(power_on), 80);
        usleep(10000);
        usb_fs_send_packet(dev, s_init, sizeof(s_init), 80);
        usleep(10000);
        usb_fs_send_packet(dev, led_on, sizeof(led_on), 80);
        log_line("usb_hotplug: GIP power/s_init/led sent on slot %d", dev->slot);
    }
    if (dev->use_fs && dev->has_out && dev->type == CTRL_NINTENDO_SWITCH_PRO) {
        /* What a Switch sends on the interrupt OUT endpoint (Linux hid-nintendo): handshake, then
         * "no timeout", then full reports. An 8BitDo receiver in Switch Pro mode dropped off USB
         * about 3 s after the control-request handshake alone, as a Pro Controller does without
         * "no timeout" (reports RP9X, Q6BP, 6UUV). */
        static const uint8_t handshake[] = {0x80, 0x02};
        static const uint8_t no_timeout[] = {0x80, 0x04};
        static const uint8_t full_reports[] = {0x01, 0x00, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x03, 0x30};
        int r1 = usb_fs_send_packet(dev, handshake, sizeof(handshake), 80);
        usleep(20000);
        int r2 = usb_fs_send_packet(dev, no_timeout, sizeof(no_timeout), 80);
        usleep(20000);
        int r3 = usb_fs_send_packet(dev, full_reports, sizeof(full_reports), 80);
        log_line("usb_hotplug: Switch handshake sent on OUT for slot %d -> %d %d %d", dev->slot, r1, r2, r3);
    }
    if (dev->use_fs && dev->has_out && (dev->drv->flags & PADDRV_XINPUT_LED_OUT)) {
        /* XInput hosts set the player LED on the interrupt OUT endpoint right after
         * connecting. Without it the 8BitDo Ultimate 2C stays silent and re-enumerates
         * after a few seconds; the SET_REPORT handshake does not count. */
        static const uint8_t led_p1[] = {0x01, 0x03, 0x02};
        int r = usb_fs_send_packet(dev, led_p1, sizeof(led_p1), 80);
        log_line("usb_hotplug: XInput player LED sent on OUT for slot %d -> %d", dev->slot, r);
    }
    uint8_t rumble_probe[PAD_RUMBLE_MAX], last_l2 = 0, last_r2 = 0;
    dev->can_rumble = dev->use_fs && dev->has_out && pad_rumble_packet(dev->drv, &dev->rumble, 1, rumble_probe) > 0;
    log_line("usb_hotplug: slot %d %s", dev->slot, dev->can_rumble ? "takes rumble" : "has no rumble");
    char link_name[40];
    snprintf(link_name, sizeof(link_name), "usb_hotplug: slot %d", dev->slot);
    gip_link_init(&dev->link, link_name, link_send, dev);
#endif

    while (!dev->stop_thread) {
        long cur_time = now_ms();

#ifdef __PROSPERO__
        /* Send periodic Player 1 LED / keepalive ONLY for genuine Microsoft Xbox 360 controller */
        if (dev->use_fs && dev->has_out && is_genuine_x360 && (cur_time - last_led_time > 1500)) {
            last_led_time = cur_time;
            uint8_t x360_led[] = { 0x01, 0x03, 0x06 };
            usb_fs_send_packet(dev, x360_led, sizeof(x360_led), 40);
        }
        forward_rumble(dev, last_l2, last_r2, cur_time);
        if (is_xbox_one) audio_pump(dev, cur_time, started_at);
#endif

        int n = 0;
#ifdef __PROSPERO__
        if (dev->use_fs) {
            n = usb_fs_recv_packet(dev, report, sizeof(report), dev->audio_playing ? 4 : 15);
            if (n > 0 && is_xbox_one) {
                ack_gip_packet(dev, report, n);
                /* Authentication and the headset's packets are the link's, not input */
                if (gip_link_rx(&dev->link, report, n)) n = 0;
            }
        }
#else
        for (int i = 0; i < 6; i++) {
            if (dev->ep_fd[i] >= 0) {
                ssize_t rb = read(dev->ep_fd[i], report, sizeof(report));
                if (rb > 0) { n = (int)rb; break; }
            }
        }
        if (n <= 0 && dev->fd >= 0) {
            ssize_t rb = read(dev->fd, report, sizeof(report));
            if (rb > 0) n = (int)rb;
        }
#endif

        if (n > 0) {
            consecutive_errors = 0;
            int parsed = pad_driver_parse(dev->drv, report, (size_t)n, &st);
            int status = parsed == PAD_PARSE_STATUS;
            if (status) parsed = 0;
            reports++;
            if (!parsed && !status) unparsed++;
            int cmp = n < RAW_LOG_BYTES ? n : RAW_LOG_BYTES;
            if (cur_time - started_at < RAW_LOG_FOR_MS && cur_time - last_raw_t >= RAW_LOG_EVERY_MS &&
                (cmp != last_raw_len || memcmp(report, last_raw, (size_t)cmp) != 0)) {
                last_raw_t = cur_time;
                memcpy(last_raw, report, (size_t)cmp);
                last_raw_len = cmp;
                log_raw_report(dev->slot, parsed ? "report" : status ? "status packet" : "report not parsed", report, n, &st);
            }
            if (parsed && (st.buttons & PAD_BTN_PS) && !(last_buttons & PAD_BTN_PS))
                log_raw_report(dev->slot, "PS pressed", report, n, &st);
            if (parsed) last_buttons = st.buttons;
            if (capture_wants(dev->slot)) {
                capture_add(CAPTURE_KIND_USB, dev->slot, dev->vid, dev->pid, report, n, parsed,
                            st.buttons, st.lx, st.ly, st.rx, st.ry, st.l2, st.r2);
            }
            if (parsed) {
                st.conn_type = dev->conn_type;
                st.vid = dev->vid;
                st.pid = dev->pid;
                snprintf(st.controller_name, sizeof(st.controller_name), "%s", dev->name);
                /* Slot freed (2.4G standby, rest mode, or the dashboard) while the pad stayed
                 * plugged in: its next input brings the virtual pad back */
                if (vpad_slot_is_free(dev->slot) && !rest_quiet()) {
                    log_line("usb_hotplug: slot %d controller active — re-arming virtual pad", dev->slot);
                    vpad_add(dev->slot, dev->conn_type, dev->name);
                }
                vpad_update(dev->slot, &st);
                last_data_time = cur_time;
#ifdef __PROSPERO__
                last_l2 = st.l2;
                last_r2 = st.r2;
#endif

                if (st.buttons != 0 && (cur_time - last_log_t > 300)) {
                    last_log_t = cur_time;
                    log_line("usb_hotplug: slot %d button press 0x%08x (LX=%d LY=%d)",
                             dev->slot, (unsigned)st.buttons, st.lx, st.ly);
                }
            } else if (!status && cur_time - last_log_t > 2000) {
                last_log_t = cur_time;
                log_line("usb_hotplug: slot %d unparsed %d bytes: %02x %02x %02x %02x %02x %02x",
                         dev->slot, n, report[0], report[1], report[2], report[3], report[4], report[5]);
            }
        } else if (n < 0) {
            consecutive_errors++;
            if (consecutive_errors >= 50) {
                log_line("usb_hotplug: slot %d disconnected (read error n=%d, errs=%d) — terminating reader",
                         dev->slot, n, consecutive_errors);
                dev->stop_thread = 1;
                break;
            }
        } else if (cur_time - last_data_time > 3000 && cur_time - last_log_t > 3000) {
            last_log_t = cur_time;
            log_line("usb_hotplug: slot %d idle/standby (n=%d, use_fs=%d)",
                     dev->slot, n, dev->use_fs);
            /* No packets for idle_release_ms: assume the pad behind the dongle was switched off and release the vpad to free the user profile */
            if (dev->idle_release_ms > 0 && (cur_time - last_data_time > dev->idle_release_ms)) {
                if (!vpad_slot_is_free(dev->slot)) {
                    log_line("usb_hotplug: slot %d 2.4G dongle idle for %lds — releasing virtual pad to standby",
                             dev->slot, dev->idle_release_ms / 1000);
                    vpad_remove(dev->slot);
                }
            }
        }

#ifdef __PROSPERO__
        if (dev->audio_playing) continue;    /* the receive above already waited; audio cannot wait 4 ms more */
#endif
        usleep(4000); /* ~250 Hz polling tick */
    }


#ifdef __PROSPERO__
    if (g_audio_slot == dev->slot) g_audio_slot = -1;
    gip_link_closed(&dev->link);
    const pad_rumble_t still = { 0, 0, 0, 0 };
    if (dev->can_rumble && memcmp(&dev->rumble, &still, sizeof(still)) != 0) send_rumble(dev, &still);
    dev->can_rumble = 0;
    if (dev->use_fs && dev->fd >= 0) {
        struct usb_fs_uninit uninit;
        memset(&uninit, 0, sizeof(uninit));
        ioctl(dev->fd, USB_FS_UNINIT, &uninit);
        dev->use_fs = 0;
    }
#endif

    log_line("usb_hotplug: Reader thread stopped for slot %d after %ld ms, %u reports, %u not parsed",
             dev->slot, now_ms() - started_at, (unsigned)reports, (unsigned)unparsed);
    return NULL;
}

static int is_device_claimed(const char *path)
{
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (g_usb_hotplug.devices[i].active &&
            strcmp(g_usb_hotplug.devices[i].dev_path, path) == 0) {
            return 1;
        }
    }
    return 0;
}

static int find_free_slot(void)
{
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (!g_usb_hotplug.devices[i].active && vpad_slot_is_free(i)) {
            return i;
        }
    }
    return -1;
}

/* Fills summary (if not NULL) with each interface's class/subclass/protocol and endpoint count, from
 * the configuration the kernel already read: an unknown device's log line then says what it offers. */
static usb_controller_type_t usb_inspect_descriptors(int fd, const char **name_out, char *summary, size_t n)
{
    if (summary && n) summary[0] = 0;
#ifdef __PROSPERO__
    struct usb_gen_descriptor desc;
    uint8_t raw[512];
    memset(&desc, 0, sizeof(desc));
    memset(raw, 0, sizeof(raw));
    desc.ugd_data = raw;
    desc.ugd_maxlen = sizeof(raw);
    if (ioctl(fd, USB_GET_FULL_DESC, &desc) != 0) return CTRL_UNKNOWN;
    int len = desc.ugd_actlen;
    if (len <= 0 || len > (int)sizeof(raw)) len = (int)sizeof(raw);

    usb_controller_type_t found = CTRL_UNKNOWN;
    size_t used = 0;
    int endpoints = -1;
    int offset = 0;
    while (offset + 2 <= len) {
        int entry = raw[offset];
        if (entry < 2 || offset + entry > len) break;
        uint8_t bDescriptorType = raw[offset + 1];
        if (bDescriptorType == 0x04 && entry >= 9) { /* Interface descriptor */
            uint8_t if_class = raw[offset + 5];
            uint8_t if_subclass = raw[offset + 6];

            if (summary && endpoints >= 0 && used < n) used += (size_t)snprintf(summary + used, n - used, " %d ep,", endpoints);
            if (summary && used < n) used += (size_t)snprintf(summary + used, n - used, " %02x/%02x/%02x", if_class, if_subclass, raw[offset + 7]);
            endpoints = 0;

            /* Xbox 360 / XInput interface (Class 0xFF, SubClass 0x5D) */
            if (if_class == 0xFF && if_subclass == 0x5D && found == CTRL_UNKNOWN) {
                if (name_out) *name_out = "XInput Compatible Controller";
                found = CTRL_XBOX_XINPUT;
            }
        } else if (bDescriptorType == 0x05 && endpoints >= 0) {
            endpoints++;
        }
        offset += entry;
    }
    if (summary && endpoints >= 0 && used < n) snprintf(summary + used, n - used, " %d ep", endpoints);
    return found;
#else
    (void)fd; (void)name_out; (void)n;
#endif
    return CTRL_UNKNOWN;
}

/* Logs the HID report descriptor of each HID interface: it says where a pad puts its buttons and sticks,
 * so a driver can be written from a report instead of guessed from raw bytes (a GameSir in HID mode read
 * as XInput, report AWDX; a G7 Pro dongle taken for a keyboard). Read-only standard request, once per
 * device seen, never on the console's own Bluetooth radio. */
#define HID_DESC_LOG_MAX 256
#define HID_DESC_LINE    32

static void log_hid_report_descriptors(int fd, uint16_t vid, uint16_t pid)
{
#ifdef __PROSPERO__
    if (vid == 0x0e8d || vid == 0x1286) return;
    struct usb_gen_descriptor desc;
    uint8_t raw[512];
    memset(&desc, 0, sizeof(desc));
    desc.ugd_data = raw;
    desc.ugd_maxlen = sizeof(raw);
    if (ioctl(fd, USB_GET_FULL_DESC, &desc) != 0) return;
    int len = desc.ugd_actlen;
    if (len <= 0 || len > (int)sizeof(raw)) len = (int)sizeof(raw);

    int iface = -1, logged = 0;
    for (int off = 0; off + 2 <= len && logged < 3; ) {
        int entry = raw[off];
        if (entry < 2 || off + entry > len) break;
        if (raw[off + 1] == 0x04 && entry >= 9) {
            iface = raw[off + 5] == 0x03 ? raw[off + 2] : -1;          /* HID class only */
        } else if (raw[off + 1] == 0x21 && entry >= 9 && iface >= 0 && raw[off + 6] == 0x22) {
            int want = raw[off + 7] | (raw[off + 8] << 8);
            uint8_t rd[HID_DESC_LOG_MAX];
            struct usb_ctl_request req;
            memset(&req, 0, sizeof(req));
            req.ucr_request.bmRequestType = 0x81;                     /* standard, to an interface */
            req.ucr_request.bRequest = 0x06;                          /* GET_DESCRIPTOR */
            USETW(req.ucr_request.wValue, 0x2200);                    /* report descriptor */
            USETW(req.ucr_request.wIndex, (uint16_t)iface);
            USETW(req.ucr_request.wLength, (uint16_t)(want < HID_DESC_LOG_MAX ? want : HID_DESC_LOG_MAX));
            req.ucr_data = rd;
            req.ucr_flags = USB_SHORT_XFER_OK;
            logged++;
            if (ioctl(fd, USB_DO_REQUEST, &req) != 0) {
                log_line("usb_hotplug: %04x:%04x interface %d report descriptor not read (%s)", vid, pid, iface, strerror(errno));
            } else {
                int got = req.ucr_actlen > 0 && req.ucr_actlen <= HID_DESC_LOG_MAX ? req.ucr_actlen : 0;
                log_line("usb_hotplug: %04x:%04x interface %d report descriptor, %d of %d bytes:", vid, pid, iface, got, want);
                for (int i = 0; i < got; i += HID_DESC_LINE) {
                    char hex[HID_DESC_LINE * 3 + 1];
                    size_t used = 0;
                    for (int k = i; k < got && k < i + HID_DESC_LINE; k++)
                        used += (size_t)snprintf(hex + used, sizeof(hex) - used, "%02x ", rd[k]);
                    log_line("usb_hotplug:   %s", hex);
                }
            }
            iface = -1;
        }
        off += entry;
    }
#else
    (void)fd; (void)vid; (void)pid;
#endif
}

static void probe_usb_devices(void)
{
    char path[32];

    for (int bus = 0; bus <= 5; bus++) {
        for (int dev = 1; dev <= 20; dev++) {
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", bus, dev);

            if (is_device_claimed(path) || bt_adapter_owns(path) || xbox_dongle_owns(path)) continue;

            int fd = open(path, O_RDWR | O_NONBLOCK);
            if (fd < 0) continue;

            uint16_t vid = 0, pid = 0;
#ifdef __PROSPERO__
            struct usb_device_descriptor dd;
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0) {
                vid = UGETW(dd.idVendor);
                pid = UGETW(dd.idProduct);

                /* Explicitly ignore non-gamepad classes:
                 * 0x08 = Mass Storage, 0x09 = Hub, 0x02 = CDC, 0x01 = Audio, 0x0e = Video, 0xE0 = Bluetooth */
                if (dd.bDeviceClass == 0x08 || dd.bDeviceClass == 0x09 ||
                    dd.bDeviceClass == 0x02 || dd.bDeviceClass == 0x01 ||
                    dd.bDeviceClass == 0x0e || dd.bDeviceClass == 0xE0) {
                    close(fd);
                    continue;
                }
            }
#endif
            if (vid == 0 && pid == 0) {
                close(fd);
                continue;
            }

            /* Per-model driver by VID/PID; otherwise an XInput interface descriptor picks a class driver */
            const pad_driver_t *drv = pad_driver_lookup(vid, pid);
            char ifaces[160] = "";
            if (!drv && usb_inspect_descriptors(fd, NULL, ifaces, sizeof(ifaces)) == CTRL_XBOX_XINPUT) {
                drv = pad_driver_for_xinput_class(vid, pid);
            }
            usb_controller_type_t ctype = drv ? drv->type : CTRL_UNKNOWN;
            const char *ctrl_name = drv ? drv->name : "Unknown / Non-Gamepad USB Device";

            if (vid != 0 || pid != 0) {
                uint32_t packed = ((uint32_t)vid << 16) | pid;
                if (s_last_seen[bus][dev] != packed) {
                    s_last_seen[bus][dev] = packed;
                    log_line("usb_hotplug: Device discovered on %s (VID 0x%04x, PID 0x%04x, type %d: %s)",
                             path, vid, pid, (int)ctype, ctrl_name ? ctrl_name : "unrecognized");
                    /* Class/subclass/protocol per interface: what a new driver for it would read */
                    if (ctype == CTRL_UNKNOWN && ifaces[0]) log_line("usb_hotplug: %04x:%04x interfaces:%s", vid, pid, ifaces);
                    log_hid_report_descriptors(fd, vid, pid);
                }
            }

            /* Skip non-gamepad / unrecognized devices (flash drives, keyboards, SSDs) */
            if (ctype == CTRL_UNKNOWN) {
                close(fd);
                continue;
            }

            int slot = find_free_slot();
            if (slot < 0) {
                log_line("usb_hotplug: No free vpad slot for %s (%04x:%04x)", ctrl_name, vid, pid);
                close(fd);
                return;
            }

            log_line("usb_hotplug: Claiming %s on %s (slot %d)", ctrl_name, path, slot);
            /* What it offers: some receivers show the same ID with other endpoints than their pad on a cable */
            if (!ifaces[0]) usb_inspect_descriptors(fd, NULL, ifaces, sizeof(ifaces));
            if (ifaces[0]) log_line("usb_hotplug: %04x:%04x interfaces:%s", vid, pid, ifaces);

            /* Perform controller-specific wake-up / LED handshake */
            int slow_start = (drv->flags & PADDRV_SLOW_START) != 0;
            if (!slow_start) usb_init_controller_handshake(fd, ctype);

            usb_slot_device_t *sdev = &g_usb_hotplug.devices[slot];
            memset(sdev, 0, sizeof(usb_slot_device_t));
            sdev->active = 1;
            sdev->slot = slot;
            sdev->fd = fd;
            snprintf(sdev->dev_path, sizeof(sdev->dev_path), "%s", path);
            sdev->vid = vid;
            sdev->pid = pid;
            sdev->drv = drv;
            sdev->type = ctype;
            sdev->name = ctrl_name;
            sdev->stop_thread = 0;
            sdev->starting = slow_start;

#ifdef __PROSPERO__
            if (!slow_start && !usb_fs_setup_device(sdev)) {
                log_line("usb_hotplug: Failed to setup usb_fs for %s, closing", path);
                close(fd);
                memset(sdev, 0, sizeof(usb_slot_device_t));
                continue;
            }
#else
            for (int ep = 1; ep <= 6; ep++) {
                char ep_path[40];
                snprintf(ep_path, sizeof(ep_path), "%s.%d", path, ep);
                sdev->ep_fd[ep - 1] = open(ep_path, O_RDONLY | O_NONBLOCK);
            }
#endif
            sdev->conn_type = drv->conn;
            sdev->idle_release_ms = drv->idle_release_ms;
            if (drv->conn == CONN_USB_DONGLE_24G) {
                if (drv->idle_release_ms) {
                    log_line("usb_hotplug: slot %d idle release after %lds without input", slot, drv->idle_release_ms / 1000);
                } else {
                    log_line("usb_hotplug: slot %d idle release off", slot);
                }
            }
            if (drv->verified) {
                log_line("usb_hotplug: slot %d driver '%s' verified on %s", slot, drv->name, drv->verified);
            }

            if (!slow_start) vpad_add(slot, sdev->conn_type, ctrl_name);
            pthread_create(&sdev->thread, NULL, usb_reader_worker, sdev);
        }
    }
}

int usb_hotplug_slot_ids(int slot, uint16_t *vid, uint16_t *pid)
{
    if (slot < 0 || slot >= MAX_SLOTS || !g_usb_hotplug.devices[slot].active) return 0;
    *vid = g_usb_hotplug.devices[slot].vid;
    *pid = g_usb_hotplug.devices[slot].pid;
    return 1;
}

long usb_hotplug_idle_release_ms(int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS || !g_usb_hotplug.devices[slot].active) return 0;
    return g_usb_hotplug.devices[slot].idle_release_ms;
}

int usb_hotplug_init(void)
{
    memset(&g_usb_hotplug, 0, sizeof(g_usb_hotplug));
    pthread_mutex_init(&g_usb_hotplug.lock, NULL);
    log_line("usb_hotplug: Initialized USB hotplug manager");
    return 1;
}

void usb_hotplug_poll(long now)
{
    if (rest_quiet()) return;   /* no new pads while the console wakes up */
    /* Scan every 1500 ms */
    if (now - g_usb_hotplug.last_scan_time < 1500) return;
    g_usb_hotplug.last_scan_time = now;

    int dead[MAX_SLOTS];
    int n_dead = 0;

    pthread_mutex_lock(&g_usb_hotplug.lock);
    for (int i = 0; i < MAX_SLOTS; i++) {
        /* Still starting: joining its thread now would stop the main loop for what is left of its wait */
        if (g_usb_hotplug.devices[i].active && !g_usb_hotplug.devices[i].starting) {
            if (access(g_usb_hotplug.devices[i].dev_path, F_OK) != 0 ||
                g_usb_hotplug.devices[i].stop_thread) {
                log_line("usb_hotplug: Controller disconnected from %s (slot %d)",
                         g_usb_hotplug.devices[i].dev_path, i);
                g_usb_hotplug.devices[i].stop_thread = 1;
                dead[n_dead++] = i;
            }
        }
    }
    pthread_mutex_unlock(&g_usb_hotplug.lock);

    /* Join and release resources WITHOUT holding the hotplug lock */
    for (int d = 0; d < n_dead; d++) {
        int i = dead[d];
        pthread_join(g_usb_hotplug.devices[i].thread, NULL);

        pthread_mutex_lock(&g_usb_hotplug.lock);
        int bus = 0, dev_idx = 0;
        if (sscanf(g_usb_hotplug.devices[i].dev_path, "/dev/ugen%d.%d", &bus, &dev_idx) == 2) {
            if (bus >= 0 && bus < 6 && dev_idx >= 0 && dev_idx < 21) {
                s_last_seen[bus][dev_idx] = 0;
            }
        }
#ifndef __PROSPERO__
        for (int e = 0; e < 6; e++) {
            if (g_usb_hotplug.devices[i].ep_fd[e] >= 0) {
                close(g_usb_hotplug.devices[i].ep_fd[e]);
                g_usb_hotplug.devices[i].ep_fd[e] = -1;
            }
        }
#endif
        if (g_usb_hotplug.devices[i].fd >= 0) {
            close(g_usb_hotplug.devices[i].fd);
            g_usb_hotplug.devices[i].fd = -1;
        }
        vpad_remove(i);
        memset(&g_usb_hotplug.devices[i], 0, sizeof(usb_slot_device_t));
        pthread_mutex_unlock(&g_usb_hotplug.lock);
    }

    pthread_mutex_lock(&g_usb_hotplug.lock);
    probe_usb_devices();
    pthread_mutex_unlock(&g_usb_hotplug.lock);
}

void usb_hotplug_cleanup(void)
{
    pthread_mutex_lock(&g_usb_hotplug.lock);
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (g_usb_hotplug.devices[i].active) {
            g_usb_hotplug.devices[i].stop_thread = 1;
        }
    }
    pthread_mutex_unlock(&g_usb_hotplug.lock);

    for (int i = 0; i < MAX_SLOTS; i++) {
        if (g_usb_hotplug.devices[i].active) {
            pthread_join(g_usb_hotplug.devices[i].thread, NULL);
#ifndef __PROSPERO__
            for (int e = 0; e < 6; e++) {
                if (g_usb_hotplug.devices[i].ep_fd[e] >= 0) {
                    close(g_usb_hotplug.devices[i].ep_fd[e]);
                    g_usb_hotplug.devices[i].ep_fd[e] = -1;
                }
            }
#endif
            if (g_usb_hotplug.devices[i].fd >= 0) {
                close(g_usb_hotplug.devices[i].fd);
                g_usb_hotplug.devices[i].fd = -1;
            }
            vpad_remove(i);
            memset(&g_usb_hotplug.devices[i], 0, sizeof(usb_slot_device_t));
        }
    }
}
