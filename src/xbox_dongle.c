#include "xbox_dongle.h"
#include "ps5_vpad.h"
#include "usb_controllers.h"
#include "pad_drivers.h"
#include "pad_types.h"
#include "log.h"
#include "haptics.h"
#include "pad_rumble.h"
#include "usb_hotplug.h"
#include "gip_crypto.h"
#include "p256-m.h"
#include "rest.h"
#include "ui_text.h"
#include "util.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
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

#define XB_SCAN_INTERVAL_MS 2000
#define XB_PAIRING_MS       30000
#define XB_MAX_CLIENTS      16
#define XB_FW_MAX           (128 * 1024)
#define XB_USB_RESETS       2          /* tries to revive a stuck adapter before asking for a replug */

/* Endpoints of the MT76 interface, as xone uses them */
#define XB_EP_OUT       0x04
#define XB_EP_IN_WLAN   0x84
#define XB_EP_IN_CMD    0x85

#define XB_RX_CMD       0x0654           /* xone's command packet size */
#define XB_RX_WLAN      4096
#define XB_FW_CHUNK     0x3800
#define XB_TX_MAX       (XB_FW_CHUNK + 64)
#define XB_RXQ_LEN      32

/* ---- MT76 registers and fields used here (xone transport/mt76_defs.h) ---- */
#define MT_VEND_TYPE_CFG            (1u << 30)
#define MT_VEND_DEV_MODE            0x01
#define MT_VEND_MULTI_WRITE         0x06
#define MT_VEND_MULTI_READ          0x07
#define MT_VEND_WRITE_CFG           0x46
#define MT_VEND_READ_CFG            0x47

#define MT_CMB_CTRL                 0x0020
#define MT_EFUSE_CTRL               0x0024
#define MT_EFUSE_CTRL_MODE          (3u << 6)
#define MT_EFUSE_CTRL_AIN           (0x3ffu << 16)
#define MT_EFUSE_CTRL_KICK          (1u << 30)
#define MT_EFUSE_DATA_BASE          0x0028
#define MT_LDO_CTRL_1               0x0070
#define MT_XO_CTRL5                 0x0114
#define MT_XO_CTRL5_C2_VAL          (0x7fu << 8)
#define MT_XO_CTRL6                 0x0118
#define MT_XO_CTRL6_C2_CTRL         (0x7fu << 8)
#define MT_USB_U3DMA_CFG            0x9018
#define MT_USB_DMA_CFG_RX_BULK_EN   (1u << 22)
#define MT_USB_DMA_CFG_TX_BULK_EN   (1u << 23)
#define MT_WPDMA_GLO_CFG            0x0208
#define MT_WMM_AIFSN                0x0214
#define MT_WMM_CWMIN                0x0218
#define MT_WMM_CWMAX                0x021c
#define MT_FCE_DMA_ADDR             0x0230
#define MT_FCE_DMA_LEN              0x0234
#define MT_USB_DMA_CFG              0x0238
#define MT_TSO_CTRL                 0x0250
#define MT_PBF_SYS_CTRL             0x0400
#define MT_PBF_CFG                  0x0404
#define MT_PBF_TX_MAX_PCNT          0x0408
#define MT_RF_BYPASS_0              0x0504
#define MT_RF_SETTING_0             0x050c
#define MT_FCE_PSE_CTRL             0x0800
#define MT_FCE_L2_STUFF             0x080c
#define MT_TX_CPU_FROM_FCE_BASE_PTR     0x09a0
#define MT_TX_CPU_FROM_FCE_MAX_COUNT    0x09a4
#define MT_TX_CPU_FROM_FCE_CPU_DESC_IDX 0x09a8
#define MT_FCE_PDMA_GLOBAL_CONF     0x09c4
#define MT_PAUSE_ENABLE_CONTROL1    0x0a38
#define MT_FCE_SKIP_FS              0x0a6c
#define MT_MAC_SYS_CTRL             0x1004
#define MT_MAC_SYS_CTRL_RESET_CSR   (1u << 0)
#define MT_MAC_SYS_CTRL_RESET_BBP   (1u << 1)
#define MT_MAC_SYS_CTRL_ENABLE_TX   (1u << 2)
#define MT_MAC_SYS_CTRL_ENABLE_RX   (1u << 3)
#define MT_MAC_ADDR_DW0             0x1008
#define MT_MAC_BSSID_DW0            0x1010
#define MT_MAX_LEN_CFG              0x1018
#define MT_AMPDU_MAX_LEN_20M1S      0x1030
#define MT_AMPDU_MAX_LEN_20M2S      0x1034
#define MT_XIFS_TIME_CFG            0x1100
#define MT_BKOFF_SLOT_CFG           0x1104
#define MT_CH_TIME_CFG              0x110c
#define MT_BEACON_TIME_CFG          0x1114
#define MT_BEACON_TIME_CFG_TIMER_EN  (1u << 16)
#define MT_BEACON_TIME_CFG_SYNC_MODE (3u << 17)
#define MT_BEACON_TIME_CFG_TBTT_EN   (1u << 19)
#define MT_BEACON_TIME_CFG_BEACON_TX (1u << 20)
#define MT_PWR_PIN_CFG              0x1204
#define MT_RF_PA_MODE_ADJ0          0x1228
#define MT_RF_PA_MODE_ADJ1          0x122c
#define MT_DACCLK_EN_DLY_CFG        0x1264
#define MT_EDCA_CFG_AC(n)           (0x1300 + ((n) << 2))
#define MT_TX_PIN_CFG               0x1328
#define MT_TX_SW_CFG0               0x1330
#define MT_TX_SW_CFG1               0x1334
#define MT_TXOP_CTRL_CFG            0x1340
#define MT_TX_RTS_CFG               0x1344
#define MT_TX_TIMEOUT_CFG           0x1348
#define MT_TX_RETRY_CFG             0x134c
#define MT_CCK_PROT_CFG             0x1364
#define MT_OFDM_PROT_CFG            0x1368
#define MT_MM20_PROT_CFG            0x136c
#define MT_GF20_PROT_CFG            0x1374
#define MT_GF40_PROT_CFG            0x1378
#define MT_EXP_ACK_TIME             0x1380
#define MT_TX0_RF_GAIN_CORR         0x13a0
#define MT_TX1_RF_GAIN_CORR         0x13a4
#define MT_TX_ALC_CFG_2             0x13a8
#define MT_TX_ALC_CFG_3             0x13ac
#define MT_TX_ALC_CFG_0             0x13b0
#define MT_TX_ALC_CFG_4             0x13c0
#define MT_TX_PROT_CFG6             0x13e0
#define MT_TX_PROT_CFG7             0x13e4
#define MT_TX_PROT_CFG8             0x13e8
#define MT_PIFS_TX_CFG              0x13ec
#define MT_RX_FILTR_CFG             0x1400
#define MT_AUTO_RSP_CFG             0x1404
#define MT_LEGACY_BASIC_RATE        0x1408
#define MT_HT_BASIC_RATE            0x140c
#define MT_EXT_CCA_CFG              0x141c
#define MT_PN_PAD_MODE              0x150c
#define MT_TXOP_HLDR_ET             0x1608
#define MT_WCID_ADDR(n)             (0x1800 + (n) * 8)
#define MT_BBP_AGC(n)               (0x2300 + ((n) << 2))
#define MT_WCID_KEY(n)              (0x8000 + (n) * 32)
#define MT_WCID_IV(n)               (0xa000 + (n) * 8)
#define MT_WCID_ATTR(n)             (0xa800 + (n) * 4)
#define MT_BEACON_BASE              0xc000
#define MT_MCU_MEMMAP_WLAN          0x410000
#define MT_RF_PATCH                 0x0130

#define MT_EE_CHIP_ID               0x0000
#define MT_EE_MAC_ADDR              0x0004
#define MT_EE_XTAL_TRIM_1           0x003a
#define MT_EE_TX_POWER_0_START_2G   0x0056
#define MT_EE_TX_POWER_0_START_5G   0x0062
#define MT_EE_XTAL_TRIM_2           0x009e
#define MT_TX_POWER_GROUP_SIZE_5G   5

/* MCU message header (the 4 bytes before every bulk OUT message and RX packet) */
#define MT_MCU_MSG_TYPE_CMD         (1u << 30)
#define MT_PORT_SHIFT               27
#define MT_CMD_TYPE_SHIFT           20
#define MT_TXD_INFO_80211           (1u << 19)
#define MT_TXD_INFO_WIV             (1u << 24)
#define MT_TXD_QSEL_EDCA            (2u << 25)
#define MT_RXINFO_L2PAD             (1u << 14)

enum { MT_WLAN_PORT = 0, MT_CPU_RX_PORT = 1, MT_CPU_TX_PORT = 2 };

enum {
    MT_CMD_FUN_SET_OP = 1, MT_CMD_LOAD_CR = 2, MT_CMD_INIT_GAIN_OP = 3, MT_CMD_BURST_WRITE = 8,
    MT_CMD_LED_MODE_OP = 16, MT_CMD_POWER_SAVING_OP = 20, MT_CMD_SWITCH_CHANNEL_OP = 30,
    MT_CMD_CALIBRATION_OP = 31,
};

enum { MT_RADIO_OFF = 0x30, MT_RADIO_ON = 0x31 };
enum { MT_MCU_CAL_TEMP_SENSOR = 2, MT_MCU_CAL_RXDCOC = 3, MT_MCU_CAL_RC = 4 };
enum { MT_PHY_BW_20, MT_PHY_BW_40, MT_PHY_BW_80 };
enum { MT_CH_5G_UNII_1 = 1, MT_CH_5G_UNII_3 = 5 };

/* Commands of Microsoft's firmware, sent through MT_CMD_INIT_GAIN_OP */
enum { MS_SET_MAC_ADDRESS = 0x00, MS_ADD_CLIENT = 0x01, MS_REMOVE_CLIENT = 0x02, MS_SET_IDLE_TIME = 0x05,
       MS_SET_CHAN_CANDIDATES = 0x07 };

enum { LED_BLINK = 0x00, LED_ON = 0x01, LED_OFF = 0x02 };

enum { EVT_BUTTON = 0x04, EVT_PACKET_RX = 0x0c, EVT_CLIENT_LOST = 0x0e };

/* 802.11 */
#define FC_FTYPE_MASK       0x000c
#define FC_STYPE_MASK       0x00f0
#define FC_MGMT             0x0000
#define FC_DATA             0x0008
#define FC_ASSOC_REQ        0x0000
#define FC_ASSOC_RESP       0x0010
#define FC_BEACON           0x0080
#define FC_DISASSOC         0x00a0
#define FC_QOS_DATA         0x0080
#define FC_RESERVED         0x0070
#define FC_FROMDS           0x0200
#define HDR3_LEN            24
#define QOS_HDR_LEN         26
#define TXWI_LEN            20
#define RXWI_LEN            32

enum { CLIENT_PAIR_REQ = 0x01, CLIENT_PAIR_RESP = 0x02, CLIENT_ENABLE_ENCRYPTION = 0x10 };

/* GIP */
enum { GIP_ACK = 0x01, GIP_ANNOUNCE = 0x02, GIP_STATUS = 0x03, GIP_IDENTIFY = 0x04, GIP_POWER = 0x05,
       GIP_AUTHENTICATE = 0x06, GIP_GUIDE = 0x07, GIP_AUDIO_CTRL = 0x08, GIP_RUMBLE = 0x09, GIP_LED = 0x0a,
       GIP_INPUT = 0x20, GIP_AUDIO_SAMPLES = 0x60 };
#define GIP_OPT_ACK_REQ     0x10
#define GIP_OPT_INTERNAL    0x20

/* Headset-audio sub-protocol (ported from xone bus/protocol.c). A pad spawns a separate GIP
 * client (non-zero low-nibble id, GIP_OPT_INTERNAL set) when something is plugged into its 3.5mm
 * jack; streaming PCM to that client plays out the jack. See research notes / feat/xbox-pad-audio. */
#define GIP_AUD_SUB_FORMAT  0x02        /* GIP_AUDIO_CTRL subcommand: set format {in,out} */
#define GIP_AUD_SUB_VOLUME  0x03        /* GIP_AUDIO_CTRL subcommand: set volume + mute byte */
#define GIP_AUD_UNMUTED     0x04        /* mute byte that opens the jack */
#define GIP_AUD_FMT_16K_MONO   0x05
#define GIP_AUD_FMT_24K_MONO   0x09
#define GIP_AUD_FMT_48K_STEREO 0x10
#define XB_Q_DATA           0x00        /* dongle TX queue selector (header byte 2) */
#define XB_Q_AUDIO          0x02        /* audio rides a separate QoS queue */
#define GIP_AUDIO_MS        8           /* one audio buffer every 8 ms */

/* Headset-audio handshake state (per pad). */
enum { HS_NONE = 0, HS_IDENTIFY, HS_FORMAT, HS_POWER, HS_VOLUME, HS_STREAM };

typedef struct {
    uint8_t index, band, bandwidth, group, scan, power;
} xb_channel_t;

static const xb_channel_t k_channels[] = {
    { 0x01, 0x01, MT_PHY_BW_20, 0, 1, 0 },
    { 0x06, 0x02, MT_PHY_BW_20, 0, 1, 0 },
    { 0x0b, 0x03, MT_PHY_BW_20, 0, 1, 0 },
    { 0x24, 0x01, MT_PHY_BW_40, MT_CH_5G_UNII_1, 1, 0 },
    { 0x28, 0x01, MT_PHY_BW_40, MT_CH_5G_UNII_1, 0, 0 },
    { 0x2c, 0x02, MT_PHY_BW_40, MT_CH_5G_UNII_1, 1, 0 },
    { 0x30, 0x02, MT_PHY_BW_40, MT_CH_5G_UNII_1, 0, 0 },
    { 0x95, 0x01, MT_PHY_BW_80, MT_CH_5G_UNII_3, 1, 0 },
    { 0x99, 0x01, MT_PHY_BW_80, MT_CH_5G_UNII_3, 0, 0 },
    { 0x9d, 0x02, MT_PHY_BW_80, MT_CH_5G_UNII_3, 1, 0 },
    { 0xa1, 0x02, MT_PHY_BW_80, MT_CH_5G_UNII_3, 0, 0 },
    { 0xa5, 0x02, MT_PHY_BW_80, MT_CH_5G_UNII_3, 0, 0 },
};
#define XB_NUM_CHANNELS ((int)(sizeof(k_channels) / sizeof(k_channels[0])))

