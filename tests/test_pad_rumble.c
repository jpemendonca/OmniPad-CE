/* What a pad's motors are told: the mix of game vibration and haptics, and each USB packet. */
#include "pad_rumble.h"

#include <stdio.h>
#include <string.h>

static int g_checks, g_failures;

#define CHECK(cond, ...) do { \
    g_checks++; \
    if (!(cond)) { g_failures++; printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

static const uint8_t k_no_effect[TRIGGER_EFFECT_LEN] = { 0 };

static void test_pad_rumble_mix_gameVibrationOnly_scalesTo100(void)
{
    /* arrange */
    pad_rumble_t r;

    /* act */
    pad_rumble_mix(255, 128, k_no_effect, k_no_effect, 0, 0, 0, &r);

    /* assert */
    CHECK(r.large == 100, "a full large motor is 100, got %d", r.large);
    CHECK(r.small == 50, "a half small motor is 50, got %d", r.small);
    CHECK(r.l2 == 0 && r.r2 == 0, "no trigger effect leaves the trigger motors off, got %d %d", r.l2, r.r2);
}

static void test_pad_rumble_mix_hapticsAboveVibration_takesTheHaptics(void)
{
    /* arrange */
    pad_rumble_t r;

    /* act */
    pad_rumble_mix(51, 0, k_no_effect, k_no_effect, 0, 0, 255, &r);

    /* assert */
    CHECK(r.large == 100, "full haptics win over a weak large motor, got %d", r.large);
    CHECK(r.small == 75, "three quarters of the haptics reach the small motor, got %d", r.small);
}

static void test_pad_rumble_mix_hapticsBelowVibration_keepsTheVibration(void)
{
    /* arrange */
    pad_rumble_t r;

    /* act */
    pad_rumble_mix(255, 255, k_no_effect, k_no_effect, 0, 0, 51, &r);

    /* assert */
    CHECK(r.large == 100 && r.small == 100, "weak haptics do not lower the game's vibration, got %d %d", r.large, r.small);
}

static void test_pad_rumble_packet_gipPad_sendsXonesRumble(void)
{
    /* arrange */
    const pad_driver_t *drv = pad_driver_lookup(0x045e, 0x0b12);
    const pad_rumble_t r = { .large = 80, .small = 40, .l2 = 10, .r2 = 20 };
    const uint8_t want[13] = { 0x09, 0x00, 0x07, 0x09, 0x00, 0x0f, 10, 20, 80, 40, 0xff, 0x00, 0xeb };
    uint8_t out[PAD_RUMBLE_MAX];

    /* act */
    size_t n = pad_rumble_packet(drv, &r, 0x07, out);

    /* assert */
    CHECK(n == sizeof(want), "a Series pad gets the 13-byte GIP rumble, got %zu bytes", n);
    CHECK(memcmp(out, want, sizeof(want)) == 0, "the GIP rumble carries the sequence and all four motors");
}

static void test_pad_rumble_packet_xinputPad_sendsBothMotors(void)
{
    /* arrange */
    const pad_driver_t *drv = pad_driver_lookup(0x045e, 0x028e);
    const pad_rumble_t r = { .large = 100, .small = 20, .l2 = 50, .r2 = 50 };
    const uint8_t want[8] = { 0x00, 0x08, 0x00, 255, 51, 0x00, 0x00, 0x00 };
    uint8_t out[PAD_RUMBLE_MAX];

    /* act */
    size_t n = pad_rumble_packet(drv, &r, 0, out);

    /* assert */
    CHECK(n == sizeof(want), "an Xbox 360 pad gets the 8-byte XInput rumble, got %zu bytes", n);
    CHECK(memcmp(out, want, sizeof(want)) == 0, "the XInput rumble carries the two motors as bytes and no triggers");
}

static void test_pad_rumble_packet_unknownXinputClone_sendsXinputRumble(void)
{
    /* arrange */
    const pad_driver_t *drv = pad_driver_for_xinput_class(0xbeef, 0x0001);
    const pad_rumble_t r = { .large = 100, .small = 100 };
    uint8_t out[PAD_RUMBLE_MAX];

    /* act */
    size_t n = pad_rumble_packet(drv, &r, 0, out);

    /* assert */
    CHECK(n == 8 && out[1] == 0x08, "a pad known only by its XInput interface rumbles too, got %zu bytes", n);
}

static void test_pad_rumble_packet_ds4_setsOnlyTheRumbleBit(void)
{
    /* arrange */
    const pad_driver_t *drv = pad_driver_lookup(0x054c, 0x09cc);
    const pad_rumble_t r = { .large = 100, .small = 20 };
    uint8_t out[PAD_RUMBLE_MAX];

    /* act */
    size_t n = pad_rumble_packet(drv, &r, 0, out);

    /* assert */
    CHECK(n == 32, "a DualShock 4 gets a 32-byte output report, got %zu bytes", n);
    CHECK(out[0] == 0x05 && out[1] == 0x01, "it is report 0x05 with only the rumble bit, got %02x %02x", out[0], out[1]);
    CHECK(out[4] == 51 && out[5] == 255, "the weak motor is byte 4 and the strong one byte 5, got %d %d", out[4], out[5]);
    CHECK(out[6] == 0 && out[7] == 0 && out[8] == 0, "the light bar bytes stay untouched");
}

static void test_pad_rumble_packet_padWithoutRumble_returns0(void)
{
    /* arrange */
    const pad_rumble_t r = { .large = 100, .small = 100 };
    uint8_t out[PAD_RUMBLE_MAX];

    /* act */
    size_t wireless360 = pad_rumble_packet(pad_driver_for_xinput_class(0x045e, 0x0719), &r, 0, out);
    size_t hid = pad_rumble_packet(pad_driver_lookup(0x0079, 0x0006), &r, 0, out);
    size_t sw = pad_rumble_packet(pad_driver_lookup(0x057e, 0x2009), &r, 0, out);

    /* assert */
    CHECK(wireless360 == 0, "the Xbox 360 wireless receiver gets no packet, got %zu bytes", wireless360);
    CHECK(hid == 0, "a generic HID pad gets no packet, got %zu bytes", hid);
    CHECK(sw == 0, "a Switch Pro on USB gets no packet, got %zu bytes", sw);
}

int main(void)
{
    test_pad_rumble_mix_gameVibrationOnly_scalesTo100();
    test_pad_rumble_mix_hapticsAboveVibration_takesTheHaptics();
    test_pad_rumble_mix_hapticsBelowVibration_keepsTheVibration();
    test_pad_rumble_packet_gipPad_sendsXonesRumble();
    test_pad_rumble_packet_xinputPad_sendsBothMotors();
    test_pad_rumble_packet_unknownXinputClone_sendsXinputRumble();
    test_pad_rumble_packet_ds4_setsOnlyTheRumbleBit();
    test_pad_rumble_packet_padWithoutRumble_returns0();
    printf("test_pad_rumble: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
