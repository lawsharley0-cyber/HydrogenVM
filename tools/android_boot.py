#!/usr/bin/env python3
"""Builds the classes of Android's own Java library that HydrogenVM ships (src/runtime/android/boot).

    python3 tools/android_boot.py --d8 r8.jar          # needs javac; writes src/runtime/android/boot/boot.inc

The sources in boot/java are Android 4.0.4's, unchanged (NOTICE.txt there). Add a file there, run this and commit both.
r8.jar comes from https://dl.google.com/dl/android/maven2/com/android/tools/r8/8.7.18/r8-8.7.18.jar.

    python3 tools/android_boot.py --d8 r8.jar --test   # the check in tests/android/java: Boot.java to boot.dex
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BOOT, TEST = ROOT / "src/runtime/android/boot", ROOT / "tests/android/java"
# What the sources need to compile and the engine has: not in the DEX file.
STUBS = {"sun/misc/Unsafe.java": """package sun.misc;
public final class Unsafe {
    public static native Unsafe getUnsafe();
    public native long objectFieldOffset(java.lang.reflect.Field f);
    public native int arrayBaseOffset(Class c);
    public native int arrayIndexScale(Class c);
    public native boolean compareAndSwapInt(Object o, long at, int a, int b);
    public native boolean compareAndSwapLong(Object o, long at, long a, long b);
    public native boolean compareAndSwapObject(Object o, long at, Object a, Object b);
    public native int getInt(Object o, long at);
    public native int getIntVolatile(Object o, long at);
    public native long getLong(Object o, long at);
    public native long getLongVolatile(Object o, long at);
    public native Object getObject(Object o, long at);
    public native Object getObjectVolatile(Object o, long at);
    public native void putInt(Object o, long at, int v);
    public native void putIntVolatile(Object o, long at, int v);
    public native void putOrderedInt(Object o, long at, int v);
    public native void putLong(Object o, long at, long v);
    public native void putLongVolatile(Object o, long at, long v);
    public native void putOrderedLong(Object o, long at, long v);
    public native void putObject(Object o, long at, Object v);
    public native void putObjectVolatile(Object o, long at, Object v);
    public native void putOrderedObject(Object o, long at, Object v);
}
""", "android/util/Log.java": "package android.util; public class Log { public static native int e(String tag, String text); }"}


ANDROID = {"android/util/Log.java": "package android.util; public class Log { public static native int e(String tag, String text); }",
           "android/util/LruCache.java": """package android.util;
public class LruCache<K, V> {
    public LruCache(int size) {}
    public native V get(K key);
    public native V put(K key, V value);
    public native int size();
}
""",
           "android/app/Activity.java": """package android.app;
public class Activity {
    public void onCreate(android.os.Bundle b) {}
    public Application getApplication() { return null; }
    public ActionBar getActionBar() { return null; }
}
""",
           "android/app/ActionBar.java": "package android.app; public abstract class ActionBar {}",
           "android/app/Application.java": """package android.app;
import android.os.Bundle;
public class Application {
    public interface ActivityLifecycleCallbacks {
        void onActivityCreated(Activity a, Bundle b);
        void onActivityStarted(Activity a);
        void onActivityResumed(Activity a);
        void onActivityPaused(Activity a);
        void onActivityStopped(Activity a);
        void onActivitySaveInstanceState(Activity a, Bundle b);
        void onActivityDestroyed(Activity a);
    }
    public native void registerActivityLifecycleCallbacks(ActivityLifecycleCallbacks c);
}
""",
           "android/os/Bundle.java": "package android.os; public class Bundle {}"}


def put(root: Path, files: dict[str, str]) -> list[Path]:
    for name, text in files.items():
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text(text)
    return [root / name for name in files]


def dex(d8: Path, work: Path, sources: list[Path], stubs: dict[str, str], *flags: str, api: int = 15) -> bytes:
    """Compiles them all and leaves the stubs out of the DEX file."""
    out = work / "out"
    subprocess.run(["javac", "-nowarn", "-g:none", "-XDstringConcat=inline", *flags, "-d", str(out), *map(str, sources)], check=True)
    left_out = {Path(name).with_suffix("") for name in stubs}
    classes = sorted(str(c) for c in out.rglob("*.class") if c.relative_to(out).with_name(c.stem.split("$")[0]) not in left_out)
    subprocess.run(["java", "-cp", str(d8), "com.android.tools.r8.D8", "--min-api", str(api), "--release", "--output", str(work), *classes],
                   check=True)
    return (work / "classes.dex").read_bytes()


def library(d8: Path, work: Path) -> bytes:
    patch = work / "patch/java.base"
    sources = put(patch, {str(f.relative_to(BOOT / "java")): f.read_text() for f in sorted((BOOT / "java").rglob("*.java"))})
    return dex(d8, work, sources + put(patch, STUBS), STUBS, "--patch-module", f"java.base={patch}", api=24)   # interfaces keep their default methods


def write_library(code: bytes) -> None:
    words = [f"0x{w:x}" for (w,) in struct.iter_unpack("<Q", code + bytes(-len(code) % 8))]
    lines = [",".join(words[i:i + 8]) + "," for i in range(0, len(words), 8)]
    (BOOT / "boot.inc").write_text("// Made by tools/android_boot.py from the sources in java/; see NOTICE.txt.\n"
                                   f"constexpr size_t kBootSize = {len(code)};\nconstexpr uint64_t kBootWords[] = {{\n"
                                   + "\n".join(lines) + "\n};\n")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--d8", type=Path, required=True)
    parser.add_argument("--test", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        work, d8 = Path(folder), args.d8.resolve()
        try:
            if args.test:
                own = {str(f.relative_to(BOOT / "java")): f.read_text() for part in ("org", "android", "com")   # a desktop has none
                       for f in sorted((BOOT / "java" / part).rglob("*.java"))}
                code = dex(d8, work, [TEST / "Boot.java", *put(work / "stubs", own | ANDROID)], own | ANDROID)
                (TEST / "boot.dex").write_bytes(code)
            else:
                code = library(d8, work)
                write_library(code)
        except subprocess.CalledProcessError as failed:
            raise SystemExit(f"{failed.cmd[0]} failed; what it said is above")
    print(len(code), "bytes of DEX")


if __name__ == "__main__":
    main()
