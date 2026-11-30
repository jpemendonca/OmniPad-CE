# SPECS.md

## Product

OmniPad CE runs as a payload on a jailbroken PS5 (FW 7.00 – 13.60). Third-party controllers become virtual DualSense pads in 3 slots, for players 2 to 4. Player 1 is the official DualSense, which the system handles.

In scope:
- USB pads and 2.4 GHz dongles, through one driver per model.
- Bluetooth pads through a separate USB Bluetooth adapter.
- A dashboard on port 8105, also reachable from a Media tab tile.
- PS5 notifications and dashboard in English, Portuguese, Spanish, French, German, Russian and Japanese, following the console's language. English when it has no translation.

Out of scope:
- The console's internal Bluetooth radio.
- Rumble, haptics and adaptive triggers on Bluetooth pads, the Switch Pro and generic HID pads.
- The touchpad as a surface (it is a single click).
- The microphone of a headset plugged into a pad.

## Architecture

One process, with these threads:

| Thread | Code | Does |
|---|---|---|
| main | `main.c` | 250 Hz loop: `vpad_poll` (slot state machine, input injection), `usb_hotplug_poll` (scan), `tcp_stream_poll`, stop flag |
| USB readers | `usb_hotplug.c` | One per claimed USB pad. Keeps one IN transfer queued, parses through its driver, calls `vpad_update` |
| Xbox adapter | `xbox_dongle.c` | Scans every 2 s for an Xbox Wireless Adapter, uploads its firmware, brings the radio up, pairs pads and maps them to slots |
| Bluetooth worker | `bt_adapter.c` | Scans every 2 s for an adapter, brings it up, runs the host (`src/bt/host.c`) with `host_poll` every 10 ms, maps host pads to slots |
| web | `web.c` | HTTP server for the dashboard and API |

Shared state goes through `ps5_vpad.c` (`g_vpad_mutex`) and small mutex-guarded structs (`g_bt.lock`). The vendored host is not thread-safe: only the Bluetooth worker calls it. Other threads leave requests (`pair_req`, `forget_req`) for the worker to pick up.

### Controllers

- USB: `pad_drivers.c` holds one entry per model: VID:PID, name, connection type, idle-release time, flags (`PADDRV_GIP`, `PADDRV_X360_KEEPALIVE`, `PADDRV_XINPUT_LED_OUT`) and parser. Pads with an XInput interface and no exact entry get a class driver. A new USB pad is a new table entry, not a change to shared code.
- Xbox Wireless Adapter: `xbox_dongle.c`, ported from xone. The firmware comes from the user (`/data/anypad/FW_ACC_00U.bin` or a USB drive root). Each pad's GIP input goes through the USB driver of its model (`pad_driver_lookup` on the vid:pid it announces), since the report is the same as on the cable. A chip that stops taking writes gets a USB reset, up to twice, before the user is told.
- Bluetooth: the host's profiles (`src/bt/bt_profiles.c`, `generic.c`) cover DualShock 4, DualSense, Switch Pro, single Joy-Cons, Wii U Pro and generic HID. A pad connects in one of two ways. In pairing mode, it is found by the background search or the Pair button. Once paired, it calls the adapter itself when PS is pressed.
- Joy-Cons: OmniPad takes them only as a pair, in `bt_adapter.c`, with the mapping in `joycon_join.c`. One alone gets no slot, so the console opens no profile screen, and a notification asks for the other. Once the pair's slot is live, a notification says to confirm the profile with B, since A is Circle. It stays in its default report (`profile_joycon_quiet`) and does not count as connected for the background search: on a CSR clone the commands that set up a second link hung while a Joy-Con streamed, and did not with nothing streaming (2026-11-08). When the other connects, the pair takes one slot as model `057e:2008`, and both start their full report. When one leaves, the slot goes and the other waits again. The notification asks for the sync button because a right Joy-Con that called back on a button press hung up 200 ms after encryption, 3 of 3 times, while pairing always worked. Motion is not sent yet.

