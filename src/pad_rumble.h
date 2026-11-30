#ifndef PAD_RUMBLE_H
#define PAD_RUMBLE_H

/* What a pad's motors should do, and the packet that tells a USB pad so.
 *
 * The game's vibration, its trigger effects and the DualSense-haptics envelope are mixed into one
 * set of motor levels here, so every connection type plays the same thing. */

#include "pad_drivers.h"
#include "trigger_effect.h"

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint8_t large, small;   /* low- and high-frequency motors, 0-100 */
    uint8_t l2, r2;         /* trigger motors, 0-100; pads without them ignore these */
} pad_rumble_t;

/* What a rumble test found on a slot */
#define PAD_RUMBLE_NONE     0   /* no pad there that OmniPad can make rumble */
#define PAD_RUMBLE_MOTORS   1   /* the two motors */
#define PAD_RUMBLE_TRIGGERS 2   /* the two motors and the trigger motors */

/* Longest packet pad_rumble_packet writes */
#define PAD_RUMBLE_MAX 32

/* Mix the game's motor bytes (0-255), its trigger effects with the triggers pressed to l2_pos and
 * r2_pos (0-255), and the haptics envelope (0-255, 0 when off) into `out`. */
void pad_rumble_mix(uint8_t large, uint8_t small,
                    const uint8_t l2_effect[TRIGGER_EFFECT_LEN], const uint8_t r2_effect[TRIGGER_EFFECT_LEN],
                    uint8_t l2_pos, uint8_t r2_pos, uint8_t haptic, pad_rumble_t *out);

/* Write the packet that sets `r` on a USB pad of this driver, for its OUT endpoint. `seq` is the
 * GIP sequence number, unused by the others. Returns its length, or 0 for a pad OmniPad cannot
 * make rumble. */
size_t pad_rumble_packet(const pad_driver_t *drv, const pad_rumble_t *r, uint8_t seq, uint8_t out[PAD_RUMBLE_MAX]);

#endif /* PAD_RUMBLE_H */
