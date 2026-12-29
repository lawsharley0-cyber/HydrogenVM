# Hydrogen device shells

On iPhone select Classic iOS or Classic Android under Settings → Show games as.
On a new install the built-ins are on Home. With games installed, use the grid
beside Edit on the classic Home screen or Apps → System applications on Holo.
Tap or pull down on the status bar for sounds, lock, recent tools and alerts.
The lock is visual only. It does not protect data. Recents reopen tools or games,
and do not suspend multiple running guests. The existing Game Bridge still runs
a second supported title.

## Host capabilities

The iPhone shell uses DeviceEra for styling and DeviceDesk for presentation and
audio. Game data, folder membership, imports, profiles and emulator settings
stay in the existing stores. System volume and individual switches are separate
per era. Each theme has its own wallpaper, icon and audio choices. Contacts, the note, calendar memos, last address and the message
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

On iPhone, open Settings → Sounds & Home. Choose Wallpaper or App icons.
For a sound, tap the folder on its row and select a local clip. Tap the play
button to preview. Choose Restore default from the same menu to remove an
override. The clip limit is 2 MB and 5 seconds, with 1 second for clicks
and 15 seconds for alarms. All 13 built-ins and 11 in-app cues are supported.
When both platforms are installed the library offers iPhone and Android.
Home, search, folders, the drawer and recent games follow the chosen platform.
With only one platform, all its games remain visible in either theme.

On the standalone Android launcher, open Settings → Personalize for the
wallpaper, 13 Home and drawer shortcuts, and four events (touch, lock, unlock
and import). The limit is 2 MB and 5 seconds, or 1 second for touch. Enable
sound feedback and system touch sounds for previews. Images can be up to
24 MB. Choose transparent PNGs for freeform icons. To revert, select the
same item and Restore default. The Home settings switch can also hide a
custom wallpaper without deleting it.

Choices are stored in the app's private files. They affect Hydrogen's own
interface. Phone settings, the real device launcher, external apps and the
original icons in imported games stay unchanged.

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
  cue uniqueness, PCM lengths, calculator operations and URL handling.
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

On iPhone, choose Classic Android → Sounds & Home for the optional Android
game controls and touch feedback. On Android, open Settings from the dock.
Back sends an Android key event to the game. Home and Recents offer to close
the running guest first. Switching games does not create a save point.

The iPhone package includes static instances of Roboto Regular, Roboto Light
and Roboto Condensed Regular from [Google Fonts](https://github.com/google/fonts/tree/main/ofl).
Their [Roboto](../../app/HydrogenVM/Type/roboto-OFL.txt) and
[Roboto Condensed](../../app/HydrogenVM/Type/robotocondensed-OFL.txt)
SIL Open Font Licenses accompany the fonts. The Android host uses the
platform sans-serif families and respects the system touch sound and haptic settings.
