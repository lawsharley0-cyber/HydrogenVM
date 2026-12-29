#!/usr/bin/env python3
"""Made-up games with saves for LibraryUITests, written as the app stores imported games.

usage: make_library_fixture.py <the app's Documents folder> [--more]

--more adds 19 plain games to those that are there, so that the Home screen has a second page.

The games hold no code: the library only reads their names, icons and headers. "Sky Racer" looks like
an armv7 iPhone game, "Block Quest" like one that is 64-bit only, so both states show up."""

import json
import plistlib
import struct
import sys
import zlib
from datetime import datetime, timedelta, timezone
from pathlib import Path


def png(size, pixel, height=None):
    height = height or size
    rows = b"".join(b"\0" + b"".join(bytes(pixel(x, y)) for x in range(size)) for y in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", size, height, 8, 6 if len(pixel(0, 0)) == 4 else 2, 0, 0, 0)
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


def figures(x, y):
    """A sheet with two planes, a red one and a blue one, on nothing."""
    red, x = x < 64, x % 64
    body = abs(y - 32) < 7 and 6 < x < 58
    wing = 24 < x < 38 and abs(y - 32) < 24 or 6 < x < 14 and 14 < y < 34
    if not (body or wing):
        return (0, 0, 0, 0)
    return (225, 60, 50, 255) if red else (50, 90, 220, 255)


def beep(seconds, pitch, rate=8000):
    """A .wav with one tone, 8 bits a sample."""
    count = int(seconds * rate)
    data = bytes(128 + (60 if (index * pitch * 2 // rate) % 2 else -60) for index in range(count))
    form = struct.pack("<HHIIHH", 1, 1, rate, rate, 1, 8)
    return b"RIFF" + struct.pack("<I", 36 + count) + b"WAVEfmt " + struct.pack("<I", 16) + form + b"data" + struct.pack("<I", count) + data


def art(bundle):
    """Something for the museum: what the game starts with, a sheet with its list, and two sounds and a song."""
    (bundle / "Default.png").write_bytes(png(160, lambda x, y: sky(x * 114 // 160, y * 114 // 240), 240))
    (bundle / "planes.png").write_bytes(png(128, figures, 64))
    frame = {"offset": "{0,0}", "rotated": False, "sourceColorRect": "{{0,0},{64,64}}", "sourceSize": "{64,64}"}
    (bundle / "planes.plist").write_bytes(plistlib.dumps({
        "frames": {"red_plane.png": dict(frame, frame="{{0,0},{64,64}}"), "blue_plane.png": dict(frame, frame="{{64,0},{64,64}}")},
        "metadata": {"format": 2, "size": "{128,64}", "textureFileName": "planes.png"}}))
    (bundle / "Jump.wav").write_bytes(beep(0.3, 660))
    (bundle / "Crash.wav").write_bytes(beep(0.5, 110))
    (bundle / "Theme.wav").write_bytes(beep(21, 220))
    # And its rules, for the game tweaks.
    (bundle / "planes.csv").write_text("name,speed,damage,price\nRed Baron,120,5,100\nBlue Bird,90,2,40\n")


def pack(bundle):
    """The same kind of things, all in one file as most games keep them: a picture and two sounds, and nothing says so."""
    ship = png(64, lambda x, y: (240, 240, 240, 255) if abs(x - 32) < y / 3 else (0, 0, 0, 0))
    (bundle / "World.dat").write_bytes(b"WORLD\1\0\0" + b"\0" * 56 + ship + bytes(-len(ship) % 16) + beep(0.6, 440) + beep(0.4, 220) + b"the end." * 8)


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
    art(home / "SkyRacer.app")
    pack(game(apps, "test.hydrogenvm.blockquest", "Block Quest", True, blocks) / "BlockQuest.app")
    diver = game(apps, "test.hydrogenvm.cavediver", "Cave Diver", False, cave)   # the one a test deletes
    (diver / "CaveDiver.app" / "animals.csv").write_text("name,damage\nBat,2\nBear,8\n")
    saves = home / "Documents" / "slots"
    saves.mkdir(parents=True)
    (saves / "slot1.json").write_text('{"level": 7, "coins": 1250}')
    (home / "Documents" / "notes.txt").write_text("best lap 1:02")
    preferences = home / "Library" / "Preferences"
    preferences.mkdir(parents=True)
    (preferences / "test.hydrogenvm.skyracer.plist").write_bytes(plistlib.dumps({"music": True}))
    # A save that only the game can read: 4210 is in it twice, once as the best lap.
    (home / "Documents" / "laps.dat").write_bytes(b"LAPS" + struct.pack("<iif", 4210, 77, 4210.0) + bytes(range(1, 60)))
    # A mod that was added and is still off, as ModStore.swift keeps it.
    kept = Path(documents).parent / "Library/Application Support/HydrogenVM/Games" / home.name
    mods = kept / "Mods"
    package = mods / "packages" / "NIGHT"
    package.mkdir(parents=True)
    (package / "Icon.png").write_bytes(png(114, cave))
    mod = {"id": "NIGHT", "info": {"name": "Night sky", "author": "HydrogenVM", "version": "1.0"}, "isOn": False, "files": 1}
    (mods / "list.json").write_text(json.dumps({"mods": [mod]}))
    # Game tweaks for the version before this one.
    tweaks = {"kinds": {"damage": {"times": {"_0": 2}}}, "families": {}, "single": {}, "seed": 1}
    mod = {"id": "OLD", "info": {"name": "Tweaks: Damage ×2"}, "isOn": True, "files": 1, "madeWith": "1.3", "tweaks": tweaks}
    mods = kept.parent / diver.name / "Mods"
    (mods / "packages" / "OLD").mkdir(parents=True)
    (mods / "packages" / "OLD" / "animals.csv").write_text("name,damage\nBat,4\nBear,16\n")
    (mods / "list.json").write_text(json.dumps({"mods": [mod]}))
    # What it told the emulator about achievements and scores, as Trophies.cpp keeps it.
    day = datetime(2026, 12, 1, 18, 30)
    (kept / "trophies.plist").write_bytes(plistlib.dumps({
        "achievements": [{"id": "skyracer.ten_laps", "name": "Ten laps", "percent": 100.0, "changed": day, "earned": day},
                         {"id": "skyracer.night_flight", "name": "Night flight", "percent": 40.0, "changed": day}],
        "scores": [{"id": "skyracer.best_lap", "name": "Best lap", "highest": 4210, "lowest": 120, "latest": 3990, "context": 0,
                    "count": 12, "highestAt": day, "latestAt": day}]}))
    # The play diary, as PlayDiary.swift writes it: three days in a row up to yesterday, and one before. Its dates count from 2001.
    noon = datetime.now().replace(hour=12, minute=0, second=0, microsecond=0)
    visits = [("skyracer", "Sky Racer", 1, 95), ("blockquest", "Block Quest", 1, 20), ("skyracer", "Sky Racer", 2, 42),
              ("skyracer", "Sky Racer", 3, 64), ("blockquest", "Block Quest", 6, 31)]
    (kept.parents[1] / "play-diary.json").write_text(json.dumps({"visits": [
        {"game": f"test.hydrogenvm.{game}", "title": title, "seconds": minutes * 60,
         "start": (noon - timedelta(days=days)).timestamp() - datetime(2001, 1, 1, tzinfo=timezone.utc).timestamp()}
        for game, title, days, minutes in visits]}))
    # And one from before that the app couldn't read, as it puts it aside.
    (kept.parents[1] / "play-diary.json.unreadable").write_text("not a diary")


def more(documents):
    for number in range(1, 20):
        color = (number * 47 % 200 + 40, number * 83 % 200 + 40, number * 29 % 200 + 40)
        game(Path(documents) / "Apps", f"test.hydrogenvm.more{number}", f"Game {number:02}", False, lambda x, y: color)


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3) or sys.argv[2:] not in ([], ["--more"]):
        sys.exit(__doc__)
    (more if sys.argv[2:] else main)(sys.argv[1])
