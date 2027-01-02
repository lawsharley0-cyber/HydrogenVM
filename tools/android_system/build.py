#!/usr/bin/env python3
"""Builds Android 4's own framework for HydrogenVM's "Boot into Android" (docs/ANDROID_ENVIRONMENT.md).

    python3 tools/android_system/build.py --work W --out FILES --d8 r8.jar --library android.jar --aapt2 aapt2 --pack AndroidSystem.zip
    build/hvm android-system AndroidSystem.zip SYSTEM
    build/hvm run SYSTEM/apps/Launcher.app --android-system SYSTEM --phone --gpu

The app's build does the first (.github/workflows/ipa.yml) and the phone the second. Nothing that it makes is in the repository.

The first run downloads Android 4.0.4's sources (Apache 2.0) to W/aosp. HydrogenVM's side of it is here:
  changes.patch   what is changed in Android's files: mostly native methods that answer in Java
  phone/          what Android expects around it: its list of apps, screens, windows and settings
  apps/           what is changed in Android's apps: a patch, or resources in place of theirs
  standins/       empty classes for what is left out (certificates, phone numbers, the web)
To change one of Android's files, edit it in W/tree and add --save, which writes changes.patch anew.
Where to get the three tools: tools/android_boot.py.
"""
import argparse
import difflib
import hashlib
import io
import re
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
import zipfile
import xml.etree.ElementTree as ElementTree
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SOURCE = "https://android.googlesource.com/platform/{}/+archive/android-4.0.4_r2.1/{}.tar.gz"
BASE = "frameworks/base"
# An earlier one wins where two have the same file.
PARTS = {"policy": (BASE, "policy/src"), "core": (BASE, "core/java"), "telephony": (BASE, "telephony/java"), "media": (BASE, "media/java"),
         "location": (BASE, "location/java"), "wifi": (BASE, "wifi/java"), "opengl": (BASE, "opengl/java"), "graphics": (BASE, "graphics/java"),
         "dalvik": ("libcore", "dalvik/src/main/java"), "luni": ("libcore", "luni/src/main/java"),
         "tagsoup": ("external/tagsoup", "src"), "server": (BASE, "services/java")}
OF_LIBCORE = ("dalvik/", "libcore/", "org/apache/harmony/", "org/apache/commons/", "org/kxml2/")   # the rest is in boot/java
LEFT_OUT = ("android/webkit/", "android/net/http/", "org/apache/harmony/xnet/", "org/apache/harmony/xml/")
KEPT = ("android/webkit/MimeTypeMap.java", "android/webkit/URLUtil.java", "android/webkit/DebugFlags.java")   # HydrogenVM's own phone/ has the rest of it
APPS = {"Calculator": ("packages/apps/Calculator", ""), "DeskClock": ("packages/apps/DeskClock", ""), "Launcher2": ("packages/apps/Launcher2", ""),
        "Settings": ("packages/apps/Settings", ""), "SystemUI": (BASE, "packages/SystemUI"), "LatinIME": ("packages/inputmethods/LatinIME", "java")}
OWN = ("HydrogenVM",)   # whole apps in apps/: the icon that leads out of Android
NAMES = {"DeskClock": "Clock", "Launcher2": "Launcher", "LatinIME": "Keyboard"}   # as the player knows them
# Only these, and what they need, where an app has pages for parts that a phone in a phone doesn't have.
STARTS = {"Settings": [f"com/android/settings/{name}" for name in ("Settings", "SubSettings", "DisplaySettings", "WallpaperTypeSettings",
                       "DateTimeSettings", "DeviceInfoSettings", "PointerSpeedPreference", "BrightnessPreference", "inputmethod/InputMethodAndLanguageSettings")],
          "SystemUI": ["com/android/systemui/SystemUIService", "com/android/systemui/statusbar/phone/PhoneStatusBar"],
          "LatinIME": ["com/android/inputmethod/latin/LatinIME"]}
