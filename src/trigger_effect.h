#ifndef TRIGGER_EFFECT_H
#define TRIGGER_EFFECT_H

#include <stdint.h>

/* One DualSense adaptive-trigger effect as the kernel stores it: mode byte, then 10 parameters */
#define TRIGGER_EFFECT_LEN 11

/* Xbox trigger motor level (0-100) that stands in for `effect` with the trigger pressed to `pos`
 * (0-255): a light buzz where the DualSense would resist, a stronger one where it would vibrate. */
uint8_t trigger_effect_level(const uint8_t effect[TRIGGER_EFFECT_LEN], uint8_t pos);

#endif /* TRIGGER_EFFECT_H */
