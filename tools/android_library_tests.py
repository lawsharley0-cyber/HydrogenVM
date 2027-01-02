#!/usr/bin/env python3
"""Runs Android's own tests of its Java library (java.lang, java.util, java.text, java.math, java.io) in HydrogenVM.

    python3 tools/android_library_tests.py --hvm build/hvm            # all; tools/android_testlab.py does this too
    python3 tools/android_library_tests.py --hvm build/hvm DecimalFormatTest   # only classes with this in their name
    python3 tools/android_library_tests.py --build r8.jar             # makes tests/android/library/tests.zip again; needs javac and the network

The tests are Android 4.0.4's (platform/libcore, tag android-4.0.4_r2.1, Apache License 2.0): list.txt names their files, which
--build fetches; own/ has the little of JUnit 3 they use, and Generate.java writes what runs them. known.txt names the tests
that fail and why: a failure that isn't there is a mistake, and a line there whose test passes can go.
"""
import argparse
import base64
import concurrent.futures
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HERE, BOOT = ROOT / "tests/android/library", ROOT / "src/runtime/android/boot/java"
SOURCE = "https://android.googlesource.com/platform/libcore/+/android-4.0.4_r2.1/"
# Android removed Thread.stop and suspend of a running thread; these wait for it forever.
WITHOUT = ["OldThreadTest.test_stop", "OldThreadTest.test_stopLjava_lang_Throwable_subtest0", "OldThreadTest.test_suspend"]


def fetch(name: str, folder: Path) -> Path:
    for part in ("luni", "support"):
        for wait in (1, 3, 0):
            try:
                with urllib.request.urlopen(f"{SOURCE}{part}/src/test/java/{name}?format=TEXT", timeout=40) as answer:
                    text = base64.b64decode(answer.read()).decode()
                made = folder / name
                made.parent.mkdir(parents=True, exist_ok=True)
                made.write_text(text.replace("public final class ", "public class "))   # ours extend them
                return made
            except urllib.error.HTTPError as no:
                if no.code == 404:
                    break
                time.sleep(wait)
            except OSError:
                time.sleep(wait)
    raise SystemExit(f"{name}: not there, or no network")


def build(d8: Path) -> None:
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        with concurrent.futures.ThreadPoolExecutor(6) as pool:
            sources = list(pool.map(lambda name: fetch(name, work / "source"), (HERE / "list.txt").read_text().split()))
        # What a test uses by name of Android's library that the JDK doesn't have. Only to compile with: the engine has them.
        for part in ("org/kxml2", "org/xmlpull", "org/apache/harmony/xml", "libcore"):
            (work / "android" / part).parent.mkdir(parents=True, exist_ok=True)
            (work / "android" / part).symlink_to(BOOT / part)
        java = ["javac", "-nowarn", "-encoding", "UTF-8", "--release", "8"]
        subprocess.run([*java, "-d", work / "ours", "-sourcepath", work / "android", *(BOOT / "org/kxml2/io").glob("*.java"), BOOT / "org/apache/harmony/xml/ExpatReader.java"], check=True)
        java += ["-cp", f"{work / 'tests'}:{work / 'ours'}"]
        (work / "made").mkdir()
        own = [f for f in (HERE / "own").rglob("*.java") if "android" not in f.relative_to(HERE / "own").parts[0]]
        subprocess.run([*java, "-d", work / "tests", *sources, *own], check=True)
        subprocess.run(["javac", "-d", work / "tool", HERE / "Generate.java"], check=True)
        subprocess.run(["java", "-cp", f"{work / 'tool'}:{work / 'tests'}:{work / 'ours'}", "Generate", work / "tests", work / "made", work / "tests.txt", *WITHOUT], check=True)
        subprocess.run([*java, "-d", work / "run", *(work / "made").glob("*.java"), *(HERE / "own/android").rglob("*.java")], check=True)
        classes = [*(work / "tests").rglob("*.class"), *(work / "run/hvm").glob("*.class")]
        subprocess.run(["java", "-cp", d8, "com.android.tools.r8.D8", "--min-api", "15", "--release", "--output", work, *classes], check=True, stderr=subprocess.DEVNULL)
        with zipfile.ZipFile(HERE / "tests.zip", "w") as made:
            for name in ("classes.dex", "tests.txt"):
                made.writestr(zipfile.ZipInfo(name), (work / name).read_bytes(), zipfile.ZIP_DEFLATED, 9)   # no time in it: the same bytes each time
        print((work / "tests.txt").read_text())


