# Third-party components

## Realtek Bluetooth firmware

Release builds embed `rtl_bt/rtl8761bu_fw.bin` and `rtl_bt/rtl8761bu_config.bin` from [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git). OmniPad uploads them, unchanged, to RTL8761B USB Bluetooth adapters. They are not part of this repository; `tools/get-bt-firmware.sh` downloads them. Their licence, as linux-firmware ships it:

```
Copyright (c) 2010, Realtek Semiconductor Corporation
All rights reserved.

Redistribution.  Redistribution and use in binary form, without
modification, are permitted provided that the following conditions are
met:

* Redistributions must reproduce the above copyright notice and the
  following disclaimer in the documentation and/or other materials
  provided with the distribution.
* Neither the name of Realtek Semiconductor Corporation nor the names of its
  suppliers may be used to endorse or promote products derived from this
  software without specific prior written permission.
* No reverse engineering, decompilation, or disassembly of this software
  is permitted.

Limited patent license. Realtek Semiconductor Corporation grants a world-wide,
royalty-free, non-exclusive license under patents it now or hereafter
owns or controls to make, have made, use, import, offer to sell and
sell ("Utilize") this software, but solely to the extent that any
such patent is necessary to Utilize the software alone, or in
combination with an operating system licensed under an approved Open
Source license as listed by the Open Source Initiative at
http://opensource.org/licenses.  The patent license shall not apply to
any other combinations which include this software.  No hardware per
se is licensed hereunder.

DISCLAIMER.  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING,
BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS
OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
DAMAGE.
```

## Media tab icon

The controller glyph in `assets/launcher/icon0.png`, in `assets/icon128.png` (the PLK Payload Manager icon) and in the favicon of `web/index.html` is "sports_esports" from [Material Symbols](https://github.com/google/material-design-icons) by Google, under the Apache License 2.0.

## Bluetooth host

`src/bt/` comes from AnyPad-PS5 (GPL-3.0-or-later). See [src/bt/README.md](../src/bt/README.md).

## Xbox Wireless Adapter driver

`src/xbox_dongle.c` ports the adapter's bring-up and pairing from [xone](https://github.com/medusalix/xone) (`transport/mt76.c`, `transport/dongle.c`, `transport/mt76_defs.h`), Copyright (C) 2021 Severin von Wnuck-Lipinski, GPL-2.0-or-later. Its register definitions come from the Linux mt76 driver by Felix Fietkau, Lorenzo Bianconi and Stanislaw Gruszka. The GIP handshake follows [xow](https://github.com/medusalix/xow) by the same author, GPL-2.0-or-later. OmniPad uses them under GPL-3.0.

The adapter firmware, `FW_ACC_00U.bin`, is Microsoft's and is not part of OmniPad. Users copy it to the console from their own Windows driver package.

The controller authentication handshake in `src/xbox_dongle.c` ports xone's `auth/auth.c` (Copyright (C) 2023 Severin von Wnuck-Lipinski, GPL-2.0-or-later), used under GPL-3.0. It needs no Microsoft keys: the controller holds the secret, our side only runs public crypto.

## P-256 (ECDH) — p256-m

`src/p256-m.c` and `src/p256-m.h` are [p256-m](https://github.com/mpg/p256-m) by Manuel Pégourié-Gonnard, a self-contained constant-time P-256 implementation, under the Apache License 2.0. They are used unmodified to perform the ephemeral ECDH key exchange of the Xbox controller authentication handshake. `src/gip_crypto.c` (SHA-256/HMAC/PRF) and `src/gip_rng.c` are OmniPad's own code.