SUPPORT = ("frameworks/support", "v4")   # a source folder for each Android version
HIDDEN = ["honeycomb_mr2/android/support/v4/os/ParcelableCompatHoneycombMR2.java"]   # its class has another name
FONTS = ["AndroidClock.ttf", "AndroidClock_Highlight.ttf", "AndroidClock_Solid.ttf", "Clockopia.ttf"]   # Roboto is in the engine
# What nothing else refers to by name, or only its compiled form.
FIRST = ["android/view/View", "android/view/LayoutInflater", "android/widget/EditText", "android/widget/ListView", "android/widget/ViewSwitcher",
         "android/widget/PopupMenu", "android/view/WindowManagerImpl", "android/app/LoaderManager", "android/app/FragmentManager",
         "android/animation/TimeAnimator", "com/android/internal/policy/impl/Policy", "com/android/server/AppWidgetService",
         "com/android/internal/app/PlatLogoActivity", "com/android/internal/app/ExternalMediaFormatActivity", "com/android/internal/telephony/cdma/TtyIntent",
         "com/android/internal/content/PackageHelper", "android/preference/PreferenceFrameLayout", "android/preference/SeekBarDialogPreference", "android/widget/AppSecurityPermissions",
         "com/android/internal/app/AlertActivity", "com/android/internal/app/IBatteryStatsDefault", "com/android/internal/widget/DialogTitle", "com/android/internal/widget/WeightedLinearLayout", "android/widget/DateTimeView",
         "android/inputmethodservice/ExtractButton"]
# Need their own engines: pictures worked out by a graphics chip, files over USB, safe connections, a phone's numbers, a voice.
NOT_PUBLIC = ("android/renderscript/", "android/mtp/", "android/test/", "android/net/SSL", "android/net/Vpn", "android/telephony/PhoneNumberFormatting",
              "android/speech/tts/", "android/os/RecoverySystem")
# Of the boot library (src/runtime/android/boot), but Android's real ones are wanted here.
REAL = re.compile(r"widget/(TextView|ImageView)|view/Choreographer|internal/R$")


def run(*command, **more):
    result = subprocess.run([str(part) for part in command], capture_output=True, text=True, **more)
    if result.returncode:
        sys.exit(f"{command[0]} failed:\n" + "\n".join(line for line in (result.stdout + result.stderr).splitlines() if "warning" not in line)[-60000:])
    return result.stdout


def fetch(where, to):
    if to.exists():
        return
    for wait in (5, 20, 60, 0):   # the server turns away those who ask for much at once
        try:
            with urllib.request.urlopen(where, timeout=120) as answer:
                data = answer.read()
            break
        except OSError:
            if not wait:
                raise
            time.sleep(wait)
    half = to.with_name(to.name + ".part")
    shutil.rmtree(half, ignore_errors=True)
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        archive.extractall(half, filter="data")
    half.rename(to)


def original(aosp, name):
    return next((aosp / part / name for part in PARTS if (aosp / part / name).exists()), None)