### Bluetooth adapter

- Any USB device with an HCI interface (`E0/01/01`) is used, unless its vendor is MediaTek (`0e8d`) or Marvell (`1286`), the console's radio. The vendor is checked before any other request reaches the device.
- Bring-up sequence:
  1. HCI reset.
  2. Read the version.
  3. If the chip is a Realtek RTL8761B still on its ROM (subversion `0x8761`), load the linux-firmware patch (`bt_rtl.c`, vendor command `0xFC20`, 252-byte fragments).
  4. Reset again.
  5. Set the class of device and the name "OmniPad", turn on extended inquiry results, then `host_open`.
- Transport: the event endpoint (interrupt) and ACL (bulk) each keep one read queued. Events and ACL packets are rebuilt from their headers. Host commands go through a queue that respects the controller's command credits (Num_HCI_Command_Packets).
- Background search, with no pad connected: it searches all the time. With one connected, it looks for 3.84 s every 20 s. With every slot taken, it does not search.
- LE scan, needed while a stored LE pad is off: 30 ms every 60 ms with no pad connected or a search open, and 20 ms every 640 ms with a pad connected. During a search it takes turns with the Classic inquiry: 5.12 s of inquiry, 3 s of LE scan.
- Chip quirks: a CSR8510 clone (`0a12:0001` with a manufacturer other than `0x000A`) gets no background search and no LE scan while a pad is connected.
- Recovery: if the adapter locks up and is still on its node with the same ids, it gets a USB reset (`USB_DEVICEENUMERATE`), up to 2 times, before the user is asked to replug it.

## Data on the console

No network service or account is needed. The firmware is embedded at build time.

| Path on the PS5 | What |
|---|---|
| `/data/anypad/anypad.log` | Log, appended across runs. The path is kept from upstream. |
| `/data/anypad/omnipad.pid`, `/data/anypad/stop` | Single-instance control |
| `/data/anypad/omnipad_bt.db` | Bluetooth link keys. It is not PR 18's `pads.db`, whose keys belong to the internal radio. |
| `/data/anypad/maps/` | Per-pad Bluetooth profile settings |
| `/data/anypad/remap.txt` | Button rules per controller model, one `vvvv:pppp a+b=c,d=e` per line |
| `/user/app/OMNP00001/sce_sys/` | Media tab tile: `param.json` (category 65536, `deeplinkUri` `http://127.0.0.1:8105/start`) and `icon0.png` |

## Contracts

HTTP on port 8105 (`web.c`):

| Route | Does |
|---|---|
| `GET /` | Dashboard. `?tv=1` switches to the TV layout. |
| `GET /start` | The Media tab tile's page (`web/start.html`). Sent without `no-store`, so the browser can keep it. |
| `GET /omnipad.appcache` | AppCache manifest of `/start`: `CACHE: /start`, `NETWORK: *`, and a comment with the version and an FNV-1a hash of the page. Sent without `no-store`. |
| `GET /ping`, `GET /ping.gif` | `omnipad-ok` and a 1x1 GIF, with `Access-Control-Allow-Origin: *`. The start page asks both to learn that OmniPad is running. |
| `GET /api/state` | Version, console language (`lang`), uptime, per slot (status, name, conn, battery, charging, battery_known, vid/pid, buttons, raw_buttons (before the rules of `remap.c`), raw_seen (pressed since the last read, cleared by reading), sticks, triggers, counters, idle release), and `bt` (state, adapter, address, pairing_left, paired, pads) |
| `GET /api/status` | Older per-slot summary |
| `GET /api/log[?since=N]` | Up to 32 KB of the log. `X-Log-Offset` says where the next read starts. |
| `POST /api/pair?seconds=N` | Bluetooth search for N s. `0` stops it. |
| `POST /api/bt_forget` | Forget every paired Bluetooth pad |
| `GET /api/remap` | Button rules of every model: `{"pads":[{"vid","pid","rules"}]}` |
| `POST /api/remap?vid=N&pid=N&rules=l3%2Br3%3Dtouchpad` | Replace a model's rules, `rules=` empty clears them. `400` if not understood. |
| `POST /api/press_ps?slot=N` | Simulate PS on a slot |
| `POST /api/disconnect?slot=N` | Free a slot; `-1` frees all |
| `POST /api/exit` | Stop the payload |

