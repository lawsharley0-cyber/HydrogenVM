# Android inside HydrogenVM

The owner chose this on 2027-01-01: our own, almost exact Android 4 environment, grown on HydrogenVM's engine out of Android's
own open-source parts (`android-4.0.4_r2.1`, Apache 2.0). Not a whole phone in a virtual machine: without JIT we expect that to
be very slow (not measured), and every game would carry it.

## Two ways in (owner's yes, 2027-01-01)

- **Just launch my game**: as today. Nothing of the environment loads, so it costs a game nothing.
- **Boot into Android**: the home screen, with the player's Android games and Android's own apps on it.

The library's "Android", next to "iPhone", boots into Android (the owner's idea, 2027-01-02); a switch in Settings turns that off.
Leaving Android shows the same games with their pages. A game's own page and its Home Screen icon still just launch it.

## Games on Android's own framework (2027-01-02)

A game runs on one of two: HydrogenVM's engine, which has its own stand-ins for Android's classes, or Android's framework on top of
the same engine. The game's page has **Runs on** under "Fix a problem":

- **Automatic**: the engine's, until a start fails there (`PlaySettings.started`: it crashed in the first minute, closed itself or
  stayed without a picture for 30 seconds). Then the framework, unless that fails too. No game is named anywhere.
- **HydrogenVM** or **Android**: always that one.

Both keep a save in the same files: `Library/files`, `Library/app_NAME` and `Library/shared_prefs/NAME.prefs`, so a player can change
between them, and the save editor and the backups know every game's. `GamePreferences.java` reads and writes the engine's format.
What Android's own apps store beside a game is in `Library/Caches/android`.

| 40 free games, a picture after 9 seconds | Games |
|---|---|
| Engine, before this work | 26 |
| Engine, now | 29 |
| Framework, before | 4 |
| Framework, now | 37 |

Better on the framework: Kumquats, AppleFlinger, Hyper Roid, Simon Tatham's Puzzles, Meritous, Freedoom, Flare, Box Smasher and Quinb. Of these Kumquats
and Quinb show an empty page and the puzzles a page without its list. Ball2Box is slow to start and had no picture yet there. Boxcars and Minesweeper stop
on both. `hvm run GAME --android-system DIR` is the framework on the bench. A picture on the bench is no promise for the iPhone.

## Order

| Step | Done when |
|---|---|
| 1. Android's own `View`, `ViewGroup`, `TextView` and widgets, for Android's own apps only | the Calculator draws and adds two numbers, and its speed is measured |
| 2. Calculator, then Clock | both built from source, with a lab check each |
| 3. Home screen (Launcher2) | it shows the player's Android games and starts one |
| 4. Status bar, notifications, Settings | a game's notification shows and opens the game |
| 5. Gallery, Music, Contacts, a dialer and messages | see the limits below |
| 6. Games use the same view classes | none of the 40 free games is worse |

## Limits, to say plainly in the app

- Calls: a dialer can hand a number to the iPhone. Messages: we can fill one in, the player sends it in Apple's own window.
- iOS gives no app the phone's incoming calls or texts. Pretend ones between apps in here must be marked as pretend.
- Google Play and Google's own apps are not open source and stay out.
- Contacts, camera and location only with the player's permission on the iPhone. "Allow internet" stays off by default.

## Measured first (2027-01-01)

- The Calculator, built from its source with the support library, imports and starts. Its `onCreate` stops with a `ClassCastException`:
  a `ViewSwitcher` with our view tree doesn't give its text field. The view tree of `JavaViews.cpp` is a copy of the behaviour, not Android's code.
- `android.view` and `android.widget` are 226 files, 156,000 lines. `View`, `ViewGroup`, `TextView` and `ViewRootImpl` have no native methods.
- Clock: 25 files, 4,700 lines. Launcher2: 74 files, 28,800 lines.
- Android's own resources (`core/res`: the Holo themes, layouts and pictures) build with today's aapt2 after two changes: `private-symbols`
  goes from `public.xml` to `--private-symbols`, and the two styles in `styles.xml` with an attribute as their parent get none. That
  also gives `com.android.internal.R`, which the widgets need. Built whole it is 14 MB, so ship only what is used.
