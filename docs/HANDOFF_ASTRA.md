# Handoff to Astra

Written 2026-12-30 by the head-engineer session, at the owner's request. Read `CLAUDE.md` (role, limits), `AGENTS.md` (gates)
and [MERGING.md](MERGING.md) first; [HEAD_ENGINEER_HANDOFF.md](HEAD_ENGINEER_HANDOFF.md) has the how-to. This page is what is
open now.

**Since then:** #643 merged on 2027-01-01, so §1 is done. The next steps for the engine are in [ANDROID_ENGINE_PLAN.md](ANDROID_ENGINE_PLAN.md).

## What the owner asked for

> Corruption mode needs improvement I wanted it to be like the Wii corruption videos on YouTube. A rework of the UI for Android
> and IOS was created but it doesn't look right and sounds were added in the themes that should be removed [...] and a better
> android engine was added for games but most fail to launch at all. I wanted the themes to be almost 1:1 of their original designs

Added later: sounds are fine if they are Android's original audio; use Android's original open-source artwork; use real Android
code in the engine too; and "merge things a bit more quickly".

## 1. First: finish pull request #643

Branch `claude/gifted-cray-1zj9v2`. It holds Corruption Mode, both themes, Android's own artwork and sounds, and the engine
work of §2. Look at the pull request first: it may be merged by the time you read this.

1. **The iPhone build has not passed yet on this branch's newest code.** Two failures were fixed, and neither fix has been
   confirmed by a Mac: a name used twice in `DeviceShell.swift` (`36403ab6`), and `.java` files copied into the app
   (`f778e0b5`, now excluded in `app/project.yml`). Linux can't compile the SwiftUI part, so wait for "iPhone — unsigned
   package", "editor" and "crash journal". GitHub is short of Macs: a job "cancelled" with 0 steps never ran; ask for it again.
   Also fixed: `.gitignore` skipped `*.png`, so Android's own icons were in neither app until the commit that added them.
   Check in the pictures that they show.
2. **Nobody has looked at the newest theme pictures.** Artifact `file-editor-validation` of the editor job has them. Compare
   with the originals; "almost 1:1" is the owner's measure.
3. Merge, run `ipa.yml` on `main`, and send the link once that build has succeeded. Say to install over the old app: deleting
   it first deletes games and saves.