Rest mode (`rest.c`): any thread calls `rest_signal`. Everything that touches the system checks `rest_quiet()` first, and `main.c` releases every slot when `rest_take_resume()` fires.

Notifications (`notify_ps5`, text through `ui_text`): started (with the IP), pad connected/disconnected (player = slot + 2), adapter ready or failed. Portuguese when the system language is 7 or 17, English otherwise.

## Tests

The policy is to test the main path only.
- Host tests (`make test`) cover the logic the main path depends on that runs without a PS5: report parsers and drivers, the virtual pad ABI, Realtek firmware selection, the SDP server, and the Bluetooth host over a simulated adapter.
- `tests/test_bt_sim.c` runs the real host (`src/bt/`) and the real command queue (`src/bt_sched.c`) over a fake chip on a fake clock, with a stored DS4 and Xbox. The chip has the habits seen on the PS5: it drops a command that arrives early, a clone hangs on a command sent while a pad reports, an Xbox subscribed before its values are read stays silent, and a scan or search takes reports from a pad.
- A Bluetooth bug seen on the PS5 goes into that chip and into the list in `tools/check_tests_catch_bugs.py`, which puts each bug back into a copy of the code and fails if the simulator does not notice (`make check-tests`).
- Recordings: `tools/record_pads.py` walks the maintainer through every button, both sticks and both triggers of one controller on the PS5, and saves its raw reports with what each decoded to in `tests/captures/`. `tests/test_captures.c` replays them through this build's parsers and fails if any report decodes differently. A change meant to alter a recorded controller is checked on the PS5, then refreshed with `./build/test_captures --update`. Recordings cover the parsers and the drivers, not the console side: the virtual pad, its handle and the profile screen still need the PS5. Bluetooth pads on the generic profile are skipped, since their HID descriptor is not recorded. Nintendo sticks are not compared: the profile learns where they rest when the pad connects, before the recording starts.
- The simulator shows the host does not repeat what real chips were seen to punish. It says nothing about a chip nobody has tried: only the PS5 does. `tools/check_pads.py` measures reports/s on the console against the reference table.
- New tests are added only for logic on the main path, or for a bug that broke it.
- Hardware behaviour is validated by the maintainer on a PS5. Commit messages and release notes say which parts were validated where.

Reference for checking working controllers on the PS5, measured from `/api/state` while moving the sticks:

| Controller | Link | Adapter | Reports/s | Injections/s | Measured |
|---|---|---|---|---|---|
| DualShock 4 | Bluetooth | CSR8510 clone (Baseus) | 97 | 240 | 2026-11-02 |
| DualShock 4 | USB | 8BitDo USB Wireless Adapter 2 (`054c:05c4`) | 125 | 241 | 2026-11-05 |

The 8BitDo Ultimate 2C has no row: it reports only when something changes, so its rate follows the hands. Add a row when a controller gets its first measurement. `tools/check_pads.py` reads this table, so keep its columns.

## Secrets and config

There are none. No `.env`, keys or accounts. The only external input is the Realtek firmware, which `tools/get-bt-firmware.sh` downloads into `firmware/` (gitignored). The build embeds it when it is present.

## Releases

GitHub releases on `jpemendonca/OmniPad-CE`. Assets: `OmniPad-CE.elf` and the Realtek licence file. A release is published only on the maintainer's explicit request. The steps are in `AGENTS.md`.

## Decisions

