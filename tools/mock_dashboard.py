#!/usr/bin/env python3
"""Serve web/index.html with a fake OmniPad API, to work on the dashboard without a PS5.

Slot 1 is a DualShock 4 on a cable that never stops reporting, cycling through every button.
Slot 2 is a generic 2.4G dongle under the 60s idle rule that only reports on change: it moves for
a few seconds, then goes quiet long enough to show the idle countdown; its right stick rests off
centre, to try the dead zone on. Slot 3 is free.

With --proxy, /api/* goes to a real OmniPad instead (the page is still served from disk), so the
dashboard can be worked on against live controllers without rebuilding the payload.

The update balloon offers 1.7.4. Update downloads it for 4 s, starts it, and the version changes,
so the page reloads. With --busy, Update is refused as when a controller is connected.

Usage: python tools/mock_dashboard.py [port] [--busy] [--proxy http://<PS5_IP>:8105]
       (default port 8105, then open http://localhost:<port>/)
"""
import json
import math
import sys
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

PROXY = None
REMAP = {}
BUSY = False
UPDATE = {"version": "1.0.4-mock", "started": None}
SUPPORT = {"due": True}
LATEST = "1.7.4"

ROOT = Path(__file__).resolve().parent.parent
PAGE = ROOT / "web" / "index.html"
START = time.time()
BITS = [0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, 16, 20]

log_lock = threading.Lock()
log_text = ""


def log(msg):
    global log_text
    t = time.localtime()
    ms = int((time.time() % 1) * 1000)
    with log_lock:
        log_text += f"[{t.tm_hour:02d}:{t.tm_min:02d}:{t.tm_sec:02d}.{ms:03d}] {msg}\n"


def now_ms():
    return int((time.time() - START) * 1000)


def ds4_slot(t):
    phase = int(t / 0.6) % len(BITS)
    a = t * 1.3
    return {
        "status": 3, "name": "Sony DualShock 4 (USB)", "conn": 3, "vid": 0x054C, "pid": 0x05C4,
        "user_id": 0x10000001, "battery": 62, "charging": 0, "battery_known": 1,
        "injected": int(t * 250), "inputs": int(t * 250), "input_age_ms": 4,
        "connected_ms": int(t * 1000), "idle_release_ms": 0, "buttons": (1 << BITS[phase]) if t % 0.6 < 0.4 else 0,
        "lx": int(128 + 120 * math.cos(a)), "ly": int(128 + 120 * math.sin(a)),
        "rx": int(128 + 90 * math.sin(a * 0.7)), "ry": 128,
        "l2": int(127 + 127 * math.sin(t * 2)), "r2": int(127 + 127 * math.cos(t * 2)),
    }


class Dongle:
    """Event-driven pad: active 6s out of every 80s, silent otherwise."""

    def __init__(self):
        self.inputs = 0
        self.last_input = 0.0

    def slot(self, t):
        cycle = t % 80
        active = cycle < 6
        if active:
            self.inputs += 3
            self.last_input = t
        age = int((t - self.last_input) * 1000)
        return {
            "status": 3, "name": "ShanWan 2.4G Gamepad", "conn": 4, "vid": 0x1A34, "pid": 0xF517,
            "user_id": 0x10000002, "battery": 100, "charging": 0, "battery_known": 0,
            "injected": int(t * 250), "inputs": self.inputs, "input_age_ms": age,
            "connected_ms": int(t * 1000), "idle_release_ms": 60000,
            "buttons": (1 << 14) if active and int(t * 2) % 2 else 0,
            "lx": 128, "ly": 128 if not active else int(128 + 100 * math.sin(t * 3)),
            # a worn right stick that rests off centre, to try the dead zone on
            "rx": 150, "ry": 116, "l2": 0, "r2": 255 if active and cycle > 4 else 0,
        }


