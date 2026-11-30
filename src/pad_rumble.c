#include "pad_rumble.h"

#include <string.h>

void pad_rumble_mix(uint8_t large, uint8_t small,
                    const uint8_t l2_effect[TRIGGER_EFFECT_LEN], const uint8_t r2_effect[TRIGGER_EFFECT_LEN],
                    uint8_t l2_pos, uint8_t r2_pos, uint8_t haptic, pad_rumble_t *out)
{
    out->large = (uint8_t)(large * 100 / 255);
    out->small = (uint8_t)(small * 100 / 255);
    out->l2 = trigger_effect_level(l2_effect, l2_pos);
    out->r2 = trigger_effect_level(r2_effect, r2_pos);
    /* Haptics are an audio signal the motor bytes never carry: their envelope goes on top, mostly
     * on the large motor, with some on the small one for texture. */
    int hap = haptic * 100 / 255;
    int hap_small = hap * 3 / 4;
    if (hap > out->large) out->large = (uint8_t)hap;
    if (hap_small > out->small) out->small = (uint8_t)hap_small;
}

static uint8_t to_byte(uint8_t pct)
{
    return (uint8_t)((pct > 100 ? 100 : pct) * 255 / 100);
}

size_t pad_rumble_packet(const pad_driver_t *drv, const pad_rumble_t *r, uint8_t seq, uint8_t out[PAD_RUMBLE_MAX])
{
    if (!drv || !r || !out) return 0;
    memset(out, 0, PAD_RUMBLE_MAX);

    if (drv->flags & PADDRV_GIP) {
        /* xone's gip_send_rumble: all four motors, held until the next packet */
        const uint8_t gip[13] = { 0x09, 0x00, seq, 0x09, 0x00, 0x0f, r->l2, r->r2, r->large, r->small, 0xff, 0x00, 0xeb };
        memcpy(out, gip, sizeof(gip));
        return sizeof(gip);
    }
    /* A pad that takes the XInput player-LED command on its OUT endpoint takes the rumble command
     * there too. The Xbox 360 wireless receiver wraps its commands differently and is left out. */
    if (drv->type == CTRL_XBOX_XINPUT && (drv->flags & PADDRV_XINPUT_LED_OUT)) {
        out[1] = 0x08;
        out[3] = to_byte(r->large);
        out[4] = to_byte(r->small);
        return 8;
    }
    if (drv->type == CTRL_SONY_DS4) {
        /* Output report 0x05 as Linux's hid-sony sends it on USB. Only the rumble bit is set, so
         * the light bar keeps its colour. */
        out[0] = 0x05;
        out[1] = 0x01;
        out[4] = to_byte(r->small);
        out[5] = to_byte(r->large);
        return 32;
    }
    return 0;
}
