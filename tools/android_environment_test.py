#!/usr/bin/env python3
"""Plays with Android's own home screen and apps and looks at what they keep (docs/ANDROID_ENVIRONMENT.md).

    python3 tools/android_environment_test.py --hvm build/hvm --archive AndroidSystem.zip

The archive comes from tools/android_system/build.py --pack. The player's game is the lab's own (tests/android/java/screens.zip). Places are in
points of a screen of 320 x 610."""
import argparse
import plistlib
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import android_testlab as lab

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


# What a game does by itself (tests/android), on Android's own framework.
# On a phone a click comes a moment after the finger has left, and these look at once.
LATER = {"Play": {4, 5, 13}}


FINGERS = "touch 0 160 142 1\ntouch 0 160 426 2\ntouch 1 170 142 1\ntouch 3 160 426 2\ntouch 3 170 142 1\n"   # one on each half


def game(phone, source, library, activity, seconds, ready=None, framework=True):
    """The log of a game of the lab; the fingers come a moment after the line `ready`. Without Android's framework the engine has its own."""
    name = activity.rsplit(".", 1)[-1]
    lab.build_bundle(phone.home, source, library, f"{name}.app")
    with zipfile.ZipFile(ROOT / "tests/android/java/screens.zip") as made:
        made.extractall(phone.home / f"{name}.app")
    info = phone.home / f"{name}.app/Info.plist"
    info.write_bytes(plistlib.dumps(plistlib.loads(info.read_bytes()) | {"CFBundleIdentifier": "hvm.screens", "HydrogenVMAndroidLauncherActivity": f"hvm.screens{activity}"}))
    (phone.home / name).mkdir(exist_ok=True)
    touches = phone.home / f"{name}.touches"
    touches.write_text("")
    command = [phone.hvm, "run", phone.home / f"{name}.app", "--gpu", "--phone", "--home", f"{phone.home / name}/", "--run-for", seconds, "--graceful", "--input-file", touches]
    if framework:
        command += ["--android-system", f"{phone.system}/", "--android-intent", f"intent:#Intent;component=hvm.screens/{activity};end"]
    log = []
    with subprocess.Popen([str(part) for part in command], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace") as running:
        stop = threading.Timer(seconds + 90, running.kill)
        stop.start()
        for line in running.stdout:
            log.append(line)
            if ready and ready in line:
                ready = None
                threading.Timer(1, touches.write_text, [FINGERS]).start()
        stop.cancel()
    return "".join(log)


def games(phone):
    screens = ROOT / "tests/android/java/DexScreens.c", "libgdx.so"
    for what, checks, *how in (("its own views and resources", 50, *screens, ".Screens", 6), ("pictures, a Canvas on its surface", 76, *screens, ".Draw", 7),
                               ("calls of newer Androids", 43, *screens, ".Later", 6),
                               ("layouts, OpenGL on its surface, fingers", 30, *screens, ".Play", 12, "created ES 3 context"),
                               ("all in C++", 10, lab.NA_SRC, lab.NA_LIB, "android.app.NativeActivity", 10, "created ES 2 context")):
        log = game(phone, *how)
        good, bad = (len(re.findall(rf"^\s*{word}\b.*", log, re.M)) for word in ("ok", "FAIL"))
        late = sum(f"FAIL a game's own screens, check {n:02}" in log for n in LATER.get(how[2][1:], ()))
        yield f"a game with {what}", bad == late and good + late >= checks and "raised" not in log, \
            "\n".join(re.findall(r".*(?:FAIL|raised|done:).*", log)) + log[-3000:]


def saves(phone):
    for turn, framework in enumerate((False, True, False, True)):
        log = game(phone, ROOT / "tests/android/java/DexScreens.c", "libgdx.so", ".Kept", 5, framework=framework)
        yield f"a save goes on with{'' if framework else 'out'} Android's framework, turn {turn}", \
            f"turn {turn}" in log and "done: a game's own screens" in log and "FAIL" not in log and "raised" not in log, log[-4000:]
    kept = phone.home / "Kept"
    strangers = [one.relative_to(kept) for one in kept.rglob("*") if one.is_file() and not {"Caches", "HydrogenVM", "tmp"} & {*one.relative_to(kept).parts}]
    yield "nothing but the game's own is in its save", sorted(one.name for one in strangers) == ["activity.prefs", "cellar", "default_prefs.prefs", "save.dat", "slot_one.prefs"], strangers


def main():
    parse = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parse.add_argument("--hvm", type=lambda path: Path(path).resolve(strict=True), required=True)
    parse.add_argument("--archive", type=Path, required=True)
    parse.add_argument("--only", nargs="+", default=[], help="these parts, such as games or clock")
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
        parts = [alarm, home_screen, recent_apps, notifications, settings, clock, calculator, saves, games]   # the longest first, and the busiest last
        parts = [part for part in parts if not tools.only or part.__name__ in tools.only]
        with ThreadPoolExecutor(4) as pool:
            for answers in pool.map(lambda part: list(part(Phone(tools.hvm, work, part.__name__))), parts):
                for what, good, seen in answers:
                    print(("ok   " if good else "FAIL ") + what + ("" if good else f"\n     {seen}"))
                    failed += not good
    print(f"{failed} failed")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
