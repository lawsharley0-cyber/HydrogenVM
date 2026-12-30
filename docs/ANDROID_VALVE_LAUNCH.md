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
