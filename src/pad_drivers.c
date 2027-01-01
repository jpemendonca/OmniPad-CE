#include "pad_drivers.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

#define WIRED   CONN_USB_WIRED
#define DONGLE  CONN_USB_DONGLE_24G
#define IDLE_DONGLE_MS 60000L  /* a dongle stays on USB when its pad switches off; silence is the only hint */
#define GIP_INPUT_MIN 18       /* bytes usb_parse_input_report reads from a GIP 0x20 report */
#define GIP_GUIDE_MIN 5        /* and from a GIP 0x07 packet */

/* The Xbox 360 wireless receiver wraps the wired pad's report: byte 0 bit 3 marks a link status
 * packet, byte 1 bit 0 marks input, and the wired report starts at byte 4 (Linux xpad). Read with the
 * wired layout from byte 0, its header `00 01 00 f0` held A, B, X and Y (issue 15). Its other packets
 * (`00 f8 ..`, `00 00 00 f0 ..`) are status, and were logged as unparsed every 2 s. */
static int parse_x360_wireless(const uint8_t *data, size_t len, pad_state_t *st)
{
    if (len < 4 + 14 || (data[0] & 0x08) || !(data[1] & 0x01)) return len > 0 ? PAD_PARSE_STATUS : 0;
    return usb_parse_input_report(CTRL_XBOX_XINPUT, data + 4, len - 4, st);
}

/* DragonRise 0079:0006, in generic gamepads and zero-delay arcade encoders: 8-byte reports with no
 * report id. X, Y, an unused axis that drifts, the right stick, then the hat in the low nibble of
 * byte 5 (15 = centred), buttons 1-4 in its high nibble and 5-12 in byte 6. Buttons follow the SDL
 * mapping for this ID. The generic layout read the hat byte as buttons, so seven were held at rest,
 * and a stick pushed left made byte 0 zero, read as a report id (issue 13, report C9YM). A read can
 * hold several reports in a row: the last one is the newest. */
#define DRAGONRISE_REPORT 8

static int parse_dragonrise(const uint8_t *data, size_t len, pad_state_t *st)
{
    static const uint32_t k_buttons[12] = { PAD_BTN_TRIANGLE, PAD_BTN_CIRCLE, PAD_BTN_CROSS, PAD_BTN_SQUARE,
                                            PAD_BTN_L1, PAD_BTN_R1, PAD_BTN_L2, PAD_BTN_R2,
                                            PAD_BTN_SHARE, PAD_BTN_OPTIONS, PAD_BTN_L3, PAD_BTN_R3 };
    static const uint32_t k_hat[8] = { PAD_DPAD_UP, PAD_DPAD_UP | PAD_DPAD_RIGHT, PAD_DPAD_RIGHT,
                                       PAD_DPAD_DOWN | PAD_DPAD_RIGHT, PAD_DPAD_DOWN,
                                       PAD_DPAD_DOWN | PAD_DPAD_LEFT, PAD_DPAD_LEFT, PAD_DPAD_UP | PAD_DPAD_LEFT };
    if (len < 7) return 0;
    if (len >= 2 * DRAGONRISE_REPORT && len % DRAGONRISE_REPORT == 0) data += len - DRAGONRISE_REPORT;
    pad_state_neutral(st);
    st->lx = data[0];
    st->ly = data[1];
    st->rx = data[3];
    st->ry = data[4];
    if ((data[5] & 0x0f) < 8) st->buttons |= k_hat[data[5] & 0x0f];
    uint32_t b = (uint32_t)(data[5] >> 4) | ((uint32_t)data[6] << 4);
    for (int i = 0; i < 12; i++) if (b & (1u << i)) st->buttons |= k_buttons[i];
    if (st->buttons & PAD_BTN_L2) st->l2 = 255;
    if (st->buttons & PAD_BTN_R2) st->r2 = 255;
    return 1;
}

/* Thrustmaster T248X in PC mode (044f:b696), from its HID report descriptor (issue 17, report KUTN):
 * report 0x07, then the wheel X in 16 bits, three 10-bit pedal axes (16 bits apiece), six 8-bit axes
 * it declares, 26 buttons in 4 bytes, and the hat in the low nibble of the last byte. The descriptor
 * names neither the pedals nor the buttons. Both follow a capture of the T598, which has the same ID
 * and layout (issue 17): brake, throttle, clutch, 1023 when released. Not yet checked on a T248X. */