def deadzones(vid, pid):
    zones = {"deadzone_left": 0, "deadzone_right": 0}
    for rule in REMAP.get((vid, pid), "").split(","):
        key, _, value = rule.partition("=")
        if key in zones:
            zones[key] = int(value)
    return zones["deadzone_left"], zones["deadzone_right"]


def apply_deadzone(x, y, pct):
    """The radial dead zone of src/remap.c."""
    if not pct:
        return x, y
    nx, ny, d = (x - 128) / 127, (y - 128) / 127, pct / 100
    m = math.hypot(nx, ny)
    if m <= d:
        return 128, 128
    k = min(1.0, (m - d) / (1 - d)) / m

    def axis(n):
        return max(0, min(255, 128 + int(n * 127 + (0.5 if n >= 0 else -0.5))))

    return axis(nx * k), axis(ny * k)


dongle = Dongle()
FREE = {"status": 0, "name": "", "conn": 0, "vid": 0, "pid": 0, "user_id": 0, "battery": 0, "charging": 0,
        "injected": 0, "inputs": 0, "input_age_ms": -1, "connected_ms": -1, "idle_release_ms": 0,
        "buttons": 0, "lx": 128, "ly": 128, "rx": 128, "ry": 128, "l2": 0, "r2": 0}


class Handler(BaseHTTPRequestHandler):
    def _send(self, code, body, ctype, extra=None):
        data = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def _proxy(self, method):
        req = urllib.request.Request(PROXY + self.path, method=method, data=b"" if method == "POST" else None)
        try:
            with urllib.request.urlopen(req, timeout=3) as res:
                extra = {k: v for k, v in res.headers.items() if k in ("X-Log-Offset",)}
                self._send(res.status, res.read(), res.headers.get("Content-Type", "text/plain"), extra)
        except (urllib.error.URLError, TimeoutError) as e:
            self._send(502, f"proxy error: {e}", "text/plain")

    def do_GET(self):
        url = urlparse(self.path)
        t = time.time() - START
        if PROXY and url.path.startswith("/api/"):
            self._proxy("GET")
        elif url.path == "/start":
            self._send(200, (ROOT / "web" / "start.html").read_bytes(), "text/html; charset=UTF-8")
        elif url.path == "/omnipad.appcache":
            self._send(200, "CACHE MANIFEST\n# mock\n\nCACHE:\n/start\n\nNETWORK:\n*\n", "text/cache-manifest")
        elif url.path == "/ping":
            self._send(200, "omnipad-ok", "text/plain", {"Access-Control-Allow-Origin": "*"})
        elif url.path == "/ping.gif":
            self._send(200, bytes.fromhex("47494638396101000100800000000000ffffff21f90401000000002c00000000010001000002024401003b"),
                       "image/gif", {"Access-Control-Allow-Origin": "*"})
        elif url.path == "/api/state":
            state = {"version": UPDATE["version"], "build": 0, "lang": "en", "uptime_ms": now_ms(), "now_ms": now_ms(),
                     "slots": [ds4_slot(t), dongle.slot(t), FREE], "update": update_state(), "support": SUPPORT["due"]}
            for slot in state["slots"]:
                slot["raw_buttons"] = slot["raw_seen"] = slot["buttons"]
                for k in ("lx", "ly", "rx", "ry"):
                    slot["raw_" + k] = slot[k]
                left, right = deadzones(slot["vid"], slot["pid"])
                slot["lx"], slot["ly"] = apply_deadzone(slot["lx"], slot["ly"], left)
                slot["rx"], slot["ry"] = apply_deadzone(slot["rx"], slot["ry"], right)
                slot["swipe_dir"] = 0
            self._send(200, json.dumps(state), "application/json")
        elif url.path == "/api/status":
            self._send(200, json.dumps({"version": "1.0.4-mock", "build": 0, "slots": []}), "application/json")
        elif url.path == "/api/remap":
            pads = [{"vid": k[0], "pid": k[1], "rules": v} for k, v in REMAP.items()]
            self._send(200, json.dumps({"pads": pads}), "application/json")
        elif url.path == "/api/log":
            with log_lock:
                data = log_text.encode()
            since = parse_qs(url.query).get("since")
            start = int(since[0]) if since and 0 <= int(since[0]) <= len(data) else max(0, len(data) - 32768)
            chunk = data[start:start + 32768]
            self._send(200, chunk, "text/plain; charset=utf-8", {"X-Log-Offset": str(start + len(chunk))})
        else:
            self._send(200, PAGE.read_bytes(), "text/html; charset=UTF-8")

    def do_POST(self):
        if PROXY:
            self._proxy("POST")
            return
        log(f"web: mock received POST {self.path}")
        url = urlparse(self.path)
        if url.path == "/api/support":
            SUPPORT["due"] = False
        if url.path == "/api/update":
            if BUSY:
                self._send(409, '{"status":"refused","error":"busy"}', "application/json")
                return
            UPDATE["started"] = time.time()
        if url.path == "/api/remap":
            q = parse_qs(url.query, keep_blank_values=True)
            key = (int(q["vid"][0]), int(q["pid"][0]))
            rules = q["rules"][0]
            sources = [r.split("=")[0] for r in rules.split(",") if r]
            if len(set(sources)) != len(sources) or any("ps" in s.split("+") for s in sources) or "swipe_btn=ps" in rules.split(","):
                self._send(400, '{"status":"bad_rules"}', "application/json")
                return
            if rules:
                REMAP[key] = rules
            else:
                REMAP.pop(key, None)
        self._send(200, '{"status":"ok"}', "application/json")

    def log_message(self, *args):
        pass


