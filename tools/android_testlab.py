#!/usr/bin/env python3
"""HydrogenVM Android Test Lab runner.

Builds tests/android/testlab.c into an armeabi-v7a library with plain clang (no NDK), wraps it in
a minimal imported-APK bundle, runs it through `hvm run --gpu` and checks the per-case output.

    python3 tools/android_testlab.py                 # build/hvm, report in build/android-testlab
    python3 tools/android_testlab.py --phone         # also run under phone mode

Exit status: 0 all cases passed, 1 a case failed, 2 the run itself broke (no clang, crash, ...).
"""
import argparse
import json
import os
import plistlib
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import zipfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import android_library_tests  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "tests" / "android" / "testlab.c"
NA_SRC = ROOT / "tests" / "android" / "native_activity_test.c"
LIB = "libhvmtestlab.so"
NA_LIB = "libhvmnativeactivity.so"
LIFECYCLE_SRC = ROOT / "tests" / "android" / "native_lifecycle_test.c"
LIFECYCLE_LIB = "libhvmnativelifecycle.so"
SLOW_SRC = ROOT / "tests" / "android" / "slow_pause_test.c"
CLANG_FLAGS = ["--target=armv7a-linux-androideabi19", "-march=armv7-a", "-mfloat-abi=softfp", "-marm",
               "-O1", "-fPIC", "-shared", "-nostdlib", "-fuse-ld=lld", "-ffreestanding",
               "-fno-builtin", "-fno-stack-protector", "-Wl,-soname," + LIB]
PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
\t<key>CFBundleIdentifier</key><string>com.hydrogenvm.androidtestlab</string>
\t<key>CFBundleName</key><string>Android Test Lab</string>
\t<key>CFBundleExecutable</key><string>lib/armeabi-v7a/{lib}</string>
\t<key>HydrogenVMAndroidLibrary</key><string>lib/armeabi-v7a/{lib}</string>
\t<key>HydrogenVMAndroidEngine</key><string>{engine}</string>
\t<key>HydrogenVMAndroidEngineSupport</key><string>driver</string>
\t<key>MinimumOSVersion</key><string>Android</string>
</dict>
</plist>
"""
LINE = re.compile(r"^(ok|FAIL) ([^:\n]+?)(?:: (.*))?$")


def find_clang() -> str:
    for name in ("clang", "clang-18", "clang-17", "clang-19"):
        path = shutil.which(name)
        if path:
            return path
    raise SystemExit("[android-testlab] clang not found")


def build_bundle(work: Path, src: Path = SRC, lib: str = LIB, name: str = "AndroidTestLab.app", engine: str = "Test Lab") -> Path:
    app = work / name
    libdir = app / "lib" / "armeabi-v7a"
    libdir.mkdir(parents=True, exist_ok=True)
    flags = [f if not f.startswith("-Wl,-soname,") else f"-Wl,-soname,{lib}" for f in CLANG_FLAGS]
    if src == SRC:   # it needs a library of its own, as a game needs its C++ one
        own = [f if not f.startswith("-Wl,-soname,") else "-Wl,-soname,libhvmown.so" for f in CLANG_FLAGS]
        subprocess.run([find_clang(), *own, "-Wl,--hash-style=gnu,--pack-dyn-relocs=android+relr", str(src.parent / "testlab_own.c"), "-o", str(libdir / "libhvmown.so")], check=True)
        flags.append(str(libdir / "libhvmown.so"))
    cmd = [find_clang(), *flags, "-I", str(src.parent), str(src), "-o", str(libdir / lib)]
    subprocess.run(cmd, check=True)
    (app / "Info.plist").write_text(PLIST.format(lib=lib, engine=engine))
    return app


def parse(output: str) -> list:
    cases = []
    for line in output.splitlines():
        m = LINE.match(line.strip())
        if m:
            cases.append({"name": m.group(2), "passed": m.group(1) == "ok", "detail": m.group(3) or ""})
    return cases


def run_once(hvm: str, app: Path, home: Path, phone: bool, timeout: int, extra_args: list[str] | None = None, mode_suffix: str = "") -> dict:
    cmd = [hvm, "run", str(app), "--gpu", "--home", str(home)]
    if phone:
        cmd.append("--phone")
    if extra_args:
        cmd.extend(extra_args)
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        out, code = proc.stdout + proc.stderr, proc.returncode
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or b"").decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        code = None
    cases = parse(out)
    finished = "done:" in out
    mode = ("phone" if phone else "desktop") + mode_suffix
    return {"mode": mode, "exitCode": code, "finished": finished,
            "cases": cases, "log": out[-20000:]}


def pixels(png: Path):
    """What a screenshot shows: at(x, y) in parts of its size, as (red, green, blue)."""
    data, at, packed = png.read_bytes(), 8, b""
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        part = data[at + 8:at + 8 + size]
        if kind == b"IHDR":
            width, height, depth, color = struct.unpack(">IIBB", part[:10])
            if depth != 8 or color not in (2, 6):
                raise ValueError("not a picture of 8 bits a colour")
        packed += part if kind == b"IDAT" else b""
        at += size + 12
    each = 4 if color == 6 else 3
    stride, raw, rows, above = width * each, zlib.decompress(packed), [], bytes(width * each)
    for y in range(height):
        how, row = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride) if how else ():
            left, up, corner = row[i - each] if i >= each else 0, above[i], above[i - each] if i >= each else 0
            guess = left + up - corner
            paeth = min((left, up, corner), key=lambda v: abs(guess - v))
            row[i] = (row[i] + (0, left, up, (left + up) // 2, paeth)[how]) & 255
        rows.append(row)
        above = row
    return lambda x, y: tuple(rows[int(y * height)][int(x * width) * each:][:3])


def check_picture(run: dict, png: Path, name: str, wanted: dict) -> None:
    """Adds a case: the screen shows these colours at these places."""
    try:
        at = pixels(png)
        seen = {place: at(*place) for place in wanted}
    except (OSError, ValueError, zlib.error) as e:
        run["cases"].append({"name": name, "passed": False, "detail": str(e)})
        return
    good = all(abs(a - b) <= 3 for place in wanted for a, b in zip(seen[place], wanted[place]))
    run["cases"].append({"name": name, "passed": good, "detail": "" if good else str(seen)})


def newer_manifest(sdk: int, needs_es3: bool) -> bytes:
    """Binary XML of a game for Android `sdk` and newer that knows OpenGL ES 3, and may need it."""
    return binary_xml(lambda element: element("manifest", {"package": "com.example.newer"}, (
        element("uses-sdk", {"minSdkVersion": sdk}),
        element("uses-feature", {"glEsVersion": 0x20000}),
        element("uses-feature", {"glEsVersion": 0x30000, **({} if needs_es3 else {"required": False})}))))


def launcher_manifest() -> bytes:
    """Binary XML for a launcher alias preceded by misleading intent filters."""
    return binary_xml(launcher_elements)


def launcher_elements(element) -> bytes:
    action = element("action", {"name": "android.intent.action.MAIN"})
    category = element("category", {"name": "android.intent.category.LAUNCHER"})
    launcher = element("intent-filter", children=(action, category))
    app = element("application", children=(
        element("activity", {"name": ".SplitFilters", "screenOrientation": 0}, (
            element("intent-filter", children=(action,)), element("intent-filter", children=(category,)))),
        element("activity", {"name": ".Disabled", "enabled": False}, (launcher,)),
        element("activity", {"name": "com.example.launcher.Play", "screenOrientation": 12}),   # userPortrait
        element("activity-alias", {"name": ".FromHome", "targetActivity": ".Play"}, (launcher,)),
    ))
    return element("manifest", {"package": "com.example.launcher"}, (app,))


def binary_xml(build) -> bytes:
    """What `build` makes with element(tag, attributes, children), with its strings before it."""
    strings: list[str] = []

    def string(value: str) -> int:
        if value not in strings:
            strings.append(value)
        return strings.index(value)

    def node(kind: int, payload: bytes) -> bytes:
        return struct.pack("<HHIII", kind, 16, 16 + len(payload), 1, 0xffffffff) + payload

    def element(tag: str, attrs=None, children=()) -> bytes:
        name = string(tag)
        attrs = attrs or {}
        start = struct.pack("<IIHHHHHH", 0xffffffff, name, 20, 20, len(attrs), 0, 0, 0)
        for key, value in attrs.items():
            attr_name = string(key)
            attr_value = string(value) if isinstance(value, str) else 0xffffffff
            kind, data = (3, attr_value) if isinstance(value, str) else (0x12 if isinstance(value, bool) else 0x10, int(value))
            start += struct.pack("<IIIHBBI", 0xffffffff, attr_name, attr_value, 8, 0, kind, data)
        return node(0x0102, start) + b"".join(children) + node(0x0103, struct.pack("<II", 0xffffffff, name))

    body = build(element)
    values = bytearray()
    offsets = []
    for value in strings:
        offsets.append(len(values))
        values += struct.pack("<H", len(value)) + value.encode("utf-16-le") + b"\0\0"
    values += b"\0" * (-len(values) % 4)
    start = 28 + 4 * len(offsets)
    pool = struct.pack("<HHIIIIII", 1, 28, start + len(values), len(offsets), 0, 0, start, 0)
    pool += struct.pack(f"<{len(offsets)}I", *offsets) + values
    return struct.pack("<HHI", 3, 8, 8 + len(pool) + len(body)) + pool + body


def run_import_check(hvm: str, work: Path, timeout: int) -> dict:
    fixtures = ROOT / "tests/android/java"
    images = [(fixtures / name).read_bytes() for name in ("classes.dex", "classes2.dex", "jni.dex")]
    base, feature = work / "base.apk", work / "feature.apk"
    with zipfile.ZipFile(base, "w", zipfile.ZIP_DEFLATED) as apk:
        apk.writestr("AndroidManifest.xml", launcher_manifest())
        apk.writestr("classes2.dex", images[1])
        apk.writestr("classes.dex", images[0])
        for invalid in ("nested/classes.dex", "classes01.dex", "classes1.dex", "classesExtra.dex"):
            apk.writestr(invalid, b"ignored")
    with zipfile.ZipFile(feature, "w", zipfile.ZIP_DEFLATED) as apk:
        apk.writestr("classes.dex", images[2])
    split = work / "split.apks"
    with zipfile.ZipFile(split, "w") as archive:
        archive.write(feature, feature.name)
        archive.write(base, base.name)

    cases = []
    for source, expected in ((base, images[:2]), (split, images)):
        destination = work / ("installed-" + source.stem)
        try:
            run = subprocess.run([hvm, "import", str(source), str(destination)], capture_output=True,
                                 text=True, timeout=timeout)
        except (OSError, subprocess.TimeoutExpired) as err:
            out_text = ""
            if isinstance(err, subprocess.TimeoutExpired):
                for part in (err.stdout, err.stderr):
                    if isinstance(part, bytes):
                        out_text += part.decode("utf-8", errors="replace")
                    elif isinstance(part, str):
                        out_text += part
            cases.append({"name": f"import {source.suffix} preserves canonical DEX images in order",
                          "passed": False, "detail": f"{err}\n{out_text}".strip()})
            continue
        bundles = list(destination.glob("*/*.app"))
        actual = {str(p.relative_to(bundles[0])): p.read_bytes() for p in bundles[0].rglob("*.dex")} if len(bundles) == 1 else {}
        wanted = dict(zip(("classes.dex", "classes2.dex", "classes3.dex"), expected))
        passed = run.returncode == 0 and actual == wanted
        if len(bundles) == 1:
            info = plistlib.loads((bundles[0] / "Info.plist").read_bytes())
            activity = info.get("HydrogenVMAndroidLauncherActivity")
        else:
            activity, info = None, {}
        cases.append({"name": f"import {source.suffix} takes the screen's direction from the activity a phone starts",
                      "passed": info.get("UISupportedInterfaceOrientations") == ["UIInterfaceOrientationPortrait"], "detail": str(info.get("UISupportedInterfaceOrientations"))})
        cases.append({"name": f"import {source.suffix} retains the enabled MAIN/LAUNCHER alias target",
                      "passed": activity == "com.example.launcher.Play", "detail": str(activity or "")})
        cases.append({"name": f"import {source.suffix} preserves canonical DEX images in order",
                      "passed": passed, "detail": "" if passed else run.stderr + repr(list(actual))})
    return {"mode": "APK import", "group": "java", "exitCode": 0, "finished": True,
            "cases": cases, "log": ""}


def compile_java_checks(work: Path, timeout: int, sources: list[str]) -> dict:
    """Object files for the DEX checks: what they share is compiled once, and everything side by side."""
    dex = ROOT / "src/runtime/android/dex"
    shared = [dex / (name + ".cpp") for name in ("DexFile", "CoreLang", "JavaText", "TextCodec", "CoreMath", "CoreRandom",
                                                 "CoreRegex", "Interpreter", "Heap", "Machine")]
    shared += [ROOT / "src/runtime/GuestClock.cpp", ROOT / "src/runtime/Rest.cpp"]
    if sys.platform == "darwin":
        shared.append(dex / "CoreRegexApple.mm")
    fixtures = [ROOT / "tests/android/java" / (source + ".cpp") for source in sources]
    compiler = shlex.split(os.environ.get("CXX", "c++"))

    def build(source: Path) -> tuple[Path, str]:
        made = work / (source.stem + ".o")
        command = [*compiler, "-std=c++20", "-O2", "-pthread", "-I", str(ROOT / "src"), "-c", str(source), "-o", str(made)]
        if source.suffix == ".mm":
            command.append("-fobjc-arc")
        try:
            run = subprocess.run(command, capture_output=True, text=True, timeout=timeout)
            return made, "" if run.returncode == 0 else run.stdout + run.stderr
        except (OSError, subprocess.TimeoutExpired) as err:
            return made, str(err)

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 1) as pool:
        built = dict(zip([*shared, *fixtures], pool.map(build, [*shared, *fixtures])))
    return {"compiler": compiler, "shared": [built[source] for source in shared],
            "checks": {source: built[fixture] for source, fixture in zip(sources, fixtures)}}


def run_java_check(work: Path, timeout: int, objects: dict, source: str, label: str) -> dict:
    """Run a host-side DEX check with the same C++ sources as the runtime."""
    parts = [objects["checks"][source], *objects["shared"]]
    executable = work / source
    libraries = ["-framework", "Foundation"] if sys.platform == "darwin" else ["-licui18n", "-licuuc"]
    try:
        if problems := "".join(problem for _, problem in parts):
            output, code = problems, 1
        else:
            run = subprocess.run([*objects["compiler"], "-pthread", *(str(made) for made, _ in parts), *libraries,
                                  "-o", str(executable)], capture_output=True, text=True, timeout=timeout)
            if run.returncode == 0:
                run = subprocess.run([str(executable), str(ROOT / "tests/android/java")], capture_output=True, text=True,
                                     timeout=timeout)
            output, code = run.stdout + run.stderr, run.returncode
    except (OSError, subprocess.TimeoutExpired) as err:
        output, code = str(err), None
    return {"mode": f"java ({label}, host)", "group": "java", "exitCode": code, "finished": "done:" in output,
            "cases": parse(output), "log": output[-20000:]}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("--hvm", default=str(ROOT / "build" / "hvm"))
    ap.add_argument("--out", default=str(ROOT / "build" / "android-testlab"))
    ap.add_argument("--phone", action="store_true", help="also run under phone mode")
    ap.add_argument("--timeout", type=int, default=120)
    args = ap.parse_args()

    if not Path(args.hvm).exists():
        print(f"[android-testlab] hvm not found at {args.hvm}", file=sys.stderr)
        return 2
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        app = build_bundle(work)
        na_app = build_bundle(work, NA_SRC, NA_LIB, "NativeActivityTest.app", "NativeActivity")
        java = ROOT / "tests/android/java"
        shutil.copyfile(java / "native-driver.dex", na_app / "classes.dex")
        bridge_app = build_bundle(work, java / "JniRoundTrip.c", LIB, "JniRoundTrip.app")
        shutil.copyfile(java / "jni.dex", bridge_app / "classes.dex")
        activity_app = build_bundle(work, java / "DexActivity.c", "libgdx.so", "DexActivity.app", "libGDX")
        activity_plist = activity_app / "Info.plist"
        props = plistlib.loads(activity_plist.read_bytes())
        props["HydrogenVMAndroidLauncherActivity"] = "test.Launcher"
        activity_plist.write_bytes(plistlib.dumps(props))
        shutil.copyfile(java / "activity.dex", activity_app / "classes.dex")
        tasks_app = build_bundle(work, java / "DexTasks.c", "libgdx.so", "DexTasks.app", "libGDX")
        props["HydrogenVMAndroidLauncherActivity"] = "test.Tasks"
        (tasks_app / "Info.plist").write_bytes(plistlib.dumps(props))
        shutil.copyfile(java / "tasks.dex", tasks_app / "classes.dex")
        boot_app = build_bundle(work, java / "DexBoot.c", "libgdx.so", "DexBoot.app", "libGDX")
        props["HydrogenVMAndroidLauncherActivity"] = "test.Boot"
        (boot_app / "Info.plist").write_bytes(plistlib.dumps(props))
        shutil.copyfile(java / "boot.dex", boot_app / "classes.dex")
        screens_app = build_bundle(work, java / "DexScreens.c", "libgdx.so", "DexScreens.app", "libGDX")
        props["HydrogenVMAndroidLauncherActivity"] = "hvm.screens.Screens"
        (screens_app / "Info.plist").write_bytes(plistlib.dumps(props))
        with zipfile.ZipFile(java / "screens.zip") as made:
            made.extractall(screens_app)
        play_app = work / "DexPlay.app"   # the same package, another of its activities
        shutil.copytree(screens_app, play_app)
        props["HydrogenVMAndroidLauncherActivity"] = "hvm.screens.Play"
        (play_app / "Info.plist").write_bytes(plistlib.dumps(props))
        draw_app = work / "DexDraw.app"   # and a third
        shutil.copytree(screens_app, draw_app)
        props["HydrogenVMAndroidLauncherActivity"] = "hvm.screens.Draw"
        (draw_app / "Info.plist").write_bytes(plistlib.dumps(props))
        words_app, turn_app, save_app = work / "DexWords.app", work / "DexTurn.app", work / "DexSave.app"
        views_app, menu_app, pixels_app = work / "DexViews.app", work / "DexMenu.app", work / "DexPixels.app"   # what is drawn without OpenGL too
        for made, activity in ((views_app, "Views"), (menu_app, "Views$Menu"), (pixels_app, "Pixels"), (words_app, "Words"), (turn_app, "Turn"), (save_app, "Save")):
            shutil.copytree(screens_app, made)
            props["HydrogenVMAndroidLauncherActivity"] = "hvm.screens." + activity
            (made / "Info.plist").write_bytes(plistlib.dumps(props))
        newer_apps = []
        for sdk, needs_es3 in ((26, True), (16, False)):
            newer_apps.append(build_bundle(work, ROOT / "tests/android/newer_android.c", LIB, f"Newer{sdk}.app"))
            (newer_apps[-1] / "AndroidManifest.xml").write_bytes(newer_manifest(sdk, needs_es3))
        lifecycle_app = build_bundle(work, LIFECYCLE_SRC, LIFECYCLE_LIB, "NativeLifecycleTest.app", "NativeActivity")
        slow_app = build_bundle(work, SLOW_SRC, "libunity.so", "SlowPauseTest.app", "Unity")
        xash_app = build_bundle(work, java / "XashActivityDriver.c", "libxash.so", "XashActivity.app", "Xash3D")
        unity4_app = build_bundle(work, java / "Unity4Driver.c", "libunity.so", "Unity4Driver.app", "Unity")
        checks = {
            "DexLayout": "DEX layout",
            "DexExecution": "Dalvik execution",
            "DexHeap": "heap of Java objects",
            "DexLinkage": "Dalvik class linkage and threads",
            "DexRandom": "java.util.Random",
            "DexMath": "java.lang.Math",
            "DexLang": "java.lang core",
            "DexRegex": "java.util.regex and Locale",
            "DexStdlib": "collections, reflection, and format",
        }
        objects = compile_java_checks(work, args.timeout, list(checks))
        runs = [run_import_check(args.hvm, work, args.timeout),
                *(run_java_check(work, args.timeout, objects, source, label) for source, label in checks.items())]
        cases = android_library_tests.run(str(Path(args.hvm).resolve()), work, seconds=args.timeout)
        runs.append({"mode": "desktop (Android's own library tests)", "group": "java", "exitCode": 0, "finished": True, "log": "",
                     "cases": [{key: case[key] for key in ("name", "passed", "detail")} for case in cases]})
        for phone in ([False, True] if args.phone else [False]):
            home = work / ("home-phone" if phone else "home")
            home.mkdir()
            runs.append(run_once(args.hvm, app, home, phone, args.timeout))
            for made in newer_apps:
                newer_home = work / (made.stem + ("-phone" if phone else ""))
                newer_home.mkdir()
                runs.append(run_once(args.hvm, made, newer_home, phone, args.timeout, mode_suffix=f" ({made.stem})"))
            bridge_home = work / ("jni-home-phone" if phone else "jni-home")
            bridge_home.mkdir()
            runs.append(run_once(args.hvm, bridge_app, bridge_home, phone, args.timeout,
                                 mode_suffix=" (DEX JNI round-trip)"))
            runs[-1]["group"] = "java"
            activity_home = work / ("activity-home-phone" if phone else "activity-home")
            activity_home.mkdir()
            runs.append(run_once(args.hvm, activity_app, activity_home, phone, args.timeout,
                                 extra_args=["--run-for", "1", "--graceful"], mode_suffix=" (DEX activity)"))
            runs[-1]["group"] = "java"
            tasks_home = work / ("tasks-home-phone" if phone else "tasks-home")
            tasks_home.mkdir()
            runs.append(run_once(args.hvm, tasks_app, tasks_home, phone, args.timeout,
                                 extra_args=["--run-for", "2", "--graceful"], mode_suffix=" (DEX tasks)"))
            runs[-1]["group"] = "java"
            boot_home = work / ("boot-home-phone" if phone else "boot-home")
            boot_home.mkdir()
            runs.append(run_once(args.hvm, boot_app, boot_home, phone, args.timeout,
                                 extra_args=["--run-for", "5", "--graceful"], mode_suffix=" (Android's own classes)"))
            runs[-1]["group"] = "java"
            screens_home = work / ("screens-home-phone" if phone else "screens-home")
            screens_home.mkdir()
            runs.append(run_once(args.hvm, screens_app, screens_home, phone, args.timeout,
                                 extra_args=["--run-for", "3", "--graceful"], mode_suffix=" (a game's own screens)"))
            runs[-1]["group"] = "java"
            play_home, fingers = work / ("play-home-phone" if phone else "play-home"), work / "fingers"
            play_home.mkdir()
            fingers.write_text("")
            # One finger on each half of the screen, once it is there; the first moves, both leave.
            two = threading.Timer(2.5, fingers.write_text, ["touch 0 160 142 1\ntouch 0 160 426 2\ntouch 1 170 142 1\ntouch 3 160 426 2\ntouch 3 170 142 1\n"])
            two.start()
            runs.append(run_once(args.hvm, play_app, play_home, phone, args.timeout,
                                 extra_args=["--run-for", "5", "--graceful", "--input-file", str(fingers)], mode_suffix=" (views, surfaces and fingers)"))
            two.join()
            runs[-1]["group"] = "java"
            draw_home = work / ("draw-home-phone" if phone else "draw-home")
            draw_home.mkdir()
            runs.append(run_once(args.hvm, draw_app, draw_home, phone, args.timeout,
                                 extra_args=["--run-for", "3", "--graceful"], mode_suffix=" (pictures, shapes and letters)"))
            runs[-1]["group"] = "java"
            words_home = work / ("words-home-phone" if phone else "words-home")
            words_home.mkdir()
            runs.append(run_once(args.hvm, words_app, words_home, phone, args.timeout,
                                 extra_args=["--run-for", "3", "--graceful"], mode_suffix=" (styled text, and what libraries over views ask for)"))
            runs[-1]["group"] = "java"
            save_home = work / ("save-home-phone" if phone else "save-home")
            save_home.mkdir()
            runs.append(run_once(args.hvm, save_app, save_home, phone, args.timeout,
                                 extra_args=["--run-for", "3", "--graceful"], mode_suffix=" (how a game saves: files, objects, text and checksums)"))
            runs[-1]["group"] = "java"
            red, green, blue, half = (255, 0, 0), (0, 255, 0), (0, 0, 255), (0, 128, 128)
            quarters, across = ((.25, .25), (.75, .25), (.25, .75), (.75, .75)), ((.1, .5), (.4, .1), (.4, .9), (.75, .5))
            for made, what, name, places, colors in (
                    (views_app, "views that draw themselves", "views lie over the game's own picture", quarters, (red, green, green, half)),
                    (menu_app, "a screen without OpenGL", "a screen made of views alone is seen", quarters, (red, blue, blue, blue)),
                    (pixels_app, "pictures from native code", "what native code draws in the window is seen", across, (blue, red, red, green)),
                    (turn_app, "a game that turns the screen", "the screen is upright", quarters, (red, red, blue, blue))):
                home = work / (made.stem + ("-home-phone" if phone else "-home"))
                home.mkdir()
                shown = home / "shown.png"
                runs.append(run_once(args.hvm, made, home, phone, args.timeout,
                                     extra_args=["--run-for", "3", "--graceful", "--screenshot", str(shown)], mode_suffix=f" ({what})"))
                runs[-1]["group"] = "java"
                check_picture(runs[-1], shown, name, dict(zip(places, colors)))
            xash_home = work / ("xash-home-phone" if phone else "xash-home")
            xash_home.mkdir()
            runs.append(run_once(args.hvm, xash_app, xash_home, phone, args.timeout, mode_suffix=" (XashActivity)"))
            unity4_home = work / ("unity4-home-phone" if phone else "unity4-home")
            unity4_home.mkdir()
            runs.append(run_once(args.hvm, unity4_app, unity4_home, phone, args.timeout,
                                 extra_args=["--run-for", "3", "--graceful"], mode_suffix=" (Unity 4 driver)"))
            na_home = work / ("na-home-phone" if phone else "na-home")
            na_home.mkdir()
            runs.append(run_once(args.hvm, na_app, na_home, phone, args.timeout,
                                 extra_args=["--tap", "100,100@0.5", "--for", "5s"],
                                 mode_suffix=" (NativeActivity)"))
            lifecycle_home = work / ("lifecycle-home-phone" if phone else "lifecycle-home")
            lifecycle_home.mkdir()
            runs.append(run_once(args.hvm, lifecycle_app, lifecycle_home, phone, args.timeout,
                                 extra_args=["--lifecycle", "bg@0.6,fg@1.2", "--run-for", "2", "--graceful"],
                                 mode_suffix=" (native game paused, resumed and closed)"))
            slow_home = work / ("slow-home-phone" if phone else "slow-home")
            slow_home.mkdir()
            runs.append(run_once(args.hvm, slow_app, slow_home, phone, args.timeout,
                                 extra_args=["--speed", "0.1", "--run-for", "1.5", "--graceful", "--lifecycle",
                                             "bg@0.6,fg@0.8,bg@0.83,fg@1,bg@1.03,fg@1.2"],
                                 mode_suffix=" (put away in slow motion)"))

    (out / "report.json").write_text(json.dumps({"runs": runs}, indent=2))
    broken = failed = 0
    for run in runs:
        print(f"── {run['mode']} ──")
        for c in run["cases"]:
            print(f"  {'ok  ' if c['passed'] else 'FAIL'} {c['name']}" + (f" — {c['detail']}" if c["detail"] else ""))
        failed += sum(not c["passed"] for c in run["cases"])
        bad_exit = run["exitCode"] not in (0, 1)
        if not run["finished"] or not run["cases"] or (run.get("group") == "java" and bad_exit):
            broken += 1
            print(f"  run did not finish (exit {run['exitCode']}); last output:")
            print("    " + "\n    ".join(run["log"].splitlines()[-25:]))
        elif bad_exit:
            print(f"  process exited {run['exitCode']} after reporting completion")
    total = sum(len(r["cases"]) for r in runs)
    print(f"{total - failed}/{total} passed" + (", run broke" if broken else ""))
    return 2 if broken else (1 if failed else 0)


if __name__ == "__main__":
    sys.exit(main())