/* Users copy the file from a Windows driver; it cannot ship with OmniPad */
static const char *const k_fw_paths[] = {
    "/data/anypad/FW_ACC_00U.bin",
    "/mnt/usb0/FW_ACC_00U.bin",
    "/mnt/usb1/FW_ACC_00U.bin",
};

static const uint16_t k_dongle_pids[] = { 0x02e6, 0x02fe, 0x02f9, 0x091e };

typedef struct {
    int         used;
    uint8_t     addr[6];
    int         vslot;          /* -1: none */
    int         announced;
    uint16_t    vid, pid;
    uint8_t     seq;
    int         guide;          /* Guide held: the 0x07 packet carries it apart from the input report */
    pad_state_t last;           /* last input report, Guide not included */
    const pad_driver_t *drv;    /* its model's USB driver: the 48-byte report is the same over the adapter (PS5, 29 Nov) */
    uint8_t     battery, battery_known, charging;
    long        slot_wait_logged;
    uint8_t     rumble[4];      /* last sent, 0-100: large, small, left trigger, right trigger */
    /* Headset audio out (-> 3.5mm jack). Only runs while the tone test is on. */
    uint8_t     hs_id;          /* headset GIP client id (low nibble); 0 = no headset seen */
    uint8_t     hs_seq;         /* sequence for headset control packets */
    uint8_t     hs_aseq;        /* sequence for audio-sample packets (1..255, skips 0) */
    int         hs_state;       /* HS_* */
    long        hs_at;          /* time of the last state change, for the staged delays */
    long        hs_pump_at;     /* next audio frame due (ms) */
    uint8_t     hs_in, hs_out;  /* negotiated audio format bytes */
    int         hs_rate, hs_ch, hs_frame; /* derived from hs_out: rate, channels, bytes/8ms */
    double      hs_phase;       /* tone-generator phase */
    /* Controller authentication (xone-style, v2 ECDH P-256). */
    uint8_t     auth_active;    /* a handshake is in progress */
    uint8_t     auth_done;      /* handshake completed (COMPLETE sent) */
    uint8_t     auth_tried;     /* a handshake was already attempted this connection (no spinning) */
    uint8_t     auth_last;      /* last handshake command we sent */
    uint8_t     auth_do_ecdh;   /* deferred: compute ECDH + send HOST_PUBKEY after transcript update */
    uint8_t     auth_do_complete; /* deferred: send CONTROL/COMPLETE after transcript update */
    sha256_ctx  auth_ts;        /* running handshake transcript (SHA-256) */
    uint8_t     auth_rh[32];    /* random_host */
    uint8_t     auth_rc[32];    /* random_client */
    uint8_t     auth_priv[32];  /* our ephemeral P-256 private key */
    uint8_t     auth_cpub[64];  /* controller's P-256 public key (raw X||Y, big-endian) */
    uint8_t     auth_master[48];/* master secret */
    /* GIP receive-side chunk reassembly (large auth packets arrive chunked). */
    uint8_t     chunk_on;       /* a chunked transfer is in progress */
    uint8_t     chunk_cmd;      /* its GIP command */
    uint32_t    chunk_total;    /* expected total length */
    uint8_t     chunk_buf[1024];
    /* Outgoing (host->controller) chunking for auth payloads > 58 bytes. */
    uint8_t     tx_active;      /* a chunked send is awaiting acks */
    uint32_t    tx_total;       /* payload length being sent */
    uint8_t     tx_buf[120];    /* the payload */
} xb_client_t;

typedef struct {
    uint8_t data[XB_RX_WLAN];
    int     len;
} xb_pkt_t;

enum { EP_OUT = 0, EP_CMD = 1, EP_WLAN = 2, EP_COUNT = 3 };

typedef struct {
    int      fd;
    char     path[32];
    uint16_t vid, pid;
    struct usb_fs_endpoint eps[EP_COUNT];
    void    *frame[EP_COUNT];
    uint32_t frame_len[EP_COUNT];
    int      pending[EP_COUNT];
    uint8_t  rx_cmd[XB_RX_CMD];
    uint8_t  rx_wlan[XB_RX_WLAN];
    uint8_t  tx[XB_TX_MAX];
    int      out_done, out_status;
    int      gone;
    unsigned io_errors, rx_dropped, rx_count;
    int      out_failures;          /* bulk writes failed in a row */
    int      stuck;                 /* the chip stopped taking writes */
    int      no_firmware;

    uint8_t  addr[6];
    xb_channel_t channels[XB_NUM_CHANNELS];
    int      chan;                      /* index into channels */
    int      pairing;
    long     pairing_until;
    xb_client_t clients[XB_MAX_CLIENTS]; /* WCID = index + 1 */

    xb_pkt_t rxq[XB_RXQ_LEN];
    int      rxq_head, rxq_count;
} xb_dev_t;

static struct {
    pthread_t       thread;
    volatile int    stop;
    int             running;
    pthread_mutex_t lock;
    char            owned[32];
    char            done[32];       /* adapter that failed to start; retried after it is replugged */
    uint32_t        done_ids;
    uint32_t        logged_ids[6][21];
    int             resets;         /* USB resets tried since the adapter last started */
    int             test_slot;      /* dashboard rumble test: virtual slot, levels, end time */
    pad_rumble_t    test_level;
    long            test_until;
    volatile int    audio_mode;     /* jack audio source: 0 off, 1 haptics, 2 game, 3 both */
    volatile int    audio_hlevel;   /* haptics volume at the jack, 0-100 % */
    volatile int    audio_glevel;   /* game-audio volume at the jack, 0-100 % */
    volatile long   tone_until;     /* the test melody plays out the jack while now_ms() < this */
    volatile long   tone_start;     /* when the test melody began (for note timing) */
    volatile int    hs_detected;    /* a headset client was seen on some pad (for the dashboard) */
    volatile int    hs_streaming;   /* at least one headset reached the streaming state */
    volatile int    auth_fails;     /* consecutive auth failures; stop trying after a few (safety) */
} g_xb = { .lock = PTHREAD_MUTEX_INITIALIZER, .test_slot = -1,
          .audio_mode = 3, .audio_hlevel = 40, .audio_glevel = 40 };   /* haptics + game, on by default */

enum { AUDIO_OFF = 0, AUDIO_HAPTICS = 1, AUDIO_GAME = 2, AUDIO_BOTH = 3 };

/* The jack-audio feature (and thus the auth it needs) is active while a source mode is selected or a
 * test tone is playing. */
static int audio_enabled(void) { return g_xb.audio_mode != AUDIO_OFF || now_ms() < g_xb.tone_until; }

static xb_dev_t g_dev;
static uint8_t  s_fw[XB_FW_MAX];

/* ---- USB transport ---------------------------------------------------------- */

static int vendor_request(xb_dev_t *d, uint8_t type, uint8_t req, uint16_t value, uint16_t index,
                          void *data, uint16_t len)
{
    struct usb_ctl_request r;
    memset(&r, 0, sizeof(r));
    r.ucr_request.bmRequestType = type;
    r.ucr_request.bRequest = req;
    USETW(r.ucr_request.wValue, value);
    USETW(r.ucr_request.wIndex, index);
    USETW(r.ucr_request.wLength, len);
    r.ucr_data = data;
    r.ucr_flags = USB_SHORT_XFER_OK;
    if (ioctl(d->fd, USB_DO_REQUEST, &r) != 0) {
        if (d->io_errors++ < 8) {
            log_line("xbox: vendor request 0x%02x (%04x:%04x) failed (%s)", req, value, index, strerror(errno));
        }
        if (errno == ENXIO || errno == ENODEV) d->gone = 1;
        return 0;
    }
    return 1;
}

static uint32_t read_reg(xb_dev_t *d, uint32_t addr)
{
    uint8_t req = MT_VEND_MULTI_READ;
    if (addr & MT_VEND_TYPE_CFG) {
        req = MT_VEND_READ_CFG;
        addr &= ~MT_VEND_TYPE_CFG;
    }
    uint8_t v[4] = { 0 };
    if (!vendor_request(d, 0xc0, req, (uint16_t)(addr >> 16), (uint16_t)addr, v, sizeof(v))) return 0;
    return (uint32_t)v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16 | (uint32_t)v[3] << 24;
}

static void write_reg(xb_dev_t *d, uint32_t addr, uint32_t val)
{
    uint8_t req = MT_VEND_MULTI_WRITE;
    if (addr & MT_VEND_TYPE_CFG) {
        req = MT_VEND_WRITE_CFG;
        addr &= ~MT_VEND_TYPE_CFG;
    }
    uint8_t v[4];
    put32(v, val);
    vendor_request(d, 0x40, req, (uint16_t)(addr >> 16), (uint16_t)addr, v, sizeof(v));
}

static int poll_reg(xb_dev_t *d, uint32_t addr, uint32_t mask, uint32_t val)
{
    for (int i = 0; i < 50 && !d->gone; i++) {
        if ((read_reg(d, addr) & mask) == val) return 1;
        sleep_ms(10);
    }
    return 0;
}

static int arm_read(xb_dev_t *d, int k)
{
    if (d->pending[k]) return 1;
    d->frame_len[k] = k == EP_CMD ? XB_RX_CMD : XB_RX_WLAN;
    struct usb_fs_start start = { .ep_index = (uint8_t)k };
    if (ioctl(d->fd, USB_FS_START, &start) != 0 && errno != EBUSY) {
        log_line("xbox: cannot queue a read on endpoint %d (%s)", k, strerror(errno));
        d->gone = 1;
        return 0;
    }
    d->pending[k] = 1;
    return 1;
}

static void rxq_push(xb_dev_t *d, const uint8_t *data, int len)
{
    if (d->rxq_count == XB_RXQ_LEN) {
        d->rx_dropped++;
        return;
    }
    xb_pkt_t *p = &d->rxq[(d->rxq_head + d->rxq_count) % XB_RXQ_LEN];
    if (len > (int)sizeof(p->data)) len = (int)sizeof(p->data);
    memcpy(p->data, data, (size_t)len);
    p->len = len;
    d->rxq_count++;
}

/* Collects finished transfers for up to timeout_ms. Reads go to the queue and are queued again. */
static int pump(xb_dev_t *d, int timeout_ms)
{
    if (d->gone) return -1;
    if (!arm_read(d, EP_CMD) || !arm_read(d, EP_WLAN)) return -1;
    long deadline = now_ms() + timeout_ms;
    int got = 0;
    for (;;) {
        struct usb_fs_complete c;
        memset(&c, 0, sizeof(c));
        if (ioctl(d->fd, USB_FS_COMPLETE, &c) == 0) {
            int k = c.ep_index;
            if (k < 0 || k >= EP_COUNT) continue;
            d->pending[k] = 0;
            int st = d->eps[k].status;
            int ok = st == USB_ERR_NORMAL_COMPLETION || st == USB_ERR_SHORT_XFER;
            got++;
            if (k == EP_OUT) {
                d->out_done = 1;
                d->out_status = ok ? 0 : st;
                continue;
            }
            if (!ok) {
                if (st == USB_ERR_CANCELLED) continue;
                log_line("xbox: %s endpoint error %d", k == EP_CMD ? "command" : "radio", st);
                d->gone = 1;
                return -1;
            }
            if (d->frame_len[k] > 0) {
                d->rx_count++;
                rxq_push(d, k == EP_CMD ? d->rx_cmd : d->rx_wlan, (int)d->frame_len[k]);
            }
            if (!arm_read(d, k)) return -1;
            continue;
        }
        if (errno != EBUSY && errno != EAGAIN) {
            log_line("xbox: USB_FS_COMPLETE failed (%s)", strerror(errno));
            d->gone = 1;
            return -1;
        }
        long left = deadline - now_ms();
        if (got || left <= 0 || g_xb.stop) return got;
        fd_set rset, wset;
        FD_ZERO(&rset);
        FD_ZERO(&wset);
        FD_SET(d->fd, &rset);
        FD_SET(d->fd, &wset);
        struct timeval tv = { 0, (left < 10 ? left : 10) * 1000 };
        select(d->fd + 1, &rset, &wset, NULL, &tv);
    }
}

static int bulk_out(xb_dev_t *d, int len)
{
    if (d->gone) return 0;
    d->frame[EP_OUT] = d->tx;
    d->frame_len[EP_OUT] = (uint32_t)len;
    d->out_done = 0;
    struct usb_fs_start start = { .ep_index = EP_OUT };
    if (ioctl(d->fd, USB_FS_START, &start) != 0) {
        log_line("xbox: bulk write failed to start (%s)", strerror(errno));
        d->gone = 1;
        return 0;
    }
    d->pending[EP_OUT] = 1;
    long deadline = now_ms() + 2000;
    while (!d->out_done && !d->gone && now_ms() < deadline) pump(d, 20);
    if (!d->out_done) {
        struct usb_fs_stop st = { .ep_index = EP_OUT };
        ioctl(d->fd, USB_FS_STOP, &st);
        d->pending[EP_OUT] = 0;
    }
    if (!d->out_done || d->out_status) {
        log_line("xbox: bulk write of %d bytes failed (%s %d)", len, d->out_done ? "status" : "no completion", d->out_status);
        /* A chip that stopped taking writes only comes back after a firmware reset (PS5, 29 Nov) */
        if (++d->out_failures >= 5) {
            log_line("xbox: the adapter stopped taking writes, restarting it");
            d->stuck = 1;
            d->gone = 1;
        }
        return 0;
    }
    d->out_failures = 0;
    return 1;
}

/* ---- MCU messages: payload goes at d->tx + 4 ---------------------------------- */

#define PAYLOAD(d) ((d)->tx + 4)

/* Wraps len bytes of payload in the 4-byte header, pads to 32 bits and adds the 4-byte trailer */
static int send_msg(xb_dev_t *d, uint32_t info, int len)
{
    int padded = (len + 3) & ~3;
    put32(d->tx, info | (uint32_t)padded);
    memset(PAYLOAD(d) + len, 0, (size_t)(padded - len + 4));
    return bulk_out(d, 4 + padded + 4);
}

static int send_cmd(xb_dev_t *d, int cmd, int len)
{
    return send_msg(d, MT_MCU_MSG_TYPE_CMD | (uint32_t)MT_CPU_TX_PORT << MT_PORT_SHIFT |
                       (uint32_t)cmd << MT_CMD_TYPE_SHIFT, len);
}

