#!/usr/bin/env python3
"""Plays with Android's own home screen and apps and looks at what they keep (docs/ANDROID_ENVIRONMENT.md).

    python3 tools/android_environment_test.py --hvm build/hvm --archive AndroidSystem.zip

The archive comes from tools/android_system/build.py --pack. The player's game is the lab's own (tests/android/java/screens.zip). Places are in
points of a screen of 320 x 610."""
import argparse
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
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
        command = [self.hvm, "run", self.system / "apps" / f"{app}.app", "--gpu", "--phone", "--home", f"{self.home}/", "--android-system", f"{self.system}/",
                   "--android-height", 610, "--run-for", seconds, "--graceful", *does] + (["--android-app", self.game] if game else [])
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

    def alarms(self):
        with sqlite3.connect(next(self.home.rglob("alarms.db"))) as base:
            return base.execute("select hour, minutes, enabled, message from alarms order by _id").fetchall()

    def setting(self, name):
        for kept in self.home.rglob("settings*"):
            if kept.is_file() and (found := re.search(rf"\b{name}\b\W+(?:value=)?\W*([\w.]+)", kept.read_text(errors="replace"))):
                return found[1]
        return None


def opened(log):
    return [line.split()[3] for line in log.splitlines() if "---- opens" in line]


def started(phone):
    """Past the guide of the first start."""
    phone.run("Launcher", 6, "--tap", "262,568@4")


def home_screen(phone):
    first = phone.run("Launcher", 7, "--tap", "262,568@4")   # the guide of the first start: OK
    icons, own = phone.icons(), ["Calculator", "Clock", "HydrogenVM", "Settings"]
    yield "the first start puts the game on the home screen, and Android's own apps in the row at the bottom", \
        sorted(icons) == sorted([*own, "Screens"]) and icons["Screens"] == -100 and icons["Clock"] == -101, icons
    yield "nothing opens by itself", not opened(first), first[-1500:]
    yield "a tap on the game opens it", phone.game.name in opened(log := phone.run("Launcher", 6, "--tap", "40,115@3")), log[-1500:]
    seen = opened(phone.run("Launcher", 8, "--tap", "96,578@3", "--key", "3@5"))
    yield "a tap on the Calculator opens it, and the Home key leads back", seen == ["Calculator.app", "Launcher.app"], seen
    seen = opened(phone.run("Launcher", 7, "--tap", "290,578@3"))
    yield "the HydrogenVM icon asks to leave Android", seen[:1] == ["HydrogenVM.app"], seen
    phone.run("Launcher", 6, game=False)
    yield "a game that is gone has no icon any more", sorted(phone.icons()) == own, phone.icons()


def recent_apps(phone):
    started(phone)
    log = phone.run("Launcher", 20, "--tap", "96,578@3", "--tap", "40,205@5.5", "--key", "3@7", "--key", "187@11", "--tap", "210,490@14")
    yield "the list of recent apps brings the Calculator back", opened(log) == ["Calculator.app", "Launcher.app", "Calculator.app"], opened(log)


def notifications(phone):
    started(phone)
    kept = phone.home / "data/system/notifications.txt"
    line = "hvm.screens\t-\t7\t1798863600000\t0\t0\t0\t16\t-\t=Screens\t=Your%20burgers%20are%20ready\t0\t0\t-\n"
    down = ("--drag", "160,8,160,560@4")
    kept.write_text(line)
    seen = opened(phone.run("Launcher", 10, *down, "--tap", "150,120@7"))
    yield "a game's notification is in the panel, and a tap on it opens the game", seen[:1] == [phone.game.name], seen
    kept.write_text(line)
    phone.run("Launcher", 6)
    yield "it stays there until then", kept.read_text() == line, kept.read_text()
    phone.run("Launcher", 10, *down, "--tap", "295,50@7")
    yield "the panel can be emptied", not kept.read_text().strip(), kept.read_text()


