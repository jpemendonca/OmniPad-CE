#ifndef XBOX_DONGLE_H
#define XBOX_DONGLE_H

/* Microsoft's Xbox Wireless Adapter (045e:02e6 and its later models). A MediaTek MT76 radio that
 * runs Microsoft's firmware and speaks GIP to up to 16 Xbox pads. A thread finds the adapter, loads
 * the firmware the user copied to the console, brings the radio up and gives each pad a virtual
 * DualSense slot. The chip and pairing logic follow the xone Linux driver (GPL-2.0-or-later). */

#include "pad_rumble.h"

int xbox_dongle_init(void);
void xbox_dongle_cleanup(void);

/* 1 while the adapter thread holds this /dev/ugenX.Y, so the USB pad probe leaves it alone */
int xbox_dongle_owns(const char *dev_path);

/* Dashboard rumble test: run the motors of the Xbox pad on virtual slot `vslot` at `levels` for
 * `ms`. Returns PAD_RUMBLE_TRIGGERS, or PAD_RUMBLE_NONE if no Xbox pad is on that slot. */
int xbox_dongle_test_rumble(int vslot, const pad_rumble_t *levels, int ms);

/* Route audio to an Xbox controller's 3.5mm jack. The controller only exposes its audio when the
 * pad is authenticated, so turning this on also runs the (secret-free) GIP auth handshake.
 * mode: 0 off, 1 haptics (DualSense haptic PCM), 2 game audio, 3 both (the default). Nothing is
 * read or streamed until something is plugged into a pad's jack. */
void xbox_dongle_set_audio_mode(int mode);
int  xbox_dongle_audio_mode(void);
/* 1 while jack audio has a source selected or the test sound plays: pads are then authenticated */
int  xbox_dongle_audio_enabled(void);
/* Jack audio for a pad on a USB cable: take `frames` frames of 48 kHz stereo S16 from what the
 * adapter's thread mixed ahead. Silence fills what is missing. Returns the frames that were ready.
 * One USB reader at a time. */
int  xbox_dongle_usb_audio_read(int16_t *dst, int frames);
void xbox_dongle_set_haptic_level(int pct);  /* haptics volume at the jack, 0-100 % */
int  xbox_dongle_haptic_level(void);
void xbox_dongle_set_game_level(int pct);    /* game-audio volume at the jack, 0-100 % */
int  xbox_dongle_game_level(void);
void xbox_dongle_audio_save(void);           /* keep mode and volumes across restarts */
void xbox_dongle_test_tone(int ms);       /* play a 440 Hz test tone out the jack for `ms` ms */
int  xbox_dongle_headset_detected(void);  /* 1 if an authenticated pad exposed a headset client */
int  xbox_dongle_headset_streaming(void); /* 1 if audio is being streamed to a jack */

#endif /* XBOX_DONGLE_H */
