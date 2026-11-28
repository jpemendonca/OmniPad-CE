#!/usr/bin/env python3
"""Writes the release's catalog for PS5 Payload Manager (itsPLK/ps5-payload-manager, a custom
repository; schema in its CUSTOM_REPOSITORIES.md): payloads.json with this release's ELF and its
SHA-256, and icons.json with the OmniPad icon.

    python3 tools/make_payloads_json.py [dist/OmniPad-CE.elf] [--date YYYY-MM-DD]

Both files go next to the ELF and are uploaded with it to the GitHub release (issue 16). GitHub
serves the newest release's copy at a fixed address, the one users add to the manager:

    https://github.com/jpemendonca/OmniPad-CE/releases/latest/download/payloads.json

`latest` skips pre-releases, so test builds never reach users this way. `filename` stays
OmniPad-CE.elf, so an autoload entry in the manager keeps working across updates.

    python3 tools/make_payloads_json.py --self-test

checks the output on a stand-in ELF; `make test` runs it.
"""

import argparse
import base64
import datetime
import hashlib
import json
import os
import re
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = "jpemendonca/OmniPad-CE"
ASSET = "OmniPad-CE.elf"
ICON = os.path.join(ROOT, "assets", "icon128.png")
ICON_KEY = "omnipad"
ICON_MAX = 12288          # characters of one data URI, the manager's limit
DESCRIPTION = ("Third-party controllers on the PS5 as DualSense pads for players 2 to 4: USB, "
               "2.4 GHz dongles, and Bluetooth through a USB adapter. Dashboard on port 8105.")


def read_version():
    with open(os.path.join(ROOT, "src", "version.h"), encoding="utf-8") as f:
        m = re.search(r'#define\s+ANYPAD_VERSION\s+"([^"]+)"', f.read())
    if not m or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", m.group(1)):
        sys.exit("make_payloads_json: no release version (x.y.z) in src/version.h")
    return m.group(1)


def catalog(version, sha, date):
    return {
        "name": "OmniPad CE",
        "icons_url": "icons.json",
        "payloads": [{
            "id": "omnipad-ce",
            "name": "OmniPad CE",
            "filename": ASSET,
            "url": f"https://github.com/{REPO}/releases/download/v{version}/{ASSET}",
            "version": f"v{version}",
            "last_update": date,
            "description": DESCRIPTION,
            "category": "Utilities & Tools",
            "checksum": sha,
            "author": "jpemendonca",
            "icon_key": ICON_KEY,
            "source": f"https://github.com/{REPO}",
            "details_url": f"https://github.com/{REPO}#readme",
        }],
    }


def icons():
    with open(ICON, "rb") as f:
        uri = "data:image/png;base64," + base64.b64encode(f.read()).decode("ascii")
    if len(uri) > ICON_MAX:
        sys.exit(f"make_payloads_json: {ICON} is {len(uri)} characters as a data URI, over {ICON_MAX}")
    return {"icons": {ICON_KEY: uri}}


def check(cat, sha, version):
    """What the manager rejects or would get wrong."""
    (p,) = cat["payloads"]
    assert p["name"] and p["filename"] == ASSET, p
    assert re.fullmatch(r"[a-z0-9._-]+", p["id"]), p["id"]
    assert p["url"] == f"https://github.com/{REPO}/releases/download/v{version}/{ASSET}", p["url"]
    assert p["checksum"] == sha and re.fullmatch(r"[0-9a-f]{64}", sha), p["checksum"]
    assert re.fullmatch(r"\d{4}-\d{2}-\d{2}", p["last_update"]), p["last_update"]
    assert cat["icons_url"] == "icons.json" and p["icon_key"] == ICON_KEY


def write(elf, date):
    if os.path.basename(elf) != ASSET:
        sys.exit(f"make_payloads_json: {elf} is not named {ASSET}, the release asset")
    version = read_version()
    with open(elf, "rb") as f:
        sha = hashlib.sha256(f.read()).hexdigest()
    cat = catalog(version, sha, date)
    check(cat, sha, version)
    out = os.path.dirname(os.path.abspath(elf))
    for name, doc in (("payloads.json", cat), ("icons.json", icons())):
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as f:
            json.dump(doc, f, indent=2)
            f.write("\n")
        with open(os.path.join(out, name), encoding="utf-8") as f:
            json.load(f)
    print(f"wrote payloads.json and icons.json in {out}: v{version}, sha256 {sha}")


def self_test():
    with tempfile.TemporaryDirectory() as d:
        elf = os.path.join(d, ASSET)
        with open(elf, "wb") as f:
            f.write(b"\x7fELF stand-in")
        write(elf, "2026-01-02")
        with open(os.path.join(d, "payloads.json"), encoding="utf-8") as f:
            cat = json.load(f)
        with open(os.path.join(d, "icons.json"), encoding="utf-8") as f:
            ic = json.load(f)
        sha = hashlib.sha256(b"\x7fELF stand-in").hexdigest()
        check(cat, sha, read_version())
        assert ic["icons"][ICON_KEY].startswith("data:image/png;base64,")
    print("make_payloads_json: self-test passed")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("elf", nargs="?", default=os.path.join(ROOT, "dist", ASSET))
    ap.add_argument("--date", default=datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d"))
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        self_test()
    else:
        if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", a.date):
            sys.exit(f"make_payloads_json: --date {a.date} is not YYYY-MM-DD")
        write(a.elf, a.date)


if __name__ == "__main__":
    main()
