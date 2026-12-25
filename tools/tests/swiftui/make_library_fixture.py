#!/usr/bin/env python3
"""Made-up games with saves for LibraryUITests, written as the app stores imported games.

usage: make_library_fixture.py <the app's Documents folder>

The games hold no code: the library only reads their names, icons and headers. "Sky Racer" looks like
an armv7 iPhone game, "Block Quest" like one that is 64-bit only, so both states show up."""

import json
import plistlib
import struct
import sys
import zlib
from datetime import datetime
from pathlib import Path


def png(size, pixel):
    rows = b"".join(b"\0" + b"".join(bytes(pixel(x, y)) for x in range(size)) for y in range(size))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


def executable(wide):
    """A Mach-O header for an app: 32-bit armv7, or 64-bit arm64."""
    if wide:
        return struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 0, 0, 0x85, 0)
    return struct.pack("<7I", 0xFEEDFACE, 12, 9, 2, 0, 0, 0x85)


def sky(x, y):
    return (250, 210, 90) if (x - 82) ** 2 + (y - 36) ** 2 < 330 else (40, 110 + y // 2, 215)


def cave(x, y):
    return (90, 200, 190) if abs(x - 57) + abs(y - 57) < 34 else (50, 45, 80)


def blocks(x, y):
    return (235, 90, 70) if (x // 30 + y // 30) % 2 else (245, 190, 80)


def game(apps, bundle_id, name, wide, icon, devices=(1,), languages=()):
    home = apps / bundle_id
    bundle = home / (name.replace(" ", "") + ".app")
    bundle.mkdir(parents=True)
    info = {"CFBundleIdentifier": bundle_id, "CFBundleName": name, "CFBundleDisplayName": name,
            "CFBundleExecutable": "Game", "CFBundleShortVersionString": "1.4", "CFBundlePackageType": "APPL",
            "MinimumOSVersion": "4.3", "CFBundleIconFiles": ["Icon.png"], "UIDeviceFamily": list(devices)}
    (bundle / "Info.plist").write_bytes(plistlib.dumps(info))
    (bundle / "Game").write_bytes(executable(wide))
    (bundle / "Icon.png").write_bytes(png(114, icon))
    for language in languages:
        (bundle / f"{language}.lproj").mkdir()
        (bundle / f"{language}.lproj" / "Localizable.strings").write_text('"play" = "play";')
    return home


def main(documents):
    apps = Path(documents) / "Apps"
    home = game(apps, "test.hydrogenvm.skyracer", "Sky Racer", False, sky, devices=(1, 2), languages=("en", "de", "ja"))
    game(apps, "test.hydrogenvm.blockquest", "Block Quest", True, blocks)
    game(apps, "test.hydrogenvm.cavediver", "Cave Diver", False, cave)   # the one a test deletes
    saves = home / "Documents" / "slots"
    saves.mkdir(parents=True)
    (saves / "slot1.json").write_text('{"level": 7, "coins": 1250}')
    (home / "Documents" / "notes.txt").write_text("best lap 1:02")
    preferences = home / "Library" / "Preferences"
    preferences.mkdir(parents=True)
    (preferences / "test.hydrogenvm.skyracer.plist").write_bytes(plistlib.dumps({"music": True}))
    # A mod that was added and is still off, as ModStore.swift keeps it.
    kept = Path(documents).parent / "Library/Application Support/HydrogenVM/Games" / home.name
    mods = kept / "Mods"
    package = mods / "packages" / "NIGHT"
    package.mkdir(parents=True)
    (package / "Icon.png").write_bytes(png(114, cave))
    mod = {"id": "NIGHT", "info": {"name": "Night sky", "author": "HydrogenVM", "version": "1.0"}, "isOn": False, "files": 1}
    (mods / "list.json").write_text(json.dumps({"mods": [mod]}))
    # What it told the emulator about achievements and scores, as Trophies.cpp keeps it.
    day = datetime(2026, 12, 1, 18, 30)
    (kept / "trophies.plist").write_bytes(plistlib.dumps({
        "achievements": [{"id": "skyracer.ten_laps", "name": "Ten laps", "percent": 100.0, "changed": day, "earned": day},
                         {"id": "skyracer.night_flight", "name": "Night flight", "percent": 40.0, "changed": day}],
        "scores": [{"id": "skyracer.best_lap", "name": "Best lap", "highest": 4210, "lowest": 120, "latest": 3990, "context": 0,
                    "count": 12, "highestAt": day, "latestAt": day}]}))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
