# Bluetooth HID host

These files come from AnyPad-PS5 by elmonomalvad0, through the BearTS fork (codeberg.org/bearts/Any-Pad-ps5), as brought into OmniPad by upstream pull request 18 (diegobarbosaa/OmniPad-PS5, commit `3b745d0`). They are GPL-3.0-or-later, the same as OmniPad.

Copied from there:

- `host.c`, `host.h` and `host_int.h`: the classic Bluetooth host. It handles inquiry, pairing, link keys, L2CAP, SDP and the HID channels.
- `le.c`, `smp_crypto.c` and `smp_crypto.h`: Bluetooth LE pads.
- `bt_profiles.c` and `bt_profiles.h`: the per-pad profiles. Upstream calls them `profiles.c` and `profiles.h`. They were renamed so they don't clash with OmniPad's USB `src/profiles.h`.
- `generic.c`: the generic HID profile.
- `crc32.c`, `crc32.h` and `pad.h`.

The upstream stack shares the PS5's internal radio with the system. Here it runs on OmniPad's own USB adapter instead: see `src/bt_adapter.c`, which provides the `hci_ops` transport. The optional sharing hooks (`yield`, `event_reads`, `acl_reads`) are left out, so the host keeps every read. Changes in these files, besides the profiles rename:

- `host_int.h`: `T_SELF_AUTH` and `T_SELF_ENCRYPT` are 0. A DS4 that calls back dropped the link about 170 ms after it came up, long before the old 800 ms wait ran out.
- `host.c`: a failed authentication on reconnect only forgets the key when the pad refused it (status 0x05 or 0x06). A collision or a timeout keeps the key.
- `host.c`: `host_pair` only logs searches of 30 s or more. The short background searches from `bt_adapter.c` would fill the log.
- `host.c` and `host_int.h`: a small SDP server serves one Device ID record. A DS4 calling back opens SDP on the host first and hangs up when that is refused. On the shared radio, the system answered instead. `tests/test_bt_sdp.c` covers it.
- `host.c` and `host.h`: `host_linked_count`, `host_le_linked_count`, and a log line for reports the profile does not read.
- `le.c` and `host_int.h`: log lines for what an LE pad offers, its first notifications, refused requests and its own requests to us.
- `host.c` and `host.h`: an `on_report` event hands every input report and its parse result to `src/capture.c`, for recordings that host tests replay.
- `host.c`: `l2_send` splits a frame bigger than the controller's buffer. It used to drop it, and a 27-byte LE buffer lost the SMP public key. `tests/test_bt_l2.c` covers it.
- `le.c`: every readable HID characteristic is read before subscribing (`G_READS`). An Xbox Series pad subscribed without that stayed silent for 61 s.
- `le.c` and `host.c`: the Classic search stops while an LE pad is being connected or set up, and a pad that did not connect rests 5 s before the next try. A CSR clone left an LE connection unanswered for a minute with the search running.
- `host.c`: `ps_light` is off, so the host sends no periodic page scan commands. A CSR clone hung on that command as an LE pad began to report.
- `le.c`, `host.c` and `host_int.h`: the LE scan takes half the radio, not all of it, drops to 20 ms every 640 ms with a pad connected (off with `host_set_le_quiet_when_linked`), and is no longer repeated every 5 s. A stored LE pad that was off took the radio from a connected DS4.
- `host.c`, `le.c` and `host_int.h`: the Classic inquiry and the LE scan take turns instead of running together. A CSR clone with both on never finished an inquiry.
- `host.c`: `ids_from_name` knows "Lic2 Pro Controller", the name of PowerA's licensed Switch pad, and the ids a name gives are stored. Only a search gives the name, so a pad calling back was read as generic (issue 27). `tests/test_bt_sdp.c` covers it.
- `bt_profiles.c`: a Joy-Con's setup subcommands go out three times, since a right Joy-Con did not take them all on one pass.
- `bt_profiles.c` and `bt_profiles.h`: `profile_joycon_quiet` keeps Joy-Cons out of their full report until `src/bt_adapter.c` has both halves of a pair. A CSR clone locked up when a second link came up next to a streaming Joy-Con.
- `le.c`: LE pads are asked for legacy pairing, not Secure Connections. An Xbox Series refused the Secure Connections DHKey check on a TP-Link UB500 (issue 10).
- `le.c`: a pad's request for new connection parameters is answered: accepted when the spec allows it, refused otherwise. The event mask turns that request on, and unanswered it dropped an Xbox Series 40 s later with LL Response Timeout (issue 14). The link's parameters, their updates, data length and PHY changes are logged. `tests/test_bt_sim.c` covers it.
- `le.c`, `host.c` and `host_int.h`: while an LE pad is linked every HCI command and event is logged, up to 200 lines per link, with keys masked. Once set up, the pad's LE features, Bluetooth version, PHY and authenticated payload timeout are read and logged, the last two only where the controller lists the command. L2CAP signalling from the pad and LE events we do not handle are logged too (issue 14).
- `le.c` and `host_int.h`: once set up, an LE pad gets a small read every 15 s. The host sent it nothing after setup, and empty link packets carry no MIC, so a pad that wants an authenticated packet now and then has to ask for one (LE Ping). An Xbox Series on a UB500 dropped with LL Response Timeout after half an hour (issue 14). `tests/test_bt_sim.c` covers it.
- `hci.h`, `host.c`, `host_int.h`, `le.c`: use the optional USB product ID callback with the vendor ID to match `0a12:0001` (including clones). Enable LE Host when needed, use Bluetooth 4.0 events and wait for scan-off confirmation before Classic inquiry or LE connection setup. An advert received during a scan change shares the pending stop.
