#!/usr/bin/env python3
"""Builds the classes of Android's own Java library that HydrogenVM ships (src/runtime/android/boot).

    python3 tools/android_boot.py --d8 r8.jar --library android.jar   # needs javac; writes src/runtime/android/boot/boot.inc

The sources in boot/java (Java's own classes) and boot/drawing (android.graphics, whose native methods are in
dex/Drawing.cpp) are Android 4.0.4's (NOTICE.txt there says what changed). Add a file there, run this and commit both.
r8.jar comes from https://dl.google.com/dl/android/maven2/com/android/tools/r8/8.7.18/r8-8.7.18.jar.

    python3 tools/android_boot.py --d8 r8.jar --test   # the check in tests/android/java: Boot.java to boot.dex
    python3 tools/android_boot.py --d8 r8.jar --screens aapt2 android.jar newer/android.jar   # Screens.java, Play.java, Draw.java, Views.java, Pixels.java, Words.java, Turn.java, Save.java, Kept.java, Later.java and screens/ to screens.zip

aapt2 is in https://dl.google.com/dl/android/maven2/com/android/tools/build/aapt2/8.7.3-12006047/aapt2-8.7.3-12006047-linux.jar,
android.jar in https://dl.google.com/android/repository/android-15_r05.zip, the newer one, which has the names of what later pictures say, in platform-24_r02.zip there.
"""
import argparse
import struct
import subprocess
import tempfile
import zipfile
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
""", "javax/xml/validation/Schema.java": "package javax.xml.validation; public abstract class Schema {}"}   # Android has none that works either
# The same for both.
PHONE = {"android/util/Log.java": """package android.util;
public class Log {
    public static native int e(String tag, String text);
    public static native int e(String tag, String text, Throwable t);
}
""",
         "android/os/Handler.java": """package android.os;
public class Handler {
    public Handler() {}
    public Handler(Looper l) {}
    public void handleMessage(Message m) {}
    public final native Looper getLooper();
    public final native boolean hasMessages(int what);
    public final native boolean sendEmptyMessageAtTime(int what, long millis);
    public final native boolean sendEmptyMessageDelayed(int what, long millis);
    public final native Message obtainMessage(int what);
    public final native boolean sendMessage(Message m);
    public final native boolean sendMessageDelayed(Message m, long millis);
    public final native void removeMessages(int what);
}
""", "android/os/Message.java": "package android.os; public final class Message { public int what; }",
         "android/util/DisplayMetrics.java": "package android.util; public class DisplayMetrics { public int widthPixels, heightPixels; }",
         "android/os/Looper.java": "package android.os; public class Looper {}",
         "android/os/Build.java": "package android.os; public class Build { public static class VERSION_CODES { public static final int FROYO = 8; } }",
         "android/content/pm/ApplicationInfo.java": "package android.content.pm; public class ApplicationInfo { public int targetSdkVersion; }",
         "android/content/Context.java": "package android.content; public abstract class Context { public abstract android.content.pm.ApplicationInfo getApplicationInfo(); public abstract android.content.res.Resources getResources(); }",
         "android/content/res/Resources.java": "package android.content.res; public class Resources { public native android.util.DisplayMetrics getDisplayMetrics(); }",
         "android/view/MotionEvent.java": """package android.view;