static int cmd_u32(xb_dev_t *d, int cmd, uint32_t a)
{
    put32(PAYLOAD(d), a);
    return send_cmd(d, cmd, 4);
}

static int cmd_u32x2(xb_dev_t *d, int cmd, uint32_t a, uint32_t b)
{
    put32(PAYLOAD(d), a);
    put32(PAYLOAD(d) + 4, b);
    return send_cmd(d, cmd, 8);
}

static int ms_command(xb_dev_t *d, uint32_t cmd, const void *data, int len)
{
    put32(PAYLOAD(d), cmd);
    memcpy(PAYLOAD(d) + 4, data, (size_t)len);
    return send_cmd(d, MT_CMD_INIT_GAIN_OP, 4 + len);
}

static int write_burst(xb_dev_t *d, uint32_t idx, const void *data, int len)
{
    put32(PAYLOAD(d), idx + MT_MCU_MEMMAP_WLAN);
    memcpy(PAYLOAD(d) + 4, data, (size_t)len);
    return send_cmd(d, MT_CMD_BURST_WRITE, 4 + len);
}

static int set_led(xb_dev_t *d, uint32_t mode) { return cmd_u32(d, MT_CMD_LED_MODE_OP, mode); }

static int switch_channel(xb_dev_t *d, const xb_channel_t *c)
{
    uint8_t *p = PAYLOAD(d);
    memset(p, 0, 20);
    p[0] = c->index;
    put16(p + 4, 0x0101);       /* TX and RX stream 1 */
    p[16] = c->bandwidth;
    p[17] = c->power;
    p[18] = c->scan;
    return send_cmd(d, MT_CMD_SWITCH_CHANNEL_OP, 20);
}

/* TXWI for a frame the radio sends itself: OFDM, acknowledged */
static void put_txwi(uint8_t *p, uint16_t flags, uint8_t ack, uint8_t wcid, int len)
{
    memset(p, 0, TXWI_LEN);
    put16(p, flags);
    put16(p + 2, 0x2000);       /* PHY type OFDM */
    p[4] = ack;
    p[5] = wcid;
    put16(p + 6, (unsigned)len);
}

static void put_hdr3(uint8_t *p, uint16_t fc, const uint8_t *a1, const uint8_t *a2, const uint8_t *a3)
{
    memset(p, 0, HDR3_LEN);
    put16(p, fc);
    memcpy(p + 4, a1, 6);
    memcpy(p + 10, a2, 6);
    memcpy(p + 16, a3, 6);
}

/* An 802.11 frame of `len` bytes already at PAYLOAD + TXWI_LEN, sent by the radio as a management frame */
static int send_wlan(xb_dev_t *d, int len)
{
    put_txwi(PAYLOAD(d), 5u << 5 /* MPDU density 4 */, 0x01, 0xff, len);
    return send_msg(d, (uint32_t)MT_WLAN_PORT << MT_PORT_SHIFT | MT_TXD_QSEL_EDCA | MT_TXD_INFO_WIV |
                       MT_TXD_INFO_80211, TXWI_LEN + len);
}

/* ---- EFUSE and radio bring-up (xone_mt76_init_radio) ---------------------------- */

static int read_efuse(xb_dev_t *d, uint16_t addr, uint8_t *out, int len)
{
    uint32_t ctrl = read_reg(d, MT_EFUSE_CTRL);
    ctrl &= ~(MT_EFUSE_CTRL_AIN | MT_EFUSE_CTRL_MODE);
    ctrl |= MT_EFUSE_CTRL_KICK;
    ctrl |= ((uint32_t)(addr & ~0x0f) << 16) & MT_EFUSE_CTRL_AIN;
    write_reg(d, MT_EFUSE_CTRL, ctrl);
    if (!poll_reg(d, MT_EFUSE_CTRL, MT_EFUSE_CTRL_KICK, 0)) {
        log_line("xbox: EFUSE read at 0x%04x timed out", addr);
        return 0;
    }
    for (int i = 0; i < len; i += 4) {
        uint32_t v = read_reg(d, MT_EFUSE_DATA_BASE + (addr & 0x0c) + (uint32_t)i);
        uint8_t b[4];
        put32(b, v);
        memcpy(out + i, b, (size_t)(len - i < 4 ? len - i : 4));
    }
    return 1;
}

static int load_ivb(xb_dev_t *d)
{
    return vendor_request(d, 0x40, MT_VEND_DEV_MODE, 0x12, 0, NULL, 0);
}

static int send_firmware_part(xb_dev_t *d, uint32_t offset, const uint8_t *data, uint32_t len)
{
    for (uint32_t pos = 0; pos < len; pos += XB_FW_CHUNK) {
        uint32_t n = len - pos < XB_FW_CHUNK ? len - pos : XB_FW_CHUNK;
        uint32_t padded = (n + 3) & ~3u;
        write_reg(d, MT_FCE_DMA_ADDR | MT_VEND_TYPE_CFG, offset + pos);
        write_reg(d, MT_FCE_DMA_LEN | MT_VEND_TYPE_CFG, padded << 16);
        memcpy(PAYLOAD(d), data + pos, n);
        if (!send_cmd(d, 0, (int)n)) return 0;
        if (!poll_reg(d, MT_FCE_DMA_LEN | MT_VEND_TYPE_CFG, 0xffffffff, 0xc0000000u | padded << 16)) {
            log_line("xbox: firmware chunk at 0x%06x was not taken", offset + pos);
            return 0;
        }
    }
    return 1;
}

static long read_firmware_file(const char **found)
{
    for (size_t i = 0; i < sizeof(k_fw_paths) / sizeof(k_fw_paths[0]); i++) {
        int fd = open(k_fw_paths[i], O_RDONLY);
        if (fd < 0) continue;
        long n = read(fd, s_fw, sizeof(s_fw));
        close(fd);
        *found = k_fw_paths[i];
        return n;
    }
    return -1;
}

static int load_firmware(xb_dev_t *d)
{
    /* Still running from an earlier start (OmniPad restarted, dongle not replugged): reset it */
    if (read_reg(d, MT_FCE_DMA_ADDR | MT_VEND_TYPE_CFG)) {
        log_line("xbox: firmware already running, resetting it");
        uint32_t v = read_reg(d, MT_RF_PATCH | MT_VEND_TYPE_CFG);
        write_reg(d, MT_RF_PATCH | MT_VEND_TYPE_CFG, v & ~(1u << 19));
        if (!load_ivb(d)) return 0;
        if (!poll_reg(d, MT_FCE_DMA_ADDR | MT_VEND_TYPE_CFG, 0x80000000u, 0x80000000u)) {
            log_line("xbox: firmware reset timed out");
            return 0;
        }
        return 1;
    }

    const char *path = NULL;
    long size = read_firmware_file(&path);
    if (size < 0) {
        log_line("xbox: FW_ACC_00U.bin not found; copy it from a Windows PC to %s", k_fw_paths[0]);
        d->no_firmware = 1;
        return 0;
    }
    if (size < 32) {
        log_line("xbox: %s is too short (%ld bytes)", path, size);
        return 0;
    }
    uint32_t ilm = (uint32_t)s_fw[0] | (uint32_t)s_fw[1] << 8 | (uint32_t)s_fw[2] << 16 | (uint32_t)s_fw[3] << 24;
    uint32_t dlm = (uint32_t)s_fw[4] | (uint32_t)s_fw[5] << 8 | (uint32_t)s_fw[6] << 16 | (uint32_t)s_fw[7] << 24;
    if ((uint64_t)32 + ilm + dlm != (uint64_t)size) {
        log_line("xbox: %s is not the adapter firmware (%ld bytes, header says %u + %u)", path, size, ilm, dlm);
        return 0;
    }
    log_line("xbox: loading firmware %s (%ld bytes, built %.16s)", path, size, (const char *)s_fw + 16);

    write_reg(d, MT_USB_U3DMA_CFG | MT_VEND_TYPE_CFG, MT_USB_DMA_CFG_TX_BULK_EN | MT_USB_DMA_CFG_RX_BULK_EN);
    write_reg(d, MT_FCE_PSE_CTRL, 0x01);
    write_reg(d, MT_TX_CPU_FROM_FCE_BASE_PTR, 0x00400230);
    write_reg(d, MT_TX_CPU_FROM_FCE_MAX_COUNT, 0x01);
    write_reg(d, MT_TX_CPU_FROM_FCE_CPU_DESC_IDX, 0x01);
    write_reg(d, MT_FCE_PDMA_GLOBAL_CONF, 0x44);
    write_reg(d, MT_FCE_SKIP_FS, 0x03);

    if (!send_firmware_part(d, 0x080000, s_fw + 32, ilm)) return 0;
    if (!send_firmware_part(d, 0x110800, s_fw + 32 + ilm, dlm)) return 0;

    write_reg(d, MT_FCE_DMA_ADDR | MT_VEND_TYPE_CFG, 0);
    if (!load_ivb(d)) return 0;
    if (!poll_reg(d, MT_FCE_DMA_ADDR | MT_VEND_TYPE_CFG, 0x01, 0x01)) {
        log_line("xbox: firmware did not start");
        return 0;
    }
    log_line("xbox: firmware running");
    return 1;
}

static void init_registers(xb_dev_t *d)
{
    static const uint32_t regs[][2] = {
        { MT_MAC_SYS_CTRL, MT_MAC_SYS_CTRL_RESET_BBP | MT_MAC_SYS_CTRL_RESET_CSR },
        { MT_USB_DMA_CFG, 0 }, { MT_MAC_SYS_CTRL, 0 }, { MT_PWR_PIN_CFG, 0 },
        { MT_LDO_CTRL_1, 0x6b006464 }, { MT_WPDMA_GLO_CFG, 0x70 }, { MT_WMM_AIFSN, 0x2273 },
        { MT_WMM_CWMIN, 0x2344 }, { MT_WMM_CWMAX, 0x34aa }, { MT_FCE_DMA_ADDR, 0x041200 },
        { MT_TSO_CTRL, 0 }, { MT_PBF_SYS_CTRL, 0x080c00 }, { MT_PBF_TX_MAX_PCNT, 0x1fbf1f1f },
        { MT_FCE_PSE_CTRL, 0x01 }, { MT_MAC_SYS_CTRL, MT_MAC_SYS_CTRL_ENABLE_RX | MT_MAC_SYS_CTRL_ENABLE_TX },
        { MT_AUTO_RSP_CFG, 0x13 }, { MT_MAX_LEN_CFG, 0x3e3fff }, { MT_AMPDU_MAX_LEN_20M1S, 0xfffc9855 },
        { MT_AMPDU_MAX_LEN_20M2S, 0xff }, { MT_BKOFF_SLOT_CFG, 0x0109 }, { MT_PWR_PIN_CFG, 0 },
        { MT_EDCA_CFG_AC(0), 0x064320 }, { MT_EDCA_CFG_AC(1), 0x0a4700 }, { MT_EDCA_CFG_AC(2), 0x043238 },
        { MT_EDCA_CFG_AC(3), 0x03212f }, { MT_TX_PIN_CFG, 0x150f0f }, { MT_TX_SW_CFG0, 0x101001 },
        { MT_TX_SW_CFG1, 0x010000 }, { MT_TXOP_CTRL_CFG, 0x10583f }, { MT_TX_TIMEOUT_CFG, 0x0a0f90 },
        { MT_TX_RETRY_CFG, 0x47d01f0f }, { MT_CCK_PROT_CFG, 0x03f40003 }, { MT_OFDM_PROT_CFG, 0x03f40003 },
        { MT_MM20_PROT_CFG, 0x01742004 }, { MT_GF20_PROT_CFG, 0x01742004 }, { MT_GF40_PROT_CFG, 0x03f42084 },
        { MT_EXP_ACK_TIME, 0x2c00dc }, { MT_TX_ALC_CFG_2, 0x22160a00 }, { MT_TX_ALC_CFG_3, 0x22160a76 },
        { MT_TX_ALC_CFG_0, 0x3f3f1818 }, { MT_TX_ALC_CFG_4, 0x0606 }, { MT_PIFS_TX_CFG, 0x060fff },
        { MT_RX_FILTR_CFG, 0x017f17 }, { MT_LEGACY_BASIC_RATE, 0x017f }, { MT_HT_BASIC_RATE, 0x8003 },
        { MT_PN_PAD_MODE, 0x02 }, { MT_TXOP_HLDR_ET, 0x02 }, { MT_TX_PROT_CFG6, 0xe3f42004 },
        { MT_TX_PROT_CFG7, 0xe3f42084 }, { MT_TX_PROT_CFG8, 0xe3f42104 }, { MT_DACCLK_EN_DLY_CFG, 0 },
        { MT_RF_PA_MODE_ADJ0, 0xee000000 }, { MT_RF_PA_MODE_ADJ1, 0xee000000 },
        { MT_TX0_RF_GAIN_CORR, 0x0f3c3c3c }, { MT_TX1_RF_GAIN_CORR, 0x0f3c3c3c }, { MT_PBF_CFG, 0x1efebcf5 },
        { MT_PAUSE_ENABLE_CONTROL1, 0x0a }, { MT_RF_BYPASS_0, 0x7f000000 }, { MT_RF_SETTING_0, 0x1a800000 },
        { MT_XIFS_TIME_CFG, 0x33a40e0a }, { MT_FCE_L2_STUFF, 0x03ff0223 }, { MT_TX_RTS_CFG, 0 },
        { MT_BEACON_TIME_CFG, 0x0640 }, { MT_EXT_CCA_CFG, 0xf0e4 }, { MT_CH_TIME_CFG, 0x015f },
    };
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) write_reg(d, regs[i][0], regs[i][1]);
}

static int calibrate_crystal(xb_dev_t *d)
{
    uint8_t trim[4];
    if (!read_efuse(d, MT_EE_XTAL_TRIM_2, trim, 4)) return 0;
    uint16_t val = (uint16_t)(trim[3] << 8 | trim[2]);
    int offset = val & 0x7f;
    if ((val & 0xff) == 0xff) offset = 0;
    else if (val & 0x80) offset = -offset;
    val >>= 8;
    if (!val || val == 0xff) {
        if (!read_efuse(d, MT_EE_XTAL_TRIM_1, trim, 4)) return 0;
        val = (uint16_t)((trim[3] << 8 | trim[2]) & 0xff);
        if (!val || val == 0xff) val = 0x14;
    }
    uint32_t c2 = (uint32_t)(((val & 0x7f) + offset) & 0xffff);
    uint32_t ctrl = read_reg(d, MT_XO_CTRL5 | MT_VEND_TYPE_CFG);
    write_reg(d, MT_XO_CTRL5 | MT_VEND_TYPE_CFG, (ctrl & ~MT_XO_CTRL5_C2_VAL) | (c2 << 8));
    write_reg(d, MT_XO_CTRL6 | MT_VEND_TYPE_CFG, MT_XO_CTRL6_C2_CTRL);
    write_reg(d, MT_CMB_CTRL, 0x0091a7ff);
    return 1;
}

