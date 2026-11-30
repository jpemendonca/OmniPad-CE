#ifndef PS5_VPAD_H
#define PS5_VPAD_H

#include "pad_types.h"
#include "trigger_effect.h"
#include <stdint.h>

typedef enum {
    VP_FREE = 0,
    VP_QUEUED,
    VP_PENDING,
    VP_READY,
    VP_FAILED
} vpad_status_t;

typedef struct {
    vpad_status_t   status;
    int32_t         handle;
    int32_t         alt_handle;
    uint64_t        device_id;
    int32_t         user_id;
    pad_conn_type_t conn_type;
    char            name[64];
    uint8_t         battery_level;
    uint8_t         battery_charging;
    uint8_t         battery_known;
    uint32_t        packets_injected;
    long            connected_time;
    long            last_update_time;
    uint32_t        last_raw_buttons; /* its buttons before the rules of remap.c */
    pad_state_t     last_input;       /* last controller report, also before the slot is ready */
    long            last_input_time;  /* 0 if nothing arrived yet */
    uint32_t        inputs_received;  /* reports since the slot was added */
} vpad_slot_info_t;

int vpad_init(void);
void vpad_poll(long now);
int vpad_add(int slot, pad_conn_type_t type, const char *name);
void vpad_remove(int slot);
int vpad_is_live(int slot);
int vpad_slot_is_free(int slot);
void vpad_update(int slot, const pad_state_t *st);
/* Buttons pressed since the last call, before the rules of remap.c: a quick tap can fall between
 * two reads of the dashboard, which needs it to map buttons. */
uint32_t vpad_take_raw_seen(int slot);
#define VPAD_REMOTE_LEN 64
/* What the system set on a ready slot (scePadVirtualDeviceGetRemoteSetting); 0 if it can't be read */
int vpad_read_remote(int slot, uint8_t out[VPAD_REMOTE_LEN]);
typedef struct {
    uint8_t large, small;                       /* motors, 0-255 */
    uint8_t l2_effect[TRIGGER_EFFECT_LEN];      /* adaptive-trigger effects */
    uint8_t r2_effect[TRIGGER_EFFECT_LEN];
} vpad_feedback_t;
/* The game's vibration and trigger effects on a ready slot; 0 if they can't be read */
int vpad_get_feedback(int slot, vpad_feedback_t *out);
void vpad_get_slot_info(int slot, vpad_slot_info_t *out);
void vpad_press_ps_button(int slot);
int vpad_rebind_user(int slot, int32_t user_id);
void vpad_cleanup_all(void);

#endif /* PS5_VPAD_H */
