# HydrogenVM Test Lab

A 32-bit ARMv7 iOS guest app for compatibility testing and performance measurement.
Version 1.0 · 39 automated cases (TL-A–TL-AM) · schema version 1.
Version 1.0 · 35 automated cases (TL-A–TL-AG plus TL-AO/TL-AP) · schema version 1.

## Contents

- [Overview](#overview)
- [Test cases](#test-cases)
- [Quick start — automated (Linux/macOS)](#quick-start--automated-linuxmacos)
- [Phone import and use](#phone-import-and-use)
- [Report format](#report-format)
- [Architecture](#architecture)
- [Validation gaps](#validation-gaps)
- [Next milestone](#next-milestone)

---

## Overview

The Test Lab IPA is a genuine 32-bit ARMv7 app built through the same
toolchain as the other iOS guests (`tools/ios_build.py`).  When imported into
HydrogenVM on an iPhone it shows a menu; in automated mode each case runs as a
separate process with an external timeout.

The automated suite now covers 39 case IDs, including import integrity, CPU
correctness, graphics, audio, persistence, threading, input, and lifecycle.
TL-L is a host-driven termination check; 38 cases are guest-selectable.
The automated suite now covers 35 case IDs, including import integrity, CPU
correctness, graphics, audio, persistence, threading, input, and lifecycle.
TL-L is a host-driven termination check and TL-AO uses an iPad-only fixture; 33 cases are guest-selectable.

---

## Test cases

| ID | Name | What it checks |
|---|---|---|
| TL-A | Import and launch | `CFBundleExecutable`, `CFBundleIdentifier`, `CFBundleShortVersionString`, `tone.wav` resource present, `empty.dat` (zero-length) resource present |
| TL-B | CPU correctness | 10 M iterations of xorshift32; expected result `0x7E6798F5`, derived from a native x86-64 build of the same loop (see [Oracle rule](#oracle-rule)); timing is diagnostic only |
| TL-C | Graphics | GLES 2.0 offscreen FBO 64×64; vertex-colour triangle; probes at pixels (32,55), (13,18), (50,18), just inside each corner, check R≥200 / G≥200 / B≥200 respectively |
| TL-D | Audio | Parses the bundled `tone.wav` (original 440 Hz sine); checks rate=44100 Hz, channels=1, samples≈44100, non-zero energy; speaker playback is **not** automatically verified |
| TL-E | Persistence | Writes `0x48564D54` through `NSUserDefaults`; stops; relaunches to the same sandbox; reads and verifies. Re-importing the IPA keeps `Documents/`, `Library/` and `tmp/`, so the second launch uses the normal `hvm run <ipa>` path |
| TL-F | Threading & Mutex | `pthread_create` spawns a background worker thread computing a 64 KB FNV-1a hash (`0x75389DC5`), while main and worker threads safely increment a shared counter under `pthread_mutex_t` to 20,000, verified via `pthread_join` |
| TL-G | Keychain | `Security.framework` (`SecItemAdd`, `SecItemCopyMatching`, `SecItemDelete`); verifies generic password addition, duplicate key rejection (`errSecDuplicateItem`), query data matching, and removal/not-found verification (`errSecItemNotFound`) |
| TL-H | File System & Sandbox | `NSFileManager` nested directory creation (`createDirectoryAtPath:withIntermediateDirectories:`), atomic write of 1024-byte payload, file/dir existence and size verification via `attributesOfItemAtPath:`, payload integrity check, and recursive removal |
| TL-I | Texture formats and NPOT | Offscreen GLES sampling of RGBA, luminance, non-power-of-two textures, and a 2×2 corner-pattern texture |
| TL-J | Throughput correctness and regression | Fixed 5 M iteration floating-point workload, output hash and headless baseline throughput floor |
| TL-K | UIKit controls and sorting | UIButton and UISwitch target-action, UISearchBar properties, and NSSortDescriptor sorting |
| TL-L | Graceful shutdown persistence | Host-driven 1-second graceful termination; verifies a file saved during the guest's termination callback |
| TL-M | Mutable array insertion sort | Three equivalent sorting approaches exercise replace, exchange, remove, and insert object ownership/indices |
| TL-N | EAGL worker binding | Runs with `--gpu`. Main binds an ES2 context, then a pthread binds the same context through HostGL's shared-context path. The independent EAGL API oracle requires both calls to return true and the worker's `currentContext` to equal the object it bound. Proven red on the unfixed runtime (`workerBound=0`) for the Clumsy Ninja affinity regression |
| TL-O | RemoteIO mixing | Registers a RemoteIO render callback, starts output, and independently requires callback delivery plus non-silent mixer PCM; guards the callback/mixer path used by Angry Birds and Hungry Shark |
| TL-P | VFP VCMP | Checks ordered/unordered VCMP condition flags against the ARM architecture definition; passed before any runtime change and adds isolated coverage |
| TL-Q | RemoteIO thread timing | Requires audio callbacks to continue while the main thread sleeps; proven red with the old main-run-loop timer and green with the guest audio thread |
| TL-R | Depth/stencil & root view | Requires depth24/stencil8/packed renderbuffers with correct bit counts, real stencil reject/write behavior, and replacement of an installed root controller's view; both graphics and root-view checks were red before their fixes for Minion Rush |
| TL-X | Player-item readiness | Requires Initial KVO to report Unknown before player creation, followed by an observed ReadyToPlay transition that can start the assigned player; reproduces the UE3 startup-movie wait in Goat Simulator. Oracle: Apple's documented AVPlayerItem status lifecycle |
| TL-Y | libstdc++ 4.2 ABI | Calls the GCC 4.2 libstdc++ entry points directly: std::string COW `_Rep` (empty rep, refcopy, dispose), `std::list` node hook/unhook, red-black tree insert/rebalance and increment, and the SJLJ unwinder frame chain. Oracle: the libstdc++ 4.2 ABI layouts the app binaries are compiled against |
| TL-Z | Custom UIKeyInput | A UIView implementing UIKeyInput focuses, handles its own insert/delete, resigns and observes software-keyboard show/hide notifications. Proven red on main ff24df3 (focus/text/resign succeed, shown=hidden=0). The guest deletion also exercises NSString composed ranges for accents/surrogates; the fulltest covers joined emoji, flags, Hangul, CRLF and rejected bounds. Separate fulltest cases verify host requests, Unicode protocol forwarding, traits, focus identity and refused resignation. Phone keyboard presentation remains a device check. |
| TL-AQ | Termination run-loop work | Host-driven 1-second graceful termination; `applicationWillTerminate:` creates an offline `NSURLConnection` and pumps `-[NSRunLoop runMode:beforeDate:]` until `connection:didFailWithError:` runs. Proven red before the `RunLoop` termination fix (#496) |

### BADLAND regression cases

| ID | Name | Independent oracle |
|---|---|---|
| TL-AA | NSString byte conversion | UTF-16 ranges, partial UTF-8 scalar conversion, byte limits and sizing queries follow NSString's conversion contract |
| TL-AB | CGRect dictionaries | Signed fractional X/Y/Width/Height fields round-trip; malformed dictionaries fail |
| TL-AC | Mobile shader preambles | Unconditional extension directives in generated preambles compile after translation; strict compiler validation remains enabled |
| TL-AD | Initial and navigation layout | Layout occurs between appearance callbacks; managed navigation content fills landscape bounds without an autoresizing mask |
| TL-AE | GKScore coding | Local category, date, signed 64-bit score, context and default-board properties survive keyed archiving |
| TL-AF | Struct-valued KVC | Declared struct getters/setters preserve authored size and point values through NSValue boxing |
| TL-AG | CMTime arithmetic | Rational sums/differences, scale, rounding, overflow and nonnumeric values follow CoreMedia's public contract |

These cases reproduce shared framework failures found in BADLAND. Each was
demonstrated failing before its runtime fix. Additional runner tests cover
opaque quarter-turn presentation and the conservative shader translation rules.
See [the investigation](games/badland.md) for real-game evidence
and the remaining playability limits.

### Canabalt regressions

| ID | Name | Independent oracle |
|---|---|---|
| TL-AH | Bounded character-set search | Literal UTF-16 newline positions, forward/backward/anchored search and caught nil/range exceptions; reproduces Canabalt menu text wrapping |
| TL-AI | Legacy CGContext glyphs | The project-authored CC0 triangle font has units/em=1000 and advance=600; size-20 glyphs must paint known interior pixels, advance the text position and survive provider/font wrapper release. Also checks the float/pointer ABI of ShowGlyphsAtPoint |
| TL-AJ | Positional formatting | Authored object order/repetition and numeric width/precision oracles check `%n$` formatting through an actual NSString variadic call |

All three guest cases fail before their shared runtime corrections. Focused runners
also cover supplementary scalar membership through a custom character set,
protected output/read spans, text matrices, saved font state, invisible text and
glyph clipping. TL-AA–TL-AG are the integrated BADLAND cases; this batch adds AH–AM.

### Objective-C conformance (T8)

TL-S–TL-W are project-authored behavioral ports of selected public API test
scenarios. Their [design and pinned upstream references](archive/T8_OBJC_TEST_DESIGN.md)
identify the scope; no Apple source, headers, macros or test harness was copied.
They do not claim parity with the full modern objc4 suite.

| ID | Name | Independent oracle |
|---|---|---|
| TL-S | Selector interning | Equal name bytes and the compiled selector identify the same SEL; different names differ; name lookup round-trips. Separate input buffers rule out accidental pointer equality |
| TL-T | Class/metaclass graph | The guest declares Child : Base : NSObject. Superclass edges and class/metaclass flags must match those declarations and the public metaclass inheritance contract |
| TL-U | Method lookup | Guest-authored method bodies return 13 (base instance), 23 (override), and 31 (inherited class method). Typed IMP calls verify lookup; missing methods must return NULL |
| TL-V | Method mutation/cache | Warm dispatch, add an inherited override returning 29, reject a duplicate, replace it with 47, and preserve the base's 11. The returned previous IMP must be the authored 29 function. A fresh child class permits repeated menu runs |
| TL-W | Associated-object lifetime | Explicit MRC ownership: allocation +1, association +1, caller release -1, clear -1. The value survives until clear and deallocates exactly once. Getter autoreleases are drained before checking clear; retainCount is not an oracle |

Each case writes its checkpoint and named expected/actual numeric observations.
The host runner retains these dictionaries and the oracle description in its
report. A pass marker without a fresh complete guest result (or followed by a
nonzero exit) is a failure. `objc_conformance.m` uses ARC;
`objc_lifetime_mrc.m` is independently compiled with MRC by the existing filename
convention. The menu scrolls so all 38 selectable cases and footer controls remain
convention. The menu scrolls so all 33 selectable cases and footer controls remain
reachable.

These five cases pass on unchanged main; that is new coverage, not a runtime
repair. Fault detection is checked with a separately linked CLI whose **copied**
project-owned API wrappers deliberately return wrong results. Each case must pass
on the original binary and fail its specific named check on the faulty binary:

```sh
python3 tools/tests/validate_objc_conformance.py \
  --build build --ipa build/ios/TestLab.ipa --out build/objc-conformance-faults
```

Only generated sources, objects and an archive copy under `--out` are modified.
The helper records binary/IPA/source hashes and per-case observations in
`report.json`; CI uploads it alongside the complete Test Lab report. Native Apple
reference runs and 16 KB devices are separate evidence, not implied by Linux.

### Checkpoint / interrupted-case protocol

Before each risky section the app writes `Documents/testlab_checkpoint.json`
containing the case ID and a timestamp.  On normal completion it clears the
file.  On the next launch, if the checkpoint exists it was not cleared — the
case is reported as `interrupted` (the cause could be a crash, forced
termination, or power loss; the checkpoint alone cannot distinguish them).

The host orchestrator never automatically retries an interrupted case.  The
owner or the workflow step continues with remaining cases.

---

## Quick start — automated (Linux/macOS)

### Prerequisites and toolchain setup

Test Lab guest builds require:
- **Clang** (`clang`, supporting `--target=armv7-apple-ios*`)
- **ld64** (`arm-apple-darwin11-ld`, from `cctools-port`)
- **llvm-nm** (`llvm-nm`)
- Python 3.8+ and standard POSIX build tools (`cmake`, `ninja`, `make`, `git`)

The host engine also needs ZLIB and SQLite3 development headers and libraries
for CMake. On Ubuntu/Debian, run `sudo apt-get install zlib1g-dev libsqlite3-dev`.
On macOS, the Xcode Command Line Tools SDK provides them, or run
`brew install zlib sqlite3`. If CMake cannot find the Homebrew libraries, set
`export CMAKE_PREFIX_PATH="$(brew --prefix zlib):$(brew --prefix sqlite3)"` before
configuring. On hosts without system packages, install both libraries in a
user-owned prefix and add that prefix to `CMAKE_PREFIX_PATH`.

On Linux, GPU-backed cases like TL-N require Mesa's headless EGL/GLES runtime (e.g. Ubuntu packages `libegl1 libgles2 libgl1 libgl1-mesa-dri`).

#### Setting up the toolchain without sudo (Linux x86_64)

The build script `tools/ios_build.py` automatically checks the workspace directory `tools/toolchain/bin/` (which is gitignored), `PATH`, and standard environment variables (`HVM_CLANG`, `HVM_LD64`, `HVM_NM`, `HVM_TOOLCHAIN`).

1. **Clang & llvm-nm**:
   If system clang/llvm are already installed on the host:
   ```sh
   mkdir -p tools/toolchain/bin
   ln -sf "$(which clang)" tools/toolchain/bin/clang
   ln -sf "$(which clang++)" tools/toolchain/bin/clang++
   ln -sf "$(which llvm-nm)" tools/toolchain/bin/llvm-nm
   ```
   On a bare Linux VM without sudo or system packages, download prebuilt LLVM x86_64 binaries (e.g., from the [LLVM releases](https://github.com/llvm/llvm-project/releases)) and extract them into `tools/toolchain`, or specify `export HVM_CLANG=/path/to/clang` and `export HVM_NM=/path/to/llvm-nm`.

2. **ld64 (cctools-port)**:
   Build `cctools-port` and Apple `libdispatch` directly into the workspace toolchain without sudo:
   ```sh
   tools/build_cctools.sh
   ```
   This installs `tools/toolchain/bin/arm-apple-darwin11-ld`. Alternatively, if installed elsewhere, set:
   ```sh
   export HVM_LD64=/path/to/arm-apple-darwin11-ld
   ```

3. **Fixtures and SDK**:
   The stub SDK and crt1 objects are built automatically on the fly by `tools/ios_build.py`. Bundled fixtures (`tone.wav`, `empty.dat`) in `tests/ios/apps/testlab/` are verified or regenerated automatically if missing.

4. **Run the Test Lab gate**:
   ```sh
   # Build the host engine
   export PATH="${HVM_TOOLCHAIN:-$PWD/tools/toolchain}/bin:$PWD/tools/toolchain/bin:$PATH"
   cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
   ninja -C build hvm

   # Run all automated cases
   python3 tools/hvm_testlab.py run --hvm build/hvm --out build/testlab-report

   # Run a single case (e.g. TL-B)
   python3 tools/hvm_testlab.py run --hvm build/hvm --case TL-B --out build/testlab-report-tl-b

   # Validate report against schema
   python3 tools/hvm_testlab.py validate build/testlab-report/testlab_report.json
   ```

### Exit codes

| Code | Meaning |
|---|---|
| 0 | All requested cases passed |
| 1 | One or more cases failed |
| 2 | One or more cases were interrupted |
| 3 | Tool / build error |

### Schema unit tests

```sh
python3 -m unittest discover -s tools/testlab_schema/tests -v
python3 -m unittest discover -s tools/tests -p test_hvm_testlab.py -v
```

---

## Phone import and use

1. Build the IPA (see [Quick start](#quick-start--automated-linuxmacos)) or
   download the CI artifact from the `testlab-report` artifact on the
   `testlab.yml` workflow run.
2. Import it into HydrogenVM using the **+** button in the Library view,
   *Open in…* from Files, or drop it into the app's Files folder and pull to
   refresh.
3. Tap `TestLab` in the library to run it.
4. The menu shows the 25 guest-selectable cases (TL-A…TL-K and TL-M…TL-Z)
   with their last-known status. TL-L is a host-driven termination test.
5. Tap a row to run an individual case.  Tap **Run All** to run every case.
6. Tap **Export JSON** to write `Documents/testlab_result.json` — retrieve it
   via the Files app.
7. For TL-E (Persistence):
   - Tap **E: Persist** on first run.  Status shows "phase 1 written".
   - Stop the app from the HydrogenVM run screen.
   - Relaunch TestLab and tap **E: Persist** again.  Status should show "passed".
   - Do **not** use *Reset App Data* between phases — that would delete the
     sandbox and the persisted value.

### What the phone checks that Linux cannot

| Check | Linux | Phone |
|---|---|---|
| GLES pixel values | ✓ (software rasterizer) | ✓ (same software path) |
| Audio WAV parsing | ✓ (PCM decode check) | ✓ |
| Speaker playback | ✗ | Manual listener check only — not automatically verified |
| 16 KB host-page behaviour | ✗ | ✓ (see B-101) |
| EAGLContext on real Metal | ✗ | ✓ (but GLES is software even on device) |
| NSUserDefaults persistence across real relaunches | ✗ (one process per hvm run) | ✓ (real iOS sandbox) |

---

## Report format

Both the guest app and the host orchestrator write JSON files conforming to
schema version 1 (`tools/testlab_schema/testlab_result.schema.json`).

Validate any report with:

```sh
python3 tools/testlab_schema/validate_result.py build/testlab-report/testlab_report.json
```

### Guest report (`Documents/testlab_result.json`)

```json
{
  "schemaVersion": 1,
  "kind": "hvm-testlab-result",
  "generatedAt": "2026-10-22T01:00:00Z",
  "runId": "000004A2E96E9000",
  "appVersion": "1.0",
  "appBuild": "1",
  "sandboxMode": "hvm-home",
  "cases": [
    {
      "id": "TL-A",
      "version": 1,
      "status": "passed",
      "expected": "CFBundleExecutable=TestLab, version=1.0, tone.wav present, empty.dat present",
      "actual":   "CFBundleExecutable=TestLab, version=1.0, tone.wav=present, empty.dat=present",
      "durationMs": 2.1,
      "clockDefinition": "CLOCK_MONOTONIC",
      "checkpointWritten": true,
      "diagnostics": { ... }
    },
    ...
  ]
}
```

### Host report (`build/testlab-report/testlab_report.json`)

Extends the guest schema with host metadata:

```json
{
  "kind": "hvm-testlab-host-report",
  "host": {
    "system": "Linux",
    "machine": "x86_64",
    "pageSize": 4096,
    "compiler": "clang version 18.1.3",
    "emulatorCommit": "39904cb...",
    "emulatorDirty": false
  },
  ...
}
```

`emulatorCommit` is `null` when git is not available.  It is never inferred
from a filename.

A **4 KB Linux result is not a 16 KB iPhone memory-model pass** (see B-101).
Reports record `host.pageSize`.

---

## Architecture

```
tests/ios/apps/testlab/
  main.m          — guest app: menu UI, 17 selectable cases, checkpoint/result JSON
  gen_tone_wav.py — generates tone.wav (original 440 Hz sine)
  tone.wav        — committed resource (1 s, 44100 Hz, mono, 16-bit PCM)
  empty.dat       — committed zero-length resource (tests stored ZIP entry)

tools/
  hvm_testlab.py         — host orchestrator: build, run, timeout, report
  testlab_schema/
    testlab_result.schema.json  — Draft 2020-12 schema, version 1
    validate_result.py          — lightweight validator (no jsonschema dep)
    tests/
      test_validate_result.py   — schema unit tests

tools/tests/
  test_hvm_testlab.py   — orchestrator unit tests (IPA check, parse, schema)

.github/workflows/
  testlab.yml    — CI: build IPA, run each case, validate report, upload artifact
```

### Responsibility split

1. **Guest (`main.m`)**: exercises ARMv7 ABI and public guest APIs; writes
   checkpoint before risky code; writes result JSON to `Documents/`.
2. **Host runner (`hvm_testlab.py`)**: builds IPA, launches one case per
   process, applies external timeouts, assembles host-side report.
3. **Phone menu**: interactive; shows live status; supports individual and
   Run-All execution.

These layers share the same case IDs, schema, and checkpoint format.  There is
no separate interactive-vs-automated implementation.

---

## Validation gaps

| Gap | Reason | What would close it |
|---|---|---|
| TL-C pixel accuracy on a 16 KB device | Linux GLES is the same software path, but device page layout differs | Phone run with Export JSON |
| TL-D speaker playback | Mixer signal verified; actual sound requires a listener | Manual phone check |
| TL-E two-launch persistence on device | hvm runs one process per case | On-device relaunch via the phone UI |
| macOS/Apple-Silicon GLES code path | Linux has no Metal | macOS CI job (`mac` label on the pull request, or the Monday schedule) |
| Interrupted-case from real crash (not forced termination) | Test only uses exit-code and timeout | A deliberate crash case (future milestone) |

The Linux CI workflow marks these gaps in its step output.  A green CI run
does not claim phone-equivalent behaviour.

---

## Next milestone

1. **Verify on device** — import `TestLab.ipa` from the CI artifact, run all
   guest-selectable cases, export JSON, and inspect each result. TL-L runs only from the host runner.
2. **TL-E on device** — verify the two-launch persistence path works in the
   real iOS sandbox (NSUserDefaults survives a stop/relaunch cycle).
3. **TL-C tolerance document** — record the exact pixel values from the device
   run and compare against Linux; tighten or relax the ≥200 threshold if needed.
4. **Performance cases** — add TL-F (CoreMark-style throughput with warm-up and
   repeated runs) per the `PERFORMANCE.md` guidelines after B-101 lands.
5. **Compat-harness integration** — add TestLab as an optional harness app
   entry once the IPA hash is stable and a fixture root is available.

---

## Agent guide — Test Lab is the first gate for every emulator change

### What the IPA is for

`TestLab.ipa` is a small, deterministic, 32-bit ARMv7 iOS app whose pass/fail
answers are known *independently of the emulator*. It is the fastest way to tell
whether a change to the emulator broke something basic. It is **not** a
substitute for running real apps (see [Blind spots](#blind-spots)).

| You changed… | Run | Why |
|---|---|---|
| Anything in `src/` | `hvm_tests fulltest` **and** `hvm_testlab.py run` | unit tests cover internals; Test Lab covers the whole import → launch → result path |
| Zip / IPA import / sandbox (`src/loader/`) | Test Lab (TL-A, TL-E) | Test Lab found the empty-entry zip bug and the re-import data-loss bug |
| CPU / decoder / threaded interpreter | Test Lab TL-B plus `hvm_tests selftest` | independent native oracle |
| GLES / shader compiler / rasterizer | Test Lab TL-C plus a real shader-heavy app | TL-C only uses a passthrough shader |
| Audio | TL-D plus a real app | TL-D checks decode only, not the mixer |

### Run it yourself (no phone needed)

```sh
# one-time: ld64 (no sudo? use a prefix you own)
tools/build_cctools.sh $HOME/cctools
export HVM_LD64=$HOME/cctools/bin/arm-apple-darwin11-ld

cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
ninja -C build hvm hvm_tests

python3 tools/hvm_testlab.py run --hvm build/hvm --out build/testlab-report   # exit 0 = all pass
python3 tools/hvm_testlab.py run --hvm build/hvm --case TL-C --out /tmp/tl_c    # one case
python3 tools/hvm_testlab.py validate build/testlab-report/testlab_report.json
```

Run a single case by hand and read the guest's own result file — this is the
fastest debugging loop:

```sh
build/hvm run build/ios/TestLab.ipa --home /tmp/tl --run-for 20 -- --run TL-C
cat /tmp/tl/com.hydrogenvm.test.testlab/Documents/testlab_result.json
```

`diagnostics` in each case holds the raw values (pixel RGBA, hashes, byte counts).
Always read those before deciding whether the emulator or the test is wrong.

### On the phone

Import the IPA (CI artifact `testlab-report`, or build locally), open it, tap
**Run All**, then **Export JSON**. Compare against the Linux report: the same
case should produce the same `actual` values.

### Oracle rule

TL-N exercises CoreText caret offsets through ARMv7 soft-float calls. It uses
the repository's original CC0 geometric font (`tests/runner/TestFont.hpp`),
whose A advance is 600 design units at 1000 units/em. At size 20, a two-A line
starting at source index 1 has offsets 0, 12 and 24 at indices 1, 2 and 3;
the optional secondary offset is also 12. An empty line returns 0. This case
failed before `CTLineGetOffsetForStringIndex` was implemented and passed after.
Run with `--case TL-N` or the host runner's full suite. It does not cover bidi,
ligatures or complex shaping, which the existing layout does not support.

A test is only as good as its expected value. Two of the original five cases
were wrong the first time they ran (TL-B's constant, TL-C's probe pixels) — the
emulator was right and the *test* was wrong. Therefore:

1. Every expected value must be derived from something that is **not** the
   emulator: a native build of the same C, a hand calculation, a spec vector.
2. Write down *how* it was derived in a comment next to the constant.
3. Never "fix" a failing case by copying the emulator's output into the
   expectation. If emulator and oracle disagree, find out which is wrong.

### Blind spots

Things real apps hit that Test Lab currently does **not** exercise. A green
Test Lab run says nothing about these:

| Area | Evidence from real apps | Needed case |
|---|---|---|
| GLSL breadth | Goat Simulator: all 108 UE3 programs failed to compile (helper functions before `main`, nested scopes, large uniform arrays, `ivec`/`int`/`bool`, builtins such as `clamp`/`mix`/`pow`, `#extension`, 3-arg `texture2D`). TL-C uses a 1-line passthrough shader | TL-F: shader feature matrix, one program per feature, readback compared with a CPU reference |
| Threading / run loops | Cocos2d games crashed on thread-affine GL / `NSRunLoop` use | TL-G: worker thread, `performSelectorOnMainThread`, `NSTimer`, `CADisplayLink` ordering |
| Keychain / secure storage | Tiny Tower | TL-H: `SecItemAdd/CopyMatching/Delete` round trip across relaunch |
| Texture formats | NPOT, mipmaps, PVRTC, premultiplied alpha | TL-I: upload each format, read back |
| Performance regressions | Only timing diagnostics, no thresholds; no frame-rate, allocation or syscall pressure | TL-J: fixed workloads with recorded MIPS/fps and a tolerance against `docs/dev-system/baselines/` |
| Touch / lifecycle | Taps drive every real game; memory warnings | TL-K: injected touches (`--tap`). Leaving, returning and closing are covered outside this app: `tools/test_shutdown_watchdog.py` (iOS, also while the game is still launching) and `NativeLifecycleTest` in `tools/android_testlab.py` (Android native engines) |
| Audio path | TL-D parses WAV only; mixer/AudioQueue/OpenAL untested end-to-end | TL-L: play through the mixer, compare PCM energy |
| Big/odd archives | Empty zip entries, data descriptors, zip64, long names | Extend TL-A fixtures |
| Crash handling | Interrupted-case protocol never exercised by a real crash | TL-M: deliberate crash case |

### Bug-class process (how a new kind of bug becomes a permanent test)

1. **Reproduce** in the real app. Record the symptom: crash, blank screen,
   wrong output or slow. Capture the log, a screenshot and a perf report.
2. **Classify** it against the blind-spot table. If it fits an existing row,
   extend that case; if not, add a row.
3. **Minimise**: write the smallest guest code that shows the same failure
   (a shader, a thread pattern, a file layout). Add it as a new `TL-X` case in
   `tests/ios/apps/testlab/main.m` with an independent oracle.
4. **Prove the case fails** on the unfixed emulator (`git stash` the fix, or
   run on the base commit). A case that never failed proves nothing.
5. **Fix the emulator.** Then run `hvm_tests fulltest`, `hvm_testlab.py run`,
   and the real app again.
6. **Record**: add the case to the table above, update `docs/COMPAT.md` with
   the app, symptom, root cause and the Test Lab case that now guards it.
7. **Performance**: if the fix or the case changes speed, add the number to
   `docs/PERFORMANCE.md`; do not accept a slowdown without writing it down.

Adding a case: add a `runCaseX`, register it in the case-id lists (menu,
`--run`, `--runall`), add the id to `CASE_IDS` in `tools/hvm_testlab.py`, bump
nothing in the schema unless fields change, and add the row to this file.

### Lessons already learned (keep adding here)

- Empty zip entries are stored by some tools and deflated by others. Both must import (TL-A).
- Re-importing an IPA must keep `Documents/`, `Library/` and `tmp/`; it replaces only the `.app` bundle (TL-E).
- When you see "no `TESTLAB` line in stdout", run the case by hand: the failure is usually an import or loader error on stderr.
### TL-AK — legacy UIView animation delegate ABI

Checks deferred delivery exactly once, scalar BOOL YES, and preserved animation ID/context. Canabalt Scores dismissal exposed an NSNumber pointer passed as BOOL; the callback then left its overlay window active. Both guest and runner fail before the scalar correction.

### TL-AL / TL-AM — window ownership and UIKit timer pools

TL-AL checks that the last application reference can release a visible window. TL-AM explicitly transfers an owned object into the autorelease pool from a timer and checks deallocation before the outer pool drains. Visibility must not own UIWindow, and UIKit must drain pools around the whole main-loop turn, including timers, queued work and nested main-loop pumps. Independent Foundation/worker loops remain caller-managed. Both cases fail on the corresponding pre-fix binaries.

### Priority-folder regressions (AO/AP)

TL-AO imports a separate project-authored TestLab iPad variant with device
family [2], a generic portrait key, and an iPad-specific landscape-left key.
It checks iPad idiom/model, 768x1024 logical points, scale1 and device-specific
orientation. It fails on the original phone-only runtime. The generated variant
changes only the owned fixture metadata, preserves its executable/resources,
uses an isolated home, and records its own SHA256 in case diagnostics. AO is
host-driven rather than a normal phone-fixture menu item. The runner also checks
scalar family2, phone/universal/absent/empty/malformed family defaults.

TL-AP reproduces Angry Birds Island HD delayed legacy CoreLocation availability
query: class and deprecated instance getters must both report the configured
disabled location source, without asking for GPS or fabricating coordinates.
It interrupts on the original missing instance selector and passes after the
shared compatibility method. AH–AN are reserved by the separate Canabalt #437
and parked Super Hexagon #438 work; these IDs avoid integration collisions.

### TL-AN — Mach exception metadata

Super Hexagon queries thread exception configuration during startup. The case checks an initially empty thread, grouped masks after metadata setup, scalar behavior/flavor values, and invalid-mask rejection. The runner additionally checks task isolation, send-right copies, swap ABI, destroyed endpoints and checked output spans. Metadata setup does not implement Mach exception message delivery; non-null handlers report that unavailable behavior explicitly.

### TL-AR — Sequential Core Graphics data provider

Dead Space 1.0.2 stops on an unresolved `CGDataProviderCreateSequential` call.
An authored seven-byte stream returns at most two bytes per callback. Two
`CGDataProviderCopyData` calls must deliver the complete stream, including the
embedded zero. The release callback must receive the original context once,
after the final provider reference is released. The callback ABI and
end-of-stream semantics come from Apple's
[CGDataProvider.h](https://github.com/phracker/MacOSX-SDKs/blob/master/MacOSX10.10.sdk/System/Library/Frameworks/CoreGraphics.framework/Versions/A/Headers/CGDataProvider.h).