def known() -> dict[str, str]:
    """Tests that are known to fail, as Class.test, with the reason above them."""
    out, why = {}, ""
    for line in (HERE / "known.txt").read_text().splitlines():
        if line.startswith("#"):
            why = line[1:].strip()
        elif line.strip():
            out[line.strip()] = why
    return out


def run(hvm: str, work: Path, only: str = "", seconds: int = 60) -> list[dict]:
    """One case for each class of tests: {"name", "passed", "detail"}; "gone" has known failures that pass now."""
    from android_testlab import build_bundle   # which uses this file too
    base = build_bundle(work, ROOT / "tests/android/java/DexBoot.c", "libgdx.so", "Library.app", "libGDX")
    with zipfile.ZipFile(HERE / "tests.zip") as made:
        (base / "classes.dex").write_bytes(made.read("classes.dex"))
        classes = [(n, *line.split()) for n, line in enumerate(made.read("tests.txt").decode().splitlines())]
    fails = known()

    def one(item: tuple[int, str, str]) -> dict:
        n, name, count = item
        folder = work / f"library-{n}"
        home = folder / "home"
        app = shutil.copytree(base, folder / "Library.app")
        home.mkdir()
        props = plistlib.loads((app / "Info.plist").read_bytes()) | {"HydrogenVMAndroidLauncherActivity": f"hvm.A{n}"}
        (app / "Info.plist").write_bytes(plistlib.dumps(props))
        log, text, until = folder / "log", "", time.monotonic() + seconds
        with open(log, "w") as out:
            env = os.environ | {"HOME": str(home), "TZ": "UTC"}
            process = subprocess.Popen([hvm, "run", str(app), "--gpu", "--home", str(home), "--run-for", str(seconds)], stdout=out, stderr=subprocess.STDOUT, env=env)
            while "[test]: done" not in text and process.poll() is None and time.monotonic() < until:
                time.sleep(.1)
                text = log.read_text(errors="replace")
            process.kill()
            process.wait()
        text = log.read_text(errors="replace")
        ended = dict(re.findall(r"\[test\]: end (\S+) (.*)", text))
        short = name.rpartition(".")[2]
        label = lambda test: f"{name}.{test}"
        wrong = [f"{test}: {what[5:]}" for test, what in ended.items() if what != "ok" and label(test) not in fails]
        if len(ended) != int(count):
            began = re.findall(r"\[test\]: run (\S+)", text)
            said = re.findall(r"(?:HydrogenVM error|Crash).*", text)
            wrong.append(f"stopped in {began[-1] if began else 'its start'}, {len(ended)} of {count} tests ran {' '.join(said[-1:])}")
        good = sum(what == "ok" for what in ended.values())
        return {"name": f"{name.rpartition('.java.')[2].rpartition('.')[0]} {short} ({name.split('.')[0]}): {good} of {count}", "passed": not wrong, "detail": " | ".join(wrong)[:600],
                "good": good, "gone": [label(test) for test, what in ended.items() if what == "ok" and label(test) in fails]}

    with concurrent.futures.ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
        return list(pool.map(one, [item for item in classes if only in item[1]]))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("only", nargs="?", default="")
    parser.add_argument("--hvm", default=str(ROOT / "build/hvm"))
    parser.add_argument("--build", type=Path, metavar="R8_JAR")
    args = parser.parse_args()
    if args.build:
        try:
            build(args.build.resolve())
        except subprocess.CalledProcessError as failed:
            raise SystemExit(f"{failed.cmd[0]} failed; what it said is above")
        return 0
    with tempfile.TemporaryDirectory() as folder:
        cases = run(str(Path(args.hvm).resolve()), Path(folder), args.only)
    for case in cases:
        if not case["passed"]:
            print("FAIL", case["name"], "-", case["detail"])
        for name in case["gone"]:
            print("note:", name, "passes now: take it off known.txt")
    print(sum(case["good"] for case in cases), "tests passed,", sum(not case["passed"] for case in cases), "of", len(cases), "classes have a failure that known.txt doesn't name")
    return any(not case["passed"] for case in cases)


if __name__ == "__main__":
    sys.exit(main())
