#!/usr/bin/env python3
"""Plays with Android's own home screen and apps and looks at what they keep (docs/ANDROID_ENVIRONMENT.md).

    python3 tools/android_environment_test.py --hvm build/hvm --archive AndroidSystem.zip

The archive comes from tools/android_system/build.py --pack. The player's game is the lab's own (tests/android/java/screens.zip). Places are in
points of a screen of 320 x 568."""
import argparse
import shutil
import sqlite3
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class Phone:
    def __init__(self, hvm, work, name):
        self.hvm, self.system, self.home = hvm, work / "system", work / name
        self.game = next((work / "games").rglob("*.app"))
        self.home.mkdir(exist_ok=True)

    def run(self, app, seconds, *does, game=True):
        """The log of an app that is used for some seconds and then closed."""
        command = [self.hvm, "run", self.system / "apps" / f"{app}.app", "--gpu", "--phone", "--home", self.home, "--android-system", self.system,
                   "--run-for", seconds, "--graceful", *does] + (["--android-app", self.game] if game else [])
        done = subprocess.run([str(part) for part in command], capture_output=True, text=True, errors="replace", timeout=seconds + 90)
        log = done.stdout + done.stderr
        # The lab's game needs the library that android_testlab.py builds and stops without it. Opening it is all that is asked here.
        ours, opened, _ = log.partition(f"---- opens {self.game.name}")
        if (done.returncode and not opened) or "raised" in ours or "FATAL" in ours or "Stall:" in ours:
            sys.exit(f"{app} ended with {done.returncode}:\n{log[-4000:]}")
        return log

    def icons(self):
        with sqlite3.connect(next(self.home.rglob("launcher.db"))) as base:
            return dict(base.execute("select title, container from favorites where title is not null"))


def home_screen(phone):
    first = phone.run("Launcher", 7, "--tap", "262,530@4")   # the guide of the first start: OK
    icons = phone.icons()
    yield "the first start puts the game on the home screen, and the Calculator and the Clock in the row at the bottom", \
        sorted(icons) == ["Calculator", "Clock", "Screens"] and icons["Screens"] == -100 and icons["Clock"] == -101, icons
    yield "nothing opens by itself", "---- opens" not in first, first[-1500:]
    log = phone.run("Launcher", 6, "--tap", "40,110@3")
    yield "a tap on the game opens it", f"---- opens {phone.game.name}" in log, log[-1500:]
    log = phone.run("Launcher", 8, "--tap", "96,537@3", "--key", "3@5")
    opened = [line.split()[3] for line in log.splitlines() if "---- opens" in line]
    yield "a tap on the Calculator opens it, and the Home key leads back", opened == ["Calculator.app", "Launcher.app"], opened
    phone.run("Launcher", 6, game=False)
    yield "a game that is gone has no icon any more", sorted(phone.icons()) == ["Calculator", "Clock"], phone.icons()


def calculator(phone):
    # 7 x 8 = and then the phone closes it, which makes it keep its history.
    phone.run("Calculator", 8, "--tap", "40,205@2", "--tap", "280,302@2.6", "--tap", "120,205@3.2", "--tap", "200,520@3.8")
    kept = next(phone.home.rglob("calculator.data")).read_bytes()
    yield "the Calculator keeps what was worked out", "7\u00d78".encode() in kept, kept


def clock(phone):
    phone.run("Clock", 6)
    with sqlite3.connect(next(phone.home.rglob("alarms.db"))) as base:
        alarms = base.execute("select hour, minutes, enabled from alarms order by hour").fetchall()
    yield "the Clock makes its two alarms, both off", len(alarms) == 2 and not any(alarm[2] for alarm in alarms), alarms


def main():
    parse = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parse.add_argument("--hvm", type=lambda path: Path(path).resolve(strict=True), required=True)
    parse.add_argument("--archive", type=Path, required=True)
    tools = parse.parse_args()
    failed = 0
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        for wanted in ("installed", "already there"):
            said = subprocess.run([tools.hvm, "android-system", tools.archive, work / "system"], capture_output=True, text=True, check=True).stdout.strip()
            if said != wanted:
                sys.exit(f"Unpacking said {said!r}, not {wanted!r}")
        shutil.copyfile(ROOT / "tests/android/java/screens.zip", work / "Lab.apk")
        subprocess.run([tools.hvm, "import", work / "Lab.apk", work / "games"], capture_output=True, check=True)
        parts = [home_screen, calculator, clock]
        with ThreadPoolExecutor(3) as pool:
            for answers in pool.map(lambda part: list(part(Phone(tools.hvm, work, part.__name__))), parts):
                for what, good, seen in answers:
                    print(("ok   " if good else "FAIL ") + what + ("" if good else f"\n     {seen}"))
                    failed += not good
    print(f"{failed} failed")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
