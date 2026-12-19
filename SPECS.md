# SPECS.md

## Product

OmniPad CE runs as a payload on a jailbroken PS5 (FW 7.00 – 13.60). Third-party controllers become virtual DualSense pads in 3 slots, for players 2 to 4. Player 1 is the official DualSense, which the system handles.

In scope:
- USB pads and 2.4 GHz dongles, through one driver per model.
- Bluetooth pads through a separate USB Bluetooth adapter.
- A dashboard on port 8105, also reachable from a Media tab tile.
- PS5 notifications and dashboard in English, Portuguese, Spanish, French, German, Russian, Japanese and Chinese, following the console's language. English when it has no translation.

Out of scope:
- The console's internal Bluetooth radio.
- DualSense haptics and physical trigger resistance on other pads.
- The touchpad as a surface (it is a single click).
- The Microsoft Xbox Wireless Adapter.

## Architecture

One process, with these threads:

| Thread | Code | Does |
|---|---|---|
| main | `main.c` | 250 Hz loop: `vpad_poll` (slot state machine, input injection), `usb_hotplug_poll` (scan), `tcp_stream_poll`, stop flag |
| USB readers | `usb_hotplug.c` | One per claimed USB pad. Keeps one IN transfer queued, parses through its driver, calls `vpad_update` |
| Bluetooth worker | `bt_adapter.c` | Scans every 2 s for an adapter, brings it up, runs the host (`src/bt/host.c`) with `host_poll` every 10 ms, maps host pads to slots |
| web | `web.c` | HTTP server for the dashboard and API |
| update | `update.c` | Asks GitHub for the latest release, downloads and starts it when the user asks (see "Updates") |

Shared state goes through `ps5_vpad.c` (`g_vpad_mutex`) and small mutex-guarded structs (`g_bt.lock`). The vendored host is not thread-safe: only the Bluetooth worker calls it. Other threads leave requests (`pair_req`, `forget_req`) for the worker to pick up.

### Controllers

- USB: `pad_drivers.c` holds one entry per model: VID:PID, name, connection type, idle-release time, flags (`PADDRV_GIP`, `PADDRV_X360_KEEPALIVE`, `PADDRV_XINPUT_LED_OUT`) and parser. Pads with an XInput interface and no exact entry get a class driver. A new USB pad is a new table entry, not a change to shared code.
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

### Updates

The payload updates itself from this repository's latest GitHub release (`update.c`, maintainer, 10 Dec). The design is the one PS5 Download Manager shipped and walked on the PS5 the same day.

