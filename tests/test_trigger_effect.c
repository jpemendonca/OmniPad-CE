/* Trigger effects to Xbox trigger motor levels (src/trigger_effect.h). The effects are the ones GTA 6
 * set while driving (PS5, 30 Nov). */
#include "trigger_effect.h"

#include <stdio.h>

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* zone n spans positions n*25.6 .. (n+1)*25.6 */
#define ZONE_POS(n) ((uint8_t)((n) * 256 / 10 + 5))

static void test_level_off_isZero(void)
{
    /* arrange */
    const uint8_t off[TRIGGER_EFFECT_LEN] = { 0x05 };

    /* act */
    uint8_t level = trigger_effect_level(off, 255);

    /* assert */
    CHECK(level == 0, "an effect that is off leaves the motor still, got %u", level);
}

static void test_level_feedbackFromHalfway_buzzesOnlyPastHalfway(void)
{
    /* arrange: "21 e0 03 00 80 24": zones 5-9, strength 1 */
    const uint8_t fx[TRIGGER_EFFECT_LEN] = { 0x21, 0xe0, 0x03, 0x00, 0x80, 0x24 };

    /* act */
    uint8_t before = trigger_effect_level(fx, ZONE_POS(4));
    uint8_t after = trigger_effect_level(fx, ZONE_POS(5));

    /* assert */
    CHECK(before == 0, "no buzz before the resisting zone, got %u", before);
    CHECK(after > 0 && after <= 35, "a light buzz inside it, got %u", after);
}

static void test_level_feedbackStrength_growsWithStrength(void)
{
    /* arrange: "21 f8 03 00 22 52 09": zones 3-9, strengths 0..2 */
    const uint8_t fx[TRIGGER_EFFECT_LEN] = { 0x21, 0xf8, 0x03, 0x00, 0x22, 0x52, 0x09 };

    /* act */
    uint8_t zone3 = trigger_effect_level(fx, ZONE_POS(3));
    uint8_t zone5 = trigger_effect_level(fx, ZONE_POS(5));

    /* assert */
    CHECK(zone5 > zone3, "a stronger zone buzzes harder: zone 3 %u, zone 5 %u", zone3, zone5);
}

static void test_level_restingFinger_isZero(void)
{
    /* arrange: "21 ff 03": every zone, strength 0 */
    const uint8_t fx[TRIGGER_EFFECT_LEN] = { 0x21, 0xff, 0x03 };

    /* act */
    uint8_t rest = trigger_effect_level(fx, 0);
    uint8_t pressed = trigger_effect_level(fx, 128);

    /* assert */
    CHECK(rest == 0, "a released trigger stays still, got %u", rest);
    CHECK(pressed > 0, "a pressed one buzzes, got %u", pressed);
}

static void test_level_weapon_givesWayPastEndZone(void)
{
    /* arrange: start zone 2, end zone 6, strength 7 */
    const uint8_t fx[TRIGGER_EFFECT_LEN] = { 0x25, 0x44, 0x00, 0x07 };

    /* act */
    uint8_t inside = trigger_effect_level(fx, ZONE_POS(4));
    uint8_t past = trigger_effect_level(fx, ZONE_POS(7));

    /* assert */
    CHECK(inside > 0, "resists between start and end, got %u", inside);
    CHECK(past == 0, "gives way past the end, got %u", past);
}

static void test_level_vibration_isStrongerThanResistance(void)
{
    /* arrange: every zone at amplitude 7, and every zone at strength 7 */
    const uint8_t vib[TRIGGER_EFFECT_LEN] = { 0x26, 0xff, 0x03, 0xff, 0xff, 0xff, 0x3f, 0, 0, 0x10 };
    const uint8_t res[TRIGGER_EFFECT_LEN] = { 0x21, 0xff, 0x03, 0xff, 0xff, 0xff, 0x3f };

    /* act */
    uint8_t v = trigger_effect_level(vib, 200);
    uint8_t r = trigger_effect_level(res, 200);

    /* assert */
    CHECK(v == 100, "full vibration runs the motor at 100, got %u", v);
    CHECK(r < v, "resistance stays a lighter buzz: %u vs %u", r, v);
}

int main(void)
{
    test_level_off_isZero();
    test_level_feedbackFromHalfway_buzzesOnlyPastHalfway();
    test_level_feedbackStrength_growsWithStrength();
    test_level_restingFinger_isZero();
    test_level_weapon_givesWayPastEndZone();
    test_level_vibration_isStrongerThanResistance();
    printf("test_trigger_effect: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
