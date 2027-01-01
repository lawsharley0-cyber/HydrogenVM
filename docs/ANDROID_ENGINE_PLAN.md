# Android engine: what Android's own source says to do next

Written 2027-01-01 from measurements at `560c9573` (#643) and `991b6911` (#644), with the source of Android 4.0.4
(`android-4.0.4_r2.1`, Apache 2.0). The Linux bench was busy while measuring, so read speeds as orders of magnitude.

Of 40 free games, 18 show a picture with either version. [HANDOFF_ASTRA.md](HANDOFF_ASTRA.md) has the list of games and where each stops.

## Where it stands (2027-01-01, later)

Done, and what it gave (same bench, same 40 games: 18 showed a picture, now 26, none got worse):

| Step | Now |
|---|---|
| #644 (section 1) | fixed and merged with #645 |
| Hashing, elements at their own size, fields in the object, linked calls and fields (section 2, 1-3) | `HashMap.get` 1 microsecond at any size; a field add 106 ns (550); a call about 150 ns (600-900); `byte[]` of 1 MB takes 1 MB |
| Android's own collections, JSON, `java.util.concurrent`, sparse arrays | in the boot library (`src/runtime/android/boot`) |
| Reflection that calls a game's code, generic types, stack traces, real threads | `CoreReflect`, `JavaGenerics.cpp`, `JavaThreads.cpp` |
| Resources, themes, layouts and the view tree (section 3) | a game's own texts in the right language, styles, layouts and views (`Resources.cpp`, `JavaResources.cpp`, `JavaViews.cpp`; lab check "a game's own screens"). |
| Views that measure and place themselves, a surface for each `SurfaceView`, EGL for Java threads, touch and gestures | `JavaLayout.cpp`, `JavaGles.cpp`; weights, relative places, scrolling, two fingers on two views, Android's own `GestureDetector`; lab check "views, surfaces and fingers" |
| Pictures: `Bitmap`, `Canvas`, `Paint`, `Path`, `Matrix`, `Region`, drawables (shapes, selectors, nine-patches, layers), Android's own letters | Android's own classes (`boot/drawing`) on HydrogenVM's native half (`dex/Drawing.cpp`); a game can draw on its surface without OpenGL (`lockCanvas`, `Window.cpp`); lab check "pictures, shapes and letters" (68 checks) |
| Views that draw themselves: backgrounds, words, pictures, buttons and what a game draws in `onDraw`, over its OpenGL picture or alone; a game's own class over a layout measures as that layout | `ViewDrawing.cpp`, `Window.cpp`, `ScreenEffects::cover`; lab checks "views that draw themselves" (35 checks and the screen's colours). Placing the window ends, also when a view asks for it again each time: before, such a game placed it in every frame, and that took 80 MB a minute |
| Native code that draws without OpenGL: `AndroidBitmap_*`, `ANativeWindow_lock` | `NativePixels.cpp`, `Egl.cpp`; lab check "pictures from native code" |
| Styled text and line breaking (`TextUtils`, `SpannableStringBuilder`, `StaticLayout`), `Configuration`, pictures beside words, menus that a library draws, `Choreographer`, `RippleDrawable`, `Path.op` | Android's own classes where they exist, and `ViewExtras.cpp`; screens made with AppCompat, Material and ConstraintLayout appear; lab check "styled text, and what libraries over views ask for" |
| Screen direction: a game that turns the screen while it starts (`setRequestedOrientation`), and the newer words for it in the manifest, of the activity a phone starts | `Surface.hpp`, `Apk.cpp`; lab check "a game that turns the screen". Turning later, with a surface up, is open |
| The rare memory damage at the end of a game | the report written when the player stops a game read what the ending game had already freed; the end now waits for it (fulltest check) |
| The rest of OpenGL ES 3.0 | 46 functions; a game with ES 3 draws (Jigsaw, Godot 4) |
| Dates, time zones and numbers as Android writes them (`java.text`, `Calendar`, `Formatter`), numbers of any size (`BigInteger`, `BigDecimal`: both were kept as doubles) | Android's own classes; what they ask the ICU library for is HydrogenVM's (`boot/java/libcore/icu`: 14 languages; few time zones have names), the zones are the device's (`TimeZones.cpp`) |
| Android's own library tests (section 4) | a lab check, `tools/android_library_tests.py`: 1572 of 1649 pass, `tests/android/library/known.txt` has the others with the reason |
| Files, streams and saves (`java.io`): saved objects (`ObjectOutputStream`), `RandomAccessFile`, `PrintStream`, `FileChannel`, readers and writers in the character set they name, a game's own streams under Android's, exceptions for closed files; checksums (`MessageDigest`, `CRC32`), which were all zero | Android's own classes on `EngineFiles.cpp` and `dex/TextCodec.cpp`; lab check "how a game saves" (25 checks; saves made by desktop Java load, and ours are the same bytes). Asian character sets have no table yet |
| Half-Life's engine (Xash3D, built from its official source) | all libraries load, its console draws; a real game needs the owner's own data |

