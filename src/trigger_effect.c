#include "trigger_effect.h"

/* Modes and layouts as libScePad builds them (scePadSetTriggerEffect, +0x5bd0 on FW 11.40). Travel is
 * split into 10 zones; most modes carry a 16-bit zone mask in bytes 1-2. */
enum {
    MODE_OFF = 0x05,
    MODE_RESIST_RAW = 0x01,     /* 1: start position, 2: force */
    MODE_SECTION_RAW = 0x02,    /* 1: start position, 2: end position */
    MODE_VIBRATE_RAW = 0x06,    /* 1: frequency, 2: amplitude, 3: start position */
    MODE_FEEDBACK = 0x21,       /* zones, 3-6: 3-bit strength per zone */
    MODE_SLOPE = 0x22,          /* start and end zone, 3: strength (bits 0-2) */
    MODE_GALLOP = 0x23,         /* start and end zone, 3: timing, 4: frequency */
    MODE_WEAPON = 0x25,         /* start and end zone, 3: strength */
    MODE_VIBRATION = 0x26,      /* zones, 3-6: 3-bit amplitude per zone, 9: frequency */
    MODE_MACHINE = 0x27,        /* start and end zone, 3: amplitudes A (bits 0-2) and B (bits 3-5) */
};

#define ZONES        10
#define REST_POS     8      /* below this the finger only rests on the trigger */
#define RESIST_MIN   10
#define RESIST_MAX   35
#define VIBRATE_MIN  25
#define VIBRATE_MAX  100

static uint8_t resist(unsigned strength7)
{
    return (uint8_t)(RESIST_MIN + (RESIST_MAX - RESIST_MIN) * (strength7 & 7) / 7);
}

static uint8_t vibrate(unsigned amplitude7)
{
    return (uint8_t)(VIBRATE_MIN + (VIBRATE_MAX - VIBRATE_MIN) * (amplitude7 & 7) / 7);
}

/* Lowest and highest zone set in a start/end mask; 0 if the mask is empty */
static int zone_span(unsigned mask, int *first, int *last)
{
    mask &= (1u << ZONES) - 1;
    if (!mask) return 0;
    *first = __builtin_ctz(mask);
    *last = 31 - __builtin_clz(mask);
    return 1;
}

uint8_t trigger_effect_level(const uint8_t e[TRIGGER_EFFECT_LEN], uint8_t pos)
{
    if (pos < REST_POS) return 0;
    const int zone = pos * ZONES / 256;
    const unsigned mask = (unsigned)e[1] | (unsigned)e[2] << 8;
    const uint32_t packed = (uint32_t)e[3] | (uint32_t)e[4] << 8 | (uint32_t)e[5] << 16 | (uint32_t)e[6] << 24;
    const unsigned in_zone = mask >> zone & 1;
    int first, last;

    switch (e[0]) {
    case MODE_FEEDBACK:
        return in_zone ? resist(packed >> (3 * zone)) : 0;
    case MODE_VIBRATION:
        return in_zone ? vibrate(packed >> (3 * zone)) : 0;
    case MODE_WEAPON:
    case MODE_SLOPE:
        /* Resistance builds from the start zone and gives way past the end zone */
        return zone_span(mask, &first, &last) && zone >= first && zone < last ? resist(e[3]) : 0;
    case MODE_MACHINE: {
        unsigned a = e[3] & 7, b = e[3] >> 3 & 7;
        return zone_span(mask, &first, &last) && zone >= first && zone <= last ? vibrate(a > b ? a : b) : 0;
    }
    case MODE_GALLOP:
        return zone_span(mask, &first, &last) && zone >= first && zone <= last ? vibrate(4) : 0;
    case MODE_RESIST_RAW:
        return pos >= e[1] && e[2] ? (uint8_t)(RESIST_MIN + (RESIST_MAX - RESIST_MIN) * e[2] / 255) : 0;
    case MODE_SECTION_RAW:
        return pos >= e[1] && pos <= e[2] ? resist(4) : 0;
    case MODE_VIBRATE_RAW:
        return pos >= e[3] && e[2] ? (uint8_t)(VIBRATE_MIN + (VIBRATE_MAX - VIBRATE_MIN) * e[2] / 255) : 0;
    case MODE_OFF:
    default:
        return 0;
    }
}