- Compiled with everything they refer to, the widgets bring all of Android along: the web browser, the process that starts apps, debugging.
  So there has to be a border. From source: `android.view`, `android.widget`, `android.view.animation`, `android.text` and the few
  `com.android.internal` classes they use. HydrogenVM's own on the other side: `android.app`, `android.os`, `android.content`, windows and input.
- All of `core/java`, `graphics/java` and what it refers to then compiles: 3,331 classes, no errors. It took plain Java interfaces
  made from the `.aidl` files, `com.android.internal.R` with every resource (aapt2 with `--custom-package` and without
  `--private-symbols`), and empty stand-ins for phone numbers, certificates, the web view and the old XML readers.

## It runs (2027-01-02)

Android's own `ActivityThread`, `PhoneWindow`, `ViewRootImpl`, `Resources` and widgets start the real Calculator, draw it and take
touches: 8 + 5 = 13, and it remembers its history. On the bench it opens in 0.1 s, a key press takes 25 to 45 ms and its animations
run at 60 pictures a second. The border is lower than first planned, because that needs less: of the 1,247 files that get
compiled, 46 are changed.

| Part | Where |
|---|---|
| Downloads Android's sources, applies our changes, builds it and the apps | `tools/android_system/build.py` (see its top) |
| Our changes to Android's files, mostly native methods | `tools/android_system/changes.patch` |
| What Android expects around it: apps, screens, windows, settings | `tools/android_system/phone/` |
| Services that answer "nothing" for now; a log line says what was asked | `tools/android_system/services.txt` |
| Native methods in C++: resources, themes, touches, showing the screen | `src/runtime/android/dex/System.cpp` |
| Drawing, Java's own classes | the boot library that games use too (`src/runtime/android/boot`) |

`hvm run APP --android-system DIR` turns it on, `--android-app DIR` adds another installed app. Without the first, nothing of it
loads.

## The home screen works (2027-01-02)

Android's own home screen (Launcher2) starts with the wallpaper, lists the player's Android games with their own icons beside the
Calculator and the Clock, and a tap starts one. A game starts exactly as with "Just launch my game": nothing of the environment runs
next to it. The Home key (`--key 3@SECONDS`; Back is 4) leads back.

- Every app runs in a program (`Process`) of its own, one at a time. Opening another one ends the first: `Android::nextApp(process)`
  then says what to start next, and whoever runs it (the CLI's loop in `HvmRun.cpp`, the iPhone app's `AndroidPhone`) starts it.
- Android's own apps are in `DIR/apps/*.app` (`/system/apps` for them), the player's in `/data/app/1`, `/data/app/2`, ...
- A game that asks for a newer Android is listed too, as HydrogenVM's engine runs it. One whose manifest can't be read is left out, with a log line.
- Settings are saved as in Android (`shared_prefs/*.xml`), with Android's own XML classes. Those are in the boot library, so games have them
  too: until now they had none (`XmlPullParser`, SAX, DOM, and writing a document with `Transformer`).

### Games built for newer Androids

Android 4's framework is not the limit for a game whose own code is 32-bit: the loader reads the packed relocations and GNU hash tables of
Android 6 to 8, and Java and native code hear the same version number, the one that the game's manifest asks for (never below 4.4).
AAudio is there from 8.0 on, OpenSL ES takes decimals, and a game that requires OpenGL ES 3 gets it. `android.os.LocaleList` is what AppCompat asks
for first from Android 7 on.

Of 44 free games, 42 show a picture on the framework within 9 seconds on Linux, and the other two with more time (Apple Flinger in 25
seconds, OpenSGolf in 170). Two of the 44 pictures are the game's own page about data that it lacks (FLARE, Meritous). HydrogenVM's own
classes show 31 within 9 seconds. A picture means that the game starts, not that it was played to the end; an iPhone is slower.

What the newest of them needed:

- Flutter: the system's fonts with their lists (`/system/fonts`, `fonts.xml`; `SystemFonts.cpp` serves them from the app's own Roboto),
  `ANDROID_ROOT`, and a main thread whose message queue also serves native code's `ALooper` (`Looper.cpp`).
