#ifndef XBOX_DONGLE_H
#define XBOX_DONGLE_H

/* Microsoft's Xbox Wireless Adapter (045e:02e6 and its later models). A MediaTek MT76 radio that
 * runs Microsoft's firmware and speaks GIP to up to 16 Xbox pads. A thread finds the adapter, loads
 * the firmware the user copied to the console, brings the radio up and gives each pad a virtual
 * DualSense slot. The chip and pairing logic follow the xone Linux driver (GPL-2.0-or-later). */

int xbox_dongle_init(void);
void xbox_dongle_cleanup(void);

/* 1 while the adapter thread holds this /dev/ugenX.Y, so the USB pad probe leaves it alone */
int xbox_dongle_owns(const char *dev_path);

/* Runs the motors of the Xbox pad on virtual slot `vslot` at 0-100 for `ms` ms, over whatever the game
 * asks; 0 if no Xbox pad is on that slot */
int xbox_dongle_test_rumble(int vslot, int large, int small, int ms);

#endif /* XBOX_DONGLE_H */
