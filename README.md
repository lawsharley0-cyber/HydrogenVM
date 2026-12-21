# HydrogenVM

**Play 32-bit iPhone and Android games on a modern iPhone.**

iOS 11 dropped 32-bit apps in 2017, and thousands of early App Store games stopped working with it.
HydrogenVM brings them back. It reads the original game's instructions one by one and provides its own
version of the system the game expects, so nothing about the game itself has to change. It needs no
jailbreak and no JIT, the speed technique that iOS doesn't allow ordinary apps to use.

It is a work in progress. Some games play well, some reach a menu, and some don't start yet.
[See how known games are doing.](docs/COMPAT.md)

## What it does

- **Runs both kinds of game:** iPhone apps (`.ipa`, ARMv6 and ARMv7) and Android games (`.apk`, `.xapk`,
  `.apks`, `.apkm`, 32-bit ARM).
- **Makes old games look better:** up to 3x resolution, filling a modern screen, and 60 fps for games that
  were capped at 30. Each is a switch per game.
- **Plays your way:** touch, tilt, game controllers, or on-screen buttons you place yourself.
- **Looks after your saves:** back up, restore, browse, edit and share a game's files.
- **Keeps games private:** a game can't reach the internet unless you allow it for that game.
- **Helps fix problems:** test your whole library in one go, or send a report from inside a game.

## Install it

You need an iPhone with **iOS 26 or later** and a free Apple ID.

1. Open [**Device IPA only**](https://github.com/lawsharley0-cyber/HydrogenVM/actions/workflows/ipa.yml),
   pick the newest green run on `main`, and download **HydrogenVM-device-ipa** (you have to be signed in
   to GitHub).
2. Sign and install it with Sideloadly or AltStore. [The full guide](docs/SIDELOAD.md) has every step. With
   a free Apple ID, Apple makes you sign it again every 7 days.
3. In HydrogenVM, tap **+** and choose a game file.

**Games are not included.** Use files you have the right to use. Apps still encrypted by the App Store
(FairPlay) can't run, and HydrogenVM will not decrypt them.

There is also an early [Android version](https://github.com/lawsharley0-cyber/HydrogenVM/actions/workflows/apk.yml)
for 64-bit phones with Android 12 or later, and a [desktop version](docs/LOCAL_TESTING.md) for testing.

## Report a problem

The quickest way is **Report on GitHub** in the app, which includes the log for you. Otherwise
[open an issue](https://github.com/lawsharley0-cyber/HydrogenVM/issues/new) with the game and its version,
your iPhone and iOS version, and what you did. Please don't attach game files.

## Find your way around

| Folder | What is in it |
|---|---|
| `src/` | The emulator: CPU, memory, file loaders, and the iOS and Android systems it provides (C++20) |
| `app/` | The iPhone app (SwiftUI) |
| `android/` | The Android app |
| `tests/` | Small test games and the engine's own tests |
| `tools/` | Scripts for testing, scanning and building ([guide](tools/README.md)) |
| `docs/` | Everything written down ([index](docs/README.md)) |

## Build it

On Linux with Clang, CMake and Ninja ([packages](AGENTS.md#build-and-test)):

```sh
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
ninja -C build hvm hvm_tests
build/hvm_tests fulltest
```

For the iPhone app, on a Mac: install XcodeGen, run `xcodegen` inside `app/`, and open
`HydrogenVM.xcodeproj`.

Contributions follow [AGENTS.md](AGENTS.md) (people too, not only agents) and [how merging works](docs/MERGING.md).
