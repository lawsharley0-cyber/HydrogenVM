# Local desktop testing

The Windows workstation has Ubuntu/WSL, WSLg, Clang, CMake, Ninja and Python
available. `tools/local_test.sh` builds the current local source without fetching,
resetting, or modifying the branch. GitHub Actions is not needed.

On this workstation, the task's `outputs/` folder contains Windows launchers:

- **Play Clash Royale.cmd**: build and open a live desktop window.
- **Open Any IPA.cmd**: choose another IPA, build and open its desktop window.
- **Test an App Folder.cmd**: select a folder and scan its IPAs/`.app` bundles.
- **Run Runtime Checks.cmd**: build and run the focused runtime suite.
- **Test Offline Home.cmd**: build and verify local home acceptance/NPC requests
  across two launches, with mixer audio capture. This is a headless diagnostic;
  battles are not implemented. Allow about three minutes after the build.
- **Run Regression Probes.cmd**: run Clash and the three older-game probes.
- **Capture Startup Trace.cmd**: capture 30 seconds of trace, shaders, report and
  final screenshot in a separate diagnostic sandbox.

`HydrogenVM Local Test.ps1` resolves the Windows checkout, IPA and output paths
through `wslpath`. The launchers are local workstation files, not bundled IPAs.

## Desktop controls

Click and hold the left mouse button to touch/drag. Input is mapped from the
resizable, letterboxed window to the guest's screen points. Type into a focused
guest text field; Backspace and Return follow its original input delegate.
Press **Ctrl+S** to save a screenshot, **Ctrl+R** to zip the session (logs,
report, screenshots; not captured audio) as `<session>-report.zip` for a bug
report, **Ctrl+B** to background the guest, **Ctrl+F** to foreground it, and **Esc**
or close the window to request graceful save/stop.

