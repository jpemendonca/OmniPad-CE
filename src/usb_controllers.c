#include "usb_controllers.h"
#include "pad_drivers.h"
#include "pad_types.h"
#include "log.h"
#include "util.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

#ifdef __PROSPERO__
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usb_endian.h>
#endif

usb_controller_type_t usb_identify_controller(uint16_t vid, uint16_t pid, const char **name_out)
{
    /* The per-model table in pad_drivers.c is the single source of truth */
    const pad_driver_t *drv = pad_driver_lookup(vid, pid);
    if (name_out) *name_out = drv ? drv->name : "Unknown / Non-Gamepad USB Device";
    return drv ? drv->type : CTRL_UNKNOWN;
}

int usb_init_controller_handshake(int fd, usb_controller_type_t type)
{
    (void)type;
    if (fd < 0) return -1;

#ifdef __PROSPERO__
    struct usb_ctl_request req;

    if (type == CTRL_NINTENDO_SWITCH_PRO) {
        /* Switch Pro handshake 1: 0x80 0x02 0x01 */
        uint8_t hs1[] = { 0x80, 0x02 };
        memset(&req, 0, sizeof(req));
        req.ucr_request.bmRequestType = 0x21; /* Class, Interface */
        req.ucr_request.bRequest = 0x09;      /* SET_REPORT */
        USETW(req.ucr_request.wValue, 0x0101);
        USETW(req.ucr_request.wLength, sizeof(hs1));
        req.ucr_data = hs1;
        ioctl(fd, USB_DO_REQUEST, &req);
        usleep(20000);

        /* Handshake 2: 0x80 0x04 */
        uint8_t hs2[] = { 0x80, 0x04 };
        USETW(req.ucr_request.wLength, sizeof(hs2));
        req.ucr_data = hs2;
        ioctl(fd, USB_DO_REQUEST, &req);
        usleep(20000);

        /* Handshake 3: Enable standard 60Hz full reporting (subcommand 0x03 0x30) */
        uint8_t hs3[] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x30 };
        USETW(req.ucr_request.wLength, sizeof(hs3));
        req.ucr_data = hs3;
        ioctl(fd, USB_DO_REQUEST, &req);
        log_line("usb_ctrl: Switch Pro handshake completed");
        return 0;
    }
    else if (type == CTRL_SONY_DS3) {
        /* On a cable the DS3 sends no input until it is started. Linux reads its feature reports 0xF2
         * and 0xF5, as a PS3 does; ScpToolkit writes 0xF4 "42 0C". A genuine DS3 took the reads and
         * stayed silent on the PS5, so both are sent. The 0xF4 "42 03" sent here before only starts
         * it over Bluetooth (issue 26). */
        uint8_t f2[17], f5[8];
        uint8_t f4[] = { 0x42, 0x0c, 0x00, 0x00 };
        memset(f2, 0, sizeof f2);
        memset(&req, 0, sizeof(req));
        req.ucr_request.bmRequestType = 0xa1; /* Device to host, class, interface */
        req.ucr_request.bRequest = 0x01;      /* GET_REPORT */
        USETW(req.ucr_request.wValue, 0x03f2);
        USETW(req.ucr_request.wLength, sizeof(f2));
        req.ucr_data = f2;
        int r1 = ioctl(fd, USB_DO_REQUEST, &req);
        USETW(req.ucr_request.wValue, 0x03f5);
        USETW(req.ucr_request.wLength, sizeof(f5));
        req.ucr_data = f5;
        int r2 = ioctl(fd, USB_DO_REQUEST, &req);
        req.ucr_request.bmRequestType = 0x21; /* Host to device, class, interface */
        req.ucr_request.bRequest = 0x09;      /* SET_REPORT */
        USETW(req.ucr_request.wValue, 0x03f4);
        USETW(req.ucr_request.wLength, sizeof(f4));
        req.ucr_data = f4;
        int r3 = ioctl(fd, USB_DO_REQUEST, &req);
        log_line("usb_ctrl: DualShock 3 started (get 0xF2 r=%d, get 0xF5 r=%d, set 0xF4 r=%d, f2 %02x %02x %02x %02x)",
                 r1, r2, r3, f2[0], f2[1], f2[2], f2[3]);
        return 0;
    }
    else if (type == CTRL_XBOX_XINPUT) {
        /* Handshake 1: ShanWan / Machenike / Clone wake-up control transfer.
         * Many third-party 2.4G dongles (045e:028e clones) boot into dormant mode
         * and will not emit input until this control transfer is dispatched. */
        uint8_t dummy[32];
        memset(&req, 0, sizeof(req));
        req.ucr_request.bmRequestType = 0xc1; /* Device to host, vendor, interface */
        req.ucr_request.bRequest = 0x01;
        USETW(req.ucr_request.wValue, 0x0100);
        USETW(req.ucr_request.wIndex, 0x0000);
        USETW(req.ucr_request.wLength, 0x0014);
        req.ucr_data = dummy;
        int r1 = ioctl(fd, USB_DO_REQUEST, &req);
        usleep(20000);

        /* Handshake 2: Xbox 360 Player 1 LED initialization */
        uint8_t x360_led[] = { 0x01, 0x03, 0x02 };
        memset(&req, 0, sizeof(req));
        req.ucr_request.bmRequestType = 0x21; /* Host to device, class, interface */
        req.ucr_request.bRequest = 0x09;      /* SET_REPORT */
        USETW(req.ucr_request.wValue, 0x0200);
        USETW(req.ucr_request.wIndex, 0x0000);
        USETW(req.ucr_request.wLength, sizeof(x360_led));
        req.ucr_data = x360_led;
        int r2 = ioctl(fd, USB_DO_REQUEST, &req);
        log_line("usb_ctrl: XInput wake-up sent (r1=%d, r2=%d)", r1, r2);
        return 0;
    }