static int init_address(xb_dev_t *d)
{
    if (!read_efuse(d, MT_EE_MAC_ADDR, d->addr, 6)) return 0;
    /* Pads only connect to 62:45:bx:xx:xx:xx; some adapters start with 6c:5d:3a (xone) */
    if (d->addr[0] != 0x62) {
        d->addr[0] = 0x62;
        d->addr[1] = 0x45;
        d->addr[2] = 0xbd;
    }
    log_line("xbox: adapter address %02x:%02x:%02x:%02x:%02x:%02x",
             d->addr[0], d->addr[1], d->addr[2], d->addr[3], d->addr[4], d->addr[5]);
    uint8_t a[6];
    memcpy(a, d->addr, 6);
    return write_burst(d, MT_MAC_ADDR_DW0, a, 6) && write_burst(d, MT_MAC_BSSID_DW0, a, 6) &&
           ms_command(d, MS_SET_MAC_ADDRESS, a, 6);
}

static int calibrate_radio(xb_dev_t *d)
{
    write_reg(d, MT_BBP_AGC(8), 0x18365efa);
    write_reg(d, MT_BBP_AGC(9), 0x18365efa);
    /* xone: this reset is required for reliable associations */
    write_reg(d, MT_MAC_SYS_CTRL, 0);
    write_reg(d, MT_RF_BYPASS_0, 0);
    write_reg(d, MT_RF_SETTING_0, 0);
    if (!cmd_u32x2(d, MT_CMD_CALIBRATION_OP, MT_MCU_CAL_TEMP_SENSOR, 0)) return 0;
    if (!cmd_u32x2(d, MT_CMD_CALIBRATION_OP, MT_MCU_CAL_RXDCOC, 1)) return 0;
    if (!cmd_u32x2(d, MT_CMD_CALIBRATION_OP, MT_MCU_CAL_RC, 0)) return 0;
    write_reg(d, MT_MAC_SYS_CTRL, MT_MAC_SYS_CTRL_ENABLE_RX | MT_MAC_SYS_CTRL_ENABLE_TX);
    return 1;
}

static int channel_power(xb_dev_t *d, xb_channel_t *c)
{
    uint16_t addr;
    int idx;
    if (c->bandwidth == MT_PHY_BW_20) {
        addr = MT_EE_TX_POWER_0_START_2G;
        idx = 4;
    } else {
        addr = (uint16_t)(MT_EE_TX_POWER_0_START_5G + c->group * MT_TX_POWER_GROUP_SIZE_5G);
        idx = 5;
    }
    uint8_t e[8];
    if (!read_efuse(d, addr, e, 8)) return 0;
    uint8_t target = e[idx], offset = e[idx + c->band];
    if (offset & 0x80) c->power = (uint8_t)((offset & 0x40) ? target + (offset & 0x3f) : target - (offset & 0x3f));
    else c->power = target;
    return 1;
}

static int set_channel_candidates(xb_dev_t *d)
{
    uint8_t buf[4 * (3 + XB_NUM_CHANNELS)];
    int n = 0;
    uint8_t best = d->channels[d->chan].index;
    put32(buf + n, 1); n += 4;
    put32(buf + n, best); n += 4;
    put32(buf + n, XB_NUM_CHANNELS - 1); n += 4;
    for (int i = 0; i < XB_NUM_CHANNELS; i++) {
        if (d->channels[i].index == best) continue;
        put32(buf + n, d->channels[i].index);
        n += 4;
    }
    return ms_command(d, MS_SET_CHAN_CANDIDATES, buf, n);
}

static int init_channels(xb_dev_t *d)
{
    write_reg(d, MT_RX_FILTR_CFG, 0x014f13);   /* promiscuous while evaluating */
    memcpy(d->channels, k_channels, sizeof(k_channels));
    for (int i = 0; i < XB_NUM_CHANNELS; i++) {
        if (!channel_power(d, &d->channels[i]) || !switch_channel(d, &d->channels[i])) return 0;
    }
    d->chan = XB_NUM_CHANNELS - 1;               /* xone: the last one, not necessarily the best */
    write_reg(d, MT_RX_FILTR_CFG, 0x017f17);
    xb_channel_t *c = &d->channels[d->chan];
    c->scan = 1;
    if (!switch_channel(d, c)) return 0;
    if (!cmd_u32(d, MT_CMD_POWER_SAVING_OP, MT_RADIO_OFF)) return 0;
    sleep_ms(50);
    if (!cmd_u32(d, MT_CMD_POWER_SAVING_OP, MT_RADIO_ON)) return 0;
    c->scan = 0;
    if (!switch_channel(d, c)) return 0;
    log_line("xbox: channel 0x%02x, power %u", c->index, c->power);
    return set_channel_candidates(d);
}

/* The beacon pads look for; `pair` makes the adapter accept new pads */
static int set_pairing(xb_dev_t *d, int pair)
{
    static const int mgmt_len = HDR3_LEN + 12;
    uint8_t buf[TXWI_LEN + HDR3_LEN + 12 + 20];
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    /* Information element with Microsoft's OUI (00:50:f2), byte 10 is the pairing flag */
    uint8_t ie[20] = { 0x00, 0x00, 0xdd, 0x10, 0x00, 0x50, 0xf2, 0x11, 0x01, 0x10, 0x00,
                       0xa5, 0x30, 0x99, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    ie[10] = (uint8_t)(pair ? 1 : 0);

    put_txwi(buf, 1u << 3 /* hardware timestamp */, 0x02 /* hardware sequence */, 0, mgmt_len + 20);
    put_hdr3(buf + TXWI_LEN, FC_MGMT | FC_BEACON, bcast, d->addr, d->addr);
    uint8_t *body = buf + TXWI_LEN + HDR3_LEN;
    memset(body, 0, 12);
    put16(body + 8, 100);                       /* beacon interval */
    put16(body + 10, 0xc631);                   /* capability info of the original driver */
    memcpy(body + 12, ie, sizeof(ie));
    if (!write_burst(d, MT_BEACON_BASE, buf, (int)sizeof(buf))) return 0;
    write_reg(d, MT_BEACON_TIME_CFG, MT_BEACON_TIME_CFG_BEACON_TX | MT_BEACON_TIME_CFG_TBTT_EN |
              MT_BEACON_TIME_CFG_SYNC_MODE | MT_BEACON_TIME_CFG_TIMER_EN | 0x0640);
    return 1;
}

static int init_radio(xb_dev_t *d)
{
    uint8_t id[4];
    if (read_efuse(d, MT_EE_CHIP_ID, id, 4)) log_line("xbox: chip id 0x%04x", id[1] << 8 | id[2]);
    if (!cmd_u32x2(d, MT_CMD_FUN_SET_OP, 1 /* Q_SELECT */, 1)) return 0;
    if (!cmd_u32(d, MT_CMD_POWER_SAVING_OP, MT_RADIO_ON)) return 0;
    if (!cmd_u32(d, MT_CMD_LOAD_CR, 2 /* RF_BBP_CR */)) return 0;
    init_registers(d);
    if (!calibrate_crystal(d)) return 0;
    if (!init_address(d)) return 0;
    uint8_t idle[4];
    put32(idle, 64);                            /* keeps idle pads from disconnecting */
    if (!ms_command(d, MS_SET_IDLE_TIME, idle, 4)) return 0;
    if (!calibrate_radio(d)) return 0;
    if (!init_channels(d)) return 0;
    sleep_ms(1000);                             /* xone: mandatory after a channel change */
    if (!set_pairing(d, 0)) return 0;
    return !d->gone;
}

/* ---- Pads ---------------------------------------------------------------------- */

static int toggle_pairing(xb_dev_t *d, int on)
{
    if (d->pairing == on) return 1;
    if (!set_pairing(d, on)) return 0;
    int connected = 0;
    for (int i = 0; i < XB_MAX_CLIENTS; i++) connected |= d->clients[i].used;
    set_led(d, on ? LED_BLINK : connected ? LED_ON : LED_OFF);
    d->pairing = on;
    d->pairing_until = on ? now_ms() + XB_PAIRING_MS : 0;
    log_line("xbox: pairing %s", on ? "open for 30 s" : "closed");
    return 1;
}

/* A GIP packet for pad `wcid`, carried in a QoS data frame from the adapter. `queue` selects the
 * adapter's TX queue (XB_Q_DATA for input/rumble/control, XB_Q_AUDIO for audio samples). */
static int send_gip_q(xb_dev_t *d, int wcid, const uint8_t *gip, int len, uint8_t queue)
{
    xb_client_t *c = &d->clients[wcid - 1];
    uint8_t *p = PAYLOAD(d);
    memset(p, 0, 8);
    p[2] = queue;
    p[3] = (uint8_t)(wcid - 1);
    /* The chip strips the 2 pad bytes: the TXWI length leaves them out (xone_dongle_prep_packet) */
    put_txwi(p + 8, 5u << 5, 0x01, (uint8_t)(wcid - 1), QOS_HDR_LEN + len);
    uint8_t *h = p + 8 + TXWI_LEN;
    put_hdr3(h, FC_DATA | FC_QOS_DATA | FC_FROMDS, c->addr, d->addr, d->addr);
    put16(h + 2, 144);                          /* duration in microseconds */
    h[24] = h[25] = 0;                          /* QoS control */
    h[26] = h[27] = 0;                          /* padding */
    memcpy(h + QOS_HDR_LEN + 2, gip, (size_t)len);
    return send_cmd(d, 0, 8 + TXWI_LEN + QOS_HDR_LEN + 2 + len);
}

static int send_gip(xb_dev_t *d, int wcid, const uint8_t *gip, int len)
{
    return send_gip_q(d, wcid, gip, len, XB_Q_DATA);
}

static uint8_t next_seq(xb_client_t *c)
{
    if (c->seq == 0) c->seq = 1;
    return c->seq++;
}

static int take_slot(xb_client_t *c, const char *name)
{
    if (c->vslot >= 0 && !vpad_slot_is_free(c->vslot)) return c->vslot;
    c->vslot = -1;
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (vpad_add(i, CONN_USB_DONGLE_24G, name)) {
            c->vslot = i;
            return i;
        }
    }
    return -1;
}

static void drop_client(xb_dev_t *d, int wcid, const char *why)
{
    if (wcid < 1 || wcid > XB_MAX_CLIENTS) return;
    xb_client_t *c = &d->clients[wcid - 1];
    if (!c->used) return;
    log_line("xbox: pad %d left (%s)", wcid, why);
    if (c->auth_active && !c->auth_done && g_xb.auth_fails < 100) g_xb.auth_fails++;  /* dropped mid-auth */
    if (c->vslot >= 0) vpad_remove(c->vslot);
    memset(c, 0, sizeof(*c));
    c->vslot = -1;

    uint8_t data[4] = { (uint8_t)(wcid - 1), 0, 0, 0 };
    uint8_t zero[16] = { 0 };
    ms_command(d, MS_REMOVE_CLIENT, data, 4);
    write_burst(d, MT_WCID_ADDR(wcid), zero, 6);
    write_burst(d, MT_WCID_IV(wcid), zero, 8);
    write_burst(d, MT_WCID_ATTR(wcid), zero, 4);
    write_burst(d, MT_WCID_KEY(wcid), zero, 16);

    int connected = 0;
    for (int i = 0; i < XB_MAX_CLIENTS; i++) connected |= d->clients[i].used;
    if (!connected) { g_xb.hs_detected = 0; g_xb.hs_streaming = 0; }
    if (!connected && !d->pairing) set_led(d, LED_OFF);
}

