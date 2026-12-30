# Android launch checks for Xash3D and Source

These checks cover startup only. Use an ARMv7 APK and game data from your own
installation. Keep the APK and all game content outside the repository.

## Half-Life

The [FWGS continuous APK](https://github.com/FWGS/xash3d-fwgs/releases/tag/continuous)
exports SDL_main in libxash.so. It uses SDL2, unlike the older in.celest activity.
For either launcher, go to Files & Saves → Documents → Add folder… and
select your valve directory. Both launchers check Documents/xash/valve,
Documents/valve, then xash/valve and valve on the virtual SD card. An empty
folder from a previous launch does not take precedence over a valid installation.
Check for an extra nested valve directory or a renamed copy after importing.
Keep gameinfo.txt or liblist.gam and the original game archives together.

To reproduce the engine-only check, place xash3d-fwgs-android.apk outside
the checkout and run from the repository root.

```sh
python3 tools/android_free_games.py --apks "$APK_DIR" --work "$BENCH" --hvm build/hvm --seconds 15 xash3d-fwgs-android
```

The home is under $BENCH/runs/xash3d-fwgs-android/home. A bare APK stops
at the missing valve data. A test gameinfo.txt containing a title and gamedir
progresses to missing gfx.wad. Neither check verifies gameplay. With complete
data check the menu, level load, touch, sound, pause, saving and reopening.

## Half-Life 2

The [nillerusr engine](https://github.com/nillerusr/source-engine) and the
[Android launcher](https://github.com/nillerusr/srceng-android) are separate.
For builds exporting LauncherMainAndroid, put the installation under
Documents/srceng, with hl2/gameinfo.txt beneath that and the accompanying
platform and VPK data intact. The launcher also checks legacy Documents/hl2
and the virtual SD card's srceng/hl2 and hl2. A versioned OBB installed under
Android/obb is not a mounted Source installation. This change does not mount
proprietary archives, install a separate mod APK or provide the launcher's
additional VPK. Paths were checked with synthetic files only. Record the port
version, ABI, first missing asset or method and first frame before declaring
a specific build compatible.

## Legacy activity regression check

The [FWGS Android activity](https://github.com/FWGS/xash3d-android-project/blob/v0.19.1/src/in/celest/xash3d/XashActivity.java)
uses a single integer for the requested stencil depth and for vibration in
milliseconds. The [engine](https://github.com/FWGS/xash3d/blob/v0.19.2/engine/platform/android/android_nosdl.c)
asks the activity for the selected framebuffer attributes. The Android Test Lab
uses a small ARM guest to call those graphics methods and read the launch
environment in both desktop and phone modes.

```sh
python3 tools/android_testlab.py --phone --hvm build/hvm
```

This checks a real drawable and the paths exposed to the guest. On an iPhone,
verify a frame appears after engine startup, then check touch, pause, resume and
vibration with the game's own vibration option and Hydrogen's setting enabled.
A user stop during startup is inconclusive. Check the Xash3D log for the data
path and any engine dialog before diagnosing a missing library.

## Comparing legacy Half-Life graphics

The legacy Android package `in.celest.xash3d.hl` defaults to OpenGL ES 1
compatibility. In the game's **Fix a problem** section, leave **Software
renderer** off. With **OpenGL ES 1 compatibility** on, the log should say
`OpenGL ES 1.1 runs on an ES 2 context`. Turn compatibility off and relaunch
to compare with the native ES 1 driver on devices that support it.

Compare the same saved scene in both modes. Check the scientist's face and
coat, wall panels, floor, and lighting separately. Restore any temporary
graphics.cfg changes before comparing. The ARM test checks a mipmapped
base texture multiplied by a light map with the initial ES 1 current color.
It does not verify the device's native driver or the proprietary game assets.