#define T248X_REPORT 20
#define T248X_CENTRE 256    /* wheel counts read as centred, out of 32768 a side */
#define T248X_JUMP 51       /* games ignore small stick moves, so steering starts at 40% (T598 owner, issue 17) */

static uint8_t t248x_steer(unsigned wheel)
{
    int x = (int)wheel - 32768;
    int dist = x < 0 ? -x : x;
    if (dist <= T248X_CENTRE) return 128;
    int out = T248X_JUMP + (dist - T248X_CENTRE) * (128 - T248X_JUMP) / (32767 - T248X_CENTRE);
    if (x < 0) return (uint8_t)(out >= 128 ? 0 : 128 - out);
    return (uint8_t)(out >= 127 ? 255 : 128 + out);
}

static int parse_t248x(const uint8_t *data, size_t len, pad_state_t *st)
{
    static const struct { uint8_t bit; uint32_t button; } k_buttons[] = {
        { 0, PAD_BTN_L1 }, { 1, PAD_BTN_R1 },       /* left and right paddles */
        { 2, PAD_BTN_TRIANGLE }, { 3, PAD_BTN_SQUARE }, { 4, PAD_BTN_CIRCLE }, { 5, PAD_BTN_CROSS },
        { 6, PAD_BTN_SHARE }, { 7, PAD_BTN_OPTIONS }, { 8, PAD_BTN_R2 }, { 9, PAD_BTN_L2 },
        { 12, PAD_BTN_PS }, { 21, PAD_BTN_L3 }, { 22, PAD_BTN_R3 },
    };
    static const uint32_t k_hat[8] = { PAD_DPAD_UP, PAD_DPAD_UP | PAD_DPAD_RIGHT, PAD_DPAD_RIGHT,
                                       PAD_DPAD_DOWN | PAD_DPAD_RIGHT, PAD_DPAD_DOWN,
                                       PAD_DPAD_DOWN | PAD_DPAD_LEFT, PAD_DPAD_LEFT, PAD_DPAD_UP | PAD_DPAD_LEFT };

    if (len > 0 && data[0] != 0x07) return PAD_PARSE_STATUS;
    if (len < T248X_REPORT) return 0;
    unsigned wheel = (unsigned)data[1] | (unsigned)data[2] << 8;
    unsigned brake = ((unsigned)data[3] | (unsigned)data[4] << 8) & 0x3ff;
    unsigned throttle = ((unsigned)data[5] | (unsigned)data[6] << 8) & 0x3ff;
    pad_state_neutral(st);
    st->lx = t248x_steer(wheel);
    st->l2 = (uint8_t)((0x3ff - brake) >> 2);
    st->r2 = (uint8_t)((0x3ff - throttle) >> 2);
    uint32_t b = (uint32_t)data[15] | (uint32_t)data[16] << 8 | (uint32_t)data[17] << 16 | (uint32_t)data[18] << 24;
    for (size_t i = 0; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++)
        if (b & (1u << k_buttons[i].bit)) st->buttons |= k_buttons[i].button;
    if ((data[19] & 0x0f) < 8) st->buttons |= k_hat[data[19] & 0x0f];
    if (st->buttons & PAD_BTN_L2) st->l2 = 255;
    if (st->buttons & PAD_BTN_R2) st->r2 = 255;
    if (st->l2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_L2;
    if (st->r2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_R2;
    return 1;
}

/* PS3 arcade sticks have no report id: two bytes of buttons, the hat (8 = centred), four stick bytes.
 * The generic layout read the centred hat as a stick and its bytes as held buttons (report BVUV). */
static int parse_ps3_stick(const uint8_t *data, size_t len, pad_state_t *st)
{
    static const uint32_t k_first[8] = { PAD_BTN_SQUARE, PAD_BTN_CROSS, PAD_BTN_CIRCLE, PAD_BTN_TRIANGLE,
                                         PAD_BTN_L1, PAD_BTN_R1, PAD_BTN_L2, PAD_BTN_R2 };
    static const uint32_t k_second[6] = { PAD_BTN_SHARE, PAD_BTN_OPTIONS, PAD_BTN_L3, PAD_BTN_R3,
                                          PAD_BTN_PS, PAD_BTN_TOUCHPAD };
    static const uint32_t k_hat[8] = { PAD_DPAD_UP, PAD_DPAD_UP | PAD_DPAD_RIGHT, PAD_DPAD_RIGHT,
                                       PAD_DPAD_DOWN | PAD_DPAD_RIGHT, PAD_DPAD_DOWN,
                                       PAD_DPAD_DOWN | PAD_DPAD_LEFT, PAD_DPAD_LEFT, PAD_DPAD_UP | PAD_DPAD_LEFT };
    if (len < 7) return 0;
    pad_state_neutral(st);
    for (int i = 0; i < 8; i++) if (data[0] & (1u << i)) st->buttons |= k_first[i];
    for (int i = 0; i < 6; i++) if (data[1] & (1u << i)) st->buttons |= k_second[i];
    if (data[2] < 8) st->buttons |= k_hat[data[2]];
    st->lx = data[3];
    st->ly = data[4];
    st->rx = data[5];
    st->ry = data[6];
    if (st->buttons & PAD_BTN_L2) st->l2 = 255;
    if (st->buttons & PAD_BTN_R2) st->r2 = 255;
    return 1;
}

/* GameSir G7 SE in its HID mode (3537:1082), from its report descriptor (report 97TR): report 0x05,
 * 15 buttons in two bytes, the hat in the low nibble of byte 3 (15 = centred), X, Y, Z, Rz, then
 * brake (L2) and accelerator (R2). The buttons follow the Linux gamepad order A, B, C, X, Y, Z, L1,
 * R1, L2, R2, Select, Start, Home, L3, R3. Read as XInput, the hat and the sticks became buttons and
 * the triggers pressed PS. Its report 0x02 carries volume keys, not input. */
#define GAMESIR_HID_INPUT 9

/* The nine bytes of input, after the report id if there is one */
static void read_gamesir_hid(const uint8_t *in, pad_state_t *st)
{
    static const struct { uint8_t bit; uint32_t button; } k_buttons[] = {
        { 0, PAD_BTN_CROSS }, { 1, PAD_BTN_CIRCLE }, { 3, PAD_BTN_SQUARE }, { 4, PAD_BTN_TRIANGLE },
        { 6, PAD_BTN_L1 }, { 7, PAD_BTN_R1 }, { 8, PAD_BTN_L2 }, { 9, PAD_BTN_R2 },
        { 10, PAD_BTN_SHARE }, { 11, PAD_BTN_OPTIONS }, { 12, PAD_BTN_PS }, { 13, PAD_BTN_L3 }, { 14, PAD_BTN_R3 },
    };
    static const uint32_t k_hat[8] = { PAD_DPAD_UP, PAD_DPAD_UP | PAD_DPAD_RIGHT, PAD_DPAD_RIGHT,
                                       PAD_DPAD_DOWN | PAD_DPAD_RIGHT, PAD_DPAD_DOWN,
                                       PAD_DPAD_DOWN | PAD_DPAD_LEFT, PAD_DPAD_LEFT, PAD_DPAD_UP | PAD_DPAD_LEFT };

    pad_state_neutral(st);
    uint32_t b = (uint32_t)in[0] | (uint32_t)in[1] << 8;
    for (size_t i = 0; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++)
        if (b & (1u << k_buttons[i].bit)) st->buttons |= k_buttons[i].button;
    if ((in[2] & 0x0f) < 8) st->buttons |= k_hat[in[2] & 0x0f];
    st->lx = in[3];
    st->ly = in[4];
    st->rx = in[5];
    st->ry = in[6];
    st->l2 = in[7];
    st->r2 = in[8];
    if (st->buttons & PAD_BTN_L2) st->l2 = st->l2 ? st->l2 : 255;
    if (st->buttons & PAD_BTN_R2) st->r2 = st->r2 ? st->r2 : 255;
    if (st->l2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_L2;
    if (st->r2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_R2;
}

static int parse_gamesir_hid(const uint8_t *data, size_t len, pad_state_t *st)
{
    if (len > 0 && data[0] != 0x05) return PAD_PARSE_STATUS;
    if (len < 1 + GAMESIR_HID_INPUT) return 0;
    read_gamesir_hid(data + 1, st);
    return 1;
}

/* GameSir G7 Pro in its HID mode (3537:1022): some reports carry the descriptor's report id 0x01
 * (10 bytes: reports 3MFP and HHKQ), others are the same nine bytes with no report id (report 44NU).
 * A 20-byte report is XInput, in case a mode uses it on this ID. */
#define XINPUT_REPORT 20

static int parse_gamesir_g7_pro(const uint8_t *data, size_t len, pad_state_t *st)
{
    if (len >= XINPUT_REPORT) return usb_parse_input_report(CTRL_XBOX_XINPUT, data, len, st);
    if (len == 1 + GAMESIR_HID_INPUT) {
        if (data[0] != 0x01) return PAD_PARSE_STATUS;
        read_gamesir_hid(data + 1, st);
        return 1;
    }
    if (len == GAMESIR_HID_INPUT) {
        read_gamesir_hid(data, st);
        return 1;
    }
    return 0;
}

/* Switch Pro / NSO USB: only full input (0x30) and subcommand replies (0x21) carry input. The
 * handshake reply (0x81) fell through to the generic layout, pressing buttons and pushing the sticks
 * to 0, which poisoned the stick calibration right at connect (report MF8S, issue 29). */
static int parse_switch_pro_usb(const uint8_t *data, size_t len, pad_state_t *st)
{
    if (len > 0 && data[0] != 0x30 && data[0] != 0x21) return PAD_PARSE_STATUS;
    return usb_parse_input_report(CTRL_NINTENDO_SWITCH_PRO, data, len, st);
}

/* Recognised by VID/PID. Exact entries must come before the vendor-wide (pid 0) entry of
 * the same vendor: the first match wins. */
static const pad_driver_t k_drivers[] = {
    /* Nintendo. A genuine Switch Pro on the cable reached only 26..213 on its left stick and rested
     * at 117 (report NGCX, issue 29): its sticks are calibrated from its own reports. */
    { 0x057e, 0x2009, "Nintendo Switch Pro (USB)",      CTRL_NINTENDO_SWITCH_PRO, WIRED, 0, PADDRV_SLOW_START | PADDRV_STICK_CAL, parse_switch_pro_usb, NULL },
    { 0x057e, 0x2017, "Nintendo NSO Controller (USB)",  CTRL_NINTENDO_SWITCH_PRO, WIRED, 0, PADDRV_SLOW_START | PADDRV_STICK_CAL, parse_switch_pro_usb, NULL },
    { 0x057e, 0x2019, "Nintendo NSO Controller (USB)",  CTRL_NINTENDO_SWITCH_PRO, WIRED, 0, PADDRV_SLOW_START | PADDRV_STICK_CAL, parse_switch_pro_usb, NULL },
    { 0x057e, 0x201a, "Nintendo NSO Controller (USB)",  CTRL_NINTENDO_SWITCH_PRO, WIRED, 0, PADDRV_SLOW_START | PADDRV_STICK_CAL, parse_switch_pro_usb, NULL },

    /* Sony */
    { 0x054c, 0x05c4, "Sony DualShock 4 (USB)",         CTRL_SONY_DS4, WIRED, 0, 0, NULL,
      "PS5 FW 13.60, USB cable (CUH-ZCT1)" },
    { 0x054c, 0x09cc, "Sony DualShock 4 (USB)",         CTRL_SONY_DS4, WIRED, 0, 0, NULL, NULL },
    { 0x054c, 0x0ba0, "Sony DualShock 4 (USB)",         CTRL_SONY_DS4, WIRED, 0, 0, NULL, NULL },
    { 0x054c, 0x0268, "Sony DualShock 3 (USB)",         CTRL_SONY_DS3, WIRED, 0, 0, NULL, NULL },

    /* Hori: licensed PS4 pads that speak the DS4 protocol (report 0x01) */
    { 0x0f0d, 0x0055, "Horipad 4 FPS (USB)",             CTRL_SONY_DS4, WIRED, 0, 0, NULL, NULL },
    { 0x0f0d, 0x0066, "Horipad 4 FPS Plus (USB)",        CTRL_SONY_DS4, WIRED, 0, 0, NULL, NULL },

    /* Microsoft: the 360 pad speaks XInput, One/Series pads speak GIP */
    { 0x045e, 0x028e, "Xbox 360 / Machenike (XInput)",  CTRL_XBOX_XINPUT, WIRED, 0,
      PADDRV_XINPUT_LED_OUT | PADDRV_X360_KEEPALIVE, NULL, NULL },
    { 0x045e, 0x02d1, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP, NULL, NULL },
    { 0x045e, 0x02dd, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP, NULL, NULL },
    { 0x045e, 0x02e3, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP, NULL, NULL },
    { 0x045e, 0x02ea, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP, NULL, NULL },
    { 0x045e, 0x0b00, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP, NULL, NULL },
    { 0x045e, 0x0b05, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP, NULL, NULL },
    { 0x045e, 0x0b12, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP | PADDRV_SHARE_END_26, NULL, NULL },
    { 0x045e, 0x0b13, "Xbox Controller (USB/XInput)",   CTRL_XBOX_XINPUT, WIRED, 0, PADDRV_GIP, NULL, NULL },

    /* Machenike, ShanWan, Thunderobot, GameSir (cable, dongle and PC modes) */
    { 0x2345, 0xe02f, "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, DONGLE, IDLE_DONGLE_MS, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    { 0x2345, 0,      "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    { 0x2563, 0,      "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    { 0x2f24, 0,      "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    { 0x20bc, 0,      "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    /* GameSir G7 SE on its cable: an Xbox-licensed pad that speaks GIP (interfaces ff/47/d0), as the
     * Series cable does. Read as XInput, its GIP keep-alive held seven buttons, Create among them (the
     * console took screenshots), and its counter climbed on the left stick (report 89RJ). */
    { 0x3537, 0x1075, "GameSir G7 SE",                  CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_GIP, NULL, NULL },
    { 0x3537, 0x1082, "GameSir G7 SE (HID mode)",       CTRL_GENERIC_HID, WIRED,  0, 0, parse_gamesir_hid, NULL },
    { 0x3537, 0x1022, "GameSir G7 Pro",                 CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, parse_gamesir_g7_pro, NULL },
    /* GameSir Nova 2 Lite 2.4 GHz receiver enumerates as 3537:2106 (HID standby) while the pad is off,
     * then re-enumerates as 3537:1098 (XInput ff/5d/01) once the pad links. Ignoring 3537:2106 prevents
     * a phantom virtual DualSense slot and extra login prompt when the pad is powered down. */
    { 0x3537, 0x2106, "GameSir 2.4G Receiver (Standby)", CTRL_UNKNOWN,    DONGLE, 0, PADDRV_IGNORE, NULL,
      "PS5 FW 13.60, Nova 2 Lite receiver with pad off" },
    { 0x3537, 0x1098, "GameSir Nova 2 Lite (2.4G)",     CTRL_XBOX_XINPUT, DONGLE, 0, PADDRV_XINPUT_LED_OUT, NULL,
      "PS5 FW 13.60, 2.4G dongle" },
    { 0x3537, 0,      "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    { 0x0e8f, 0,      "MACHENIKE G5 Pro / ShanWan Pad", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    { 0x1a34, 0xf517, "Machenike 2.4G Wireless Dongle", CTRL_XBOX_XINPUT, DONGLE, IDLE_DONGLE_MS, PADDRV_XINPUT_LED_OUT, NULL,
      "PS5 FW 13.60, 2.4G dongle (original author)" },
    { 0x1a34, 0,      "ShanWan Gamepad",                CTRL_XBOX_XINPUT, DONGLE, IDLE_DONGLE_MS, PADDRV_XINPUT_LED_OUT, NULL, NULL },

    /* 8BitDo Ultimate Wired for Xbox (issue 32): licensed pads that speak GIP, like the GameSir G7 SE above */
    { 0x2dc8, 0x2002, "8BitDo Ultimate Wired for Xbox", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_GIP, NULL, NULL },
    { 0x2dc8, 0x2003, "8BitDo Ultimate Wired for Xbox", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_GIP, NULL, NULL },
    { 0x2dc8, 0x2015, "8BitDo Ultimate Wired for Xbox", CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_GIP, NULL, NULL },
    /* 8BitDo receivers and pads in their HID modes */
    /* An Ultimate 2C on this ID sent nothing without the player LED, like 2dc8:3106 (issue 3). Its
     * receiver shows as 2dc8:301c, not claimed, until the pad is on. No idle rule, as on the 3106. */
    { 0x2dc8, 0x310a, "8BitDo Ultimate 2C",             CTRL_XBOX_XINPUT, DONGLE, 0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    /* Sent nothing on its dongle without the player LED either (issue 3). It reports only on change,
     * so the idle rule dropped it during cutscenes (reported on Reddit, 8 Nov). */
    { 0x2dc8, 0x310b, "8BitDo Ultimate 2",              CTRL_XBOX_XINPUT, DONGLE, 0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    { 0x2dc8, 0x2100, "8BitDo Adapter/Pad (USB)",       CTRL_8BITDO_ADAPTER, DONGLE, IDLE_DONGLE_MS, 0, NULL, NULL },
    { 0x2dc8, 0x3012, "8BitDo Adapter/Pad (USB)",       CTRL_8BITDO_ADAPTER, DONGLE, IDLE_DONGLE_MS, 0, NULL, NULL },

    /* Generic PC HID pads (DragonRise, Betop, Retro-Bit, Mayflash, PDP...). Not SteelSeries or Razer:
     * they also make headsets, and an Arctis Nova Pro (1038:12cd) was taken as a pad (issue 7). */
    { 0x0079, 0x0006, "DragonRise Gamepad / Arcade",   CTRL_GENERIC_HID, WIRED, 0, 0, parse_dragonrise, NULL },
    /* Racing wheels in their PC mode. Its Xbox mode (044f:b69a) speaks GIP and is not read yet. */
    { 0x044f, 0xb696, "Thrustmaster T248X (PC mode)",  CTRL_GENERIC_HID, WIRED, 0, 0, parse_t248x, NULL },
    { 0x0079, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
    { 0x0810, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
    { 0x11ff, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
    { 0x12bd, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
    { 0x20d6, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
    { 0x24c6, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
    { 0x146b, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
    { 0x0738, 0x8838, "Mad Catz FightStick TE (PS3)",   CTRL_GENERIC_HID, WIRED, 0, 0, parse_ps3_stick, NULL },
    { 0x0738, 0, "Generic USB HID Gamepad", CTRL_GENERIC_HID, WIRED, 0, 0, NULL, NULL },
};

/* Not in the table above, but the USB interface descriptor says XInput (class 0xFF/0x5D).
 * Same first-match rule; the last entry catches every other XInput clone. */
static const pad_driver_t k_xinput_class_drivers[] = {
    /* Reports only on change, and switching it off drops the receiver off USB (it comes
     * back as 2dc8:3016, a HID mode that is not claimed), which frees the slot by itself,
     * so it has no idle rule. Also used on the USB-C cable, where it shows the same ID. */
    { 0x2dc8, 0x3106, "8BitDo Ultimate 2C",             CTRL_XBOX_XINPUT, DONGLE, 0, PADDRV_XINPUT_LED_OUT, NULL,
      "PS5 FW 13.60, 2.4G dongle and USB-C cable" },
    { 0x2dc8, 0,      "XInput Compatible Controller",   CTRL_XBOX_XINPUT, DONGLE, IDLE_DONGLE_MS, PADDRV_XINPUT_LED_OUT, NULL, NULL },
    /* Xbox 360 wireless receiver: XInput, not GIP; its LED command differs from the wired pad's */
    { 0x045e, 0x0719, "Xbox 360 Wireless Receiver",     CTRL_XBOX_XINPUT, DONGLE, IDLE_DONGLE_MS, 0, parse_x360_wireless, NULL },
    { 0,      0,      "XInput Compatible Controller",   CTRL_XBOX_XINPUT, WIRED,  0, PADDRV_XINPUT_LED_OUT, NULL, NULL },
};

static const pad_driver_t *find(const pad_driver_t *table, size_t count, uint16_t vid, uint16_t pid)
{
    for (size_t i = 0; i < count; i++) {
        const pad_driver_t *d = &table[i];
        if ((d->vid == 0 || d->vid == vid) && (d->pid == 0 || d->pid == pid)) return d;
    }
    return NULL;
}

const pad_driver_t *pad_driver_lookup(uint16_t vid, uint16_t pid)
{
    return find(k_drivers, sizeof(k_drivers) / sizeof(k_drivers[0]), vid, pid);
}

const pad_driver_t *pad_driver_for_xinput_class(uint16_t vid, uint16_t pid)
{
    return find(k_xinput_class_drivers, sizeof(k_xinput_class_drivers) / sizeof(k_xinput_class_drivers[0]), vid, pid);
}

/* One GIP packet that is not an XInput report. Only 0x20 and 0x07 carry input. The others are status
 * packets: a Series pad sends one every 20 s, and the generic layout read it as a stick move and
 * D-pad presses (issue 4). */
static int gip_parse(const pad_driver_t *drv, const uint8_t *data, size_t len, pad_state_t *st)
{
    if (data[0] == 0x20 && len >= GIP_INPUT_MIN) {
        int parsed = usb_parse_input_report(drv->type, data, len, st);
        /* Short reports have no Share byte: it must not land on the sticks */
        if (parsed && (drv->flags & PADDRV_SHARE_END_26) && len >= GIP_INPUT_MIN + 26 && (data[len - 26] & 0x01))
            st->buttons |= PAD_BTN_TOUCHPAD;
        return parsed;
    }
    if (data[0] == 0x07 && len >= GIP_GUIDE_MIN) {
        if (!usb_parse_input_report(drv->type, data, len, st)) pad_state_neutral(st);   /* Guide released */
        return 1;
    }
    return 0;
}

int pad_driver_parse(const pad_driver_t *drv, const uint8_t *data, size_t len, pad_state_t *st)
{
    /* A first byte of 0x00 is XInput, not GIP: a clone using a GIP ID keeps working */
    if ((drv->flags & PADDRV_GIP) && len > 0 && data[0] != 0x00) return gip_parse(drv, data, len, st);

    /* A driver's own parser knows its reports: what it refuses is not input */
    if (drv->parse) return drv->parse(data, len, st);

    int parsed = usb_parse_input_report(drv->type, data, len, st);
    if (!parsed) parsed = usb_parse_input_report(CTRL_GENERIC_HID, data, len, st);
    return parsed;
}

/* The first STICK_CAL_N reports give the rest position, if the sticks stayed still (STICK_CAL_SPREAD)
 * and near the middle (STICK_CAL_MAX); otherwise the middle is kept. Each direction then reaches full
 * scale at STICK_CAL_REACH from rest, and further once the stick has gone further: a pad with the full
 * range loses it only until its first push to the edge. The same rule as the Bluetooth Switch pads
 * (bt/bt_profiles.c), on 8-bit values. */
#define STICK_CAL_N      16
#define STICK_CAL_SPREAD 8
#define STICK_CAL_MAX    62
#define STICK_CAL_REACH  88

void pad_stick_cal_reset(pad_stick_cal_t *cal)
{
    memset(cal, 0, sizeof(*cal));
    for (int i = 0; i < 4; i++) {
        cal->rest[i] = 128;
        cal->neg[i] = cal->pos[i] = STICK_CAL_REACH;
    }
}

static void learn_rest(pad_stick_cal_t *cal, const uint8_t v[4])
{
    for (int i = 0; i < 4; i++) {
        if (cal->n == 0) cal->lo[i] = cal->hi[i] = v[i];
        if (v[i] < cal->lo[i]) cal->lo[i] = v[i];
        if (v[i] > cal->hi[i]) cal->hi[i] = v[i];
        cal->sum[i] = (uint16_t)(cal->sum[i] + v[i]);
    }
    if (++cal->n < STICK_CAL_N) return;
    for (int i = 0; i < 4; i++) {
        int avg = cal->sum[i] / STICK_CAL_N;
        int still = cal->hi[i] - cal->lo[i] <= STICK_CAL_SPREAD;
        int near = abs(avg - 128) <= STICK_CAL_MAX;
        cal->rest[i] = (uint8_t)(still && near ? avg : 128);
    }
    cal->done = 1;
    log_line("pad_drivers: stick rest %d %d %d %d", cal->rest[0], cal->rest[1], cal->rest[2], cal->rest[3]);
}

static uint8_t stretch(pad_stick_cal_t *cal, int i, uint8_t v)
{
    int d = (int)v - cal->rest[i];
    int out;

    if (d > 0) {
        if (d > cal->pos[i]) cal->pos[i] = (uint8_t)d;
        out = 128 + d * 127 / cal->pos[i];
    } else {
        if (-d > cal->neg[i]) cal->neg[i] = (uint8_t)-d;
        out = 128 + d * 128 / cal->neg[i];
    }
    return (uint8_t)(out < 0 ? 0 : out > 255 ? 255 : out);
}

void pad_stick_cal_apply(pad_stick_cal_t *cal, pad_state_t *st)
{
    uint8_t *axis[4] = { &st->lx, &st->ly, &st->rx, &st->ry };
    uint8_t v[4] = { st->lx, st->ly, st->rx, st->ry };

    if (!cal->done) learn_rest(cal, v);
    for (int i = 0; i < 4; i++) *axis[i] = stretch(cal, i, v[i]);
}