def make_tree(work):
    """All sources in one folder, with changes.patch applied."""
    tree, aosp = work / "tree", work / "aosp"
    if tree.exists():
        return
    half = work / "tree.part"
    shutil.rmtree(half, ignore_errors=True)
    for part in PARTS:
        for file in (aosp / part).rglob("*"):
            name = file.relative_to(aosp / part).as_posix()
            if file.suffix not in (".java", ".aidl") or (name.startswith(LEFT_OUT) and name not in KEPT) or (part in ("dalvik", "luni") and not name.startswith(OF_LIBCORE)):
                continue
            if not (half / name).exists():
                (half / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(file, half / name)
    run("patch", "-p1", "--no-backup-if-mismatch", "-i", HERE / "changes.patch", cwd=half)
    half.rename(tree)


def save_changes(work):
    out = []
    for file in sorted((work / "tree").rglob("*.java")):
        name = file.relative_to(work / "tree").as_posix()
        was, now = original(work / "aosp", name).read_text(), file.read_text()
        if was != now:
            lines = list(difflib.unified_diff(was.splitlines(True), now.splitlines(True), f"a/{name}\n", f"b/{name}\n", n=2, lineterm="\n"))
            lines[:2] = [f"--- a/{name}\n", f"+++ b/{name}\n"]
            out += [line if line.endswith("\n") else line + "\n\\ No newline at end of file\n" for line in lines]
    (HERE / "changes.patch").write_text("".join(out))
    print(f"changes.patch: {sum(line.startswith('+++ ') for line in out)} files")


def plain(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def make_interfaces(tree, out):
    """Java from the .aidl files. Everything runs in one program, so the objects are handed over as they are."""
    for file in tree.rglob("*.aidl"):
        text = plain(file.read_text())
        found = re.search(r"(?:oneway\s+)?interface\s+(\w+)\s*\{(.*)\}", text, re.S)
        if not found:
            continue
        name, body = found.groups()
        package = re.search(r"package\s+([\w.]+)", text)[1]
        always = ["import java.util.List;", "import java.util.Map;", "import android.os.IBinder;"]
        members = []
        for line in (" ".join(part.split()) for part in body.split(";")):
            if line.startswith("const"):
                members.append(f"public static final {line[6:]};")
            elif line:
                line = re.sub(r"\b(in|out|inout)\s+(?=\w)", "", re.sub(r"^oneway ", "", re.sub(r"=\s*\d+$", "", line)))
                members.append(f"public {line} throws android.os.RemoteException;")
        members.append(f"public static abstract class Stub extends android.os.Binder implements {name} {{ public Stub() {{}} "
                       f"public static {name} asInterface(android.os.IBinder b) {{ return ({name}) b; }} public android.os.IBinder asBinder() {{ return this; }} }}")
        to = out / package.replace(".", "/") / f"{name}.java"
        to.parent.mkdir(parents=True, exist_ok=True)
        imports = always + [line for line in re.findall(r"import\s+[\w.]+;", text) if line not in always]
        to.write_text("\n".join([f"package {package};", *imports, f"public interface {name} extends android.os.IInterface {{", *members, "}", ""]))


def make_defaults(tree, out):
    """For each interface in services.txt a class that answers "nothing" and says once what was asked."""
    for line in (HERE / "services.txt").read_text().split():
        file = next(path for path in (out / line, tree / line) if path.exists())
        text, name = plain(file.read_text()), file.stem
        if (stub := text.find("static abstract class Stub")) >= 0:   # written by hand: its own way between two programs
            depth, end = 0, text.index("{", stub)
            while end < len(text):
                depth += (text[end] == "{") - (text[end] == "}")
                end += 1
                if not depth:
                    break
            text = text[:stub] + text[end:]
        package = re.search(r"package\s+([\w.]+)", text)[1]
        lines = [f"package {package};", *re.findall(r"import\s+[\w.]+;", text), f"public class {name}Default extends android.os.Binder implements {name} {{",
                 "public android.os.IBinder asBinder() { return this; }"]
        for method in re.finditer(r"(?:public\s+)?([\w.<>\[\], ]+?)\s+(\w+)\s*\(([^()]*)\)\s*(throws\s+[\w.]+\s*)?;", text):
            kind = re.sub(r"^public ", "", " ".join(method[1].split()))
            if "new " in kind + " ":
                continue
            answer = "" if kind == "void" else "return false;" if kind == "boolean" else "return 0;" if kind in ("int", "long", "float") else "return null;"
            lines.append(f"public {kind} {method[2]}({' '.join(method[3].split())}) {'throws android.os.RemoteException' if method[4] else ''} "
                         f"{{ com.hydrogenvm.android.Phone.missing(\"{name}.{method[2]}\"); {answer} }}")
        to = out / package.replace(".", "/") / f"{name}Default.java"
        to.parent.mkdir(parents=True, exist_ok=True)
        to.write_text("\n".join(lines) + "\n}\n")


def make_resources(work, aapt2):
    """The Holo themes, layouts and pictures, and the R classes that name them."""
    made = work / "resources.apk"
    if made.exists():
        return
    res, half = work / "res", work / "resources.part"
    shutil.rmtree(res, ignore_errors=True)
    shutil.copytree(work / "aosp/res/res", res)
    # Today's aapt2 wants no such element, and no attribute as a style's parent.
    values = res / "values"
    (values / "public.xml").write_text(re.sub(r"[^\n]*<private-symbols[^\n]*\n", "", (values / "public.xml").read_text()))
    (values / "styles.xml").write_text(re.sub(r'parent="\??@?(android:)?attr/\w*"', 'parent=""', (values / "styles.xml").read_text()))
    manifest = work / "AndroidManifest.xml"
    manifest.write_text("".join(line for line in (work / "aosp/res/AndroidManifest.xml").read_text().splitlines(True) if "original-package" not in line))
    run(aapt2, "compile", "--legacy", "--dir", res, "-o", work / "res.zip")
    link = [aapt2, "link", "--manifest", manifest, "--auto-add-overlay", "-x", "--min-sdk-version", "15", "--target-sdk-version", "15",
            "--version-code", "15", "--version-name", "4.0.4", "-o", half, work / "res.zip"]
    shutil.rmtree(work / "names", ignore_errors=True)
    run(*link, "--java", work / "names", "--private-symbols", "com.android.internal")
    run(*link, "--java", work / "names", "--custom-package", "com.android.internal")
    half.rename(made)


def make_classes(work, out, d8, library):
    tree, made, classes = work / "tree", work / "made", work / "classes"
    outside = work / "outside.jar"   # what is left out, as today's Android declares it
    if not outside.exists():
        with zipfile.ZipFile(library) as jar, zipfile.ZipFile(work / "outside.part", "w") as slim:
            for name in jar.namelist():
                if name.endswith(".class") and not name.startswith(("com/", "java/")):
                    slim.writestr(name, jar.read(name))
        (work / "outside.part").rename(outside)
    for folder in (made, classes):
        shutil.rmtree(folder, ignore_errors=True)
    make_interfaces(tree, made)
    make_defaults(tree, made)
    with zipfile.ZipFile(library) as jar:   # what an app may use, whether Android itself does or not
        public = [name[:-6] for name in jar.namelist() if re.fullmatch(r"android/[^$]*\.class", name) and not name.startswith(NOT_PUBLIC)]
    first = [part / f"{name}.java" for name in [*FIRST, *public] for part in (tree, made) if (part / f"{name}.java").exists()] + [*(HERE / "phone").rglob("*.java")]
    shared = work / "shared"   # the XML classes come from HydrogenVM's Java library, as the other ones of Java's
    for part in ("org/kxml2", "org/apache/harmony/xml", "libcore/internal"):
        if not (shared / part).is_symlink():
            (shared / part).parent.mkdir(parents=True, exist_ok=True)
            (shared / part).symlink_to(ROOT / "src/runtime/android/boot/java" / part)
    drawn = Path("android/graphics/drawable/PathText.java")   # HydrogenVM's own, from its drawing classes
    if not (shared / drawn).is_symlink():
        (shared / drawn).parent.mkdir(parents=True, exist_ok=True)
        (shared / drawn).symlink_to(ROOT / "src/runtime/android/boot/drawing" / drawn)
    path = [HERE / "phone", HERE / "standins", shared, tree, made, work / "names"]
    run("javac", "-nowarn", "-proc:none", "-encoding", "UTF-8", "-g:source,lines", "--release", "8", "-Xprefer:source", "-Xmaxerrs", "1000", "-cp", outside,
        "-sourcepath", ":".join(map(str, path)), "-d", classes, *first)
    boot = {file.relative_to(part).as_posix()[:-5] for part in (ROOT / "src/runtime/android/boot/java", ROOT / "src/runtime/android/boot/drawing")
            for file in part.rglob("*.java")}
    boot = {name for name in boot if not REAL.search(name)}
    files = [file for file in classes.rglob("*.class") if re.split(r"[$.]", file.relative_to(classes).as_posix())[0] not in boot]
    (work / "classes.txt").write_text("\n".join(map(str, files)))
    run("java", "-cp", d8, "com.android.tools.r8.D8", "--min-api", "15", "--release", "--lib", outside, "--lib", library, "--output", out, f"@{work / 'classes.txt'}")
    print(f"{len(files)} classes, {(out / 'classes.dex').stat().st_size} bytes of DEX")


def only_there(manifest, classes, to):
    """The manifest without the screens, services and receivers that are left out, so that Android doesn't offer them."""
    space = "http://schemas.android.com/apk/res/android"
    ElementTree.register_namespace("android", space)
    tree = ElementTree.parse(manifest)
    package, app = tree.getroot().get("package"), tree.find("application")
    def there(name):
        full = package + name if name.startswith(".") else name if "." in name else f"{package}.{name}"
        return (classes / (full.replace(".", "/") + ".class")).exists()
    for part in list(app):
        if part.tag not in ("activity", "activity-alias", "service", "receiver", "provider"):
            continue
        shows = [data.get(f"{{{space}}}value") for data in part.findall("meta-data") if data.get(f"{{{space}}}name") == "com.android.settings.FRAGMENT_CLASS"]
        if not all(map(there, [part.get(f"{{{space}}}targetActivity") or part.get(f"{{{space}}}name"), *shows])):
            app.remove(part)
    tree.write(to, encoding="utf-8", xml_declaration=True)


def make_app(name, work, tools):
    """One of Android's own apps, ready for "hvm import"."""
    source, out, build = HERE / "apps" / name if name in OWN else work / "aosp" / name, work / "apps" / f"{name}.apk", work / "build" / name
    shutil.rmtree(build, ignore_errors=True)
    out.parent.mkdir(exist_ok=True)
    build.mkdir(parents=True)
    code = source / "src"
    if (patch := HERE / "apps" / f"{name}.patch").exists():
        code = build / "src"
        shutil.copytree(source / "src", code)
        run("patch", "-p1", "--no-backup-if-mismatch", "-i", patch, cwd=build)
    res = build / "res"   # an app's own names among Android's, which today's aapt2 doesn't take
    shutil.copytree(source / "res", res)
    for file in res.glob("anim*/*.html"):   # the Clock's "undim", a slip in Android's source: a tap on the dimmed Clock would stop it
        file.rename(file.with_suffix(".xml"))
    for file in res.glob("layout*/*.xml"):
        file.write_text(re.sub(r"@\+android:id/(text_layout|apn_radiobutton|battery_history_chart)", r"@+id/\1", file.read_text()))
    run(tools.aapt2, "compile", "--dir", res, "-o", build / "res.zip")
    ours = ["-R", build / "ours.zip"] if (HERE / "apps" / name).exists() and name not in OWN else []
    if ours:
        run(tools.aapt2, "compile", "--dir", HERE / "apps" / name, "-o", build / "ours.zip")
    link = [tools.aapt2, "link", "-I", work / "resources.apk", "--java", build / "names", "-o", build / "app.zip", "--auto-add-overlay",
            "--min-sdk-version", "14", "--target-sdk-version", "15", build / "res.zip", *ours, "--manifest"]
    run(*link, source / "AndroidManifest.xml")
    jars = list(source.glob("*.jar"))
    sources = [*code.rglob("*.java")]
    if name in STARTS:   # those, and the views that layouts name
        named = {one.replace(".", "/") for file in res.glob("layout*/*.xml") for one in re.findall(r"<([\w.]+\.\w+)", file.read_text())} if name != "Settings" else {}
        sources = [file for one in sorted({*STARTS[name], *named}) if (file := code / f"{one}.java").exists()]
    run("javac", "-nowarn", "-proc:none", "-encoding", "UTF-8", "-g:source,lines", "--release", "8", "-cp", ":".join(map(str, [work / "classes", tools.library, *jars])), "-sourcepath",
        ":".join(map(str, [code, HERE / "apps/standins", *sorted(path for path in [*(work / "aosp/support").iterdir(), work / "aosp/common"] if path.is_dir())])),
        "-d", build / "classes", *sources, *(work / "aosp/support" / file for file in HIDDEN), *(build / "names").rglob("*.java"))
    if name in STARTS:
        only_there(source / "AndroidManifest.xml", build / "classes", build / "AndroidManifest.xml")
        run(*link, build / "AndroidManifest.xml")
    run("java", "-cp", tools.d8, "com.android.tools.r8.D8", "--min-api", "15", "--release", "--classpath", work / "classes", "--lib", tools.library, "--output", build, *(build / "classes").rglob("*.class"), *jars)
    with zipfile.ZipFile(build / "app.zip") as linked, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as app:
        for entry in linked.namelist():
            app.writestr(entry, linked.read(entry))
        app.write(build / "classes.dex", "classes.dex")
    print(f"made {out}")


def pack(work, out, apps, to):
    """Everything in one file for the app: a phone would sign and copy thousands of small ones."""
    files = {file.relative_to(out).as_posix(): file for file in out.rglob("*") if file.is_file() and file.relative_to(out).parts[0] not in ("apps", "AndroidManifest.xml")}
    files |= {f"apps/{NAMES.get(app, app)}.apk": work / "apps" / f"{app}.apk" for app in apps} | {"NOTICE.txt": HERE / "NOTICE.txt"}
    version = hashlib.sha256()
    with zipfile.ZipFile(to, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name, file in sorted(files.items()):
            data = file.read_bytes()
            if name.endswith(".apk"):   # without the time of its making
                with zipfile.ZipFile(file) as app:
                    data = b"".join(part.encode() + app.read(part) for part in sorted(app.namelist()))
            version.update(name.encode() + b"\0" + hashlib.sha256(data).digest())
            archive.writestr(zipfile.ZipInfo(name, (2012, 3, 28, 0, 0, 0)), file.read_bytes(), zipfile.ZIP_DEFLATED)
        archive.writestr(zipfile.ZipInfo("version.txt", (2012, 3, 28, 0, 0, 0)), version.hexdigest() + "\n")
    print(f"{to}: {len(files)} files, {to.stat().st_size} bytes")


def main():
    parse = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parse.add_argument("--work", type=Path, required=True)
    parse.add_argument("--out", type=Path, required=True)
    for tool in ("--d8", "--library", "--aapt2"):
        parse.add_argument(tool, type=lambda path: Path(path).resolve(strict=True), required=True)
    parse.add_argument("--save", action="store_true", help="first write what W/tree changes to changes.patch")
    parse.add_argument("--apps", nargs="*", choices=[*APPS, *OWN], default=None, help="only these of Android's own apps (none after it: no app)")
    parse.add_argument("--apps-only", action="store_true", help="leave the framework as it is")
    parse.add_argument("--pack", type=Path, metavar="FILE", help="write all of it to this archive, which the app brings along")
    tools = parse.parse_args()
    work, out = tools.work.resolve(), tools.out.resolve()
    aosp = work / "aosp"
    aosp.mkdir(parents=True, exist_ok=True)
    apps = [*APPS, *OWN] if tools.apps is None else tools.apps
    wanted = {**PARTS, "res": (BASE, "core/res"), "fonts": (BASE, "data/fonts"), "support": SUPPORT, "common": ("frameworks/ex", "common/java")}
    jobs = [(SOURCE.format(*wanted[part]), aosp / part) for part in wanted]
    jobs += [(SOURCE.format(*APPS[app]).replace("/.tar.gz", ".tar.gz"), aosp / app) for app in apps if app in APPS]
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(lambda job: fetch(*job), jobs))
    if not tools.apps_only:
        make_tree(work)
        if tools.save:
            save_changes(work)
        make_resources(work, tools.aapt2)
        out.mkdir(parents=True, exist_ok=True)
        make_classes(work, out, tools.d8, tools.library)
        with zipfile.ZipFile(work / "resources.apk") as resources:
            resources.extractall(out)
        (out / "fonts").mkdir(exist_ok=True)
        for font in FONTS:
            shutil.copyfile(aosp / "fonts" / font, out / "fonts" / font)
    for app in apps:
        make_app(app, work, tools)
    if tools.pack:
        pack(work, out, apps, tools.pack)


if __name__ == "__main__":
    main()