What garbage collection is worth now, measured with 12 free games on their first screen for a minute: ten grow by 6 MB or less, Bouncy by about
8 MB a minute (the twelfth, a2050, is the one that placed its window in every frame). Play itself was not measured. So it matters for long sessions; a forgotten root would stop
games that run today. Measure a long session on a phone first.

Open, in this order: garbage collection (section 2, 4). Smaller: `javax.crypto` (`Mac`, `Cipher`), `CharsetEncoder` and tables for Shift_JIS, GBK and Big5, channels of sockets, `java.lang.reflect.Proxy`, `ActionBar` with tabs (Freedoom), shadows under views (`elevation`), `getBaseline`.

## 1. #644: change before it merges

1. **A closed descriptor is reported ready for ever.** `descriptorEvents` in `Looper.cpp` answers INVALID when a game closed a
   descriptor without `ALooper_removeFd`. Android 4 watches with epoll (`LOOPER_USES_EPOLL` in `include/utils/Looper.h`), which
   forgets a closed one. A game that loops `while (ALooper_pollAll(0, ...) >= 0)` then never draws again. Confirmed with a
   guest: pipe, addFd, close both ends, `pollAll(50)` gives the ident; it should give `ALOOPER_POLL_TIMEOUT` (-3). Drop the
   source when poll says invalid, and put that guest check in `native_activity_test.c`.
2. **`matchUniformPrecision` picks mediump for both shaders.** On hardware with 16-bit mediump that lowers a vertex
   matrix or a clock: shaking models, movement that gets choppy. Use highp for both if the fragment stage has it, else mediump.
   Found by reading, not seen on a phone.
3. **`hg_glDrawRangeElementsBaseVertex` skips what `hg_glDrawElements` does:** frames left out in fast forward, and Corruption
   Mode's drawing. Half-Life 2 uses this call. Go through the same path for base 0, and add both checks for the rest. Its query of every attribute for each draw may
   also be slow on a phone; measure it in a loaded map.

