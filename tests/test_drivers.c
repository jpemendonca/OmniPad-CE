/* Per-model driver regression tests.
 *
 * 1. Pins how every controller in src/pad_drivers.c is recognised and handled, so a new
 *    entry or an edit to one model cannot silently change another.
 * 2. Replays input reports captured from real controllers and checks the decoded state.
 *    Add captures here whenever a model is verified on hardware.
 *
 * Build: clang -Isrc src/pad_drivers.c src/usb_controllers.c src/util.c src/log.c tests/test_drivers.c */
#include <stdio.h>
#include <string.h>

#include "../src/pad_drivers.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, ...) do { \
    g_checks++; \
    if (!(cond)) { g_failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

/* ---- 1. driver table ---- */

typedef struct {
    uint16_t vid, pid;
    int via_xinput_class;  /* recognised by its interface descriptor, not by VID/PID */
    const char *name;
    usb_controller_type_t type;
    pad_conn_type_t conn;
    long idle_release_ms;
    uint32_t flags;
    int verified;
} expect_t;

static const expect_t k_expect[] = {
    /* verified on hardware */
    { 0x054c, 0x05c4, 0, "Sony DualShock 4 (USB)",         CTRL_SONY_DS4,    CONN_USB_WIRED,      0,     0, 1 },
    { 0x2dc8, 0x3106, 1, "8BitDo Ultimate 2C",             CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 0,     PADDRV_XINPUT_LED_OUT, 1 },
    { 0x1a34, 0xf517, 0, "Machenike 2.4G Wireless Dongle", CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 60000, PADDRV_XINPUT_LED_OUT, 1 },
    /* not verified yet: behaviour carried over from the original code */
    { 0x1a34, 0x1234, 0, "ShanWan Gamepad",                CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 60000, PADDRV_XINPUT_LED_OUT, 0 },
    { 0x2345, 0xe02f, 0, "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 60000, PADDRV_XINPUT_LED_OUT, 0 },
    { 0x2345, 0xe02b, 0, "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_XINPUT_LED_OUT, 0 },
    { 0x2f24, 0x0001, 0, "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_XINPUT_LED_OUT, 0 },
    { 0x045e, 0x028e, 0, "Xbox 360 / Machenike (XInput)",  CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_XINPUT_LED_OUT | PADDRV_X360_KEEPALIVE, 0 },
    { 0x045e, 0x0b12, 0, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_GIP | PADDRV_SHARE_END_26, 0 },
    { 0x045e, 0x0b13, 0, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_GIP, 0 },
    { 0x045e, 0x02ea, 0, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_GIP, 0 },
    { 0x3537, 0x1075, 0, "GameSir G7 SE",                  CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_GIP, 0 },
    { 0x3537, 0x1082, 0, "GameSir G7 SE (HID mode)",       CTRL_GENERIC_HID, CONN_USB_WIRED,      0,     0, 0 },
    { 0x3537, 0x1022, 0, "GameSir G7 Pro",                 CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_XINPUT_LED_OUT, 0 },
    { 0x3537, 0x2106, 0, "GameSir 2.4G Receiver (Standby)", CTRL_UNKNOWN,    CONN_USB_DONGLE_24G, 0,     PADDRV_IGNORE, 1 },
    { 0x3537, 0x1098, 0, "GameSir Nova 2 Lite (2.4G)",     CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 0,     PADDRV_XINPUT_LED_OUT, 1 },
    { 0x3537, 0x1234, 0, "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_XINPUT_LED_OUT, 0 },
    { 0x045e, 0x0719, 1, "Xbox 360 Wireless Receiver",     CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 60000, 0, 0 },
    { 0x054c, 0x09cc, 0, "Sony DualShock 4 (USB)",         CTRL_SONY_DS4,    CONN_USB_WIRED,      0,     0, 0 },
    { 0x054c, 0x0268, 0, "Sony DualShock 3 (USB)",         CTRL_SONY_DS3,    CONN_USB_WIRED,      0,     0, 0 },
    { 0x0f0d, 0x0055, 0, "Horipad 4 FPS (USB)",            CTRL_SONY_DS4,    CONN_USB_WIRED,      0,     0, 0 },
    { 0x0f0d, 0x0066, 0, "Horipad 4 FPS Plus (USB)",       CTRL_SONY_DS4,    CONN_USB_WIRED,      0,     0, 0 },
    { 0x057e, 0x2009, 0, "Nintendo Switch Pro (USB)",      CTRL_NINTENDO_SWITCH_PRO, CONN_USB_WIRED, 0, PADDRV_SLOW_START | PADDRV_STICK_CAL, 0 },
    { 0x0738, 0x8838, 0, "Mad Catz FightStick TE (PS3)",   CTRL_GENERIC_HID, CONN_USB_WIRED,      0,     0, 0 },
    { 0x0738, 0x1234, 0, "Generic USB HID Gamepad",        CTRL_GENERIC_HID, CONN_USB_WIRED,      0,     0, 0 },
    { 0x2dc8, 0x3012, 0, "8BitDo Adapter/Pad (USB)",       CTRL_8BITDO_ADAPTER, CONN_USB_DONGLE_24G, 60000, 0, 0 },
    { 0x2dc8, 0x2002, 0, "8BitDo Ultimate Wired for Xbox", CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_GIP, 0 },
    { 0x2dc8, 0x2003, 0, "8BitDo Ultimate Wired for Xbox", CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_GIP, 0 },
    { 0x2dc8, 0x2015, 0, "8BitDo Ultimate Wired for Xbox", CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_GIP, 0 },
    { 0x2dc8, 0x310a, 0, "8BitDo Ultimate 2C",             CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 0,     PADDRV_XINPUT_LED_OUT, 0 },
    { 0x2dc8, 0x310b, 0, "8BitDo Ultimate 2",              CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 0,     PADDRV_XINPUT_LED_OUT, 0 },
    { 0x2dc8, 0x3109, 1, "XInput Compatible Controller",   CTRL_XBOX_XINPUT, CONN_USB_DONGLE_24G, 60000, PADDRV_XINPUT_LED_OUT, 0 },
    { 0x0079, 0x0006, 0, "DragonRise Gamepad / Arcade",    CTRL_GENERIC_HID, CONN_USB_WIRED,      0,     0, 0 },
    { 0x0079, 0x0011, 0, "Generic USB HID Gamepad",        CTRL_GENERIC_HID, CONN_USB_WIRED,      0,     0, 0 },
    { 0x044f, 0xb696, 0, "Thrustmaster T248X (PC mode)",   CTRL_GENERIC_HID, CONN_USB_WIRED,      0,     0, 0 },
    { 0xbeef, 0x0001, 1, "XInput Compatible Controller",   CTRL_XBOX_XINPUT, CONN_USB_WIRED,      0,     PADDRV_XINPUT_LED_OUT, 0 },
};

static void test_driver_table(void)
{
    printf("Driver table...\n");
    for (size_t i = 0; i < sizeof(k_expect) / sizeof(k_expect[0]); i++) {
        const expect_t *e = &k_expect[i];
        const pad_driver_t *d = pad_driver_lookup(e->vid, e->pid);
        if (e->via_xinput_class) {
            CHECK(d == NULL, "%04x:%04x should only be recognised by its XInput descriptor", e->vid, e->pid);
            d = pad_driver_for_xinput_class(e->vid, e->pid);
        }
        CHECK(d != NULL, "%04x:%04x has no driver", e->vid, e->pid);
        if (!d) continue;
        CHECK(strcmp(d->name, e->name) == 0, "%04x:%04x name '%s'", e->vid, e->pid, d->name);
        CHECK(d->type == e->type, "%04x:%04x type %d", e->vid, e->pid, d->type);
        CHECK(d->conn == e->conn, "%04x:%04x conn %d", e->vid, e->pid, d->conn);
        CHECK(d->idle_release_ms == e->idle_release_ms, "%04x:%04x idle %ld", e->vid, e->pid, d->idle_release_ms);
        CHECK(d->flags == e->flags, "%04x:%04x flags 0x%x", e->vid, e->pid, d->flags);
        CHECK((d->verified != NULL) == e->verified, "%04x:%04x verified mark", e->vid, e->pid);
    }

    /* Devices that must never be claimed as controllers */
    static const uint16_t k_not_pads[][2] = {
        { 0x2dc8, 0x3016 },  /* 8BitDo receiver HID mode while no pad is connected */
        { 0x2dc8, 0x301c },  /* the same, on the 2dc8:310a (issue 3) */
        { 0x0e8d, 0x3603 },  /* PS5 internal Bluetooth radio */
        { 0x0781, 0x5583 },  /* SanDisk flash drive */
        { 0x054c, 0x0b8f },  /* Sony device that is not a pad */
        { 0x1038, 0x12cd },  /* SteelSeries Arctis Nova Pro headset (issue 7) */
        { 0x1532, 0x0527 },  /* Razer headset: same risk, same vendor rule removed */
    };
    for (size_t i = 0; i < sizeof(k_not_pads) / sizeof(k_not_pads[0]); i++) {
        CHECK(pad_driver_lookup(k_not_pads[i][0], k_not_pads[i][1]) == NULL,
              "%04x:%04x must not get a driver", k_not_pads[i][0], k_not_pads[i][1]);
    }

    /* The old entry point must agree with the table */
    const char *name = NULL;
    CHECK(usb_identify_controller(0x054c, 0x05c4, &name) == CTRL_SONY_DS4 && strcmp(name, "Sony DualShock 4 (USB)") == 0,
          "usb_identify_controller disagrees with the table");
    CHECK(usb_identify_controller(0x2dc8, 0x3016, &name) == CTRL_UNKNOWN, "2dc8:3016 identified");
}

/* ---- 2. real reports ---- */

typedef struct {
    const char *what;
    const char *hex;       /* report bytes as captured */
    uint32_t buttons;
    int lx, ly, rx, ry, l2, r2;
} capture_t;

static size_t parse_hex(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = 0;
    unsigned v;
    int used;
    while (n < cap && sscanf(hex, " %2x%n", &v, &used) == 1) {
        out[n++] = (uint8_t)v;
        hex += used;
    }
    return n;
}

static void replay(const char *model, const pad_driver_t *drv, const capture_t *caps, size_t count)
{
    printf("Real reports: %s...\n", model);
    for (size_t i = 0; i < count; i++) {
        const capture_t *c = &caps[i];
        uint8_t buf[64];
        size_t len = parse_hex(c->hex, buf, sizeof(buf));
        pad_state_t st;
        pad_state_neutral(&st);
        int ok = pad_driver_parse(drv, buf, len, &st);
        CHECK(ok, "%s: %s not parsed", model, c->what);
        CHECK(st.buttons == c->buttons, "%s: %s buttons 0x%08x, expected 0x%08x", model, c->what, st.buttons, c->buttons);
        CHECK(st.lx == c->lx && st.ly == c->ly && st.rx == c->rx && st.ry == c->ry,
              "%s: %s sticks %d,%d %d,%d", model, c->what, st.lx, st.ly, st.rx, st.ry);
        CHECK(st.l2 == c->l2 && st.r2 == c->r2, "%s: %s triggers %d,%d", model, c->what, st.l2, st.r2);
    }
}

/* DualShock 4 CUH-ZCT1 (054c:05c4) on a USB cable, PS5 FW 13.60.
 * First bytes of the 64-byte reports logged by the diag4 build, controller at rest. */
static const capture_t k_ds4[] = {
    { "at rest #1", "01 7e 80 82 82 08 00 54 00 00 97 c6 16 f5 ff 0a 00 fe ff 49 ff 9b 1f 94", 0, 126, 128, 130, 130, 0, 0 },
    { "at rest #2", "01 7d 80 83 82 08 00 74 00 00 ee dd 16 f5 ff 08 00 fd ff 4e ff 95 1f a5", 0, 125, 128, 131, 130, 0, 0 },
};

/* 8BitDo Ultimate 2C (2dc8:3106) through its 2.4G dongle, read with tools/probe_xinput.py.
 * 20-byte XInput reports; the trailing 11 16 30 68 00 10 is 8BitDo-specific and ignored. */
static const capture_t k_8bitdo[] = {
    { "left stick off-centre", "00 14 00 00 00 00 7e fd 3e fd 00 00 00 00 11 16 30 68 00 10", 0, 125, 130, 128, 128, 0, 0 },
    { "d-pad up",              "00 14 01 00 00 00 00 00 00 00 00 00 00 00 11 16 30 68 00 10", PAD_DPAD_UP, 128, 128, 128, 128, 0, 0 },
    { "d-pad up + R3",         "00 14 81 00 00 00 00 00 00 00 00 00 00 00 11 16 30 68 00 10", PAD_DPAD_UP | PAD_BTN_R3, 128, 128, 128, 128, 0, 0 },
    { "R3",                    "00 14 80 00 00 00 00 00 00 00 00 00 00 00 11 16 30 68 00 10", PAD_BTN_R3, 128, 128, 128, 128, 0, 0 },
    { "d-pad down + right",    "00 14 0a 00 00 00 00 00 00 00 00 00 00 00 11 16 30 68 00 10", PAD_DPAD_DOWN | PAD_DPAD_RIGHT, 128, 128, 128, 128, 0, 0 },
    { "d-pad right, L2 light", "00 14 08 00 14 00 00 00 00 00 00 00 00 00 11 16 30 68 00 10", PAD_DPAD_RIGHT, 128, 128, 128, 128, 20, 0 },
    { "L2 pressed",            "00 14 00 00 c9 00 00 00 00 00 00 00 00 00 11 16 30 68 00 10", PAD_BTN_L2, 128, 128, 128, 128, 201, 0 },
};

/* ---- 3. GIP packets ---- */

static int parse_on(uint16_t pid, const char *hex, pad_state_t *st)
{
    uint8_t buf[64];
    size_t len = parse_hex(hex, buf, sizeof(buf));
    pad_state_neutral(st);
    return pad_driver_parse(pad_driver_lookup(0x045e, pid), buf, len, st);
}

#define GIP_PRESS_A   "20 00 05 0e 10 00 00 00 00 00 00 00 00 00 00 00 00 00"
#define GIP_TAIL_0    "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"
#define GIP_TAIL_SHARE "01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"

static void test_gip_statusPacket_isNotInput(void)
{
    /* arrange: bytes rebuilt from the log of issue 4, where it read as 0x30 with LX=32 LY=79 */
    pad_state_t st;

    /* act */
    int parsed = parse_on(0x0b12, "03 20 4f 04 00 01 00 00", &st);

    /* assert */
    CHECK(!parsed, "a status packet must not reach the virtual pad");
}

static void test_gip_gamesirG7se_isReadAsGip(void)
{
    /* arrange: read as XInput, its keep-alive held seven buttons and its counter climbed on LY (89RJ) */
    pad_state_t st;
    uint8_t buf[64];
    const pad_driver_t *drv = pad_driver_lookup(0x3537, 0x1075);

    /* act */
    size_t len = parse_hex("03 20 0b 04 83 01 00 00", buf, sizeof(buf));
    pad_state_neutral(&st);
    int keepalive = pad_driver_parse(drv, buf, len, &st);
    len = parse_hex(GIP_PRESS_A, buf, sizeof(buf));
    pad_state_neutral(&st);
    int parsed = pad_driver_parse(drv, buf, len, &st);

    /* assert */
    CHECK(!keepalive, "its keep-alive is not input, got %d", keepalive);
    CHECK(parsed && st.buttons == PAD_BTN_CROSS, "A on its GIP report, got 0x%08x", st.buttons);
}

static void test_gip_input_stillDecoded(void)
{
    /* arrange */
    pad_state_t st;

    /* act */
    int parsed = parse_on(0x02ea, GIP_PRESS_A, &st);

    /* assert */
    CHECK(parsed && st.buttons == PAD_BTN_CROSS, "A on a GIP report, got 0x%08x", st.buttons);
}

static void test_gip_guide_pressAndRelease(void)
{
    /* arrange */
    pad_state_t st;

    /* act */
    int pressed = parse_on(0x0b12, "07 20 02 02 01 5b", &st);
    uint32_t held = st.buttons;
    int released = parse_on(0x0b12, "07 20 03 02 00 5b", &st);

    /* assert */
    CHECK(pressed && held == PAD_BTN_PS, "Guide pressed, got 0x%08x", held);
    CHECK(released && st.buttons == 0, "Guide released with no ghost press, got 0x%08x", st.buttons);
}

static void test_gip_xinputReport_stillDecoded(void)
{
    /* arrange: a clone that uses a GIP ID and speaks XInput */
    pad_state_t st;

    /* act */
    int parsed = parse_on(0x02ea, "00 14 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00", &st);

    /* assert */
    CHECK(parsed && st.buttons == PAD_DPAD_UP, "XInput report, got 0x%08x", st.buttons);
}

static void test_gip_shareOnSeries_actsAsTouchpad(void)
{
    /* arrange */
    pad_state_t st;

    /* act */
    int pressed = parse_on(0x0b12, GIP_PRESS_A " " GIP_TAIL_SHARE, &st);
    uint32_t with_share = st.buttons;
    parse_on(0x0b12, GIP_PRESS_A " " GIP_TAIL_0, &st);
    uint32_t without_share = st.buttons;

    /* assert */
    CHECK(pressed && with_share == (PAD_BTN_CROSS | PAD_BTN_TOUCHPAD), "Share pressed, got 0x%08x", with_share);
    CHECK(without_share == PAD_BTN_CROSS, "Share released, got 0x%08x", without_share);
}

static void test_gip_shareByte_onlyOnTheSeriesCable(void)
{
    /* arrange */
    pad_state_t st;

    /* act */
    parse_on(0x02ea, GIP_PRESS_A " " GIP_TAIL_SHARE, &st);
    uint32_t xbox_one = st.buttons;
    parse_on(0x0b12, "20 00 05 0e 10 00 00 00 00 00 00 00 00 00 00 00 00 00 01", &st);
    uint32_t short_report = st.buttons;
    /* 30 bytes: 26 from the end is the buttons byte, not a Share byte */
    parse_on(0x0b12, "20 00 05 0e 11 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00", &st);
    uint32_t mid_report = st.buttons;

    /* assert */
    CHECK(mid_report == PAD_BTN_CROSS, "the Share byte must not land on the buttons, got 0x%08x", mid_report);
    CHECK(xbox_one == PAD_BTN_CROSS, "other GIP models keep that byte unread, got 0x%08x", xbox_one);
    CHECK(short_report == PAD_BTN_CROSS, "a short report has no Share byte, got 0x%08x", short_report);
}

/* ---- 4. Mad Catz FightStick TE (PS3) ---- */

static int parse_stick(const char *hex, pad_state_t *st)
{
    uint8_t buf[32];
    size_t len = parse_hex(hex, buf, sizeof(buf));
    pad_state_neutral(st);
    return pad_driver_parse(pad_driver_lookup(0x0738, 0x8838), buf, len, st);
}

static void test_ps3_stick_atRest_pressesNothing(void)
{
    /* arrange: bytes 1 and 2 are the ones report BVUV showed; the generic layout read them as a stick */
    pad_state_t st;

    /* act */
    int parsed = parse_stick("00 00 08 80 80 80 80 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00", &st);

    /* assert */
    CHECK(parsed && st.buttons == 0, "nothing is held at rest, got 0x%08x", st.buttons);
    CHECK(st.lx == 128 && st.ly == 128 && st.rx == 128 && st.ry == 128, "sticks centred, got %d,%d %d,%d", st.lx, st.ly, st.rx, st.ry);
    CHECK(st.l2 == 0 && st.r2 == 0, "triggers released");
}

static void test_ps3_stick_buttonsAndHat_areRead(void)
{
    /* arrange */
    pad_state_t st;

    /* act: cross, then R2 + PS, then the hat down-left */
    parse_stick("02 00 08 80 80 80 80", &st);
    uint32_t cross = st.buttons;
    parse_stick("80 10 08 80 80 80 80", &st);
    uint32_t r2_ps = st.buttons;
    int r2 = st.r2;
    parse_stick("00 00 05 80 80 80 80", &st);
    uint32_t hat = st.buttons;

    /* assert */
    CHECK(cross == PAD_BTN_CROSS, "cross, got 0x%08x", cross);
    CHECK(r2_ps == (PAD_BTN_R2 | PAD_BTN_PS) && r2 == 255, "R2 and PS, got 0x%08x", r2_ps);
    CHECK(hat == (PAD_DPAD_DOWN | PAD_DPAD_LEFT), "hat down-left, got 0x%08x", hat);
}

static void test_ps3_stick_shortReport_isNotInput(void)
{
    /* arrange */
    pad_state_t st;

    /* act */
    int parsed = parse_stick("00 00 08", &st);

    /* assert */
    CHECK(!parsed, "a short report must not fall through to the generic layout");
}

/* A wireless receiver packet: header, then the wired report (00 13, buttons, triggers, sticks).
 * The header is the one issue 15 logged as held A, B, X and Y. */
#define X360W_HEADER "00 01 00 f0 "
#define X360W_REST   "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"

static int parse_x360w(const char *hex, pad_state_t *st)
{
    uint8_t buf[64];
    size_t len = parse_hex(hex, buf, sizeof(buf));
    pad_state_neutral(st);
    return pad_driver_parse(pad_driver_for_xinput_class(0x045e, 0x0719), buf, len, st);
}

static void test_x360_wireless_atRest_pressesNothing(void)
{
    /* arrange */
    pad_state_t st;

    /* act */
    int parsed = parse_x360w(X360W_HEADER "00 13 00 00 00 00 00 00 00 00 00 00 00 00" X360W_REST, &st);

    /* assert */
    CHECK(parsed && st.buttons == 0, "nothing is held at rest, got 0x%08x", st.buttons);
}

static void test_x360_wireless_buttonsAndStick_areRead(void)
{
    /* arrange: A and Start, left stick fully right */
    pad_state_t st;

    /* act */
    int parsed = parse_x360w(X360W_HEADER "00 13 10 10 00 00 ff 7f 00 00 00 00 00 00" X360W_REST, &st);

    /* assert */
    CHECK(parsed && st.buttons == (PAD_BTN_CROSS | PAD_BTN_OPTIONS), "A and Start, got 0x%08x", st.buttons);
    CHECK(st.lx > 250, "left stick right, got %d", st.lx);
}

static void test_x360_wireless_linkStatus_isNotInput(void)
{
    /* arrange: the packet issue 15 logged as unparsed */
    pad_state_t st;

    /* act */
    int parsed = parse_x360w("08 80 00 00 00 00", &st);
    int status = parse_x360w("00 f8 02 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00", &st);

    /* assert */
    CHECK(parsed == PAD_PARSE_STATUS, "a link status packet must not reach the virtual pad, got %d", parsed);
    CHECK(status == PAD_PARSE_STATUS, "nor the status packet logged every 2 s, got %d", status);
}

/* ---- DragonRise 0079:0006 (issue 13): reports from C9YM, an arcade stick with a 10-button panel ---- */

#define DR_REST "7f 7f 84 7f 7f 0f 00 c0"

static int parse_dr(const char *hex, pad_state_t *st)
{
    uint8_t buf[64];
    size_t len = parse_hex(hex, buf, sizeof(buf));
    pad_state_neutral(st);
    return pad_driver_parse(pad_driver_lookup(0x0079, 0x0006), buf, len, st);
}

static void test_dragonrise_atRest_pressesNothing(void)
{
    /* arrange: the generic layout held L1, L2, R1, R2, square, circle and cross here */
    pad_state_t st;

    /* act */
    int parsed = parse_dr(DR_REST, &st);

    /* assert */
    CHECK(parsed && st.buttons == 0, "nothing is held at rest, got 0x%08x", st.buttons);
    CHECK(st.lx == 127 && st.ly == 127 && st.rx == 127 && st.ry == 127, "sticks centred, got %d,%d %d,%d", st.lx, st.ly, st.rx, st.ry);
    CHECK(st.l2 == 0 && st.r2 == 0, "triggers released");
}

static void test_dragonrise_stickLeft_isRead(void)
{
    /* arrange: byte 0 is zero, which the generic layout took for a report id */
    pad_state_t st;

    /* act */
    int parsed = parse_dr("00 7f 84 7f 7f 0f 00 c0", &st);

    /* assert */
    CHECK(parsed && st.buttons == 0, "pushing left holds no button, got 0x%08x", st.buttons);
    CHECK(st.lx == 0 && st.ly == 127, "stick left, got %d,%d", st.lx, st.ly);
}

static void test_dragonrise_buttonsAndHat_areRead(void)
{
    /* arrange */
    pad_state_t st;

    /* act: button 1, button 5, button 10, then the hat right */
    parse_dr("7f 7f 84 7f 7f 1f 00 c0", &st);
    uint32_t b1 = st.buttons;
    parse_dr("7f 7f 84 7f 7f 0f 01 c0", &st);
    uint32_t b5 = st.buttons;
    parse_dr("7f 7f 84 7f 7f 0f 20 c0", &st);
    uint32_t b10 = st.buttons;
    parse_dr("7f 7f 84 7f 7f 02 00 c0", &st);
    uint32_t hat = st.buttons;

    /* assert */
    CHECK(b1 == PAD_BTN_TRIANGLE, "button 1 is triangle, got 0x%08x", b1);
    CHECK(b5 == PAD_BTN_L1, "button 5 is L1, got 0x%08x", b5);
    CHECK(b10 == PAD_BTN_OPTIONS, "button 10 is Options, got 0x%08x", b10);
    CHECK(hat == PAD_DPAD_RIGHT, "hat right, got 0x%08x", hat);
}

/* ---- Thrustmaster T248X in PC mode (issue 17): report 0x07 laid out from its descriptor (KUTN) ---- */

/* id, wheel, brake, throttle, clutch, six 8-bit axes, four button bytes, hat (0x0f: centred) */
#define T248_REPORT(wheel, brake, gas, btn, hat) "07 " wheel " " brake " " gas " ff 03  00 00 00 00 00 00  " btn " " hat
#define T248_NONE "00 00 00 00"

static int parse_t248(const char *hex, pad_state_t *st)
{
    uint8_t buf[64];
    size_t len = parse_hex(hex, buf, sizeof(buf));
    pad_state_neutral(st);
    return pad_driver_parse(pad_driver_lookup(0x044f, 0xb696), buf, len, st);
}

static void test_t248x_atRest_isCentredAndReleased(void)
{
    /* arrange: released pedals read 1023 */
    pad_state_t st;

    /* act */
    int parsed = parse_t248(T248_REPORT("00 80", "ff 03", "ff 03", T248_NONE, "0f"), &st);

    /* assert */
    CHECK(parsed == 1, "a report 0x07 is input");
    CHECK(st.lx == 128 && st.buttons == 0, "wheel centred and nothing held, got lx %d, 0x%08x", st.lx, st.buttons);
    CHECK(st.l2 == 0 && st.r2 == 0, "pedals released, got %d %d", st.l2, st.r2);
}

static void test_t248x_wheelAndPedals_areRead(void)
{
    /* arrange */
    pad_state_t st;

    /* act: full left with the throttle down, then full right with the brake half down */
    parse_t248(T248_REPORT("00 00", "ff 03", "00 00", T248_NONE, "0f"), &st);
    pad_state_t left = st;
    parse_t248(T248_REPORT("ff ff", "00 02", "ff 03", T248_NONE, "0f"), &st);

    /* assert */
    CHECK(left.lx == 0 && left.r2 == 255 && left.l2 == 0, "left and throttle, got lx %d r2 %d l2 %d", left.lx, left.r2, left.l2);
    CHECK(left.buttons == PAD_BTN_R2, "a pressed throttle is also the R2 button, got 0x%08x", left.buttons);
    CHECK(st.lx == 255 && st.l2 == 127 && st.r2 == 0, "right and half brake, got lx %d l2 %d r2 %d", st.lx, st.l2, st.r2);
}

static void test_t248x_smallTurn_clearsTheGameDeadZone(void)
{
    /* arrange */
    pad_state_t st;

    /* act: inside the centre zone, then about 2% to each side */
    parse_t248(T248_REPORT("ff 80", "ff 03", "ff 03", T248_NONE, "0f"), &st);
    int centre = st.lx;
    parse_t248(T248_REPORT("00 83", "ff 03", "ff 03", T248_NONE, "0f"), &st);
    int right = st.lx;
    parse_t248(T248_REPORT("00 7d", "ff 03", "ff 03", T248_NONE, "0f"), &st);

    /* assert */
    CHECK(centre == 128, "tiny moves stay centred, got %d", centre);
    CHECK(right >= 179 && right <= 182, "a small right turn starts near 40%%, got %d", right);
    CHECK(st.lx >= 74 && st.lx <= 77, "a small left turn starts near 40%%, got %d", st.lx);
}

static void test_t248x_buttonsAndHat_areRead(void)
{
    /* arrange */
    pad_state_t st;

    /* act: cross, then PS with R3, then the L2 button, then the hat right */
    parse_t248(T248_REPORT("00 80", "ff 03", "ff 03", "20 00 00 00", "0f"), &st);
    uint32_t cross = st.buttons;
    parse_t248(T248_REPORT("00 80", "ff 03", "ff 03", "00 10 40 00", "0f"), &st);
    uint32_t ps = st.buttons;
    parse_t248(T248_REPORT("00 80", "ff 03", "ff 03", "00 02 00 00", "0f"), &st);
    pad_state_t l2 = st;
    parse_t248(T248_REPORT("00 80", "ff 03", "ff 03", T248_NONE, "02"), &st);

    /* assert */
    CHECK(cross == PAD_BTN_CROSS, "bit 5 is cross, got 0x%08x", cross);
    CHECK(ps == (PAD_BTN_PS | PAD_BTN_R3), "bits 12 and 22 are PS and R3, got 0x%08x", ps);
    CHECK(l2.buttons == PAD_BTN_L2 && l2.l2 == 255, "the L2 button is a full trigger, got 0x%08x %d", l2.buttons, l2.l2);
    CHECK(st.buttons == PAD_DPAD_RIGHT, "hat right, got 0x%08x", st.buttons);
}

static void test_t248x_otherReport_isStatus(void)
{
    /* arrange: its vendor report 0x02 carries no input */
    pad_state_t st;

    /* act */
    int parsed = parse_t248("02 00 00 00 00 00 00 00", &st);

    /* assert */
    CHECK(parsed == PAD_PARSE_STATUS, "not input and not unknown, got %d", parsed);
}

/* ---- GameSir G7 SE in HID mode (3537:1082): reports from 97TR, laid out from its descriptor ---- */

static int parse_gs(const char *hex, pad_state_t *st)
{
    uint8_t buf[64];
    size_t len = parse_hex(hex, buf, sizeof(buf));
    pad_state_neutral(st);
    return pad_driver_parse(pad_driver_lookup(0x3537, 0x1082), buf, len, st);
}

static void test_gamesirHid_atRest_pressesNothing(void)
{
    /* arrange: read as XInput, this held four buttons and pushed the left stick */
    pad_state_t st;

    /* act */
    int parsed = parse_gs("05 00 00 0f 80 80 80 80 00 00", &st);

    /* assert */
    CHECK(parsed == 1 && st.buttons == 0, "nothing is held at rest, got 0x%08x", st.buttons);
    CHECK(st.lx == 128 && st.ly == 128 && st.rx == 128 && st.ry == 128, "sticks centred, got %d,%d %d,%d", st.lx, st.ly, st.rx, st.ry);
    CHECK(st.l2 == 0 && st.r2 == 0, "triggers released");
}

static void test_gamesirHid_buttonsAndHat_areRead(void)
{
    /* arrange */
    pad_state_t st;

    /* act: A, Y, L1, R1, Select, Home, L3, R3, then the hat down */
    parse_gs("05 01 00 0f 80 80 80 80 00 00", &st); uint32_t a = st.buttons;
    parse_gs("05 10 00 0f 80 80 80 80 00 00", &st); uint32_t y = st.buttons;
    parse_gs("05 40 00 0f 80 80 80 80 00 00", &st); uint32_t l1 = st.buttons;
    parse_gs("05 80 00 0f 80 80 80 80 00 00", &st); uint32_t r1 = st.buttons;
    parse_gs("05 00 04 0f 80 80 80 80 00 00", &st); uint32_t sel = st.buttons;
    parse_gs("05 00 10 0f 80 80 80 80 00 00", &st); uint32_t home = st.buttons;
    parse_gs("05 00 20 0f 80 80 80 80 00 00", &st); uint32_t l3 = st.buttons;
    parse_gs("05 00 40 0f 80 80 80 80 00 00", &st); uint32_t r3 = st.buttons;
    parse_gs("05 00 00 04 80 80 80 80 00 00", &st); uint32_t down = st.buttons;

    /* assert */
    CHECK(a == PAD_BTN_CROSS, "A is cross, got 0x%08x", a);
    CHECK(y == PAD_BTN_TRIANGLE, "Y is triangle, got 0x%08x", y);
    CHECK(l1 == PAD_BTN_L1 && r1 == PAD_BTN_R1, "bumpers, got 0x%08x 0x%08x", l1, r1);
    CHECK(sel == PAD_BTN_SHARE, "Select is Create, got 0x%08x", sel);
    CHECK(home == PAD_BTN_PS, "Home is PS, got 0x%08x", home);
    CHECK(l3 == PAD_BTN_L3 && r3 == PAD_BTN_R3, "stick clicks, got 0x%08x 0x%08x", l3, r3);
    CHECK(down == PAD_DPAD_DOWN, "hat down, got 0x%08x", down);
}

static void test_gamesirHid_sticksAndTriggers_areRead(void)
{
    /* arrange: both sticks moved, both triggers pulled; XInput read this as PS held */
    pad_state_t st;

    /* act */
    int parsed = parse_gs("05 00 03 0f ff 86 47 0d d9 ff", &st);

    /* assert */
    CHECK(parsed == 1, "parsed");
    CHECK(st.lx == 0xff && st.ly == 0x86 && st.rx == 0x47 && st.ry == 0x0d, "sticks, got %d,%d %d,%d", st.lx, st.ly, st.rx, st.ry);
    CHECK(st.l2 == 0xd9 && st.r2 == 0xff, "triggers analog, got %d %d", st.l2, st.r2);
    CHECK(st.buttons == (PAD_BTN_L2 | PAD_BTN_R2), "only L2 and R2, got 0x%08x", st.buttons);
}

static void test_gamesirHid_volumeReport_isStatus(void)
{
    /* arrange: report 0x02 carries the volume keys */
    pad_state_t st;

    /* act */
    int parsed = parse_gs("02 00", &st);

    /* assert */
    CHECK(parsed == PAD_PARSE_STATUS, "not input and not unknown, got %d", parsed);
}

/* ---- GameSir G7 Pro in HID mode (3537:1022): reports from 44NU, the same layout with no report id ---- */

static int parse_g7pro(const char *hex, pad_state_t *st)
{
    uint8_t buf[64];
    size_t len = parse_hex(hex, buf, sizeof(buf));
    pad_state_neutral(st);
    return pad_driver_parse(pad_driver_lookup(0x3537, 0x1022), buf, len, st);
}

static void test_g7pro_atRest_pressesNothing(void)
{
    /* arrange: read as XInput, this held Triangle, the D-pad and pushed the left stick */
    pad_state_t st;

    /* act */
    int parsed = parse_g7pro("00 00 0f 80 80 80 80 00 00", &st);

    /* assert */
    CHECK(parsed == 1 && st.buttons == 0, "nothing is held at rest, got 0x%08x", st.buttons);
    CHECK(st.lx == 128 && st.ly == 128 && st.rx == 128 && st.ry == 128, "sticks centred, got %d,%d %d,%d", st.lx, st.ly, st.rx, st.ry);
}

static void test_g7pro_buttonsSticksAndTriggers_areRead(void)
{
    /* arrange */
    pad_state_t st;

    /* act: A, B, Home, the hat to the left, then both sticks (recorded), then both triggers */
    parse_g7pro("01 00 0f 80 80 80 80 00 00", &st); uint32_t a = st.buttons;
    parse_g7pro("02 00 0f 80 80 80 80 00 00", &st); uint32_t b = st.buttons;
    parse_g7pro("00 10 0f 80 80 80 80 00 00", &st); uint32_t home = st.buttons;
    parse_g7pro("00 00 06 80 80 80 80 00 00", &st); uint32_t left = st.buttons;
    parse_g7pro("00 00 0f ec a3 10 bf 00 00", &st); pad_state_t sticks = st;
    parse_g7pro("00 00 0f 80 80 80 80 d9 ff", &st);

    /* assert */
    CHECK(a == PAD_BTN_CROSS && b == PAD_BTN_CIRCLE, "A and B, got 0x%08x 0x%08x", a, b);
    CHECK(home == PAD_BTN_PS && left == PAD_DPAD_LEFT, "Home and hat, got 0x%08x 0x%08x", home, left);
    CHECK(sticks.buttons == 0 && sticks.lx == 0xec && sticks.ly == 0xa3 && sticks.rx == 0x10 && sticks.ry == 0xbf,
          "the sticks press nothing, got 0x%08x %d,%d %d,%d", sticks.buttons, sticks.lx, sticks.ly, sticks.rx, sticks.ry);
    CHECK(st.l2 == 0xd9 && st.r2 == 0xff && st.buttons == (PAD_BTN_L2 | PAD_BTN_R2), "triggers, got %d %d 0x%08x", st.l2, st.r2, st.buttons);
}

static void test_g7pro_xinputReport_stillDecoded(void)
{
    /* arrange: A pressed, in the 20-byte XInput layout */
    pad_state_t st;

    /* act */
    int parsed = parse_g7pro("00 14 00 10 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00", &st);

    /* assert */
    CHECK(parsed == 1 && st.buttons == PAD_BTN_CROSS && st.lx == 128, "XInput on this ID, got 0x%08x LX=%d", st.buttons, st.lx);
}

static void test_g7pro_reportId01_isSkipped(void)
{
    /* arrange: 10-byte reports with report id 0x01 (reports 3MFP and HHKQ) */
    pad_state_t st;

    /* act */
    int rest = parse_g7pro("01 00 00 0f 80 80 80 80 00 00", &st);
    uint32_t rest_btn = st.buttons;
    pad_state_t rest_st = st;

    int b_ok = parse_g7pro("01 02 00 0f 80 80 80 80 00 00", &st);
    uint32_t b_btn = st.buttons;

    int stick_ok = parse_g7pro("01 00 00 0f e8 c9 80 80 00 00", &st);
    pad_state_t stick_st = st;

    int other = parse_g7pro("02 00 00 0f 80 80 80 80 00 00", &st);

    /* assert */
    CHECK(rest == 1 && rest_btn == 0 && rest_st.lx == 128 && rest_st.ly == 128 && rest_st.rx == 128 && rest_st.ry == 128 &&
          rest_st.l2 == 0 && rest_st.r2 == 0,
          "10-byte rest presses nothing, got p=%d b=0x%08x %d,%d %d,%d %d,%d",
          rest, rest_btn, rest_st.lx, rest_st.ly, rest_st.rx, rest_st.ry, rest_st.l2, rest_st.r2);
    CHECK(b_ok == 1 && b_btn == PAD_BTN_CIRCLE, "10-byte B maps to Circle, got p=%d b=0x%08x", b_ok, b_btn);
    CHECK(stick_ok == 1 && stick_st.buttons == 0 && stick_st.lx == 0xe8 && stick_st.ly == 0xc9 &&
          stick_st.rx == 128 && stick_st.ry == 128 && stick_st.l2 == 0 && stick_st.r2 == 0,
          "10-byte left stick is not shifted, got p=%d b=0x%08x %d,%d %d,%d %d,%d",
          stick_ok, stick_st.buttons, stick_st.lx, stick_st.ly, stick_st.rx, stick_st.ry, stick_st.l2, stick_st.r2);
    CHECK(other == PAD_PARSE_STATUS, "non-0x01 10-byte report is status, got %d", other);
}

static void test_dragonrise_severalReports_readsTheLast(void)
{
    /* arrange: the PS5 handed over 64 bytes, eight reports in a row */
    pad_state_t st;

    /* act */
    int parsed = parse_dr(DR_REST " " DR_REST " " DR_REST " " DR_REST " " DR_REST " " DR_REST " " DR_REST " 7f 00 84 7f 7f 0f 00 c0", &st);

    /* assert */
    CHECK(parsed && st.ly == 0 && st.buttons == 0, "the newest report is read, got LY=%d 0x%08x", st.ly, st.buttons);
}

/* ---- stick calibration (PADDRV_STICK_CAL) ---- */

static pad_state_t sticks(uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry)
{
    pad_state_t st;
    pad_state_neutral(&st);
    st.lx = lx; st.ly = ly; st.rx = rx; st.ry = ry;
    return st;
}

/* The genuine Switch Pro of report NGCX: at rest 117,128 122,142 */
static void connect_ngcx(pad_stick_cal_t *cal)
{
    pad_stick_cal_reset(cal);
    for (int i = 0; i < 16; i++) {
        pad_state_t st = sticks(117, 128, 122, 142);
        pad_stick_cal_apply(cal, &st);
    }
}

static void test_pad_stick_cal_restOffCentre_isCentred(void)
{
    /* arrange */
    pad_stick_cal_t cal;
    connect_ngcx(&cal);
    pad_state_t st = sticks(117, 128, 122, 142);

    /* act */
    pad_stick_cal_apply(&cal, &st);

    /* assert */
    CHECK(st.lx == 128 && st.ly == 128 && st.rx == 128 && st.ry == 128,
          "a pad left alone reads as centred, got %d,%d %d,%d", st.lx, st.ly, st.rx, st.ry);
}

static void test_pad_stick_cal_ngcxEdges_reachFullScale(void)
{
    /* arrange: the farthest values the user got from each direction (issue 29) */
    pad_stick_cal_t cal;
    connect_ngcx(&cal);
    pad_state_t left = sticks(26, 130, 26, 137), up = sticks(127, 34, 130, 36);
    pad_state_t right = sticks(213, 128, 222, 132), down = sticks(127, 241, 131, 234);

    /* act */
    pad_stick_cal_apply(&cal, &left);
    pad_stick_cal_apply(&cal, &up);
    pad_stick_cal_apply(&cal, &right);
    pad_stick_cal_apply(&cal, &down);

    /* assert */
    CHECK(left.lx == 0 && left.rx == 0, "left reaches 0, got %d %d", left.lx, left.rx);
    CHECK(up.ly == 0 && up.ry == 0, "up reaches 0, got %d %d", up.ly, up.ry);
    CHECK(right.lx == 255 && right.rx == 255, "right reaches 255, got %d %d", right.lx, right.rx);
    CHECK(down.ly == 255 && down.ry == 255, "down reaches 255, got %d %d", down.ly, down.ry);
}

static void test_pad_stick_cal_fullRangePad_keepsItsScaleAfterOnePush(void)
{
    /* arrange: a pad that rests at 128 and reaches 255 */
    pad_stick_cal_t cal;
    pad_stick_cal_reset(&cal);
    for (int i = 0; i < 16; i++) {
        pad_state_t st = sticks(128, 128, 128, 128);
        pad_stick_cal_apply(&cal, &st);
    }
    pad_state_t edge = sticks(255, 128, 128, 128), half = sticks(192, 128, 128, 128);

    /* act */
    pad_stick_cal_apply(&cal, &edge);
    pad_stick_cal_apply(&cal, &half);

    /* assert */
    CHECK(edge.lx == 255, "the edge is full scale, got %d", edge.lx);
    CHECK(half.lx == 192, "after one push to the edge a half push is read as it is, got %d", half.lx);
}

static void test_pad_stick_cal_movedWhileConnecting_keepsTheMiddle(void)
{
    /* arrange: the left stick was being pushed while the pad connected */
    pad_stick_cal_t cal;
    pad_stick_cal_reset(&cal);
    for (int i = 0; i < 16; i++) {
        pad_state_t st = sticks((uint8_t)(100 + i * 4), 128, 128, 128);
        pad_stick_cal_apply(&cal, &st);
    }
    pad_state_t st = sticks(128, 128, 128, 128);

    /* act */
    pad_stick_cal_apply(&cal, &st);

    /* assert */
    CHECK(st.lx == 128, "a stick that moved is not taken as its rest, got %d", st.lx);
}

static void test_switchPro_handshakeReply_isStatus(void)
{
    /* arrange: the 0x81 handshake reply from report MF8S fell through to the generic layout
     * and poisoned stick calibration with LY=0 right after connect (issue 29) */
    pad_state_t st;
    uint8_t buf[64];
    const pad_driver_t *drv = pad_driver_lookup(0x057e, 0x2009);
    size_t hs_len = parse_hex("81 01 00 03 b3 9b 4a ca f9 74 00 00 00 00 00 00 00 00 00 00", buf, sizeof(buf));

    /* act */
    pad_state_neutral(&st);
    int hs = pad_driver_parse(drv, buf, hs_len, &st);

    size_t in_len = parse_hex("30 56 91 00 80 00 8e 47 7f df 67 74 07 00", buf, sizeof(buf));
    pad_state_neutral(&st);
    int input = pad_driver_parse(drv, buf, in_len, &st);

    /* assert */
    CHECK(hs == PAD_PARSE_STATUS, "0x81 handshake reply must be ignored as status, got %d", hs);
    CHECK(input == 1 && st.buttons == 0 && st.lx == 120 && st.ly == 128 && st.rx == 125 && st.ry == 139,
          "0x30 input still decoded, got p=%d b=0x%08x %d,%d %d,%d",
          input, st.buttons, st.lx, st.ly, st.rx, st.ry);
}

int main(void)
{
    test_driver_table();
    test_ps3_stick_atRest_pressesNothing();
    test_ps3_stick_buttonsAndHat_areRead();
    test_ps3_stick_shortReport_isNotInput();
    test_x360_wireless_atRest_pressesNothing();
    test_x360_wireless_buttonsAndStick_areRead();
    test_x360_wireless_linkStatus_isNotInput();
    test_dragonrise_atRest_pressesNothing();
    test_dragonrise_stickLeft_isRead();
    test_dragonrise_buttonsAndHat_areRead();
    test_dragonrise_severalReports_readsTheLast();
    test_t248x_atRest_isCentredAndReleased();
    test_t248x_wheelAndPedals_areRead();
    test_t248x_smallTurn_clearsTheGameDeadZone();
    test_t248x_buttonsAndHat_areRead();
    test_t248x_otherReport_isStatus();
    test_gip_statusPacket_isNotInput();
    test_gip_input_stillDecoded();
    test_gip_guide_pressAndRelease();
    test_gip_xinputReport_stillDecoded();
    test_gip_shareOnSeries_actsAsTouchpad();
    test_gip_shareByte_onlyOnTheSeriesCable();
    test_gip_gamesirG7se_isReadAsGip();
    test_gamesirHid_atRest_pressesNothing();
    test_gamesirHid_buttonsAndHat_areRead();
    test_gamesirHid_sticksAndTriggers_areRead();
    test_gamesirHid_volumeReport_isStatus();
    test_g7pro_atRest_pressesNothing();
    test_g7pro_buttonsSticksAndTriggers_areRead();
    test_g7pro_xinputReport_stillDecoded();
    test_g7pro_reportId01_isSkipped();
    test_pad_stick_cal_restOffCentre_isCentred();
    test_pad_stick_cal_ngcxEdges_reachFullScale();
    test_pad_stick_cal_fullRangePad_keepsItsScaleAfterOnePush();
    test_pad_stick_cal_movedWhileConnecting_keepsTheMiddle();
    test_switchPro_handshakeReply_isStatus();
    replay("DualShock 4", pad_driver_lookup(0x054c, 0x05c4), k_ds4, sizeof(k_ds4) / sizeof(k_ds4[0]));
    replay("8BitDo Ultimate 2C", pad_driver_for_xinput_class(0x2dc8, 0x3106), k_8bitdo, sizeof(k_8bitdo) / sizeof(k_8bitdo[0]));

    if (g_failures) {
        printf("\n%d of %d checks FAILED\n", g_failures, g_checks);
        return 1;
    }
    printf("\nAll %d driver checks passed\n", g_checks);
    return 0;
}