def update_state():
    """What update.c reports: idle, then 4 s of downloading and 3 s of launching, then the new copy"""
    u = {"current": UPDATE["version"], "latest": LATEST, "available": UPDATE["version"] != LATEST, "state": "idle",
         "error": "", "loaded": 0, "total": -1}
    if UPDATE["started"] is not None:
        spent = time.time() - UPDATE["started"]
        total = 600 * 1024
        if spent < 4:
            u.update(state="downloading", loaded=int(total * spent / 4), total=total)
        elif spent < 7:
            u.update(state="launching", loaded=total, total=total)
        else:
            UPDATE["version"], UPDATE["started"] = LATEST, None
            u.update(current=LATEST, available=False)
    return u


def background_log():
    log("OmniPad CE v1.0.4-mock (Build 0)")
    log("usb_hotplug: Device discovered on /dev/ugen1.2 (VID 0x054c, PID 0x05c4, type 2: Sony DualShock 4 (USB))")
    log("vpad: slot 0 ready (handle 1, alt -1, dev 0x1, user 0x10000001)")
    log("usb_hotplug: Device discovered on /dev/ugen1.3 (VID 0x1a34, PID 0xf517, type 4: ShanWan 2.4G Gamepad)")
    log("usb_hotplug: XInput player LED sent on OUT for slot 1 -> 3")
    log("vpad: slot 1 AddDevice -> 0x803b0006")
    log("vpad: slot 1 ready (handle 2, alt -1, dev 0x2, user 0x10000002)")
    n = 0
    while True:
        time.sleep(3)
        n += 1
        log(f"usb_hotplug: slot 1 idle/standby (n=0, use_fs=1)" if n % 2 else f"usb_hotplug: slot 0 button press 0x{1 << BITS[n % len(BITS)]:08x} (LX=128 LY=128)")


if __name__ == "__main__":
    args = sys.argv[1:]
    if "--proxy" in args:
        i = args.index("--proxy")
        PROXY = args[i + 1].rstrip("/")
        del args[i:i + 2]
    if "--busy" in args:
        BUSY = True
        args.remove("--busy")
    port = int(args[0]) if args else 8105
    if not PROXY:
        threading.Thread(target=background_log, daemon=True).start()
    print(f"dashboard on http://localhost:{port}/" + (f" (API proxied to {PROXY})" if PROXY else " (simulated API)"))
    ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