def settings(phone):
    log = phone.run("Settings", 8, "--tap", "100,295@3", "--tap", "280,105@5")
    yield "Settings changes the clock to 24 hours", phone.setting("time_12_24") == "24", log[-1500:]
    log = phone.run("Settings", 11, "--tap", "100,130@3", "--tap", "100,160@4.5", "--tap", "100,351@6", "--key", "3@8")
    yield "Settings makes the letters larger", float(phone.setting("font_scale") or 1) > 1, log[-1500:]
    phone.run("Settings", 17, "--tap", "100,130@3", "--tap", "100,105@5", "--tap", "100,105@7", "--tap", "130,480@10", "--tap", "160,585@13")
    yield "another wallpaper is kept", (phone.home / "data/system/wallpaper").exists(), list((phone.home / "data/system").iterdir())


def calculator(phone):
    # 7 x 8 = and then the phone closes it, which makes it keep its history.
    phone.run("Calculator", 8, "--tap", "40,255@2", "--tap", "280,357@2.6", "--tap", "120,255@3.2", "--tap", "200,560@3.8")
    kept = next(phone.home.rglob("calculator.data")).read_bytes()
    yield "the Calculator keeps what was worked out", "7\u00d78".encode() in kept, kept


def clock(phone):
    phone.run("Clock", 6)
    yield "the Clock makes its two alarms, both off", len(alarms := phone.alarms()) == 2 and not any(alarm[2] for alarm in alarms), alarms
    phone.run("Clock", 15, "--tap", "230,370@3", "--tap", "100,85@5", "--tap", "100,300@7", "--tap", "50,410@10", "--tap", "240,341@12")
    yield "a name typed on Android's keyboard is kept with a new alarm", [alarm[3] for alarm in phone.alarms() if alarm[3]] == ["w"], phone.alarms()


def alarm(phone):
    phone.run("Clock", 6)
    soon = time.localtime(time.time() + 75)
    with sqlite3.connect(next(phone.home.rglob("alarms.db"))) as base:
        base.execute("update alarms set hour=?, minutes=?, enabled=1, daysofweek=0, alarmtime=0 where _id=1", (soon.tm_hour, soon.tm_min))
    left = 75 - soon.tm_sec
    log = phone.run("Calculator", left + 12, "--tap", f"160,435@{left + 7}")
    yield "an alarm goes off while another app is open", not phone.alarms()[0][2], log[-1500:]   # it was for once, so it is off now


def main():
    parse = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parse.add_argument("--hvm", type=lambda path: Path(path).resolve(strict=True), required=True)
    parse.add_argument("--archive", type=Path, required=True)
    tools = parse.parse_args()
    failed = 0
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        (work / "system/.part/apps").mkdir(parents=True)   # what an unpacking that failed has left
        for wanted in ("installed", "already there"):
            # The app names its folders with a '/' at the end, and so does this.
            done = subprocess.run([tools.hvm, "android-system", tools.archive, f"{work / 'system'}/"], capture_output=True, text=True)
            if done.stdout.strip() != wanted:
                sys.exit(f"Unpacking said {done.stdout + done.stderr!r}, not {wanted!r}")
        if left := [one.name for one in (*work.iterdir(), *(work / "system").iterdir()) if ".part" in one.name or ".old" in one.name]:
            sys.exit(f"Unpacking left {left}")
        shutil.copyfile(ROOT / "tests/android/java/screens.zip", work / "Lab.apk")
        subprocess.run([tools.hvm, "import", work / "Lab.apk", work / "games"], capture_output=True, check=True)
        parts = [alarm, home_screen, recent_apps, notifications, settings, clock, calculator]   # the longest first
        with ThreadPoolExecutor(4) as pool:
            for answers in pool.map(lambda part: list(part(Phone(tools.hvm, work, part.__name__))), parts):
                for what, good, seen in answers:
                    print(("ok   " if good else "FAIL ") + what + ("" if good else f"\n     {seen}"))
                    failed += not good
    print(f"{failed} failed")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
