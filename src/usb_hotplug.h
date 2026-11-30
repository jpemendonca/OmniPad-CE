#ifndef USB_HOTPLUG_H
#define USB_HOTPLUG_H

#include <stdint.h>

int usb_hotplug_init(void);
void usb_hotplug_poll(long now);
void usb_hotplug_cleanup(void);

/* VID:PID of the USB device in a slot, known from the moment it is claimed; 0 if the slot has none */
int usb_hotplug_slot_ids(int slot, uint16_t *vid, uint16_t *pid);

/* How long the slot's USB pad may stay silent before its virtual pad is released; 0 = never */
long usb_hotplug_idle_release_ms(int slot);

/* Dashboard rumble test: run the motors of the slot's USB pad at `large`/`small` (0-100) for `ms`.
 * Returns 0 if the slot has no USB pad that OmniPad can make rumble. */
int usb_hotplug_test_rumble(int slot, int large, int small, int ms);

#endif /* USB_HOTPLUG_H */