- Go (Ebitengine): a signal stack for each thread and the kernel calls that Go makes itself (`Signals.cpp`, `Syscalls.cpp`).
- Jetpack Compose and newer AppCompat: about sixty calls of Android 5 to 8, all in `changes.patch`; OpenGL ES 3 from Java.
- The phone's services (`Device.java`): the screen is on, vibration, copy and paste, and the network, which is connected only when the
  player allows the internet. There is no camera and no microphone, and games hear so.

The open-source Half-Life engine (Xash3D) starts with made-up data and reaches its console, with sound and every function it imports. What it
does with the game's real data is not tested: see [ANDROID_VALVE_LAUNCH.md](ANDROID_VALVE_LAUNCH.md).

Not there yet: broadcasts to games (the log says which), an answer from another app's activity, Back to the app that opened this one, and pictures that Android 4 can't read as an icon (Android 8's adaptive icons).

## On the iPhone (2027-01-02)

Settings has "Boot into Android", and the Android theme's app drawer has "Boot Android". Starting a game from the library is as before.

- `ipa.yml` compiles Android's files on a Linux machine from Google's sources (`build.py --pack`) and puts the result into the app as one
  file, `AndroidSystem.zip` (24 MB). It is never in the repository. It is kept between builds until something that goes into it changes.
  The app of a build without it, such as one from Xcode, doesn't offer Android.
- At the first start the phone unpacks it (`Loader::installAndroidSystem`, 50 MB; `hvm android-system ARCHIVE FOLDER` does the same) into
  `Application Support/HydrogenVM/AndroidSystem`, and again when an update brings another version. What the apps keep is next to it, in
  `AndroidPhone`, and stays.
- `AndroidPhoneView.swift` shows the apps, one session after the other, above the three keys. The third is Android's list of recent apps.
- A game that is tapped there opens in HydrogenVM's own player, with its save, mods and settings. When it ends, the home screen comes back.
- The Home key and the recent apps leave a game where it is: it waits in the background, as when the phone gets a call, while the home
  screen runs beside it (`AndroidVisit` in `RunView.swift`). Its icon, or its picture in the recent apps, goes on with it; another game, or
  too little memory, saves and ends it first.
- The home screen starts with Settings, the Calculator, the Clock and HydrogenVM in its bottom row (`apps/Launcher2/`) and an icon for every game. `Shortcuts.java`
  asks for those icons as Android's shops did when something was installed, and takes one away when its game is gone. An icon that the
  player removed doesn't come back.
- `tools/android_environment_test.py` uses the home screen, the recent apps, the panel with notifications, Settings, the keyboard, the
  Calculator and the Clock with an alarm, and looks at what each of them kept. CI runs it on every pull request.

## Status bar, notifications, keyboard, Settings, widgets (2027-01-02)

All of it is Android's own code again: SystemUI, LatinIME and a Settings with only the pages that do something here.

| Part | How |
|---|---|
| Status bar and panel | SystemUI's `PhoneStatusBar` runs in the program of whichever app is in front (`Bar.java`). The battery is the iPhone's (`hostBattery`). |
| Notifications | `Notices.java` keeps them in `data/system/notifications.txt`, one line each. A game's own come through HydrogenVM's Java layer (`JavaNotices.cpp`) into the same file; `hvm run GAME --android-notices FILE` shows it. A tap opens the game. |
| Recent apps | `Recents.java`: the apps in `recents.txt`, their last pictures in `recent/`, and in `ended.txt` what was swiped away, which the iPhone app then ends. Key 187. |
| Keyboard | LatinIME as an input method (`Typing.java`). It has no word list yet, so it suggests nothing, and its settings don't offer what isn't there. |
| Widgets | `AppWidgetService` from Android, for the widgets of Android's own apps (the Clock's). |
| Settings | Display (wallpaper, size of letters), language and keyboard, date and time (24 hours), about. `Settings.patch` takes out the rest. |
| Alarms | `Alarms.java`. They go off over whatever is in front while Android is open, with the Clock's own sound. Not while a game or nothing runs. |
| Sound | Android's `MediaPlayer` on the emulator's mixer (`System.cpp`). |
| The way out | `apps/HydrogenVM`: an icon that leads back to HydrogenVM's library. |

Known gaps: word suggestions, key clicks, a choice of ringtones, `SoundPool` and `AudioTrack` for Android's own apps, and alarms of games that don't run.