public final class MotionEvent {
    public static final int ACTION_MASK = 255, ACTION_DOWN = 0, ACTION_UP = 1, ACTION_MOVE = 2, ACTION_CANCEL = 3, ACTION_POINTER_DOWN = 5, ACTION_POINTER_UP = 6,
                            ACTION_POINTER_INDEX_MASK = 0xff00, ACTION_POINTER_INDEX_SHIFT = 8;
    public static native MotionEvent obtain(MotionEvent other);
    public static native String actionToString(int action);
    public native void recycle();
    public native int getAction();
    public native int getActionMasked();
    public native int getActionIndex();
    public native int getPointerCount();
    public native int getPointerId(int index);
    public native int findPointerIndex(int id);
    public native long getDownTime();
    public native long getEventTime();
    public native float getX();
    public native float getX(int index);
    public native float getY();
    public native float getY(int index);
    public native float getRawX();
    public native float getRawY();
    public native float getPressure(int index);
}
""", "android/view/VelocityTracker.java": """package android.view;
public final class VelocityTracker {
    public static native VelocityTracker obtain();
    public native void recycle();
    public native void addMovement(MotionEvent e);
    public native void computeCurrentVelocity(int units, float max);
    public native float getXVelocity();
    public native float getYVelocity();
    public native float getXVelocity(int id);
    public native float getYVelocity(int id);
}
""", "android/view/ViewConfiguration.java": """package android.view;
public class ViewConfiguration {
    public static native ViewConfiguration get(android.content.Context c);
    public static native int getLongPressTimeout();
    public static native int getTapTimeout();
    public static native int getDoubleTapTimeout();
    public static native int getTouchSlop();
    public static native int getDoubleTapSlop();
    public static native int getMinimumFlingVelocity();
    public static native int getMaximumFlingVelocity();
    public native int getScaledTouchSlop();
    public native int getScaledDoubleTapSlop();
    public native int getScaledEdgeSlop();
    public native int getScaledMinimumFlingVelocity();
    public native int getScaledMaximumFlingVelocity();
}
""",
         "android/os/SystemClock.java": "package android.os; public final class SystemClock { public static native long elapsedRealtime(); }"}
STUBS |= PHONE
# What the check needs besides.
ANDROID = PHONE | {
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


# Views that the engine has; the sources only hold the enums inside them.
HOSTS = {"android/widget/ImageView", "android/widget/TextView"}


def put(root: Path, files: dict[str, str]) -> list[Path]:
    for name, text in files.items():
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text(text)
    return [root / name for name in files]


def compile_java(out: Path, sources: list[Path], *flags: str) -> None:
    subprocess.run(["javac", "-nowarn", "-encoding", "UTF-8", "-g:none", "-XDstringConcat=inline", *flags, "-d", str(out), *map(str, sources)], check=True)


def dex(d8: Path, work: Path, stubs: dict[str, str], api: int = 15) -> bytes:
    """What was compiled as a DEX file, without the stubs."""
    out = work / "out"
    left_out = {Path(name).with_suffix("") for name in stubs}
    classes = sorted(str(c) for c in out.rglob("*.class") if c.relative_to(out).with_name(c.stem.split("$")[0]) not in left_out
                     and str(c.relative_to(out).with_suffix("")) not in HOSTS)
    subprocess.run(["java", "-cp", str(d8), "com.android.tools.r8.D8", "--min-api", str(api), "--release", "--output", str(work), *classes],
                   check=True)
    return (work / "classes.dex").read_bytes()


# android.jar has it without the density that the drawing classes ask for. The engine has its own.
DENSITY = {"android/util/DisplayMetrics.java": """package android.util;
public class DisplayMetrics {
    public static final int DENSITY_LOW = 120, DENSITY_MEDIUM = 160, DENSITY_TV = 213, DENSITY_HIGH = 240, DENSITY_XHIGH = 320, DENSITY_DEFAULT = 160;
    public static int DENSITY_DEVICE;
    public int widthPixels, heightPixels, densityDpi, noncompatWidthPixels, noncompatDensityDpi;
    public float density, scaledDensity, xdpi, ydpi, noncompatDensity, noncompatScaledDensity;
}
"""}


def library(d8: Path, work: Path, android: Path) -> bytes:
    patch = work / "patch/java.base"
    sources = put(patch, {str(f.relative_to(BOOT / "java")): f.read_text() for f in sorted((BOOT / "java").rglob("*.java"))})
    compile_java(work / "out", sources + put(patch, STUBS), "--patch-module", f"java.base={patch}")
    compile_java(work / "out", sorted((BOOT / "drawing").rglob("*.java")) + put(work / "density", DENSITY), "--release", "8", "-cp", f"{android}:{work / 'out'}")
    return dex(d8, work, STUBS | DENSITY, api=24)   # interfaces keep their default methods


def write_library(code: bytes) -> None:
    words = [f"0x{w:x}" for (w,) in struct.iter_unpack("<Q", code + bytes(-len(code) % 8))]
    lines = [",".join(words[i:i + 8]) + "," for i in range(0, len(words), 8)]
    (BOOT / "boot.inc").write_text("// Made by tools/android_boot.py from the sources in java/; see NOTICE.txt.\n"
                                   f"constexpr size_t kBootSize = {len(code)};\nconstexpr uint64_t kBootWords[] = {{\n"
                                   + "\n".join(lines) + "\n};\n")


def screens(d8: Path, work: Path, aapt2: Path, android: Path, named: Path) -> None:
    """tests/android/java: Screens.java, Play.java, Draw.java, Views.java, Pixels.java, Words.java, Turn.java, Save.java, Kept.java, Later.java and screens/ to screens.zip, what an APK of them holds."""
    source, kept = TEST / "screens", ("classes.dex", "resources.arsc", "AndroidManifest.xml", "res/")
    subprocess.run([aapt2, "compile", "--dir", source / "res", "-o", work / "compiled.zip"], check=True)
    subprocess.run([aapt2, "link", "-I", named, "--manifest", source / "AndroidManifest.xml", "--java", work / "gen", "-o", work / "linked.zip",
                    "--auto-add-overlay", "--no-auto-version", work / "compiled.zip"], check=True)
    out, newer = work / "out", work / "newer"
    drawing = BOOT / "drawing" / "android"   # classes that came after this android.jar: the engine's own are compiled against, and stay out
    subprocess.run(["javac", "-nowarn", "-encoding", "UTF-8", "-g:none", "--release", "8", "-cp", android, "-d", newer, drawing / "view" / "Choreographer.java", drawing / "graphics" / "drawable" / "RippleDrawable.java", TEST / "newer" / "android" / "view" / "RenderNode.java"], check=True)
    subprocess.run(["javac", "-nowarn", "-encoding", "UTF-8", "-g:none", "--release", "8", "-cp", f"{android}:{newer}", "-d", out, TEST / "Screens.java", TEST / "Play.java", TEST / "Draw.java", TEST / "Views.java", TEST / "Pixels.java", TEST / "Words.java", TEST / "Turn.java", TEST / "Save.java", TEST / "Kept.java", TEST / "SaveData.java", *(work / "gen").rglob("R.java")], check=True)
    subprocess.run(["javac", "-nowarn", "-encoding", "UTF-8", "-g:none", "--release", "8", "-cp", f"{named}:{out}", "-d", out, TEST / "Later.java"], check=True)
    subprocess.run(["java", "-cp", d8, "com.android.tools.r8.D8", "--min-api", "15", "--release", "--lib", named, "--classpath", newer, "--output", work, *out.rglob("*.class")], check=True)
    with zipfile.ZipFile(work / "linked.zip") as linked, zipfile.ZipFile(TEST / "screens.zip", "w", zipfile.ZIP_DEFLATED) as made:
        files = {name: linked.read(name) for name in linked.namelist()} | {"classes.dex": (work / "classes.dex").read_bytes()}
        for name, data in sorted(files.items()):
            if name.startswith(kept):
                made.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED)   # no time in it: the same bytes each time


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--d8", type=Path, required=True)
    parser.add_argument("--library", type=Path, metavar="ANDROID_JAR")
    parser.add_argument("--test", action="store_true")
    parser.add_argument("--screens", nargs=3, type=Path, metavar=("AAPT2", "ANDROID_JAR", "NEWER_ANDROID_JAR"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        work, d8 = Path(folder), args.d8.resolve()
        try:
            if args.screens:
                return screens(d8, work, *(path.resolve() for path in args.screens))
            if args.test:
                own = {str(f.relative_to(BOOT / "java")): f.read_text() for part in ("org", "android", "com")   # a desktop has none
                       for f in sorted((BOOT / "java" / part).rglob("*.java"))}
                compile_java(work / "out", [TEST / "Boot.java", *put(work / "stubs", own | ANDROID)])
                code = dex(d8, work, own | ANDROID)
                (TEST / "boot.dex").write_bytes(code)
            elif args.library:
                code = library(d8, work, args.library.resolve())
                write_library(code)
            else:
                parser.error("say which: --library, --test or --screens")
        except subprocess.CalledProcessError as failed:
            raise SystemExit(f"{failed.cmd[0]} failed; what it said is above")
    print(len(code), "bytes of DEX")


if __name__ == "__main__":
    main()