`tools/desktop.py --app` takes an `.ipa` or an Android `.apk` (`.xapk`, `.apks`,
`.apkm`; `--ipa` still works). It runs the game the way the iPhone app does:
phone mode (16 KB pages, the phone's memory limit, GLES1 emulation) and the GPU
path. When the machine has no host OpenGL ES it says so and restarts with the
software renderer. `--software` and `--no-phone` turn those off; the pinned Clash
workflow keeps its own settings. The picture arrives through `--frame-shm` at the
game's own rate (the window caption shows frames per second), and a landscape game
is shown turned upright, with touches mapped back by the same table as the iPhone
and Android apps (`app/HydrogenVM/PlayerGeometry.swift`). An APK sandbox is found
by the APK's checksum; a new APK is imported into a staging folder first, so an
existing sandbox and its saves are never replaced. Relaunch with the same launcher
to reuse the sandbox. Guest audio now plays through the shared 44.1 kHz stereo
mixer and SDL. On Ubuntu/WSLg install `libpulse0` (`sudo apt-get install libpulse0`);
the viewer selects PulseAudio when `PULSE_SERVER` is set. Device initialization
failures are printed and saved in `audio.json`; video can still be investigated.
`--mute` disables audio; `--capture-audio` also saves delivered PCM as `audio.wav`.
These are options for `tools/desktop.py`. The Windows play launchers enable sound.

Audio has its own clock, independent of frame capture. An inherited local
datagram socket carries 2048-frame PCM blocks; bounded kernel/SDL queues and
three-block startup priming prevent unbounded lag. Slow consumers drop complete
blocks rather than blocking the guest. Session `audio.json` records device format,
received blocks, underruns and errors; engine `report.json.audio` records mixer
frames, non-silent frames, peak, transport drops and errors. These measurements
establish signal delivery, not a guarantee that every game sound is correct.

Every desktop session gets its own dated output directory with `runtime.log`,
`report.json`, `final.png`, and `viewer-last.png`. Pressing S adds screenshots.
The window remains open after a crash so its last frame and exit code can be
inspected. A stop watchdog reports and terminates a hung host rather than waiting
forever. Real guest errors still remain failures; intentional shutdown no longer
turns into a spurious Halt/HostError crash.

The pinned IPA checksum is checked on each launch. The first launch imports the
bundle; later launches run the installed `.app` directly. **The raw CLI IPA
importer replaces an app container**, so the viewer deliberately does not import
over an existing sandbox. A different IPA hash requires a different home. The
launcher also prevents two desktop/trace sessions from using the same state root.
Generic IPA launches use a separate sandbox under `/var/tmp/hvm-local/apps/`
for each client hash. They also record app/engine hashes, commit, dirty-tree state
and sandbox path in `session.json`. See `DEVELOPMENT_AND_RELEASE.md` for the
shared-runtime development loop, app support limits and iPhone packaging gates.

Workstation paths (Linux/WSL):

| Item | Location |
|---|---|
| Automatic WSL build cache | `/var/tmp/hvm-local/build-<checkout-key>` |
| Automatic WSL source mirror | `/var/tmp/hvm-local/source-<checkout-key>` |
| Legacy/custom build cache | `/var/tmp/hvm-clash-build` |
| Viewer Python + pygame 2.6.1 | `/var/tmp/hvm-local-python` |
| Persistent app container | `/var/tmp/hvm-local/home/com.supercell.scroll` |
| Regression IPA fixtures | `/var/tmp/hvm-fixtures` |

These are persistent WSL directories, not the volatile `/tmp` build used in some
early experiments. They may be overridden through `HVM_LOCAL_BUILD`,
`HVM_LOCAL_STATE` and `HVM_LOCAL_FIXTURES`. Logs/screenshots are copied directly
into the Windows task's `outputs/local-test/` folder. Deleting that output folder
does not delete the app sandbox.

Mounted Windows checkouts use a Linux-native source mirror and build cache by
default. The helper prints both paths and performs a fresh first build. Content
checksums include current uncommitted edits and prevent clock differences from
leaving stale objects. The original Git checkout and app saves are preserved.
Rsync is required for this path. Set `HVM_LOCAL_NATIVE_SOURCE=0` to use mounted
sources; an explicit `HVM_LOCAL_BUILD` also retains its existing source pairing.
This improves build IO; it does not establish a gameplay FPS improvement. The
live frame/input bridge is already in a Linux temporary directory.

## Linux entry points

```sh
bash tools/local_test.sh play /path/to/pinned-client.ipa /path/to/results
bash tools/local_test.sh app /path/to/another-client.ipa /path/to/results
bash tools/local_test.sh scan /path/to/app-collection /path/to/results
bash tools/local_test.sh check /path/to/pinned-client.ipa /path/to/results
bash tools/local_test.sh regress /path/to/pinned-client.ipa /path/to/results
bash tools/local_test.sh trace /path/to/pinned-client.ipa /path/to/results
bash tools/local_test.sh home /path/to/pinned-client.ipa /path/to/results
```

The `play` command creates a Python virtual environment and installs pinned
pygame if needed. Build prerequisites must already be installed. A Linux desktop
or WSLg is needed for the visible window; automation can use
`SDL_VIDEODRIVER=dummy` and run `tools/desktop.py` with `--seconds` and
`--exit-on-stop`. Its optional `--tap X,Y@seconds` exercises the live input bridge.

The CLI preview interface uses `--frame-shm` (or the older `--frame-file`) and
`--input-file`. `--frame-shm PATH` maps PATH (the viewer puts it in `/dev/shm`) and
rewrites it on every presented frame: `HVF2`, a sequence number that is odd while a
frame is being written, little-endian uint32 width/height, float32 screen scale,
uint32 pixel capacity and UIKit interface orientation, then RGBA from byte 64
(`tests/runner/LiveFrame.hpp`; the reader is `tools/desktop_frames.py`). A reader
copies the frame and accepts it when the sequence was even and unchanged. `--frame-file`
previews are atomic replacements at up to 10 Hz: `HVF1`, little-endian uint32
width/height, float32 screen scale, and RGBA bytes. The regular input file receives newline
commands `touch PHASE X Y [FINGER]`, `accel X Y Z`, `background`, `foreground`, or `stop`. Phases are
0 down, 1 move, 3 up, and 4 cancel. FINGER (0-10, default 1) names the finger, so two
fingers can be down at once (hold a move button with one, look around with another).
A line whose finger field is not a whole number from 0 to 10 is rejected and logged as invalid.
`accel X Y Z` is a host accelerometer reading in g, in UIAcceleration's device axes
(x right, y up, z toward the user). Until one is sent, UIAccelerometer reports gravity
for the interface orientation (upright, not lying flat). Signs are allowed; a malformed
line is rejected. No socket or guest networking is involved.

## Must-launch check before a phone build

Every game that works has to keep working. `tools/must_launch.json` lists the games that
reach their title screen on the desktop bench, with the frames each must present and
whether it plays sound. Before a build goes to a phone:

```sh
tools/must_launch.py --apps ~/bench/apps            # all listed games, about 5 minutes
tools/must_launch.py --apps ~/bench/apps --only subway --only retry
```

It fails if a listed game crashes, shows a black screen, presents too few frames, or has
gone silent. A game whose folder is missing is reported as skipped, never as passed.

After a fix makes another game launch, add it with `--record`. Recording only adds games
or raises what is expected of them; a listed game that now fails keeps its entry, so a
regression cannot be recorded away. The games are private files, so this runs where the
games are, not in CI.

## Nightly corpus run (Windows PC, WSL)

Every night the PC builds the newest `main` and runs every `.ipa` and `.apk` in the Desktop
`test_ipa` folder under phone mode (`--phone`: 16 KB pages, no `/proc`, case-insensitive files,
the phone's memory budget). It compares each game with the previous night and, when a game got
worse, opens one GitHub issue with the game and the commit range to bisect. Game files and
screenshots stay on the PC; the issue holds only names, statuses and API names.

```sh
tools/nightly/run_nightly.sh /mnt/c/Users/<you>/Desktop/test_ipa            # try it once
tools/nightly/run_nightly.sh /mnt/c/Users/<you>/Desktop/test_ipa --publish  # also file issues
```

`run_nightly.sh` keeps its own clone in `/var/tmp/hvm-nightly/src` (moved to `origin/main` each
night) and never touches your checkout. Results land in `/var/tmp/hvm-nightly/state/nights/<date>/`
(`status.json`, `summary.md`, `shots/`); `state/latest.json` is the last night.

What counts as worse: `runs` → `no-picture` → `hang` → `crash` → `load-fail` (any step down),
sound that stopped, or new missing APIs. A screenshot that looks very different is listed under
"Worth a look" but does not open an issue on its own (title screens animate).

Per-game options, as files next to the game with the same name:
- `<game>.taps`: one `seconds x y` per line in portrait points, e.g. `10 160 240` taps the centre
  at 10 s.
- `<game>.skip`: leave the game out.

**Schedule it** (Task Scheduler on Windows, one command in PowerShell):

```powershell
powershell -ExecutionPolicy Bypass -File tools\nightly\install_windows_task.ps1
```

This registers `HydrogenVM Nightly` daily at `03:17` with Wake-to-Run enabled, running
`tools/nightly/run_nightly.sh` via `wsl.exe -e bash -lc ...` over both Desktop `IPA` and `APK`
folders with `--publish`. `--publish` uses `gh auth login` inside WSL (no tokens are stored in
the repository). Build prerequisites are the same as for `tools/local_test.sh`; see
`tools/nightly/README.md` for the `status.json` schema and options.

## Verification and current game limit

The local runtime suite passes **79 checks**. The viewer smoke test receives live
frames, delivers down/up through the file bridge, and shuts down with exit 0 and
`crashed=false`. A pre-existing file in the sandbox's Documents directory was
preserved across launch; this tests host sandbox retention, not game progression.

Clash now renders its loading artwork, logo, training-camp hint and 50% bar,
then shows a connection-error panel. The shared GLES2 interpreter executes a
bounded straight-line shader subset; all 18 captured shader sources compile.
This does not initialize native offline play. Slow startup can require longer
than the short scanner window to reach this artwork. NPC battles and offline avatar/home
persistence remain unverified. See `CLASH_ROYALE_RESTORATION.md` for the current
runtime commit, evidence and next blocker.

A separate **opt-in protocol diagnostic** can accept the pinned client's login
through loopback TCP. It is not enabled by the Play launcher. Optional pinned home
state now reaches 65% loading and a native first-NPC request; no sector/battle state
is supplied yet. Run `tools/clash_home_probe.py --hvm PATH --ipa PATH --out DIR
--seconds 90 --launches 2 --capture-audio` for home acceptance, relaunch and audio
capture. This headless probe captures mixer PCM and does not open a speaker device.
It preserves the installed app and stores initial home/avatar state separately
from the private diagnostic identity. It does not verify gameplay progression.
See `CLASH_ROYALE_RESTORATION.md` for commands, exact evidence and next blockers.
