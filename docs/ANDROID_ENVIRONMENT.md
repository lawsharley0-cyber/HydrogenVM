# Android inside HydrogenVM

The owner chose this on 2027-01-01: our own, almost exact Android 4 environment, grown on HydrogenVM's engine out of Android's
own open-source parts (`android-4.0.4_r2.1`, Apache 2.0). Not a whole phone in a virtual machine: without JIT we expect that to
be very slow (not measured), and every game would carry it.

## Two ways in (owner's yes, 2027-01-01)

- **Just launch my game**: as today. Nothing of the environment loads, so it costs a game nothing.
- **Boot into Android**: the home screen, with the player's Android games and Android's own apps on it.

Launching a game stays the default.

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
loads. Not in the iPhone app yet: that waits for the home screen, and for a small enough download.
