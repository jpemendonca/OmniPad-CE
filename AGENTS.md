# AGENTS.md

OmniPad CE (Community Edition) is a payload for jailbroken PS5 consoles (FW 7.00 – 13.60), written in C. It makes third-party controllers show up on the console as DualSense pads for players 2 to 4. They can come in over USB, over a 2.4 GHz dongle, or over Bluetooth through a separate USB adapter. The official DualSense stays player 1 on the console's own radio, and OmniPad never touches that radio.

This project is developed by AI agents with one human, the maintainer, who tests on a real PS5. This file is the source of truth for agents.

## The main path

Every change is judged against this path, as the user walks it:

1. Download `OmniPad-CE.elf` from the GitHub release.
2. Get it to the PS5 with a payload loader, by network or from an exFAT USB drive, and **start it** (Launch). The notification "OmniPad … ativo/running" appears.
3. Connect a controller. For a USB cable or a 2.4 GHz dongle, plug it in. For Bluetooth, plug in a USB adapter and put the controller in pairing mode. The notification "… conectado/connected (jogador N)" appears.
4. Press PS on that controller, pick a profile, and play.
5. If something fails, open the dashboard: the OmniPad icon in the Media tab, or `http://<PS5_IP>:8105`. Then copy the diagnostics into a GitHub issue.

## Read before working

- `docs/CODESTYLE.md`: always.
- `docs/SPECS.md`: architecture, contracts, decisions. Read the section for the area you touch.
- `src/bt/README.md`: before touching `src/bt/`, the vendored Bluetooth host.
- `docs/COMECE_AQUI.md` and `README.md`: what users are told. Keep them true when behaviour changes.

## How work is done

There is no ROADMAP. Changes are small and come from the maintainer: a bug seen on the PS5, a report from the group, a new controller or adapter.

1. Understand the request. If it touches hardware behaviour, read the PS5 log first (see "Reading the PS5" below).
2. Work on a branch named `feat/...` or `fix/...` off `main`. `main` only holds what was validated on the PS5.
3. Change the code following `docs/CODESTYLE.md`.
4. Run the quality gate.
5. Build a test ELF and hand it to the maintainer (see "Test builds" below). Say plainly what was checked on the PC and what still needs the PS5.
6. Commit in Conventional Commits, one logical change per commit.
7. When the maintainer confirms it works on the PS5, merge into `main` (fast-forward), push, and delete the branch.

Each commit says what it validated: tests, the dashboard in a browser, or the PS5. **Code that was written is not a path that was walked.** Only the maintainer's test on the PS5 counts as walked.

## Quality gate

Run it in WSL Ubuntu, with the toolchain from `tools/setup-wsl-toolchain.sh`:

```bash
make test
```

```bash
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk && make
```

Both must pass, and the payload build must have **no warnings**. If you changed `tests/test_bt_sim.c` or a rule it holds, also run `make check-tests`. If you changed `web/index.html`, also check that the extracted `<script>` blocks parse with `node --check`, and look at the page in the browser pane with `tools/mock_dashboard.py`.

GitHub Actions runs all of this on every push (`.github/workflows/ci.yml`).

What the gate does not cover: it never runs on a PS5. It does not prove that a controller connects, that the virtual pad shows up, or that an adapter works. A green gate is required, but it is not proof that the product works.

## Test builds and releases

- Test build: `make -f tools/ps5.mk VERSION=<x.y.z-label> BUILD_NUM=<n>`. The label and number are compiled in and appear in the notification and on the dashboard. A label below the latest release (`1.6.99-test`) makes the update balloon offer that release. Rename the output to `dist/OmniPad-CE-b<n>-test-<topic>.elf`, with the label and topic in English.
- **Keep only the necessary builds in `dist/`** (maintainer): the current release (`OmniPad-CE.elf`, with its `payloads.json` and `icons.json`), one test build, and the two files the maintainer asked to keep: `OmniPad-PS5-1.0.4-original-do-autor.elf` (upstream) and `OmniPad-PS5-b32-estavel.elf`. Delete everything else in the same task that creates it: older test builds, older releases (they are on GitHub), and the extra copies `make` writes. `make` also overwrites `OmniPad-CE.elf`: put the released file back with `gh release download`.
- Release: only when the maintainer asks for one explicitly in the chat. Publishing is public and needs that OK every time.
  1. Bump `src/version.h`.
  2. Run `make -f tools/ps5.mk clean`, then the full gate.
  3. Tag `vX.Y.Z` on `main`.
  4. Run `python3 tools/make_payloads_json.py`, which writes `dist/payloads.json` and `dist/icons.json` for PLK Payload Manager (issue 16). Then run `gh release create` with `dist/OmniPad-CE.elf`, those two files and `firmware/rtl_bt/LICENCE.rtlwifi_firmware.txt`. Never mark a release as a pre-release: the manager reads `releases/latest`, which skips them.
  5. Write the release notes in English: what's new, what was tested on the PS5, the sha256, and the licences. Keep them positive: no lists of what was not tested, no bugs of older versions, no apologies. Tell the maintainer in the chat about anything left open, and list as tested only what was tested.
  6. Title the release `OmniPad CE X.Y.Z: <one-line summary in English>`. OmniPad CE is the project, not an unofficial build: never call a release "não oficial".

## Reading the PS5