static void associate(xb_dev_t *d, const uint8_t *addr)
{
    /* A pad that asks again keeps its WCID: removing and adding it on every request hung the chip's
     * bulk endpoint after ~20 s of requests every 300 ms (PS5, 29 Nov) */
    int wcid = 0;
    for (int i = 0; i < XB_MAX_CLIENTS && !wcid; i++) {
        if (d->clients[i].used && memcmp(d->clients[i].addr, addr, 6) == 0) wcid = i + 1;
    }
    int again = wcid != 0;
    for (int i = 0; i < XB_MAX_CLIENTS && !wcid; i++) {
        if (!d->clients[i].used) wcid = i + 1;
    }
    if (!wcid) {
        log_line("xbox: no free pad slot on the adapter");
        return;
    }
    xb_client_t *c = &d->clients[wcid - 1];
    uint8_t a[6];
    memcpy(a, addr, 6);
    if (!again) {
        memset(c, 0, sizeof(*c));
        c->used = 1;
        c->vslot = -1;
        memcpy(c->addr, addr, 6);
        pad_state_neutral(&c->last);
        uint8_t add[8] = { (uint8_t)(wcid - 1), 0x00, 0x00, 0x00, 0x40, 0x1f, 0x00, 0x00 };
        if (!write_burst(d, MT_WCID_ADDR(wcid), a, 6) || !ms_command(d, MS_ADD_CLIENT, add, 8)) return;
    }
    c->announced = 0;

    /* Association response: status code and association ID of the original driver */
    uint8_t *f = PAYLOAD(d) + TXWI_LEN;
    put_hdr3(f, FC_MGMT | FC_ASSOC_RESP, a, d->addr, d->addr);
    memset(f + HDR3_LEN, 0, 6 + 8);
    put16(f + HDR3_LEN + 2, 0x0110);
    put16(f + HDR3_LEN + 4, 0x0f00);
    if (!send_wlan(d, HDR3_LEN + 6 + 8)) return;
    if (!d->pairing) set_led(d, LED_ON);
    log_line("xbox: pad %d %s (%02x:%02x:%02x:%02x:%02x:%02x)", wcid, again ? "associated again" : "associated",
             addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
}

static void pair_response(xb_dev_t *d, const uint8_t *addr)
{
    static const uint8_t data[9] = { 0x00, 0x45, 0x55, 0x01, 0x0f, 0x8f, 0xff, 0x87, 0x1f };
    uint8_t *f = PAYLOAD(d) + TXWI_LEN;
    put_hdr3(f, FC_MGMT | FC_RESERVED, addr, d->addr, d->addr);
    f[HDR3_LEN] = FC_RESERVED;
    f[HDR3_LEN + 1] = CLIENT_PAIR_RESP;
    memcpy(f + HDR3_LEN + 2, data, sizeof(data));
    if (send_wlan(d, HDR3_LEN + 2 + (int)sizeof(data))) {
        log_line("xbox: paired %02x:%02x:%02x:%02x:%02x:%02x",
                 addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
    }
    toggle_pairing(d, 0);
}

static void publish(xb_client_t *c)
{
    pad_state_t s = c->last;
    if (c->guide) s.buttons |= PAD_BTN_PS;
    s.connected = 1;
    s.conn_type = CONN_USB_DONGLE_24G;
    s.vid = c->vid;
    s.pid = c->pid;
    memcpy(&s.mac_or_dev_id, c->addr, 6);
    if (c->battery_known) {
        s.battery_level = c->battery;
        s.battery_charging = c->charging;
        s.battery_known = 1;
    }
    if (c->vslot < 0 || vpad_slot_is_free(c->vslot)) {
        /* No slot yet, or released after rest mode: pads come back on their next input */
        if (take_slot(c, "Xbox Wireless Controller") < 0) {
            long now = now_ms();
            if (now - c->slot_wait_logged > 10000) {
                c->slot_wait_logged = now;
                log_line("xbox: pad has input but no virtual slot is free%s", rest_quiet() ? " (console waking up)" : "");
            }
            return;
        }
        log_line("xbox: pad %04x:%04x on slot %d", c->vid, c->pid, c->vslot);
    }
    vpad_update(c->vslot, &s);
}

/* Keeps the DualSense-haptics envelope fresh while the rumble feature is on and a pad can play it
 * (`wanted`): locates the buffer once, then samples it. Nothing touches orbis_audiod otherwise.
 * Called about every 20 ms, and only from this thread: it is the one thread that reads orbis_audiod. */
#define HAPTICS_RETRY_MS      2000
#define HAPTICS_RETRY_SLOW_MS 30000    /* after HAPTICS_RETRIES misses: a firmware that lays the buffer out differently */
#define HAPTICS_RETRIES       5
static void haptics_tick(long now, int wanted)
{
    static long tried_at;
    static int misses;
    if (!haptics_enabled() || !wanted) return;
    if (haptics_found()) { misses = 0; haptics_poll(); return; }
    if (now - tried_at < (misses < HAPTICS_RETRIES ? HAPTICS_RETRY_MS : HAPTICS_RETRY_SLOW_MS)) return;
    tried_at = now;
    if (!haptics_init()) misses++;
}

/* Waits with no adapter running. USB pads play the haptics envelope too, so it is kept fresh here. */
static void idle_wait(int ms)
{
    for (int t = 0; t < ms && !g_xb.stop; t += 20) {
        if (!rest_quiet()) haptics_tick(now_ms(), usb_hotplug_rumble_pads() > 0);
        sleep_ms(20);
    }
}

/* Passes the game's vibration on to each pad, and its adaptive-trigger effects to the trigger motors.
 * The packet is xone's gip_send_rumble: all four motors, magnitudes 0-100, held until the next one. */
static void forward_rumble(xb_dev_t *d)
{
    pthread_mutex_lock(&g_xb.lock);
    int test_slot = now_ms() < g_xb.test_until ? g_xb.test_slot : -1;
    pad_rumble_t test = g_xb.test_level;
    pthread_mutex_unlock(&g_xb.lock);
    for (int i = 0; i < XB_MAX_CLIENTS; i++) {
        xb_client_t *c = &d->clients[i];
        if (!c->used || c->vslot < 0) continue;
        uint8_t m[4] = { 0, 0, 0, 0 };
        vpad_feedback_t fb;
        if (c->vslot == test_slot) {
            m[0] = test.large; m[1] = test.small; m[2] = test.l2; m[3] = test.r2;
        } else if (vpad_get_feedback(c->vslot, &fb)) {
            /* The haptics buffer is a single global stream, so it drives every pad: fine for one
             * pad, approximate with several. */
            pad_rumble_t r;
            pad_rumble_mix(fb.large, fb.small, fb.l2_effect, fb.r2_effect, c->last.l2, c->last.r2, haptics_level(), &r);
            m[0] = r.large; m[1] = r.small; m[2] = r.l2; m[3] = r.r2;
        }
        if (memcmp(m, c->rumble, sizeof(m)) == 0) continue;
        uint8_t gip[13] = { GIP_RUMBLE, 0x00, next_seq(c), 9, 0x00, 0x0f, m[2], m[3], m[0], m[1], 0xff, 0x00, 0xeb };
        if (send_gip(d, i + 1, gip, (int)sizeof(gip))) memcpy(c->rumble, m, sizeof(m));
    }
}

int xbox_dongle_test_rumble(int vslot, const pad_rumble_t *levels, int ms)
{
    int found = 0;
    pthread_mutex_lock(&g_xb.lock);
    for (int i = 0; i < XB_MAX_CLIENTS; i++) found |= g_dev.clients[i].used && g_dev.clients[i].vslot == vslot;
    if (found) {
        g_xb.test_slot = vslot;
        g_xb.test_level = *levels;
        g_xb.test_until = now_ms() + (ms < 0 ? 0 : ms > 5000 ? 5000 : ms);
    }
    pthread_mutex_unlock(&g_xb.lock);
    if (found) log_line("xbox: rumble test on slot %d (%d/%d, triggers %d/%d, %d ms)", vslot,
                        levels->large, levels->small, levels->l2, levels->r2, ms);
    return found ? PAD_RUMBLE_TRIGGERS : PAD_RUMBLE_NONE;
}

void xbox_dongle_set_audio_mode(int mode)
{
    if (mode < 0 || mode > AUDIO_BOTH) mode = AUDIO_OFF;
    g_xb.audio_mode = mode;
    g_xb.auth_fails = 0;                         /* let auth retry when the feature is (re)enabled */
    if (mode == AUDIO_OFF) g_xb.hs_streaming = 0;
    gameaudio_reset();                           /* start from the live write head, not a stale offset */
    static const char *names[] = { "off", "haptics", "game audio", "haptics + game" };
    log_line("xbox: jack audio mode = %s", names[mode]);
}
int xbox_dongle_audio_mode(void) { return g_xb.audio_mode; }
static int pct_clamp(int pct) { return pct < 0 ? 0 : pct > 100 ? 100 : pct; }
void xbox_dongle_set_haptic_level(int pct) { g_xb.audio_hlevel = pct_clamp(pct); }
int xbox_dongle_haptic_level(void) { return g_xb.audio_hlevel; }
void xbox_dongle_set_game_level(int pct) { g_xb.audio_glevel = pct_clamp(pct); }
int xbox_dongle_game_level(void) { return g_xb.audio_glevel; }

/* The jack-audio choices survive a restart: a relaunch must not reset the volumes someone set. */
#define AUDIO_CFG_PATH "/data/anypad/padaudio.cfg"

void xbox_dongle_audio_save(void)
{
    FILE *f = fopen(AUDIO_CFG_PATH ".tmp", "w");
    if (!f) { log_line("xbox: cannot write %s", AUDIO_CFG_PATH); return; }
    fprintf(f, "mode=%d\nhaptics=%d\ngame=%d\n", g_xb.audio_mode, g_xb.audio_hlevel, g_xb.audio_glevel);
    if (fclose(f) != 0 || rename(AUDIO_CFG_PATH ".tmp", AUDIO_CFG_PATH) != 0)
        log_line("xbox: cannot save %s", AUDIO_CFG_PATH);
}

static void audio_load(void)
{
    FILE *f = fopen(AUDIO_CFG_PATH, "r");
    if (!f) return;                              /* first run: keep the defaults */
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "mode=%d", &v) == 1) { if (v >= AUDIO_OFF && v <= AUDIO_BOTH) g_xb.audio_mode = v; }
        else if (sscanf(line, "haptics=%d", &v) == 1) g_xb.audio_hlevel = pct_clamp(v);
        else if (sscanf(line, "game=%d", &v) == 1) g_xb.audio_glevel = pct_clamp(v);
    }
    fclose(f);
    log_line("xbox: jack audio restored: mode %d, haptics %d%%, game %d%%",
             g_xb.audio_mode, g_xb.audio_hlevel, g_xb.audio_glevel);
}
void xbox_dongle_test_tone(int ms)              /* play the test melody out the jack for `ms` */
{
    if (ms < 0) ms = 0; if (ms > 20000) ms = 20000;
    g_xb.tone_start = now_ms();
    g_xb.tone_until = g_xb.tone_start + ms;
    g_xb.auth_fails = 0;
    log_line("xbox: jack audio test melody for %d ms", ms);
}
int xbox_dongle_headset_detected(void) { return g_xb.hs_detected; }
int xbox_dongle_headset_streaming(void) { return g_xb.hs_streaming; }

/* ------------------------------------------------------------------ *
 * Headset audio out: stream PCM to a pad's 3.5mm jack.
 * Ported from xone bus/protocol.c + driver/headset.c. When something is plugged into an Xbox
 * pad's jack, the pad spawns a second GIP client (non-zero low-nibble id, GIP_OPT_INTERNAL set).
 * We negotiate a format, power it on, unmute, then feed one S16LE buffer every 8 ms on the audio
 * queue. This prototype plays a 440 Hz tone to prove the jack unmutes; the haptic signal comes
 * later. Off unless the tone test is switched on.
 * ------------------------------------------------------------------ */
static uint8_t hs_next_seq(xb_client_t *c)
{
    if (c->hs_seq == 0) c->hs_seq = 1;
    return c->hs_seq++;
}

/* Derive rate/channels and the bytes carried in one 8 ms buffer from the out-format byte. */
static void hs_set_format(xb_client_t *c, uint8_t out_fmt)
{
    switch (out_fmt) {
    case GIP_AUD_FMT_16K_MONO: c->hs_rate = 16000; c->hs_ch = 1; break;
    case GIP_AUD_FMT_24K_MONO: c->hs_rate = 24000; c->hs_ch = 1; break;
    default: out_fmt = GIP_AUD_FMT_48K_STEREO; c->hs_rate = 48000; c->hs_ch = 2; break;
    }
    c->hs_out = out_fmt;
    c->hs_frame = c->hs_rate * c->hs_ch * 2 * GIP_AUDIO_MS / 1000;   /* S16 = 2 bytes/sample */
}

static void hs_send_identify(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t p[4] = { GIP_IDENTIFY, (uint8_t)(GIP_OPT_INTERNAL | c->hs_id), hs_next_seq(c), 0 };
    send_gip(d, wcid, p, sizeof(p));
}

static void hs_send_format(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t p[7] = { GIP_AUDIO_CTRL, (uint8_t)(GIP_OPT_INTERNAL | c->hs_id), hs_next_seq(c),
                     3, GIP_AUD_SUB_FORMAT, c->hs_in, c->hs_out };
    send_gip(d, wcid, p, sizeof(p));
}

static void hs_send_power(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t p[5] = { GIP_POWER, (uint8_t)(GIP_OPT_INTERNAL | c->hs_id), hs_next_seq(c), 1, 0x00 };
    send_gip(d, wcid, p, sizeof(p));
}

/* Set volume with the unmuted flag — this is what opens the jack. */
static void hs_send_unmute(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t p[12] = { GIP_AUDIO_CTRL, (uint8_t)(GIP_OPT_INTERNAL | c->hs_id), hs_next_seq(c),
                      8, GIP_AUD_SUB_VOLUME, GIP_AUD_UNMUTED, 100, 50, 100, 0x00, 0x00, 0x00 };
    send_gip(d, wcid, p, sizeof(p));
}

/* Build one audio-samples packet: GIP header (varint length, padded to even) + S16LE PCM. The PCM
 * is a test melody while the test button is held, otherwise the selected source: haptics, the game
 * mix, or both summed. */
static int hs_build_audio(uint8_t *buf, xb_client_t *c)
{
    int n = 0;
    buf[n++] = GIP_AUDIO_SAMPLES;
    buf[n++] = (uint8_t)(GIP_OPT_INTERNAL | c->hs_id);
    do { c->hs_aseq++; } while (c->hs_aseq == 0);        /* 1..255, never 0 */
    buf[n++] = c->hs_aseq;
    uint32_t v = (uint32_t)c->hs_frame;                  /* varint(packet_length) */
    for (;;) { buf[n] = (uint8_t)(v & 0x7f); if (v > 0x7f) buf[n] |= 0x80; v >>= 7; n++; if (!v) break; }
    if (n % 2) { buf[n - 1] |= 0x80; buf[n++] = 0; }     /* header length must be even */

    int frames = c->hs_frame / (2 * c->hs_ch);
    int16_t mono[1024];
    int16_t game[2 * 512];
    int have = 0, ghave = 0;
    int dec = c->hs_rate > 0 ? 48000 / c->hs_rate : 1;   /* game audio is 48 kHz: 1, 2 or 3 in per out */
    if (dec < 1) dec = 1;
    int testing = now_ms() < g_xb.tone_until;
    if (!testing && (g_xb.audio_mode == AUDIO_HAPTICS || g_xb.audio_mode == AUDIO_BOTH))
        have = haptics_audio_pull(mono, frames);         /* live haptic PCM (48 kHz mono) */
    if (!testing && (g_xb.audio_mode == AUDIO_GAME || g_xb.audio_mode == AUDIO_BOTH) && frames * dec <= 512)
        ghave = gameaudio_pull(game, frames * dec) / dec;   /* live game mix (48 kHz stereo) */

    static const double TWO_PI = 6.28318530717958647692;
    /* Test signal: a short recognizable melody (C-major scale up then down) with a couple of
     * harmonics so it sounds like an instrument, not a flat tone — exercises note transitions,
     * transients and pitch far better than a single sine. */
    static const double melody[] = {
        261.63, 293.66, 329.63, 349.23, 392.00, 440.00, 493.88, 523.25,
        493.88, 440.00, 392.00, 349.23, 329.63, 293.66, 261.63, 0.0 };
    long el = now_ms() - g_xb.tone_start;
    int note = (int)(el / 280) % 16;                     /* 280 ms per note */
    double freq = melody[note];
    double step = TWO_PI * freq / (double)c->hs_rate;
    for (int i = 0; i < frames; i++) {
        int l, r;
        int16_t s = 0;
        if (testing) {
            double v = (freq > 0.0)
                     ? (sin(c->hs_phase) * 0.55 + sin(c->hs_phase * 2.0) * 0.28 + sin(c->hs_phase * 3.0) * 0.13)
                     : 0.0;                               /* the 0 Hz slot is a rest */
            s = (int16_t)(v * 10000.0);
            c->hs_phase += step; if (c->hs_phase > TWO_PI) c->hs_phase -= TWO_PI;
        }
        if (testing) {                                   /* the test plays at the louder of the two volumes */
            int lv = g_xb.audio_hlevel > g_xb.audio_glevel ? g_xb.audio_hlevel : g_xb.audio_glevel;
            l = r = s * lv / 100;
        } else {
            l = r = (i < have ? mono[i] : 0) * g_xb.audio_hlevel / 100;   /* haptics: mono, both channels */
            if (i < ghave) {                             /* game: stereo, averaged down to the pad's rate */
                int gl = 0, gr = 0;
                for (int k = 0; k < dec; k++) { gl += game[(i * dec + k) * 2]; gr += game[(i * dec + k) * 2 + 1]; }
                l += gl / dec * g_xb.audio_glevel / 100;
                r += gr / dec * g_xb.audio_glevel / 100;
            }
        }
        if (c->hs_ch == 1) l = r = (l + r) / 2;
        for (int ch = 0; ch < c->hs_ch; ch++) {
            int v = ch ? r : l;
            if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
            buf[n++] = (uint8_t)(v & 0xff);
            buf[n++] = (uint8_t)((v >> 8) & 0xff);
        }
    }
    return n;
}

