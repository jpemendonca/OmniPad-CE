#ifndef TRIGGER_FEEDBACK_H
#define TRIGGER_FEEDBACK_H

#include "pad_types.h"

/* Accept every physical controller. Neutral frames and LAN debug input have no feedback target. */
static inline int32_t trigger_feedback_target(const pad_state_t *input, uint64_t device_id)
{
    if (!device_id || device_id > INT32_MAX) return 0;
    if (input->conn_type != CONN_BLUETOOTH_CLASSIC && input->conn_type != CONN_BLUETOOTH_LE &&
        input->conn_type != CONN_USB_WIRED && input->conn_type != CONN_USB_DONGLE_24G) return 0;
    return (int32_t)device_id;
}

/* Called by the main loop only, after a normal frame was accepted for this device. */
void trigger_feedback_poll(int slot, int32_t id, long connected_at, long now, uint8_t l2, uint8_t r2);

/* Release the output reader when the virtual pad manager stops. */
void trigger_feedback_close(void);

#endif