- **2026-12-01: jack audio for an Xbox pad on a cable, and `gip_host.c`.** The authentication handshake, the reassembly of chunked packets and the headset negotiation left `xbox_dongle.c` for `gip_host.c`: a link that only needs a way to send a packet, used by the adapter and by the USB readers. Learned on the PS5 (FW 11.40, Series pad):
  - A pad on a cable carries audio on interface 1, alternate setting 1: isochronous OUT `0x03` (228 bytes) and IN `0x83`. The console's `ugen` takes `USB_SET_ALTINTERFACE` and isochronous transfers. The setting must be chosen before `USB_FS_INIT`, and the kernel reads one buffer pointer per frame.
  - A transfer is 8 packets of 1 ms, each a GIP audio-samples packet with 192 bytes of 48 kHz stereo, as in xone. Two transfers stay queued on two `usb_fs` indexes of the same endpoint, so the pad does not run dry while the reader is busy.
  - The reader thread must not read `orbis_audiod`. The adapter's thread mixes ahead into a ring, kept 20 ms full, and the reader drains it: the reader's pace sets the pace. One pad on a cable plays at a time.
  - A pad announces its headset once and does not answer a second handshake. After OmniPad restarts, the handshake times out without counting as a failure and the pad is asked with a format request, which the headset answers. Its IDENTIFY answer comes chunked.
  - Reading `orbis_audiod` with `mdbg` while another thread ran a ptrace session into SceShellUI stopped the reader for good, and the next PS press never returned. The readers take the ptrace lock with trylock and skip a round.
- **2026-12-01: DualSense haptics as rumble is on by default.** Games that send little or no classic vibration left the pads still. `orbis_audiod` is read only while a pad that takes rumble is connected. The switch and the tuning are kept in `/data/anypad/haptics.cfg`.

- **2026-11-30: rumble on USB pads** (`pad_rumble.c`, `usb_hotplug.c`). One mix of the game's motor bytes, its trigger effects and the haptics envelope serves the Xbox adapter and the USB readers. The packet comes from what the driver already says: `PADDRV_GIP` gets xone's GIP rumble, an XInput pad that takes the player-LED command on its OUT endpoint gets the XInput rumble there, a DualShock 4 gets output report 0x05 with only the rumble bit. The reader sends it when the levels change, checked every 20 ms. A send can hold the reader for up to 40 ms, so a pad that refuses five in a row gets no more. The haptics envelope is still read only on the Xbox adapter's thread, which now polls it with no adapter plugged in too; a level older than 200 ms is not played. A GameSir pad that shows as `045e:028e` rumbled on its cable and on its dongle (PS5, FW 11.40, 30 Nov); its OUT endpoint is 0x05.

- **2026-11-30: feedback and audio for pads on the Xbox Wireless Adapter** (`xbox_dongle.c`, `haptics.c`, `trigger_effect.c`, `gip_crypto.c`). Learned on the PS5 (FW 11.40, Series pad):
  - Classic vibration and trigger effects come from `scePadVirtualDeviceGetRemoteSetting` and go out as the GIP motor command. A trigger effect becomes a level on that trigger's motor.
  - DualSense haptics are audio and never reach that call. They are read from `orbis_audiod`'s memory with `mdbg_copyout`: a pool of 256-sample float grains, replayed by following the grain the mixer wrote last. Game audio comes from the same process's output rings (stereo float, 48 kHz), read 768 frames behind the write head.
  - Every read of `orbis_audiod` happens on the adapter's thread. Reading it from a second thread at the same time hung OmniPad until the console was restarted.
  - A pad sends audio to its jack only after the GIP authentication handshake (ECDH on P-256, with the vendored p256-m). Audio then goes as one packet per 8 ms; sending in bursts was audible.
  - The buffers are found by their region's type, size and a signature or header inside it, not by address. The offsets inside the haptic region are the ones seen on FW 11.40: a firmware that lays it out differently does not match, and the feature stays off.