/* A GIP packet addressed to a pad's headset client (non-zero id): drive the handshake. */
static void hs_handle_gip(xb_dev_t *d, int wcid, xb_client_t *c, const uint8_t *g, int len, uint8_t opt)
{
    uint8_t cmd = g[0];
    if (!c->hs_id) {
        c->hs_id = opt & 0x0f;
        g_xb.hs_detected = 1;
        log_line("xbox: pad %d headset client %u appeared (plug in the jack)", wcid, c->hs_id);
    }
    int hlen = (g[3] & 0x80) ? 6 : 4;           /* even-padded GIP header */
    const uint8_t *pl = g + hlen;
    int pllen = len - hlen;
    if (pllen < 0) return;

    if (cmd == GIP_IDENTIFY && pllen >= 22) {
        /* descriptor: 16 unknown bytes, then 8 le16 offsets; audio_formats is the 3rd (bytes 20-21) */
        unsigned off = (unsigned)pl[20] | ((unsigned)pl[21] << 8);
        unsigned upllen = (unsigned)pllen;              /* pllen >= 22 here */
        if (off && off + 1u < upllen) {
            uint8_t count = pl[off];
            if (count && off + 1u + (unsigned)count * 2u <= upllen) {
                c->hs_in = pl[off + 1];
                hs_set_format(c, pl[off + 2]);
                log_line("xbox: pad %d headset formats=%u in=%02x out=%02x (%d Hz, %d ch)",
                         wcid, count, c->hs_in, c->hs_out, c->hs_rate, c->hs_ch);
                if (audio_enabled() && c->hs_state <= HS_IDENTIFY) {
                    hs_send_format(d, wcid, c); c->hs_state = HS_FORMAT; c->hs_at = now_ms();
                }
            }
        }
    } else if (cmd == GIP_AUDIO_CTRL && pllen >= 1) {
        if (pl[0] == GIP_AUD_SUB_FORMAT && pllen >= 3 && c->hs_state == HS_FORMAT) {
            if (pl[2] != c->hs_out) {           /* device proposes a different format: adopt and resend */
                c->hs_in = pl[1]; hs_set_format(c, pl[2]); hs_send_format(d, wcid, c); c->hs_at = now_ms();
            } else {                            /* accepted */
                c->hs_state = HS_POWER; c->hs_at = now_ms();
            }
        } else if (pl[0] == GIP_AUD_SUB_VOLUME && c->hs_state == HS_VOLUME) {
            hs_send_unmute(d, wcid, c);
            c->hs_state = HS_STREAM; c->hs_pump_at = now_ms(); g_xb.hs_streaming = 1;
            log_line("xbox: pad %d headset streaming (tone)", wcid);
        }
    }
}

/* Advance the handshake on timers and, once streaming, feed the 8 ms audio pump. */
static void hs_tick(xb_dev_t *d, int wcid, xb_client_t *c, long now)
{
    if (!audio_enabled()) { if (c->hs_state != HS_NONE) c->hs_state = HS_NONE; return; }
    if (!c->hs_id) return;

    switch (c->hs_state) {
    case HS_NONE:
        hs_send_identify(d, wcid, c); c->hs_state = HS_IDENTIFY; c->hs_at = now;
        break;
    case HS_IDENTIFY:
        if (now - c->hs_at > 1200) {            /* no descriptor: assume a stereo headset and push on */
            if (!c->hs_out) { c->hs_in = GIP_AUD_FMT_24K_MONO; hs_set_format(c, GIP_AUD_FMT_48K_STEREO); }
            hs_send_format(d, wcid, c); c->hs_state = HS_FORMAT; c->hs_at = now;
            log_line("xbox: pad %d headset identify timed out, assuming 48 kHz stereo", wcid);
        }
        break;
    case HS_FORMAT:
        if (now - c->hs_at > 1200) { c->hs_state = HS_POWER; c->hs_at = now; }  /* assume accepted */
        break;
    case HS_POWER:
        if (now - c->hs_at > 1000) { hs_send_power(d, wcid, c); c->hs_state = HS_VOLUME; c->hs_at = now; }
        break;
    case HS_VOLUME:
        if (now - c->hs_at > 1500) {            /* no volume report: unmute anyway */
            hs_send_unmute(d, wcid, c);
            c->hs_state = HS_STREAM; c->hs_pump_at = now; g_xb.hs_streaming = 1;
            log_line("xbox: pad %d headset streaming (tone, unmuted without volume report)", wcid);
        }
        break;
    case HS_STREAM: {
        if (c->hs_frame <= 0 || c->hs_frame > 1536) break;
        /* Like xone's hrtimer: send EXACTLY ONE buffer per 8 ms deadline, never a burst (bursts
         * overrun then starve the controller's buffer -> stutter/static). */
        if (now >= c->hs_pump_at) {
            uint8_t pkt[6 + 1536];
            int n = hs_build_audio(pkt, c);
            send_gip_q(d, wcid, pkt, n, XB_Q_AUDIO);
            c->hs_pump_at += GIP_AUDIO_MS;
            if (now - c->hs_pump_at > 24) c->hs_pump_at = now + GIP_AUDIO_MS;  /* resync, don't catch up in a burst */
        }
        break;
    }
    default: break;
    }
}

/* ------------------------------------------------------------------ *
 * Controller authentication (ported from xone auth/auth.c).
 * A TLS-1.2-style handshake where the controller holds the secret key and we are the relay: our
 * side needs no Microsoft secret, only public crypto (SHA-256/HMAC/PRF + ephemeral ECDH P-256).
 * MS controllers run in a reduced mode until this completes (ours dropped the link without it), so
 * it is almost certainly what gates headset audio. We implement the v2 (ECDH) path; the controller
 * upgrades to it from the v1 start. All multi-byte lengths are big-endian; P-256 keys/secret are
 * raw big-endian, matching the Linux ecdh xone used (so no byte-swapping).
 * ------------------------------------------------------------------ */
enum {
    GA_HOST_HELLO_V1 = 0x01, GA_CLIENT_HELLO_V1 = 0x02,
    GA2_HOST_HELLO = 0x21, GA2_CLIENT_HELLO = 0x22, GA2_CLIENT_CERT = 0x23,
    GA2_CLIENT_PUBKEY = 0x24, GA2_HOST_PUBKEY = 0x25, GA2_HOST_FINISH = 0x26, GA2_CLIENT_FINISH = 0x27,
};
static void auth_fail(xb_client_t *c, const char *why);

#define GIP_PKT_MAX 58          /* max GIP packet_length before chunking is required */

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

/* Send a single auth GIP chunk/packet: header + optional payload. */
static void auth_tx_raw(xb_dev_t *d, int wcid, xb_client_t *c, uint8_t opt, uint32_t plen, uint32_t choff, const uint8_t *data)
{
    uint8_t p[12 + GIP_PKT_MAX];
    int n = gip_enc_hdr(p, GIP_AUTHENTICATE, (uint8_t)(GIP_OPT_INTERNAL | opt), next_seq(c), plen, choff);
    if (plen) memcpy(p + n, data, plen);
    send_gip(d, wcid, p, n + (int)plen);
}

/* Wrap an auth payload in GIP 0x06 packet(s). <=58 bytes goes whole; larger payloads are chunked
 * (first chunk now, the rest driven by the controller's acks in auth_tx_on_ack). */
static void auth_gip_send(xb_dev_t *d, int wcid, xb_client_t *c, const uint8_t *payload, int plen, int ack)
{
    if (plen <= GIP_PKT_MAX) {
        auth_tx_raw(d, wcid, c, (uint8_t)(ack ? GIP_OPT_ACK_REQ : 0), (uint32_t)plen, 0, payload);
        return;
    }
    if (plen > (int)sizeof(c->tx_buf)) return;
    memcpy(c->tx_buf, payload, (size_t)plen);
    c->tx_total = (uint32_t)plen; c->tx_active = 1;
    /* first chunk: CHUNK_START | CHUNK | ACK, chunk_offset carries the total length */
    auth_tx_raw(d, wcid, c, 0x40 | 0x80 | GIP_OPT_ACK_REQ, GIP_PKT_MAX, (uint32_t)plen, c->tx_buf);
}

/* The controller acked one of our chunks: send the remaining chunks, then the empty completion. */
static void auth_tx_on_ack(xb_dev_t *d, int wcid, xb_client_t *c, const uint8_t *g, int len)
{
    if (!c->tx_active || len < 4 + 5) return;
    const uint8_t *pl = g + 4;                  /* ack payload: unknown,command,options,length(le16),... */
    if (pl[1] != GIP_AUTHENTICATE) return;      /* an ack for some other command */
    unsigned acklen = (unsigned)pl[3] | ((unsigned)pl[4] << 8);
    if (acklen < c->tx_total) {                 /* send the rest */
        uint32_t o = GIP_PKT_MAX;
        while (o < c->tx_total) {
            uint32_t m = c->tx_total - o; if (m > GIP_PKT_MAX) m = GIP_PKT_MAX;
            int last = (o + m >= c->tx_total);
            auth_tx_raw(d, wcid, c, (uint8_t)(0x80 | (last ? GIP_OPT_ACK_REQ : 0)), m, o, c->tx_buf + o);
            o += m;
        }
    } else {                                    /* all received: empty completion chunk */
        auth_tx_raw(d, wcid, c, 0x80, 0, c->tx_total, NULL);
        c->tx_active = 0;
    }
}

/* Fill the auth headers of a data packet (handshake[6] + data[4] + payload + trailer[8]), hash the
 * data portion into the transcript, and send it (acknowledged). `len` is the whole struct length. */
static void auth_send(xb_dev_t *d, int wcid, xb_client_t *c, uint8_t cmd, uint8_t *pkt, int len)
{
    int data_len = len - 6 - 8;                 /* exclude handshake header and trailer */
    pkt[0] = 0x00; pkt[1] = 0x41; pkt[2] = 0x00; pkt[3] = cmd;   /* ACKNOWLEDGE|FROM_HOST */
    pkt[4] = (uint8_t)(data_len >> 8); pkt[5] = (uint8_t)data_len;
    pkt[6] = cmd; pkt[7] = (uint8_t)(cmd >= GA2_HOST_HELLO ? 0x02 : 0x01);
    pkt[8] = (uint8_t)((data_len - 4) >> 8); pkt[9] = (uint8_t)(data_len - 4);
    c->auth_last = cmd;
    sha256_update(&c->auth_ts, pkt + 6, (size_t)data_len);
    auth_gip_send(d, wcid, c, pkt, len, 1);
}

/* Ask the controller to send a data packet of command `cmd` (expected payload `expect` bytes). */
static void auth_request(xb_dev_t *d, int wcid, xb_client_t *c, uint8_t cmd, int expect)
{
    uint8_t pkt[14];
    memset(pkt, 0, sizeof(pkt));
    int data_len = expect + 4;                  /* + data header */
    pkt[0] = 0x00; pkt[1] = 0x42; pkt[2] = 0x00; pkt[3] = cmd;   /* REQUEST|FROM_HOST */
    pkt[4] = (uint8_t)(data_len >> 8); pkt[5] = (uint8_t)data_len;
    auth_gip_send(d, wcid, c, pkt, 14, 1);
}