Checked on Linux with the engine work in it (`166e2a70`; only includes and the iPhone project file changed after): `fulltest`
1946 passed, 0 failed; stub lint 0 new; Android test lab 209 of 210 (the last needs IPv6, which that machine didn't have). The whole gate list was
last run before the engine work.

## 2. Android's own code in the engine

About 200 classes of Android 4.0.4's Java library run in the engine where it had none.

- Sources and licences: `src/runtime/android/boot/` (`NOTICE.txt`). Only Apache 2.0 or public-domain files. `libcore/icu/*`
  there is our own small table.
- `tools/android_boot.py --d8 <r8.jar>` compiles them to `boot.inc`; `--test` compiles `tests/android/java/Boot.java`. It needs
  a JDK and Google's r8 jar (8.7.18 was used, from dl.google.com).
- Order when a class is looked up: the game's own, then these, then the engine's native ones. **A class added here replaces
  the native one of the same name**, so don't add one whose state native code keeps (ArrayList, HashMap, Thread).
- `sun.misc.Unsafe` is in `JniBridge.cpp` (`unsafe()`), on real fields and arrays.
- Fixed on the way: threads no longer end after 50 million steps; `Class.forName` reports a class that isn't there;
  `text + object` calls the object's `toString()`; lists, sets and maps have one; Locale constants keep their country.

It is taken piece by piece because Android's lower layers (graphics, sound, input, system services) expect Linux drivers and
Android's own processes.

## 3. Android games that don't start

40 free games from F-Droid: **17 show a picture**; 19 did in a run before the boot classes. The two missing ones hit the
random crash below. It is older than the boot classes (the old engine crashed in 1 of 6 runs, the new one in 3 of 6; too
few to say whether it became more frequent). Repeat with `tools/android_free_games.py`; the ids are in the table and list below.

### The random crash, best next step

`com.xenris.liquidwarsos`, `org.pipoypipagames.cowsrevenge` and `org.pipoypipagames.towerjumper` sometimes end hvm itself with
"free(): corrupted unsorted chunks" or similar, around closing time. Known:

- Under gdb, in two runs, it appears when a host thread ends and glibc empties that thread's cache (`tcache_thread_shutdown`). That is where
  the damage is noticed, not where it is done.
- One 25-second run of each game in an AddressSanitizer build reported nothing. `src/core/cpu` was left out of that build
  (its handlers need tail calls, and overflow the stack otherwise), and Mesa isn't covered either.
- So a write by the CPU core or by the graphics driver through a guest pointer is possible, but that is a guess. Next: more and
  longer sanitizer runs with `--run-for 5` (the crashes came with short runs), then Mesa's software driver or valgrind.

### What stops the others

| Game | Stops at |
|---|---|
| com.agateau.tinywheels.android | `android.util.Log.println(int, String, String)` |
| com.agateau.burgerparty | runs, then `java.io.StreamTokenizer` (in libcore: a boot candidate) |
| com.unciv.app | main thread busy inside the engine without guest code; `ScheduledThreadPoolExecutor` also missing |
| com.dozingcatsoftware.bouncy | NullPointerException in `onDrawFrame` (its field manager is null) |
| com.dozingcatsoftware.kumquats, xyz.deepdaikon.quinb | `View.generateViewId`; both are Flutter |
| com.simondalvai.ball2box | `Activity.invalidateOptionsMenu` |
| io.gitlab.derjosef.jigsaw | `Intent.toString` |
| com.drodin.tuxrider | `Resources.getDrawable(int)` |
| com.gitlab.ardash.appleflinger.android | `RelativeLayout.LayoutParams` |
| com.picross.nonocross | `Application.registerActivityLifecycleCallbacks`; then an AppCompat theme |
| net.nullsum.freedoom | `Activity.getActionBar` |
| org.mattvchandler.a2050 | AppCompat reads the theme's attributes |
| com.rocket9labs.boxcars | reads address 0x18 (NULL) |
| com.roguetemple.hyperroid, net.asceai.meritous | run, but the screen has one colour |
| com.github.m374lx.alexvsbus, org.flare.app, se.voxelmanip.boxsmasher, name.boyle.chris.sgtpuzzles | no frame; cause not found |
| io.github.johnathan.minesweeper | Jetpack Compose; leave it |

Working: com.alaskalinuxuser.criticalvelocity, com.bithack.principia, com.serwylo.retrowars,
com.shatteredpixel.shatteredpixeldungeon, dev.lonami.klooni, dev.serwin.AnarchRE, org.artsoft.rocksndiamonds, org.liri.liri,
org.pgnapps.pk2, org.pipoypipagames.towerjumper, pl.sanszo.pcis, pl.suve.colorful.android, se.tube42.kidsmem.android,
se.voxelmanip.tensy, stack.tower3d, ardash.lato, atm.rocketguardian.

The Android layouts and widgets (`LayoutParams`, `getDrawable`, menus) are the biggest group: one piece of work helps several.

### Checks still to write

Earlier fixes without a check of their own: float field type, a missing non-void Java method still raises, AtomicBoolean,
openFileOutput, DataInputStream.available, Bundle, SimpleDateFormat, UUID, a JNI static field of a DEX class, one activity
handing over to another.

## 4. Waiting for the owner

- #641 and #636 (Clash): they try the games on their phone.
- #540 / #126 (Minecraft: Story Mode freeze): needs a log from a new build; the cause is not proven.
- Never answered, so not done: deleting finished old branches; closing draft #361.
- The GitHub description and topics have to be pasted in by them.

## 5. Ideas

Android's original boot animation when the Android theme opens. A darker Spotlight page, closer to iOS 6. HashMap in the DEX
engine searches one by one; a real hash would speed up big games.