Good, keep: descriptor events, display rotation with device-axis sensors (agrees with SDL's own code), `pollOnce`, the
OpenSL late fill, ES 1 start values, the pixel-reading ARM test.

## 2. The Java machine (`src/runtime/android/dex/`)

| Measured | Result |
|---|---|
| Memory thrown away | never freed: `new int[256]` in a loop ends in OutOfMemoryError after 122,870 arrays (120 MB of data, the 512 MB budget) |
| `HashMap.get`, 100 / 1000 entries | about 10 / 78 microseconds: it searches one by one |
| Method call; field add; array add | about 600-900; 550; 190 ns |
| Shattered Pixel Dungeon left at its menu | grew by about 27 MB a minute; two other Java games stayed level |

Why, and what Dalvik does (`platform/dalvik`, `vm/`):

| Now | Android's way | Source |
|---|---|---|
| One `std::map` holds every field of every object | the fields lie in the object, at an offset fixed when the class loads | `oo/Object.h`, `oo/Class.cpp` |
| Every array element takes 16 bytes, also in `byte[]` | the element's own size | `ArrayObject` in `oo/Object.h` |
| A mutex, a condition and a list in every object | one word; a real monitor only when two threads want it | `Sync.cpp` (thin locks) |
| Nothing is freed | mark and sweep from a list of roots | `alloc/MarkSweep.cpp`, `alloc/Visit.cpp` |
| Member found by name through maps | the instruction is rewritten once to an offset or table place | `analysis/Optimize.cpp` (`OP_IGET_QUICK`, `OP_INVOKE_VIRTUAL_QUICK`) |

Dalvik itself doesn't drop in: it expects Linux processes and raw pointers, and our objects are shared with the C++ classes. Take the designs.
None of this is a JIT: the rewriting changes our decoded copy of the bytecode, and no machine code is made.

**Order** (each its own PR, with the benchmark above as a test):

1. Real hashing in HashMap and HashSet, keeping Android's order of elements (`HashMap.java` in libcore). Small and safe.
2. Elements at their own size, fields inside the object, locks made when needed. Done when `byte[]` of 1 MB takes about 1 MB.
3. Cached members for each instruction. Done when a field add costs at most a third.
4. Garbage collection. Hard part: finding every root. Interpreter frames mark their references already; also JNI local and global
   references, statics, interned strings, class objects, and **every C++ table that holds a reference** (collections, listeners, threads,
   timers). Start with a mode that only marks and poisons, so a forgotten root is a clear error in the lab and not a random
   crash on a phone. Collect only at safepoints.

## 3. The Android environment

The 40 games mention 2,444 Android classes of which something isn't there by name; many are never reached. The largest groups
after the support library (which games bring themselves): `view`, `graphics`, `content`, `app`, `widget`, `text`.

- **Real views and layouts.** `View`, `ViewGroup`, `LinearLayout`, `RelativeLayout`, `TextView`, `Dialog` from
  `frameworks/base/core/java`, drawn through our own `Canvas`. Appleflinger, Tux Rider, Freedoom, Nonocross and 2050 stop in this area. First cut:
  measuring and layout only, with our drawing under it.
- **Real resources.** `ResourceTypes.cpp` reads `resources.arsc`: themes, styles and the right picture for each
  screen. That's what AppCompat's "does not support the current theme features" asks for.
- **Small Java classes that fit the boot library now:** `StreamTokenizer`, `ScheduledThreadPoolExecutor`, `android.util` and `android.text`
  helpers, `ClipData`, `IntentFilter`, `Uri`. Not those whose state C++ keeps (see the handoff, §2).
- **Say a newer version.** The engine says Android 4.4 (19). Games that need more should be told apart at import:
  "this game needs Android 8" beats a crash.

## 4. Android's own tests

Most useful for the least work. Android publishes the tests phones have to pass: `platform/cts` (graphics, text, view, widget, os ...)
and `libcore/luni/src/test`. Build a selection with `tools/android_boot.py`, run it in the Android lab, and list what fails.
Then each gap is found by a test and not by a player. Keep failing ones listed as failing; never delete them to get green.

## 5. Quick wins

| Game | Missing |
|---|---|
| Pixel Wheels | `android.util.Log.println` |
| Burger Party | `java.io.StreamTokenizer` |
| ball2box | `Activity.invalidateOptionsMenu` |
| Jigsaw | `Intent.toString` |
| Alex vs Bus | `SL_IID_AUDIOIODEVICECAPABILITIES` (with #644) |

Each may stop at something else after it. The random crash at closing (Liquid Wars, Tower Jumper, Cow's Revenge) is still
open and hit one game in each of the two sweeps.