- The agent cannot send payloads. The maintainer sends and starts them.
- The dashboard and API are at `http://<PS5_IP>:8105`. The IP has changed before (from `.23` to `.14`). If it doesn't answer, ask the maintainer for the current one.
- `GET /api/log` returns the last 32 KB of the log. The log file is kept across restarts. To read all of it, page with `GET /api/log?since=<offset>`, following the `X-Log-Offset` header.
- `GET /api/state` returns the slots, the controller input and the Bluetooth state.
- `python tools/check_pads.py <PS5_IP>` measures each connected controller for 20 s and compares it with the reference in `docs/SPECS.md`. The maintainer moves the sticks while it runs.
- `python tools/record_pads.py <PS5_IP>` records one controller while the maintainer follows the script it prints, into `tests/captures/`. Commit the file: `make test` replays it on every build. Ask for a recording when a controller is approved on the PS5, and again after a change meant to alter how it decodes.
- A PS5 that answers ping while port 8105 times out usually means the IP changed, not that OmniPad crashed. Check the IP before diagnosing.

## Hard rules

- **A change for one controller or adapter must not degrade the ones that work.** The driver table only isolates USB pads: Bluetooth pads share one radio and one host, and a stored pad can take radio time from a connected one. A change to shared code (`src/bt/`, `bt_adapter.c`, `ps5_vpad.c`, `usb_hotplug.c`, the main loop) says which working controllers it can affect. It does not enter `main` until those were checked on the PS5, with reports/s measured from `/api/state` against the reference in `docs/SPECS.md`.
- **Never send any request to the console's internal Bluetooth radio** (MediaTek, vendor `0e8d`, or Marvell, vendor `1286`) beyond reading its device descriptor. Sharing it locks up the DualSense until the console restarts.
- The payload and the dashboard reach only two outside hosts: GitHub, for the payload's own updates from this repository's latest release (`docs/SPECS.md`, "Updates"), and the maintainer's diagnostics API, only when the user presses Send (`docs/SPECS.md`, Decisions, 2026-11-06). Nothing else leaves the console. No telemetry.
- Never inject into or patch system processes other than the existing `SceShellUI`/`SceShellCore` calls in `shellui_inject.c`. Do not revive the dropped `SceRemotePlay` route.
- No warnings in the payload build. Fix the code, don't suppress the warning.
- Never bypass the gate (`--no-verify` or similar), and never commit with it red.
- No new dependency or vendored code without the maintainer asking for it. Vendored code keeps its licence and is listed in `docs/THIRD_PARTY.md`.
- **Nothing goes in without a caller.** A function, driver or route that production code never calls is not done. A test does not count as a caller.
- Never add `Co-Authored-By` or any other AI authorship line to commits, PRs or releases.
- Firmware blobs (`firmware/`) and the maintainer's notes (`anotacoes/`) are never committed.
- Do not change files you were not asked to change. If a change outside the scope looks necessary, say so first.
- Keep `README.md`, `docs/COMECE_AQUI.md` and `docs/COMPATIBILITY.md` true. A user-visible change updates them in the same branch.

## Repository map

| Path | What it is |
|---|---|
| `src/main.c` | Start-up, the 250 Hz main loop, shutdown, the start notification |
| `src/ps5_vpad.c` | Virtual DualSense slots (`vpad_*`), profile binding, connect/disconnect notifications |
| `src/usb_hotplug.c` | USB scan, one reader thread per pad, idle rules |
| `src/remap.c` | Button rules per controller model, applied at the start of `vpad_update` |
| `src/pad_drivers.c` | **One driver per controller model** (VID:PID, connection type, idle rule, flags, parser) |
| `src/usb_controllers.c`, `src/profiles.c` | USB report parsers used by the drivers |
| `src/bt_adapter.c` | OmniPad's own USB Bluetooth adapter: detection, firmware, HCI transport, glue to slots, background search, chip quirks |
| `src/joycon_join.c` | How two Bluetooth Joy-Cons map onto one controller |
| `src/bt_rtl.c` | Realtek firmware patch selection |
| `src/bt_sched.c` | HCI command queue and background search rule, apart from USB so host tests can run them |
| `src/bt/` | Vendored Bluetooth host from AnyPad (see its README) |
| `src/launcher.c` | The Media tab tile (`/user/app/OMNP00001`) |
| `src/update.c` | Self-update: the latest GitHub release, its SHA-256 check, and the hand-over to the new copy through the loader |
| `src/https.c` | HTTPS GETs over the console's `libSceHttp`, with the embedded roots; the PC build has none |
| `src/json.c`, `src/sha256.c` | JSON reader and SHA-256 for `update.c` |
| `assets/certs/mozilla-roots.pem` | Mozilla root certificates, embedded in the ELF for the update check |
| `src/web.c`, `web/index.html` | Dashboard server, HTTP API, and the single-file page (embedded at build time) |
| `src/shellui_inject.c` | ptrace calls into SceShellUI/SceShellCore (PS button, profile bind) |
| `src/log.c` | Log file, notifications |
| `src/ui_text.c` | Notification texts in every language, chosen by the system language |
| `tests/` | Host tests (`make test`) |
| `tools/` | Build file (`ps5.mk`), `Dockerfile`, toolchain setup, firmware download, embedders, mock dashboard, screenshots, PC probes |
| `assets/launcher/` | Tile icon (`icon.html` renders `icon0.png`) |
| `docs/` | `CODESTYLE.md`, `SPECS.md`, user and technical docs; `COMECE_AQUI.md` is the Portuguese user guide |
