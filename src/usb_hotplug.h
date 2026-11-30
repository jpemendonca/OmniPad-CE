#ifndef USB_HOTPLUG_H
#define USB_HOTPLUG_H

#include "pad_rumble.h"

#include <stdint.h>

int usb_hotplug_init(void);
void usb_hotplug_poll(long now);
void usb_hotplug_cleanup(void);

/* VID:PID of the USB device in a slot, known from the moment it is claimed; 0 if the slot has none */
int usb_hotplug_slot_ids(int slot, uint16_t *vid, uint16_t *pid);

/* How long the slot's USB pad may stay silent before its virtual pad is released; 0 = never */
long usb_hotplug_idle_release_ms(int slot);

/* Arm or disarm the jack-audio probe: the next Xbox pad plugged in on a cable has its audio
 * endpoints tried, and the result goes to the log. */
void usb_hotplug_set_audio_probe(int on);

/* How many connected USB pads take rumble */
int usb_hotplug_rumble_pads(void);

/* Dashboard rumble test: run the motors of the slot's USB pad at `levels` for `ms`. Returns
 * PAD_RUMBLE_NONE, PAD_RUMBLE_MOTORS or PAD_RUMBLE_TRIGGERS: what that pad can play. */
int usb_hotplug_test_rumble(int slot, const pad_rumble_t *levels, int ms);

#endif /* USB_HOTPLUG_H */