- **2026-11-29: Xbox Wireless Adapter support** (`xbox_dongle.c`). It runs in userland over `/dev/ugen`, like the Bluetooth adapter. Four things were learned on the PS5 (FW 11.40, adapter `045e:02e6`, Series pad firmware 5.22):
  - The TXWI length of a pad's data frame leaves out the 2 pad bytes the chip strips. With them, the pad dropped 1.5 s after it announced.
  - A pad that associates again keeps its WCID. Removing and adding it on every request hung the chip's bulk endpoint, and only a replug brought it back.
  - The wireless report of a Series pad is the 48-byte USB one, so its USB driver decodes it, Share included.
  - Pads paired on Windows connect without pairing again: the adapter's address comes from its EFUSE.

- **2026-11-08: a Switch-mode USB device starts on its reader thread** (`PADDRV_SLOW_START`). An 8BitDo adapter in that mode took 15 s to answer the handshake, which stopped the main loop, read as rest mode and released every pad. Other drivers keep their start-up path.
- **2026-11-08: SteelSeries and Razer are no longer pads by vendor.** A SteelSeries headset was taken as a controller. XInput pads of these brands still match through their interface descriptor.
- **2026-11-06: reports go from the dashboard's browser to the omnipad-diagnostics API** (Cloudflare Workers + D1, contract in that repo's `CONTRACT.md`). The payload has no TLS, so the page posts with `fetch`. It sends the end of the log (up to 200 KB, read in `/api/log` pages), the diagnostics text, version, build, firmware and an optional message, and only when the person presses Send. On a 413 it halves the log and tries again. No contact field: the message is free text.

- **2026-10-22: one IN transfer kept queued per USB pad.** Restarting a timed-out transfer every 15 ms lost presses from pads that report only on change.
- **2026-10-22: the 8BitDo Ultimate 2C needs the XInput player-LED command (`01 03 02`) on its OUT endpoint** before it reports.
- **2026-10-24: one driver per controller model** (`pad_drivers.c`), so that fixing one pad cannot break another.
- **2026-10-24: Bluetooth through OmniPad's own USB adapter.** Sharing the internal radio, as AnyPad and PR 18 do, left the DualSense stuck until a restart.
- **2026-10-25: the AnyPad host was vendored** (`src/bt/`) rather than rewritten. Three changes were needed for a dedicated adapter, and they are listed in `src/bt/README.md`:
  - authentication at once on reconnect, since the DS4 drops a link after ~170 ms;
  - an SDP server, since the DS4 hangs up when its SDP request is refused;
  - a key is forgotten only when the pad refuses it.