static void auth2_send_hello(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t pkt[54];                            /* header10 + random32 + unknown4 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    p256_generate_random(c->auth_rh, 32);
    memcpy(pkt + 10, c->auth_rh, 32);
    auth_send(d, wcid, c, GA2_HOST_HELLO, pkt, 54);
}

/* Start: init transcript, send a v1 HOST_HELLO; the controller upgrades us to v2. */
static void auth_start(xb_dev_t *d, int wcid, xb_client_t *c)
{
    sha256_init(&c->auth_ts);
    c->auth_active = 1; c->auth_done = 0; c->auth_tried = 1;
    c->auth_do_ecdh = 0; c->auth_do_complete = 0;
    p256_generate_random(c->auth_rh, 32);
    uint8_t pkt[58];                            /* header10 + random32 + unknown4 + unknown4 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    memcpy(pkt + 10, c->auth_rh, 32);
    auth_send(d, wcid, c, GA_HOST_HELLO_V1, pkt, 58);
    log_line("xbox: pad %d auth handshake started", wcid);
}

/* ECDH: our ephemeral keypair, shared secret = SHA-256(ECDH X), master = PRF(secret,"Master
 * Secret", rh||rc); then send HOST_PUBKEY. Called after the transcript has the client pubkey. */
static void auth_do_ecdh(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t our_pub[64], shared[32], secret[32], rnd[64];
    if (p256_gen_keypair(c->auth_priv, our_pub) != 0) { auth_fail(c, "keygen"); return; }
    if (p256_ecdh_shared_secret(shared, c->auth_priv, c->auth_cpub) != 0) { auth_fail(c, "ecdh"); return; }
    sha256(shared, 32, secret);
    memcpy(rnd, c->auth_rh, 32); memcpy(rnd + 32, c->auth_rc, 32);
    gip_prf(secret, 32, "Master Secret", rnd, 64, c->auth_master, 48);
    uint8_t pkt[82];                            /* header10 + pubkey64 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    memcpy(pkt + 10, our_pub, 64);
    auth_send(d, wcid, c, GA2_HOST_PUBKEY, pkt, 82);
}

static void auth_send_finish(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t ts[32], fin[32];
    sha256_peek(&c->auth_ts, ts);
    gip_prf(c->auth_master, 48, "Host Finished", ts, 32, fin, 32);
    uint8_t pkt[50];                            /* header10 + transcript32 + trailer8 */
    memset(pkt, 0, sizeof(pkt));
    memcpy(pkt + 10, fin, 32);
    auth_send(d, wcid, c, GA2_HOST_FINISH, pkt, 50);
}

static void auth_send_complete(xb_dev_t *d, int wcid, xb_client_t *c)
{
    uint8_t pl[2] = { 0x01, 0x00 };             /* context=CONTROL, control=COMPLETE; no ack */
    auth_gip_send(d, wcid, c, pl, 2, 0);
    c->auth_done = 1; c->auth_active = 0;
    g_xb.auth_fails = 0;                         /* success: clear the failure count */
    log_line("xbox: pad %d authenticated (headset audio available)", wcid);
}

/* Abort the handshake and count the failure (caps retries so a pad we can't auth won't loop). */
static void auth_fail(xb_client_t *c, const char *why)
{
    (void)why;
    if (c->auth_active && g_xb.auth_fails < 100) g_xb.auth_fails++;
    c->auth_active = 0;
}

/* Controller ACK (inner command 0x01): advance based on what we sent last. */
static void auth_on_ack(xb_dev_t *d, int wcid, xb_client_t *c)
{
    switch (c->auth_last) {
    case GA_HOST_HELLO_V1: auth_request(d, wcid, c, GA_CLIENT_HELLO_V1, 80); break;
    case GA2_HOST_HELLO:   auth_request(d, wcid, c, GA2_CLIENT_HELLO, 172); break;
    case GA2_HOST_PUBKEY:  auth_send_finish(d, wcid, c); break;
    case GA2_HOST_FINISH:  auth_request(d, wcid, c, GA2_CLIENT_FINISH, 64); break;
    default: break;
    }
}

/* A client data packet (dcmd). Handlers that only request the next packet send now; those that must
 * be ordered in the transcript (pubkey, finish) defer their send via the auth_do_* flags. */
static void auth_dispatch(xb_dev_t *d, int wcid, xb_client_t *c, uint8_t dcmd, const uint8_t *body, int blen)
{
    switch (dcmd) {
    case GA2_CLIENT_HELLO:
        if (blen >= 32) { memcpy(c->auth_rc, body, 32); auth_request(d, wcid, c, GA2_CLIENT_CERT, 768); }
        break;
    case GA2_CLIENT_CERT:
        auth_request(d, wcid, c, GA2_CLIENT_PUBKEY, 128);
        break;
    case GA2_CLIENT_PUBKEY:
        if (blen >= 64) { memcpy(c->auth_cpub, body, 64); c->auth_do_ecdh = 1; }
        break;
    case GA2_CLIENT_FINISH:
        if (blen >= 32) {
            uint8_t ts[32], expect[32];
            sha256_peek(&c->auth_ts, ts);
            gip_prf(c->auth_master, 48, "Device Finished", ts, 32, expect, 32);
            if (memcmp(body, expect, 32) == 0) { c->auth_do_complete = 1; }
            else { log_line("xbox: pad %d auth finish mismatch", wcid); auth_fail(c, "finish"); }
        }
        break;
    default: break;
    }
}

/* Process an auth payload (the GIP 0x06 packet body, already de-chunked if it arrived chunked). */
static void auth_process_payload(xb_dev_t *d, int wcid, xb_client_t *c, const uint8_t *pl, int pllen)
{
    if (!c->auth_active) return;
    if (pllen < 6) return;
    uint8_t ctx = pl[0], iopts = pl[1], ierr = pl[2], hcmd = pl[3];
    if (ctx != 0x00) return;                    /* handshake context only */
    if (ierr != 0x00) { log_line("xbox: pad %d auth error 0x%02x", wcid, ierr); auth_fail(c, "error"); return; }
    if (iopts & 0x01) {                         /* ACKNOWLEDGE */
        if (hcmd == 0x01) auth_on_ack(d, wcid, c);
        else { log_line("xbox: pad %d auth rejected (cmd 0x%02x)", wcid, hcmd); auth_fail(c, "rejected"); }
        return;
    }
    if (pllen < 10) return;
    uint8_t dcmd = pl[6];
    if (hcmd != dcmd) {                          /* protocol upgrade -> v2 */
        sha256_init(&c->auth_ts);
        auth2_send_hello(d, wcid, c);
        return;
    }
    auth_dispatch(d, wcid, c, dcmd, pl + 10, pllen - 10);
    sha256_update(&c->auth_ts, pl + 6, (size_t)(pllen - 6));   /* hash data header + payload */
    if (c->auth_do_ecdh)     { c->auth_do_ecdh = 0;     auth_do_ecdh(d, wcid, c); }
    if (c->auth_do_complete) { c->auth_do_complete = 0; auth_send_complete(d, wcid, c); }
}

/* Acknowledge a received chunk (xone gip_acknowledge_pkt): length = bytes so far, remaining = rest. */
static void send_chunk_ack(xb_dev_t *d, int wcid, uint8_t seq, uint8_t cmd, unsigned received, unsigned total)
{
    unsigned rem = total > received ? total - received : 0;
    uint8_t ack[13] = { GIP_ACK, GIP_OPT_INTERNAL, seq, 9,
                        0x00, cmd, GIP_OPT_INTERNAL,
                        (uint8_t)received, (uint8_t)(received >> 8), 0x00, 0x00,
                        (uint8_t)rem, (uint8_t)(rem >> 8) };
    send_gip(d, wcid, ack, sizeof(ack));
}

/* Reassemble a chunked GIP transfer (opt has GIP_OPT_CHUNK). Returns 1 if fully handled. */
static int gip_reassemble(xb_dev_t *d, int wcid, xb_client_t *c, const uint8_t *g, int len)
{
    uint8_t cmd = g[0], opt = g[1], seq = g[2];
    int p = 3;
    unsigned plen = 0; int sh = 0;
    do { plen |= (unsigned)(g[p] & 0x7f) << sh; sh += 7; } while ((g[p++] & 0x80) && p < len);
    unsigned choff = 0; sh = 0;
    do { choff |= (unsigned)(g[p] & 0x7f) << sh; sh += 7; } while ((g[p++] & 0x80) && p < len);
    int hl = p;
    const uint8_t *data = g + hl;
    if (opt & 0x40) {                           /* CHUNK_START: choff carries the total length */
        c->chunk_on = (choff <= sizeof(c->chunk_buf));
        c->chunk_cmd = cmd;
        c->chunk_total = choff;
        choff = 0;
    }
    if (c->chunk_on && cmd == c->chunk_cmd) {
        if (plen > 0 && (uint64_t)choff + plen <= c->chunk_total && hl + (int)plen <= len)
            memcpy(c->chunk_buf + choff, data, plen);
        if (opt & GIP_OPT_ACK_REQ) send_chunk_ack(d, wcid, seq, cmd, choff + plen, c->chunk_total);
        if (plen == 0) {                        /* empty chunk => transfer complete */
            if (cmd == GIP_AUTHENTICATE && c->auth_active)
                auth_process_payload(d, wcid, c, c->chunk_buf, (int)c->chunk_total);
            c->chunk_on = 0;
        }
    }
    return 1;
}

static void handle_gip(xb_dev_t *d, int wcid, const uint8_t *g, int len)
{
    if (wcid < 1 || wcid > XB_MAX_CLIENTS || !d->clients[wcid - 1].used || len < 4) return;
    xb_client_t *c = &d->clients[wcid - 1];
    uint8_t cmd = g[0], opt = g[1], seq = g[2];
    unsigned glen = g[3] & 0x7f;                /* variable length: 7 bits per byte */
    if ((g[3] & 0x80) && len >= 5) glen |= (unsigned)(g[4] & 0x7f) << 7;

    if (opt & 0x80) { gip_reassemble(d, wcid, c, g, len); return; }  /* chunked transfer */

    if (opt & GIP_OPT_ACK_REQ) {
        uint8_t ack[13] = { GIP_ACK, (uint8_t)(GIP_OPT_INTERNAL | (opt & 0x0f)), seq, 9,
                            0x00, cmd, (uint8_t)(GIP_OPT_INTERNAL | (opt & 0x0f)), (uint8_t)glen, (uint8_t)(glen >> 8),
                            0x00, 0x00, 0x00, 0x00 };
        send_gip(d, wcid, ack, sizeof(ack));
    }
    if (opt & 0x0f) {                           /* an accessory, such as a headset on the 3.5mm jack */
        hs_handle_gip(d, wcid, c, g, len, opt);
        return;
    }

    switch (cmd) {
    case GIP_ANNOUNCE:
        if (len >= 4 + 28) {
            c->vid = (uint16_t)le16(g + 4 + 8);
            c->pid = (uint16_t)le16(g + 4 + 10);
            c->drv = pad_driver_lookup(c->vid, c->pid);
            log_line("xbox: pad %d announced %04x:%04x, firmware %u.%u.%u, decoded as '%s'", wcid, c->vid, c->pid,
                     le16(g + 16), le16(g + 18), le16(g + 20), c->drv ? c->drv->name : "generic GIP");
        }
        if (!c->announced) {
            c->announced = 1;
            uint8_t power[5] = { GIP_POWER, GIP_OPT_INTERNAL, next_seq(c), 1, 0x00 };
            uint8_t led[7] = { GIP_LED, GIP_OPT_INTERNAL, next_seq(c), 3, 0x00, 0x01, 0x14 };
            send_gip(d, wcid, power, sizeof(power));
            send_gip(d, wcid, led, sizeof(led));
            publish(c);
        }
        /* Authenticate the controller when the jack-audio feature is on — that is what makes the
         * controller expose its headset client. Skipped after repeated failures (safety). */
        if (audio_enabled() && g_xb.auth_fails < 3) auth_start(d, wcid, c);
        break;
    case GIP_AUTHENTICATE:
        if (c->auth_active) {
            int hl = (g[3] & 0x80) ? 5 : 4;
            auth_process_payload(d, wcid, c, g + hl, len - hl);
        }
        break;
    case GIP_ACK:
        if (c->tx_active) auth_tx_on_ack(d, wcid, c, g, len);
        break;
    case GIP_STATUS:
        if (len >= 5) {
            static const uint8_t levels[4] = { 5, 30, 65, 100 };
            c->battery = levels[g[4] & 0x03];
            c->charging = ((g[4] >> 2) & 0x03) == 0;
            c->battery_known = 1;
            /* The dashboard showed a new level only after the next button press (PS5, 29 Nov) */
            if (c->announced) publish(c);
        }
        break;
    case GIP_GUIDE:
        if (len >= 5) {
            c->guide = (g[4] & 0x03) != 0;
            publish(c);
        }
        break;
    case GIP_INPUT: {
        pad_state_t s;
        pad_state_neutral(&s);
        /* Its model's USB driver reads the extra buttons, such as Share on a Series pad */
        int ok = c->drv ? pad_driver_parse(c->drv, g, (size_t)len, &s)
                        : usb_parse_input_report(CTRL_XBOX_XINPUT, g, (size_t)len, &s);
        if (ok) {
            c->last = s;
            publish(c);
        }
        break;
    }
    default:
        break;
    }
}

static int hdr_len(uint16_t fc)
{
    if ((fc & FC_FTYPE_MASK) == FC_MGMT) return HDR3_LEN;
    if ((fc & FC_FTYPE_MASK) != FC_DATA) return 0;
    int n = HDR3_LEN;
    if ((fc & 0x0300) == 0x0300) n += 6;        /* four addresses */
    if (fc & FC_QOS_DATA) {
        n += 2;
        if (fc & 0x8000) n += 4;                /* HT control */
    }
    return n;
}

static void process_wlan(xb_dev_t *d, const uint8_t *p, int n)
{
    if (n < RXWI_LEN + HDR3_LEN) return;
    uint32_t rxinfo = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    uint32_t ctl = (uint32_t)p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
    int wcid = (int)(ctl & 0xff);
    int mpdu = (int)((ctl >> 16) & 0x3fff);
    p += RXWI_LEN;
    n -= RXWI_LEN;

    uint16_t fc = (uint16_t)le16(p);
    int hl = hdr_len(fc);
    if (!hl || mpdu < hl) return;
    int pad = (rxinfo & MT_RXINFO_L2PAD) ? 2 : 0;
    if (hl + pad + (mpdu - hl) > n) return;
    const uint8_t *body = p + hl + pad;
    int blen = mpdu - hl;
    const uint8_t *src = p + 10;

    switch (fc & (FC_FTYPE_MASK | FC_STYPE_MASK)) {
    case FC_DATA | FC_QOS_DATA:
        handle_gip(d, wcid, body, blen);
        break;
    case FC_MGMT | FC_ASSOC_REQ:
        associate(d, src);
        break;
    case FC_MGMT | FC_DISASSOC:
        drop_client(d, wcid, "disassociated");
        break;
    case FC_MGMT | FC_RESERVED:
        if (blen < 2 || body[0] != FC_RESERVED) break;
        if (body[1] == CLIENT_PAIR_REQ) pair_response(d, src);
        else if (body[1] == CLIENT_ENABLE_ENCRYPTION) log_line("xbox: pad %d asked for encryption, not supported yet", wcid);
        break;
    default:
        break;
    }
}

static void process_packet(xb_dev_t *d, const uint8_t *p, int n)
{
    if (n < 8) return;
    uint32_t info = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    int port = (int)((info >> 27) & 0x07);
    if (((info >> 16) & 0x0f) == 0x01) return;  /* command response */
    p += 4;
    n -= 8;                                     /* header and trailer */
    if (port == MT_WLAN_PORT) {
        process_wlan(d, p, n);
        return;
    }
    if (port != MT_CPU_RX_PORT) return;
    switch ((info >> 20) & 0x0f) {
    case EVT_BUTTON:
        toggle_pairing(d, 1);
        break;
    case EVT_PACKET_RX:
        process_wlan(d, p, n);
        break;
    case EVT_CLIENT_LOST:
        if (n >= 1) drop_client(d, p[0], "lost");
        break;
    default:
        break;
    }
}

/* ---- Adapter life cycle ---------------------------------------------------------- */

int xbox_dongle_owns(const char *dev_path)
{
    pthread_mutex_lock(&g_xb.lock);
    int owns = g_xb.owned[0] && strcmp(g_xb.owned, dev_path) == 0;
    pthread_mutex_unlock(&g_xb.lock);
    return owns;
}

static int is_dongle(uint16_t vid, uint16_t pid)
{
    if (vid != 0x045e) return 0;
    for (size_t i = 0; i < sizeof(k_dongle_pids) / sizeof(k_dongle_pids[0]); i++) {
        if (k_dongle_pids[i] == pid) return 1;
    }
    return 0;
}

/* Logs the interface's endpoints and checks that the three xone uses are there */
static int check_endpoints(xb_dev_t *d)
{
    uint8_t raw[512];
    struct usb_gen_descriptor desc;
    memset(&desc, 0, sizeof(desc));
    desc.ugd_data = raw;
    desc.ugd_maxlen = sizeof(raw);
    if (ioctl(d->fd, USB_GET_FULL_DESC, &desc) != 0) {
        log_line("xbox: cannot read the configuration of %s (%s)", d->path, strerror(errno));
        return 0;
    }
    int len = desc.ugd_actlen > 0 && desc.ugd_actlen <= (int)sizeof(raw) ? desc.ugd_actlen : 0;
    char list[160] = "";
    size_t used = 0;
    int found = 0;
    for (int off = 0; off + 2 <= len;) {
        int dl = raw[off];
        if (dl < 2 || off + dl > len) break;
        if (raw[off + 1] == 0x05 && dl >= 7) {
            uint8_t addr = raw[off + 2];
            int mps = raw[off + 4] | (raw[off + 5] & 0x07) << 8;
            if (used < sizeof(list)) used += (size_t)snprintf(list + used, sizeof(list) - used, " %02x/%d", addr, mps);
            if (addr == XB_EP_OUT || addr == XB_EP_IN_WLAN || addr == XB_EP_IN_CMD) found++;
        }
        off += dl;
    }
    log_line("xbox: endpoints%s", list);
    return found == 3;
}

static int xb_open(xb_dev_t *d)
{
    int n = 0;
    if (ioctl(d->fd, USB_IFACE_DRIVER_ACTIVE, &n) == 0) {
        log_line("xbox: a system driver holds %s, detaching it", d->path);
        n = 0;
        if (ioctl(d->fd, USB_IFACE_DRIVER_DETACH, &n) != 0) log_line("xbox: detach failed (%s)", strerror(errno));
    }
    int config = 0;
    if (ioctl(d->fd, USB_GET_CONFIG, &config) == 0 && (config & 0xff) == 0xff) {
        config = 0;
        ioctl(d->fd, USB_SET_CONFIG, &config);
    }
    if (!check_endpoints(d)) {
        log_line("xbox: %s does not have the endpoints of the adapter", d->path);
        return 0;
    }

    struct usb_fs_init init;
    memset(d->eps, 0, sizeof(d->eps));
    memset(&init, 0, sizeof(init));
    init.pEndpoints = d->eps;
    init.ep_index_max = EP_COUNT;
    if (ioctl(d->fd, USB_FS_INIT, &init) != 0) {
        log_line("xbox: USB_FS_INIT failed on %s (%s)", d->path, strerror(errno));
        return 0;
    }
    static const uint8_t ep_no[EP_COUNT] = { XB_EP_OUT, XB_EP_IN_CMD, XB_EP_IN_WLAN };
    static const uint32_t bufsize[EP_COUNT] = { XB_TX_MAX, XB_RX_CMD, XB_RX_WLAN };
    d->frame[EP_OUT] = d->tx;
    d->frame[EP_CMD] = d->rx_cmd;
    d->frame[EP_WLAN] = d->rx_wlan;
    for (int k = 0; k < EP_COUNT; k++) {
        struct usb_fs_open op;
        memset(&op, 0, sizeof(op));
        op.max_bufsize = bufsize[k];
        op.max_frames = 1;
        op.ep_index = (uint8_t)k;
        op.ep_no = ep_no[k];
        if (ioctl(d->fd, USB_FS_OPEN, &op) != 0) {
            log_line("xbox: cannot open endpoint 0x%02x (%s)", ep_no[k], strerror(errno));
            struct usb_fs_uninit un = { 0 };
            ioctl(d->fd, USB_FS_UNINIT, &un);
            return 0;
        }
        d->eps[k].ppBuffer = &d->frame[k];
        d->eps[k].pLength = &d->frame_len[k];
        d->eps[k].nFrames = 1;
        d->eps[k].flags = USB_FS_FLAG_SINGLE_SHORT_OK;
        d->eps[k].timeout = k == EP_OUT ? 1000 : USB_FS_TIMEOUT_NONE;
    }
    return 1;
}

static void xb_close(xb_dev_t *d)
{
    for (int i = 0; i < XB_MAX_CLIENTS; i++) {
        if (d->clients[i].used && d->clients[i].vslot >= 0) vpad_remove(d->clients[i].vslot);
        d->clients[i].used = 0;
    }
    if (d->fd < 0) return;
    for (int k = 0; k < EP_COUNT; k++) {
        if (!d->pending[k]) continue;
        struct usb_fs_stop st = { .ep_index = (uint8_t)k };
        ioctl(d->fd, USB_FS_STOP, &st);
    }
    struct usb_fs_uninit un = { 0 };
    ioctl(d->fd, USB_FS_UNINIT, &un);
    close(d->fd);
    d->fd = -1;
    memset(d->pending, 0, sizeof(d->pending));
}

static int find_dongle(xb_dev_t *d)
{
    for (int bus = 0; bus <= 5; bus++) {
        for (int dev = 1; dev <= 20; dev++) {
            char path[32];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", bus, dev);
            int fd = open(path, O_RDWR | O_NONBLOCK);
            if (fd < 0) continue;
            struct usb_device_descriptor dd;
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) != 0) {
                close(fd);
                continue;
            }
            uint16_t vid = UGETW(dd.idVendor), pid = UGETW(dd.idProduct);
            uint32_t ids = (uint32_t)vid << 16 | pid;
            if (!is_dongle(vid, pid) || (strcmp(g_xb.done, path) == 0 && g_xb.done_ids == ids)) {
                close(fd);
                continue;
            }
            if (g_xb.logged_ids[bus][dev] != ids) {
                g_xb.logged_ids[bus][dev] = ids;
                log_line("xbox: Xbox Wireless Adapter %04x:%04x on %s", vid, pid, path);
            }
            d->fd = fd;
            snprintf(d->path, sizeof(d->path), "%s", path);
            d->vid = vid;
            d->pid = pid;
            return 1;
        }
    }
    return 0;
}

