# Hydrogen device shells

On iPhone select Classic iOS or Classic Android under Settings → Show games as.
The aim is to look as close to the two phones of 2012 as we may. Android 4's look
uses its own icons, wallpapers, keys, status symbols and sounds, from the Android
Open Source Project. Apple's are not free to use, so the iOS look is drawn by us:
no picture, icon, logo or sound of Apple is in the app. The built-ins stand on
the last Home page (iOS) or in the Apps drawer by name (Android).
Pull down from the top of the screen for alerts, recent tools and the lock.
The lock is visual only. It does not protect data. Recents reopen tools or games,
and do not suspend multiple running guests. The existing Game Bridge still runs
a second supported title.

## Host capabilities

The iPhone shell uses DeviceEra for styling and DeviceDesk for presentation. Game data, folder membership, imports, profiles and emulator settings
stay in the existing stores. Each theme has its own wallpaper and icons. Contacts, the note, calendar memos, last address and the message
draft stay in local preferences. These are not encrypted vaults.

Phone uses the system dialer. Messages requires the system composer to send.
No background telephony or incoming SMS interception is provided. Clock alarms
are foreground reminders and may be delayed when suspended. Browser uses Safari.
Weather contacts Open-Meteo only after an explicit request. Music plays a user
selected local file. Camera and Photos use system pickers. A custom keyboard is
available in Notes alongside the accessible system keyboard. Native permission
prompts, pickers, system keyboards and some navigation controls retain host styling.

The standalone Android host has an ICS launcher with widget, lock, wallpaper
choices, drawer, recents and device app handoffs through Android intents. It
uses Android's own keyboard, notification shade, sound settings and installed
applications. It does not run the SwiftUI app suite. Device handlers may be
absent. No new Android permissions are required.

## Personalization

On iPhone, open Settings → Home screen. Choose Wallpaper or App icons. Choose
Restore default from the same menu to go back.
When both platforms are installed the library offers iPhone and Android.
Home, search, folders, the drawer and recent games follow the chosen platform.
With only one platform, all its games remain visible in either theme.

On the standalone Android launcher, open Settings → Personalize for the
wallpaper and 13 Home and drawer shortcuts. Images can be up to
24 MB. Choose transparent PNGs for freeform icons. To revert, select the
same item and Restore default. The Home settings switch can also hide a
custom wallpaper without deleting it.

Choices are stored in the app's private files. They affect Hydrogen's own
interface. Phone settings, the real device launcher, external apps and the
original icons in imported games stay unchanged.

## Android 4's own pictures and sounds

They come from tag `android-4.0.4_r2.1` of the
[Android Open Source Project](https://android.googlesource.com/platform/)
(Apache License 2.0). [android-NOTICE.txt](../../app/HydrogenVM/AndroidArt/android-NOTICE.txt)
lists every file with the place it came from, and ships with the app. Add a file
there when you add a picture. Not in that project, and so not in the app: Google's
own apps (Play, Gmail, Maps, YouTube) and their icons. Weather, Notes, Import,
Recent, Tools and Lock had no open icon either and are drawn by us.

Settings → Home screen has the switch for the clicks, and Android's alarms, ringtones
and notification sounds to choose from: the Clock's alarm rings with one, and an
imported game or a sent message plays another. The phone's silent switch quiets all. The iOS look has no sounds.

## Visual checks

Real MainActivity views rendered with Robolectric native graphics on API 34,
with empty and synthetic libraries. These renders exclude the Android system bars.

| Before | Home | Drawer |
|---|---|---|
| ![Original](before.png) | ![Home](normal.png) | ![Apps](drawer.png) |

[Compact landscape](wide.png) · [Clock hidden](no-clock.png)

| Populated drawer | Settings | Personal wallpaper and Phone icon |
|---|---|---|
| ![Games](all-games.png) | ![Settings](settings-new.png) | ![Custom](personal.png) |

[Home with sample games](games.png) · [Recents](played.png)

## Repeatable tests

* Run `bash tools/tests/swift/run.sh` for portable suites. The retro group checks
  theme pictures, calculator operations and URL handling.
* See [Android walk](../../tools/tests/android-ui/README.md) for launcher actions.
* On macOS use File editor Apple validation with the input
  `LibraryUITests/testDeviceClassic LibraryUITests/testDeviceHolo`.
  The device walks open the built-ins, exercise the calculator, navigate back
  and attach screenshots. Inspect the images before accepting a layout.
* On hardware check charging, interruption handling, playback, the silent
  switch, camera access, composer cancellation, dialer confirmation, VoiceOver,
  reduced motion, large text, keyboard placement and resuming games. These
  checks cannot be inferred from a build or from the portable suite.

## Holo controls and fonts

On iPhone, choose Classic Android → Home screen for the optional Android
game controls and touch feedback. On Android, open Settings from the dock.
Back sends an Android key event to the game. Home and Recents offer to close
the running guest first. Switching games does not create a save point.

The iPhone package includes static instances of Roboto Thin, Light, Regular
and Bold and Roboto Condensed Regular from [Google Fonts](https://github.com/google/fonts/tree/main/ofl).
Their [Roboto](../../app/HydrogenVM/Type/roboto-OFL.txt) and
[Roboto Condensed](../../app/HydrogenVM/Type/robotocondensed-OFL.txt)
SIL Open Font Licenses accompany the fonts. The Android host uses the
platform sans-serif families and respects the system haptic settings.
