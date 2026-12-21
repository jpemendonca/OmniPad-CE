#ifndef REMAP_H
#define REMAP_H

#include "pad_types.h"

/* Button remapping, per controller model. With no rules for a model its state passes untouched,
 * so a user who configures nothing runs the same code path as before. */

#define REMAP_MAX_PADS  16
#define REMAP_MAX_RULES 8

/* Direction codes for touchpad swipe gestures */
#define SWIPE_NONE  0
#define SWIPE_UP    1
#define SWIPE_DOWN  2
#define SWIPE_LEFT  3
#define SWIPE_RIGHT 4

/* Control used with the swipe trigger button */
#define SWIPE_AXIS_DPAD  0
#define SWIPE_AXIS_LEFT  1
#define SWIPE_AXIS_RIGHT 2

/* Per-slot runtime state for touchpad swipe gestures and tap-vs-hold */
typedef struct {
    int      held;
    int      used;
    uint8_t  last_dir;
    uint8_t  swipe_dir;
    uint8_t  touch_id;
    long     swipe_start_ms;
    long     tap_end_ms;
    uint32_t tap_btn;
} remap_swipe_state_t;

/* Loads the rules from path and remembers it for saving. A missing file means no rules. */
void remap_init(const char *path);

/* True once any model has rules. Call before remap_apply, so the state is only copied when needed. */
int  remap_active(void);

/* Applies the rules of st's vid:pid to its buttons, triggers and stick dead zones. */
void remap_apply(pad_state_t *st);

/* Resets per-slot swipe runtime state (on connect or disconnect). */
void remap_swipe_reset(remap_swipe_state_t *sw);

/* Updates swipe/tap-vs-hold state on a new controller report for st's vid:pid.
 * When a swipe trigger button is configured, suppresses it until release (sending a brief tap
 * if no swipe happened) and suppresses the direction input used to trigger the swipe. */
void remap_swipe_input(pad_state_t *st, remap_swipe_state_t *sw, long now_ms);

/* Applies any active swipe animation or brief tap onto the outgoing report frame at 250 Hz.
 * Returns the active swipe direction (SWIPE_NONE..SWIPE_RIGHT). */
int  remap_swipe_frame(remap_swipe_state_t *sw, long now_ms, uint32_t *buttons,
                       uint8_t *touch_down, uint16_t *touch_x, uint16_t *touch_y, uint8_t *touch_id);

/* Sets a model's rules, as "l3+r3=touchpad,create=square,deadzone_right=12,swipe_btn=create",
 * and saves them; "" clears them. "r2=none" turns a button off. A dead zone is a percent of
 * the stick's travel, from 0 to 99.
 * Returns 0 and changes nothing if the text is not understood or there is no room. */
int  remap_set(uint16_t vid, uint16_t pid, const char *rules);

/* Writes every model's rules as {"pads":[{"vid":1,"pid":2,"rules":"..."}]}. Returns the length. */
int  remap_json(char *out, int n);

#endif /* REMAP_H */