static void check_done_unplugged(void)
{
    if (!g_xb.done[0]) return;
    int fd = open(g_xb.done, O_RDWR | O_NONBLOCK);
    struct usb_device_descriptor dd;
    int same = fd >= 0 && ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0 &&
               ((uint32_t)UGETW(dd.idVendor) << 16 | UGETW(dd.idProduct)) == g_xb.done_ids;
    if (fd >= 0) close(fd);
    if (!same) {
        int bus, dev;
        if (sscanf(g_xb.done, "/dev/ugen%d.%d", &bus, &dev) == 2 && bus >= 0 && bus < 6 && dev >= 0 && dev < 21) {
            g_xb.logged_ids[bus][dev] = 0;
        }
        g_xb.done[0] = 0;
        log_line("xbox: adapter unplugged");
    }
}

static int same_dongle(const xb_dev_t *d)
{
    int fd = open(d->path, O_RDWR | O_NONBLOCK);
    struct usb_device_descriptor dd;
    int same = fd >= 0 && ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0 &&
               UGETW(dd.idVendor) == d->vid && UGETW(dd.idProduct) == d->pid;
    if (fd >= 0) close(fd);
    return same;
}

/* A USB reset, as xone does on every probe: a chip that stopped taking writes kept failing after a
 * firmware reset and only came back when replugged (PS5, 29 Nov) */
static int usb_reset(const char *path)
{
    int fd = open(path, O_RDWR | O_NONBLOCK);
    if (fd < 0) return 0;
    int zero = 0;
    rest_hold_gaps(120000);
    int ok = ioctl(fd, USB_DEVICEENUMERATE, &zero) == 0;
    rest_hold_gaps(3000);
    if (ok) log_line("xbox: adapter reset over USB (%s)", path);
    else log_line("xbox: USB reset of %s failed (%s)", path, strerror(errno));
    close(fd);
    return ok;
}

static void run(xb_dev_t *d)
{
    log_line("xbox: adapter ready; press its button, then the pair button on the pad");
    set_led(d, LED_OFF);
    long stats_at = now_ms(), rumble_at = 0;
    while (!g_xb.stop && !d->gone) {
        /* When streaming audio, wake right at the next 8 ms audio deadline so frames go out on a
         * steady cadence (one per deadline), instead of blocking a full 10 ms and sending in bursts. */
        int to = 10;
        if (g_xb.hs_streaming) {
            long nowp = now_ms(), soonest = nowp + 10;
            for (int i = 0; i < XB_MAX_CLIENTS; i++)
                if (d->clients[i].used && d->clients[i].hs_state == HS_STREAM && d->clients[i].hs_pump_at < soonest)
                    soonest = d->clients[i].hs_pump_at;
            to = (int)(soonest - nowp);
            if (to < 1) to = 1; else if (to > 10) to = 10;
        }
        if (pump(d, to) < 0) break;
        while (d->rxq_count && !d->gone) {
            xb_pkt_t *p = &d->rxq[d->rxq_head];
            d->rxq_head = (d->rxq_head + 1) % XB_RXQ_LEN;
            d->rxq_count--;
            process_packet(d, p->data, p->len);
        }
        long now = now_ms();
        /* Headset-audio handshake + 8 ms tone pump, every loop (faster than the rumble cadence). */
        for (int i = 0; i < XB_MAX_CLIENTS; i++) {
            if (!d->clients[i].used) continue;
            hs_tick(d, i + 1, &d->clients[i], now);
            /* If the audio feature was switched on after a pad was already connected, authenticate
             * it once now so its headset client appears. */
            if (audio_enabled() && g_xb.auth_fails < 3 && d->clients[i].announced && !d->clients[i].auth_tried)
                auth_start(d, i + 1, &d->clients[i]);
        }
        if (now - rumble_at >= 20) {
            rumble_at = now;
            int pads = usb_hotplug_rumble_pads();
            for (int i = 0; i < XB_MAX_CLIENTS; i++) pads += d->clients[i].used;
            haptics_tick(now, pads > 0);
            forward_rumble(d);
        }
        if (d->pairing && now > d->pairing_until) toggle_pairing(d, 0);
        if (now - stats_at > 60000) {
            stats_at = now;
            log_line("xbox: %u packets in the last minute, %u dropped", d->rx_count, d->rx_dropped);
            d->rx_count = d->rx_dropped = 0;
        }
    }
    if (d->gone) log_line("xbox: adapter lost");
}

static void *xb_worker(void *arg)
{
    (void)arg;
    while (!g_xb.stop) {
        check_done_unplugged();
        xb_dev_t *d = &g_dev;
        memset(d, 0, sizeof(*d));
        d->fd = -1;
        for (int i = 0; i < XB_MAX_CLIENTS; i++) d->clients[i].vslot = -1;
        if (rest_quiet() || !find_dongle(d)) {
            idle_wait(XB_SCAN_INTERVAL_MS);
            continue;
        }
        pthread_mutex_lock(&g_xb.lock);
        snprintf(g_xb.owned, sizeof(g_xb.owned), "%s", d->path);
        pthread_mutex_unlock(&g_xb.lock);

        int started = xb_open(d) && load_firmware(d) && init_radio(d);
        if (started) {
            g_xb.resets = 0;
            run(d);
        } else {
            log_line("xbox: adapter did not start");
        }
        xb_close(d);

        pthread_mutex_lock(&g_xb.lock);
        g_xb.owned[0] = 0;
        pthread_mutex_unlock(&g_xb.lock);
        if (g_xb.stop) break;
        if ((!started || d->stuck) && !d->no_firmware && g_xb.resets < XB_USB_RESETS && same_dongle(d)) {
            g_xb.resets++;
            if (usb_reset(d->path)) {
                sleep_ms(3000);
                continue;
            }
        }
        if (!started) {
            notify_ps5("%s", ui_text(d->no_firmware ? UI_XB_NO_FIRMWARE : UI_XB_NO_START));
            snprintf(g_xb.done, sizeof(g_xb.done), "%s", d->path);
            g_xb.done_ids = (uint32_t)d->vid << 16 | d->pid;
        }
        idle_wait(XB_SCAN_INTERVAL_MS);
    }
    return NULL;
}

int xbox_dongle_init(void)
{
    g_xb.stop = 0;
    audio_load();
    haptics_load();
    if (pthread_create(&g_xb.thread, NULL, xb_worker, NULL) != 0) {
        log_line("xbox: worker thread not started");
        return 0;
    }
    g_xb.running = 1;
    log_line("xbox: watching for an Xbox Wireless Adapter");
    return 1;
}

void xbox_dongle_cleanup(void)
{
    if (!g_xb.running) return;
    g_xb.stop = 1;
    pthread_join(g_xb.thread, NULL);
    g_xb.running = 0;
}

#else

int xbox_dongle_init(void) { return 1; }
void xbox_dongle_cleanup(void) {}
int xbox_dongle_owns(const char *dev_path) { (void)dev_path; return 0; }
int xbox_dongle_test_rumble(int vslot, const pad_rumble_t *levels, int ms) { (void)vslot; (void)levels; (void)ms; return PAD_RUMBLE_NONE; }
void xbox_dongle_set_audio_mode(int mode) { (void)mode; }
int xbox_dongle_audio_mode(void) { return 0; }
void xbox_dongle_set_haptic_level(int pct) { (void)pct; }
int xbox_dongle_haptic_level(void) { return 40; }
void xbox_dongle_set_game_level(int pct) { (void)pct; }
int xbox_dongle_game_level(void) { return 40; }
void xbox_dongle_audio_save(void) {}
void xbox_dongle_test_tone(int ms) { (void)ms; }
int xbox_dongle_headset_detected(void) { return 0; }
int xbox_dongle_headset_streaming(void) { return 0; }

#endif