1. 10 seconds after start, and every 6 hours, `GET https://api.github.com/repos/jpemendonca/OmniPad-CE/releases/latest`, with the certificate checked. Releases are never pre-releases, so this is the newest.
2. A tag newer than `ANYPAD_VERSION` (numbers only, `v` optional, labels ignored) is an update, and a balloon at the top of the dashboard says so. Nothing happens until the user presses Update in it and confirms. The release must have `OmniPad-CE.elf` with a `sha256:` digest, which GitHub gives for every asset.
3. It is downloaded into `/data/anypad/update/` without checking the certificate: the PS5 does not verify with the embedded roots, and its own list failed `release-assets.githubusercontent.com`, where GitHub sends the file (PS5 Download Manager, PS5, 10 Dec). The SHA-256 comes from `api.github.com`, whose certificate is checked, so a changed file is still refused (maintainer's choice, 10 Dec). The file is kept only if it starts with the ELF magic, has a plausible size (100 KB to 16 MB), and its SHA-256 matches. Otherwise it is deleted and the balloon says why.
4. It is sent to the loader's elfldr on `127.0.0.1:9021`, the port payloads are sent to. The new copy starts and stops this one with the stop flag and the pid file, as when the user sends it by hand. The dashboard reloads when `/api/state` answers with another version or build, so it shows the new copy's page. The downloaded `OmniPad-CE.elf` and a `version.txt` fallback stay in `/data/anypad/update/`.
5. On every start-up, right after opening the log and before touching the stop flag, pid file, subsystems or notifications, `upd_handoff` checks `/data/anypad/update/OmniPad-CE.elf` in streaming 64 KB chunks. It verifies the ELF magic and OmniPad signature, reads the compiled-in `omnipad-version:<VERSION>` marker (falling back to `version.txt` only when absent), and compares it with `ANYPAD_VERSION`: if newer, it sends the staged ELF to `127.0.0.1:9021` and exits cleanly so an old copy launched after a reboot still opens the updated version (even offline); if equal, it boots normally without looping; if older, it deletes the obsolete staged files and boots normally; if port 9021 does not answer, it logs why and continues booting.
6. Without elfldr on 9021 during an update, the file waits in `/data/anypad/update/`, and a notification and the balloon say to send it with the loader.

An update is refused with `busy` while any slot holds a controller (maintainer, 10 Dec): the restart drops every pad, and the balloon asks to turn them off or unplug them first. The check runs again right before the hand-over, in case a pad connected during the download. There are no automatic updates and no setting for them. The balloon can be closed; it comes back on the next visit or the next version.

HTTPS goes through the console's `libSceHttp` and `libSceSsl` (`https.c`), with no TLS library in the payload. The payload sees no certificate store of the console, so it loads the Mozilla roots in `certs/mozilla-roots.pem`, embedded at build time, as PEM with `sceHttpsLoadCert`. PS5 Download Manager learned on the console: GitHub's answers need a 64 KB header limit, `sceHttpsDisableOption` takes the process down (skipping the check is an SSL callback that accepts), and with the roots loaded `api.github.com` verifies. The library starts on the first check, not at start-up, and logs how much of its pools it used.

What the PC cannot check: that the loader has elfldr on 9021, and that the hand-over works on the PS5. The self-update reaches users only from the first release that contains it.

### Virtual trigger feedback

The default PS5 build enables virtual trigger feedback for every physical controller over USB, a 2.4 GHz receiver or Bluetooth. Each slot uses the same L2/R2 travel as its accepted DualSense frame after button remapping. Digital triggers supply only the two endpoints. Frames without a connection type and LAN debug input are excluded.

After normal input succeeds for a valid virtual device ID, the main loop checks the virtual pad's output at intervals of at least 10 ms through a read-only HID descriptor. It reports changes and refreshes active states every 100 ms. A read or insert error disables feedback for that connection while ordinary input continues. No physical force is sent to the controller.

- The output layout follows the 12-field request described by [ProsperoSunshine](https://github.com/Darkatek7/ProsperoSunshine/blob/main/docs/re/pad-output.md) on 13.00. Its [effect notes](https://github.com/Darkatek7/ProsperoSunshine/blob/main/docs/re/adaptive-triggers.md) identify field 5, the side mask and the L2/R2 blocks. This avoids assuming the argument layout of the GetRemoteSetting wrapper. OmniPad leaves SetTriggerEffectSetting alone.
- The 12-byte InsertTriggerInternalState declaration follows the [AnyPS5 header](https://github.com/boykopovar/AnyPS5/blob/aed8867533ffb9c056854f5a4625ce81966e1ffc/core/libs/prx/libScePad/include/Pad.hpp). Its implementation is a stub. OmniPad assumes that the two words take the same state codes as the [effect query](https://github.com/boykopovar/AnyPS5/blob/aed8867533ffb9c056854f5a4625ce81966e1ffc/core/libs/prx/libScePad/src/PadState.cpp). Mode and flags stay zero.
- Ten travel zones select feedback (0x21, states 1/2), weapon (0x25, states 3/4/5), or vibration (0x26, states 6/7). Off, unknown modes and malformed zones yield 0. Digital and analog inputs are preserved.
- Compare Astro Bot before and after the change with the same system trigger setting. Move and hold R2 on the galaxy map, try the left and right gloves separately, and check the Sky Garden balloon. Look for `trigger:` lines with modes, travel, states or errors. A successful return only confirms that the call completed. Confirm the actions in game. See the [Astro Bot test results](docs/COMPATIBILITY.md#virtual-trigger-feedback-in-astro-bot).

## Data on the console

No network service or account is needed. The update check is the one thing that goes online by itself (see "Updates"). The firmware is embedded at build time.

| Path on the PS5 | What |
|---|---|
| `/data/anypad/anypad.log` | Log, appended across runs. The path is kept from upstream. |
| `/data/anypad/omnipad.pid`, `/data/anypad/stop` | Single-instance control |
| `/data/anypad/omnipad_bt.db` | Bluetooth link keys. It is not PR 18's `pads.db`, whose keys belong to the internal radio. |
| `/data/anypad/maps/` | Per-pad Bluetooth profile settings |
| `/data/anypad/update/` | A downloaded update, `OmniPad-CE.elf`, while it waits to be started |
| `/data/anypad/remap.txt` | Button rules per controller model, one `vvvv:pppp a+b=c,d=e` per line; `a=none` turns a off |
| `/user/app/OMNP00001/sce_sys/` | Media tab tile: `param.json` (category 65536, `deeplinkUri` `http://127.0.0.1:8105/start`) and `icon0.png` |

## Contracts

HTTP on port 8105 (`web.c`):

| Route | Does |
|---|---|
| `GET /` | Dashboard. `?tv=1` switches to the TV layout. |
| `GET /start` | The Media tab tile's page (`web/start.html`). Sent without `no-store`, so the browser can keep it. |
| `GET /omnipad.appcache` | AppCache manifest of `/start`: `CACHE: /start`, `NETWORK: *`, and a comment with the version and an FNV-1a hash of the page. Sent without `no-store`. |
| `GET /ping`, `GET /ping.gif` | `omnipad-ok` and a 1x1 GIF, with `Access-Control-Allow-Origin: *`. The start page asks both to learn that OmniPad is running. |
| `GET /api/state` | Version, console language (`lang`), uptime, per slot (status, name, conn, battery, charging, battery_known, vid/pid, buttons, raw_buttons (before the rules of `remap.c`), raw_seen (pressed since the last read, cleared by reading), sticks, triggers, counters, idle release), `bt` (state, adapter, address, pairing_left, paired, pads), and `update` (current, latest, available, state: `idle`, `checking`, `downloading`, `launching`, `manual` or `error`, error, loaded, total) |
| `GET /api/status` | Older per-slot summary |
| `GET /api/log[?since=N]` | Up to 32 KB of the log. `X-Log-Offset` says where the next read starts. |
| `POST /api/pair?seconds=N` | Bluetooth search for N s. `0` stops it. |
| `POST /api/bt_forget` | Forget every paired Bluetooth pad |
| `GET /api/remap` | Button rules of every model: `{"pads":[{"vid","pid","rules"}]}` |
| `POST /api/remap?vid=N&pid=N&rules=l3%2Br3%3Dtouchpad` | Replace a model's rules, `rules=` empty clears them. `400` if not understood. |
| `POST /api/press_ps?slot=N` | Simulate PS on a slot |
| `POST /api/disconnect?slot=N` | Free a slot; `-1` frees all |
| `POST /api/update` | Download the newer release and start it. `409` with `error` `busy` while a controller is connected, or with why there is nothing to do. |
| `POST /api/exit` | Stop the payload |

Rest mode (`rest.c`): any thread calls `rest_signal`. Everything that touches the system checks `rest_quiet()` first, and `main.c` releases every slot when `rest_take_resume()` fires.

Notifications (`notify_ps5`, text through `ui_text`): started (with the IP), pad connected/disconnected (player = slot + 2), adapter ready or failed, updating, update waiting for the loader. Portuguese when the system language is 7 or 17, English otherwise.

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

There are none. No `.env`, keys or accounts. The external inputs are the Realtek firmware, which `tools/get-bt-firmware.sh` downloads into `firmware/` (gitignored) and the build embeds when it is present, and the Mozilla root certificates in `certs/mozilla-roots.pem` (`docs/THIRD_PARTY.md`).

## Releases

GitHub releases on `jpemendonca/OmniPad-CE`. Assets: `OmniPad-CE.elf` and the Realtek licence file. The self-update looks for `OmniPad-CE.elf` by that name in `releases/latest`, so the name stays and no release is a pre-release. A release is published only on the maintainer's explicit request. The steps are in `AGENTS.md`.

## Decisions

- **2026-12-10: OmniPad updates itself from GitHub** (maintainer), as PS5 Download Manager does. Only the user starts it, from the balloon, and only with no controller connected. The Mozilla roots are embedded so the release's SHA-256 comes over a checked connection (maintainer's choice over checking nothing).

- **2026-12-04: a Support button on the dashboard** (maintainer). It opens a window with LivePix (Pix, from Brazil) and Ko-fi (card or PayPal), each with a QR code drawn by the page itself and, off the PS5, a link. Nothing is fetched: the user's phone opens the site. Ko-fi replaces Buy Me a Coffee.
- **2026-12-12: a Bluetooth pad with no ids is known by its name, and the ids are stored** (issue 27). A PowerA Switch pad answers `0000:0000` and calls itself "Lic2 Pro Controller": it was read as generic, with the wrong buttons and no Map buttons, which needs a model id. Names match exactly, and pads that give ids are not affected.
- **2026-12-05: OmniPad holds `/dev/klog` from start-up to shutdown** (issue 22). It takes one reader, and ps5debug-NG's logger took it between two pads, while its server on port 3232 sent nothing. The port 3232 server is now used only when another program held `/dev/klog` first. The cost: while OmniPad runs, no other program reads `/dev/klog`.
- **2026-12-03: both kernel log lines that announce a virtual pad are read** (`klog_parse.h`). Only the login manager's was. After rest mode it can be missing (report AQDP), and the pad stayed "ready" with no handle.
- **2026-11-08: a Switch-mode USB device starts on its reader thread** (`PADDRV_SLOW_START`). An 8BitDo adapter in that mode took 15 s to answer the handshake, which stopped the main loop, read as rest mode and released every pad. Other drivers keep their start-up path.
- **2026-11-08: SteelSeries and Razer are no longer pads by vendor.** A SteelSeries headset was taken as a controller. XInput pads of these brands still match through their interface descriptor.
- **2026-11-06: reports go from the dashboard's browser to the omnipad-diagnostics API** (Cloudflare Workers + D1, contract in that repo's `CONTRACT.md`). The payload has no TLS, so the page posts with `fetch`. It sends the end of the log (up to 200 KB, read in `/api/log` pages), the diagnostics text, version, build, firmware and an optional message, and only when the person presses Send. On a 413 it halves the log and tries again. No contact field: the message is free text.

- **2026-10-22: one IN transfer kept queued per USB pad.** Restarting a timed-out transfer every 15 ms lost presses from pads that report only on change.
- **2026-10-22: the 8BitDo Ultimate 2C needs the XInput player-LED command (`01 03 02`) on its OUT endpoint** before it reports.
- **2026-10-24: one driver per controller model** (`pad_drivers.c`), so that fixing one pad cannot break another.
- **2026-10-24: Bluetooth through OmniPad's own USB adapter.** Sharing the internal radio, as AnyPad and PR 18 do, left the DualSense stuck until a restart. Injecting into `SceRemotePlay` was dropped.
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
- **2026-10-27: the dashboard checks GitHub for a newer release**, at most every 6 h, and shows a banner. Replaced on 2026-12-10 by the payload's own check and the Update balloon (see "Updates").
- **2026-12-10: Chinese, the eighth language.** Notifications and dashboard follow the console's language setting; values 10 and 11 (Traditional and Simplified) both read the Simplified text.