- **2026-10-25: the adapter searches by itself.** The user only puts the pad in pairing mode, with no dashboard needed.
- **2026-10-27: Media tab tile** with the same mechanism as ps5-web-file-manager: an app with no executable, plus a `deeplinkUri`.
- **2026-11-16: the tile opens `/start`, not the dashboard.** With OmniPad stopped the tile showed the browser's page error. The start page's AppCache manifest lets the console's browser keep a copy and show it while nothing answers on the port: the page asks `/ping` (XHR) and `/ping.gif` (an image) at once, opens the dashboard with `?tv=1` on the first answer, or says how to start OmniPad and asks again every 4 s. The browser only has the copy after the tile was opened once with OmniPad running. `file://` links do not open on the console. An installed tile keeps its old link, so a changed `param.json` is registered after an uninstall (`sceAppInstUtilAppUnInstall`), and only then.
- **2026-10-27: notifications follow the system language**. Since 2026-11-03 in seven languages, English by default. The translations are ours, with no native review, so reports from users are expected to correct them.
- **2026-11-03: 1.5.0 went out without rechecking the Xbox Series and the short search on a good chip (UB500)**: the maintainer no longer has them and decided so. They rest on the 2 Nov PS5 tests and on the simulator.
- **2026-11-03: a DS4 once stayed linked and mute**, 18 s after reconnecting on the Baseus clone, until switched off. It did not happen again and the cause is unknown; the maintainer closed it. `bt_adapter.c` logs "silent for" with the transport counters, so a recurrence explains itself.
- **2026-11-05: recordings are taken through the API only** (`/api/capture_start`, `_mark`, `_stop`, `GET /api/capture`). The dashboard has no control for them, so users see nothing new. Off, each report costs one flag check; on, it records one slot into a buffer of about 4 MB allocated on the first start.
- **2026-11-05: GIP pads only pass input packets on USB** (`0x20`, `0x07`, and `0x00` for clones with a GIP ID). A status packet every 20 s read as a stick move and D-pad presses. The driver flag keeps this away from every other model, which shares the same parser.
- **2026-11-05: on `045e:0b12`, Share acts as the touchpad.** The pad has no touchpad, and View is already Create. The byte position comes from the Linux `xpad` driver.
- **2026-11-05: `l2_send` splits a frame bigger than the controller's buffer.** Frames that fit take the same path, with the same bytes, as before.
- **2026-11-04: a PS press reaches SceShellUI at most once per burst** (`ps_gate.h`), and the dashboard's Simulate PS sends one press, not three. The two user reports of a console error came with presses 20 to 150 ms apart. The press that activates a new pad does not go through this limit.
- **2026-11-03: the project is in English** from v1.5.0 on. `docs/COMECE_AQUI.md`, the Portuguese user guide, stays.
- **2026-11-03: a USB DS4 only accepts report 0x01.** Through the 8BitDo adapter, stray presses and PS presses repeating every ~70 ms were seen, and once `SceShellUI` restarted right after them. The parser took any other first byte as a report with no ID. On 1.5.1 the symptoms stopped, but no ignored report showed in the log (`unparsed N bytes`), so this cause is not proven. The maintainer closed it. `vpad_update` still has no limit on PS injections.
- **2026-11-03: the dashboard follows the console's language** through `lang` in `/api/state`. A language picked on the page is saved in that browser and wins.
- **2026-10-27: CSR8510 clones get no background search while linked, and locked-up adapters get a USB reset.** A clone locked up 25 s after a DS4 connected.
- **2026-11-02: Xbox Series over Bluetooth LE.** Four things held it back, and they helped every Bluetooth pad:
  - HCI commands now wait for the controller's credits. CSR clones dropped commands sent early, an LE Create Connection among them.
  - The host reads every readable HID value before subscribing. Without that the pad stayed silent for 61 s.
  - The Classic inquiry and the LE scan take turns, and neither runs while an LE pad is being set up. A clone with both on never finished an inquiry.
  - The LE scan for a stored pad that is off no longer takes the whole radio. It had left a connected DS4 at 28 reports/s.
- **2026-11-02: known limit of CSR8510 clones.** An HCI command sent while a pad is reporting can hang the control endpoint for 5 s and lock the chip up, while ACL data still flows (seen with `0x0c1b` and `0x200c`). So there are no periodic commands while linked, and no search unless the user asks. The Pair button with a pad playing can still hit it.
- **2026-10-27: renamed to OmniPad CE**, the community continuation. Upstream has been inactive since early October 2026.
- **2026-10-27: quiet period around rest mode** (`src/rest.c`). With a pad connected, OmniPad called into SceShellUI and SceShellCore and created a virtual pad at the instant the console woke up, and the console stayed on a grey screen or showed a system software error. Now, for 12 s after any rest signal (the main loop stopped for more than 3 s, or the system closed the sockets), OmniPad injects nothing, adds and removes no virtual pad, calls nothing in the system and runs no Bluetooth search. Bluetooth pads are dropped when the console goes to rest. Every slot is released when the quiet period ends, and USB pads come back on their next input.
- **2026-10-27: the dashboard reopens its listening socket** when rest mode closes it. Before, the server thread spun on a dead socket after waking up.
- **2026-10-27: the dashboard checks GitHub for a newer release**, at most every 6 h, and shows a banner.