#endif
    return 0;
}

uint8_t axis16_to_u8(int16_t val, int invert_y)
{
    if (val == 0) return 128;
    int v = ((int)val + 32768) >> 8;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)(invert_y ? (255 - v) : v);
}

int usb_parse_input_report(usb_controller_type_t type, const uint8_t *data, size_t len, pad_state_t *st)
{
    if (!data || len == 0 || !st) return 0;
    pad_state_neutral(st);

    switch (type) {
    case CTRL_NINTENDO_SWITCH_PRO: {
        /* Full input report 0x30, or a subcommand reply 0x21 with the same first bytes, laid out as
         * over Bluetooth (switch_parse in bt/bt_profiles.c): [3] right buttons, [4] shared, [5] left.
         * Bit 7 of [4] is the charging grip, not a button: read as R2, it held R2 down (issue 12). */
        if (len < 12 || (data[0] != 0x30 && data[0] != 0x21)) return 0;
        uint8_t right = data[3];
        uint8_t shared = data[4];
        uint8_t left = data[5];

        /* Buttons by position, as on a PS5 pad */
        if (right & 0x01) st->buttons |= PAD_BTN_SQUARE;   /* Y */
        if (right & 0x02) st->buttons |= PAD_BTN_TRIANGLE; /* X */
        if (right & 0x04) st->buttons |= PAD_BTN_CROSS;    /* B */
        if (right & 0x08) st->buttons |= PAD_BTN_CIRCLE;   /* A */
        if (right & 0x40) st->buttons |= PAD_BTN_R1;       /* R */
        if (right & 0x80) { st->buttons |= PAD_BTN_R2; st->r2 = 255; }   /* ZR */

        if (shared & 0x01) st->buttons |= PAD_BTN_SHARE;    /* Minus */
        if (shared & 0x02) st->buttons |= PAD_BTN_OPTIONS;  /* Plus */
        if (shared & 0x04) st->buttons |= PAD_BTN_R3;
        if (shared & 0x08) st->buttons |= PAD_BTN_L3;
        if (shared & 0x10) st->buttons |= PAD_BTN_PS;       /* Home */
        if (shared & 0x20) st->buttons |= PAD_BTN_TOUCHPAD; /* Capture */

        if (left & 0x01) st->buttons |= PAD_DPAD_DOWN;
        if (left & 0x02) st->buttons |= PAD_DPAD_UP;
        if (left & 0x04) st->buttons |= PAD_DPAD_RIGHT;
        if (left & 0x08) st->buttons |= PAD_DPAD_LEFT;
        if (left & 0x40) st->buttons |= PAD_BTN_L1;        /* L */
        if (left & 0x80) { st->buttons |= PAD_BTN_L2; st->l2 = 255; }    /* ZL */

        /* Analog Sticks (12-bit packed in Switch Pro) */
        uint16_t raw_lx = (uint16_t)(data[6] | ((data[7] & 0x0F) << 8));
        uint16_t raw_ly = (uint16_t)((data[7] >> 4) | (data[8] << 4));
        uint16_t raw_rx = (uint16_t)(data[9] | ((data[10] & 0x0F) << 8));
        uint16_t raw_ry = (uint16_t)((data[10] >> 4) | (data[11] << 4));

        uint8_t ly_u8 = (uint8_t)(raw_ly >> 4);
        uint8_t ry_u8 = (uint8_t)(raw_ry >> 4);
        st->lx = (uint8_t)(raw_lx >> 4);
        st->ly = (ly_u8 == 128) ? 128 : (uint8_t)(255 - ly_u8);
        st->rx = (uint8_t)(raw_rx >> 4);
        st->ry = (ry_u8 == 128) ? 128 : (uint8_t)(255 - ry_u8);
        return 1;
    }

    case CTRL_SONY_DS4: {
        /* Standard DS4 USB report: report ID 0x01, sticks at offsets 1..4. The 8BitDo adapter
         * mixes in reports with other first bytes; read as buttons, they pressed arrows and face
         * buttons by themselves and turned one PS press into several (PS5, 3 Nov). */
        const int offset = 1;
        if (data[0] != 0x01 || len < (size_t)(offset + 9)) return 0;

        st->lx = data[offset + 0];
        st->ly = data[offset + 1];
        st->rx = data[offset + 2];
        st->ry = data[offset + 3];

        uint8_t dpad = data[offset + 4] & 0x0F;
        switch (dpad) {
        case 0: st->buttons |= PAD_DPAD_UP; break;
        case 1: st->buttons |= PAD_DPAD_UP | PAD_DPAD_RIGHT; break;
        case 2: st->buttons |= PAD_DPAD_RIGHT; break;
        case 3: st->buttons |= PAD_DPAD_DOWN | PAD_DPAD_RIGHT; break;
        case 4: st->buttons |= PAD_DPAD_DOWN; break;
        case 5: st->buttons |= PAD_DPAD_DOWN | PAD_DPAD_LEFT; break;
        case 6: st->buttons |= PAD_DPAD_LEFT; break;
        case 7: st->buttons |= PAD_DPAD_UP | PAD_DPAD_LEFT; break;
        default: break;
        }

        uint8_t b1 = data[offset + 4];
        if (b1 & 0x10) st->buttons |= PAD_BTN_SQUARE;
        if (b1 & 0x20) st->buttons |= PAD_BTN_CROSS;
        if (b1 & 0x40) st->buttons |= PAD_BTN_CIRCLE;
        if (b1 & 0x80) st->buttons |= PAD_BTN_TRIANGLE;

        uint8_t b2 = data[offset + 5];
        if (b2 & 0x01) st->buttons |= PAD_BTN_L1;
        if (b2 & 0x02) st->buttons |= PAD_BTN_R1;
        if (b2 & 0x04) st->buttons |= PAD_BTN_L2;
        if (b2 & 0x08) st->buttons |= PAD_BTN_R2;
        if (b2 & 0x10) st->buttons |= PAD_BTN_SHARE;
        if (b2 & 0x20) st->buttons |= PAD_BTN_OPTIONS;
        if (b2 & 0x40) st->buttons |= PAD_BTN_L3;
        if (b2 & 0x80) st->buttons |= PAD_BTN_R3;

        uint8_t b3 = data[offset + 6];
        if (b3 & 0x01) st->buttons |= PAD_BTN_PS;
        if (b3 & 0x02) st->buttons |= PAD_BTN_TOUCHPAD;

        st->l2 = data[offset + 7];
        st->r2 = data[offset + 8];
        return 1;
    }

    case CTRL_XBOX_XINPUT:
    case CTRL_8BITDO_ADAPTER: {
        /* 1. Xbox One GIP Controller Input Report */
        if (data[0] == 0x20 && len >= 18) {
            uint16_t btn = (uint16_t)(data[4] | ((uint16_t)data[5] << 8));
            btn &= (uint16_t)~0x0002u; /* Bit 2 is GIP keep-alive flag */

            if (btn & 0x0004) st->buttons |= PAD_BTN_OPTIONS;  /* Menu / Start */
            if (btn & 0x0008) st->buttons |= PAD_BTN_SHARE;    /* View / Back */
            if (btn & 0x0010) st->buttons |= PAD_BTN_CROSS;    /* A -> Cross */
            if (btn & 0x0020) st->buttons |= PAD_BTN_CIRCLE;   /* B -> Circle */
            if (btn & 0x0040) st->buttons |= PAD_BTN_SQUARE;   /* X -> Square */
            if (btn & 0x0080) st->buttons |= PAD_BTN_TRIANGLE; /* Y -> Triangle */
            if (btn & 0x0100) st->buttons |= PAD_DPAD_UP;
            if (btn & 0x0200) st->buttons |= PAD_DPAD_DOWN;
            if (btn & 0x0400) st->buttons |= PAD_DPAD_LEFT;
            if (btn & 0x0800) st->buttons |= PAD_DPAD_RIGHT;
            if (btn & 0x1000) st->buttons |= PAD_BTN_L1;
            if (btn & 0x2000) st->buttons |= PAD_BTN_R1;
            if (btn & 0x4000) st->buttons |= PAD_BTN_L3;
            if (btn & 0x8000) st->buttons |= PAD_BTN_R3;

            /* 16-bit analog triggers (0-1023) */
            uint16_t trig_l = (uint16_t)(data[6] | ((uint16_t)data[7] << 8));
            uint16_t trig_r = (uint16_t)(data[8] | ((uint16_t)data[9] << 8));
            st->l2 = (uint8_t)(trig_l > 1023 ? 255 : (trig_l >> 2));
            st->r2 = (uint8_t)(trig_r > 1023 ? 255 : (trig_r >> 2));
            if (st->l2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_L2;
            if (st->r2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_R2;

            /* 16-bit signed joysticks -> 8-bit unsigned coordinates */
            int16_t sx = (int16_t)(data[10] | ((uint16_t)data[11] << 8));
            int16_t sy = (int16_t)(data[12] | ((uint16_t)data[13] << 8));
            int16_t rx = (int16_t)(data[14] | ((uint16_t)data[15] << 8));
            int16_t ry = (int16_t)(data[16] | ((uint16_t)data[17] << 8));

            st->lx = axis16_to_u8(sx, 0);
            st->ly = axis16_to_u8(sy, 1);
            st->rx = axis16_to_u8(rx, 0);
            st->ry = axis16_to_u8(ry, 1);
            return 1;
        }

        /* 2. Xbox One GIP Guide (PS) Button Packet */
        if (data[0] == 0x07 && len >= 5) {
            if ((len >= 6 && data[4] == 0x5b && (data[5] & 0x01)) || (data[4] & 0x03)) {
                st->buttons |= PAD_BTN_PS;
                return 1;
            }
            return 0;
        }

        /* 3. Standard Wired Xbox 360 / Wireless Receiver / Generic XInput */
        int off = -1;
        if (len >= 14 && data[0] == 0x00) {
            /* Any Xbox 360 packet starting with 0x00 has button data at offset 2.
             * Byte 1 is packet length (0x14 for official, but clones may report 0x00 or variable). */
            off = 2;
        } else if (len >= 18 && (data[1] & 0x01) && (data[0] == 0x00 || (data[0] & 0x08))) {
            off = 4; /* Wireless receiver */
        }

        if (off < 0 || len < (size_t)(off + 12)) {
            /* Fallback to generic HID parser if XInput header did not match */
            return usb_parse_input_report(CTRL_GENERIC_HID, data, len, st);
        }

        uint16_t btn = (uint16_t)(data[off + 0] | ((uint16_t)data[off + 1] << 8));

        if (btn & 0x0001) st->buttons |= PAD_DPAD_UP;
        if (btn & 0x0002) st->buttons |= PAD_DPAD_DOWN;
        if (btn & 0x0004) st->buttons |= PAD_DPAD_LEFT;
        if (btn & 0x0008) st->buttons |= PAD_DPAD_RIGHT;
        if (btn & 0x0010) st->buttons |= PAD_BTN_OPTIONS; /* Start -> Options */
        if (btn & 0x0020) st->buttons |= PAD_BTN_SHARE;   /* Back -> Share */
        if (btn & 0x0040) st->buttons |= PAD_BTN_L3;
        if (btn & 0x0080) st->buttons |= PAD_BTN_R3;
        if (btn & 0x0100) st->buttons |= PAD_BTN_L1;
        if (btn & 0x0200) st->buttons |= PAD_BTN_R1;
        if (btn & 0x0400) st->buttons |= PAD_BTN_PS;       /* Guide -> PS */
        if (btn & 0x1000) st->buttons |= PAD_BTN_CROSS;    /* A -> Cross */
        if (btn & 0x2000) st->buttons |= PAD_BTN_CIRCLE;   /* B -> Circle */
        if (btn & 0x4000) st->buttons |= PAD_BTN_SQUARE;   /* X -> Square */
        if (btn & 0x8000) st->buttons |= PAD_BTN_TRIANGLE; /* Y -> Triangle */

        /* Triggers: present at off+2 and off+3 */
        st->l2 = data[off + 2];
        st->r2 = data[off + 3];
        if (st->l2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_L2;
        if (st->r2 >= PAD_TRIGGER_DIGITAL_THRESHOLD) st->buttons |= PAD_BTN_R2;

        /* 16-bit signed sticks -> 8-bit unsigned */
        int16_t sx = (int16_t)(data[off + 4] | ((uint16_t)data[off + 5] << 8));
        int16_t sy = (int16_t)(data[off + 6] | ((uint16_t)data[off + 7] << 8));
        int16_t rx = (int16_t)(data[off + 8] | ((uint16_t)data[off + 9] << 8));
        int16_t ry = (int16_t)(data[off + 10] | ((uint16_t)data[off + 11] << 8));

        st->lx = axis16_to_u8(sx, 0);
        st->ly = axis16_to_u8(sy, 1);
        st->rx = axis16_to_u8(rx, 0);
        st->ry = axis16_to_u8(ry, 1);
        return 1;
    }

    case CTRL_SONY_DS3: {
        /* DualShock 3 standard HID report */
        if (len < 10) return 0;
        uint8_t b1 = data[2];
        uint8_t b2 = data[3];

        if (b1 & 0x01) st->buttons |= PAD_BTN_SHARE;   /* Select */
        if (b1 & 0x02) st->buttons |= PAD_BTN_L3;
        if (b1 & 0x04) st->buttons |= PAD_BTN_R3;
        if (b1 & 0x08) st->buttons |= PAD_BTN_OPTIONS; /* Start */
        if (b1 & 0x10) st->buttons |= PAD_DPAD_UP;
        if (b1 & 0x20) st->buttons |= PAD_DPAD_RIGHT;
        if (b1 & 0x40) st->buttons |= PAD_DPAD_DOWN;
        if (b1 & 0x80) st->buttons |= PAD_DPAD_LEFT;

        if (b2 & 0x01) { st->buttons |= PAD_BTN_L2; st->l2 = 255; }
        if (b2 & 0x02) { st->buttons |= PAD_BTN_R2; st->r2 = 255; }
        if (b2 & 0x04) st->buttons |= PAD_BTN_L1;
        if (b2 & 0x08) st->buttons |= PAD_BTN_R1;
        if (b2 & 0x10) st->buttons |= PAD_BTN_TRIANGLE;
        if (b2 & 0x20) st->buttons |= PAD_BTN_CIRCLE;
        if (b2 & 0x40) st->buttons |= PAD_BTN_CROSS;
        if (b2 & 0x80) st->buttons |= PAD_BTN_SQUARE;

        if (len > 4 && (data[4] & 0x01)) st->buttons |= PAD_BTN_PS;
        /* The triggers' travel, also under the digital threshold */
        if (len >= 20) {
            st->l2 = data[18];
            st->r2 = data[19];
        }

        if (len >= 10) {
            st->lx = data[6];
            st->ly = data[7];
            st->rx = data[8];
            st->ry = data[9];
        }
        return 1;
    }

    default: {
        /* Robust generic HID gamepad fallback */
        int off = (len >= 7 && data[0] <= 0x04) ? 1 : 0;
        if (len >= (size_t)(off + 5)) {
            st->lx = data[off + 0];
            st->ly = data[off + 1];
            st->rx = (len >= (size_t)(off + 4)) ? data[off + 2] : 128;
            st->ry = (len >= (size_t)(off + 4)) ? data[off + 3] : 128;

            uint8_t hat = data[off + 4] & 0x0F;
            switch (hat) {
            case 0: st->buttons |= PAD_DPAD_UP; break;
            case 1: st->buttons |= PAD_DPAD_UP | PAD_DPAD_RIGHT; break;
            case 2: st->buttons |= PAD_DPAD_RIGHT; break;
            case 3: st->buttons |= PAD_DPAD_DOWN | PAD_DPAD_RIGHT; break;
            case 4: st->buttons |= PAD_DPAD_DOWN; break;
            case 5: st->buttons |= PAD_DPAD_DOWN | PAD_DPAD_LEFT; break;
            case 6: st->buttons |= PAD_DPAD_LEFT; break;
            case 7: st->buttons |= PAD_DPAD_UP | PAD_DPAD_LEFT; break;
            default: break;
            }

            if (len >= (size_t)(off + 6)) {
                uint16_t b = (uint16_t)(data[off + 4] >> 4) | ((uint16_t)data[off + 5] << 4);
                if (len >= (size_t)(off + 7)) {
                    b |= ((uint16_t)data[off + 6] << 12);
                }
                if (b & 0x01) st->buttons |= PAD_BTN_CROSS;
                if (b & 0x02) st->buttons |= PAD_BTN_CIRCLE;
                if (b & 0x04) st->buttons |= PAD_BTN_SQUARE;
                if (b & 0x08) st->buttons |= PAD_BTN_TRIANGLE;
                if (b & 0x10) st->buttons |= PAD_BTN_L1;
                if (b & 0x20) st->buttons |= PAD_BTN_R1;
                if (b & 0x40) { st->buttons |= PAD_BTN_L2; st->l2 = 255; }
                if (b & 0x80) { st->buttons |= PAD_BTN_R2; st->r2 = 255; }
                if (b & 0x0100) st->buttons |= PAD_BTN_SHARE;   /* Select / Back */
                if (b & 0x0200) st->buttons |= PAD_BTN_OPTIONS; /* Start */
                if (b & 0x0400) st->buttons |= PAD_BTN_L3;
                if (b & 0x0800) st->buttons |= PAD_BTN_R3;
                if (b & 0x1000) st->buttons |= PAD_BTN_PS;      /* Home / Guide */
            }
            return 1;
        }
        break;
    }
        break;
    }
    return 0;
}
