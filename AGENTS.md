# Agent instructions

The working agreement for any coding agent on this repository. It doesn't change the emulator.

HydrogenVM is a JIT-less ARMv7 user-mode emulator. Guest code is decoded into `Op` records and executed by ahead-of-time C++ handlers. No guest code is written into executable host memory. One process owns a 4 GB `GuestArena`, an `Engine`, guest threads that are host threads, and a symbol table that binds Mach-O and ELF imports to host functions. iOS frameworks are a guest Objective-C runtime in C++; Android games get Bionic, JNI and a Dalvik interpreter. The UI is composited in software. The phone shell is SwiftUI under `app/`, the Android shell is under `android/`, and the desktop CLI is `hvm`.

## Read first

| For | Read |
|---|---|
| Every document, by purpose | [docs/README.md](docs/README.md) |
| What to work on | [docs/EXPANSION_PLAN.md](docs/EXPANSION_PLAN.md) (the current plan) |
| Rules for running several agents, and the T1–T8 cards | [docs/PLAN.md](docs/PLAN.md) |
| How a change gets merged | [docs/MERGING.md](docs/MERGING.md) |
| Which files a role owns | [docs/dev-system/ARCHITECTURE_MAP.md](docs/dev-system/ARCHITECTURE_MAP.md) |
| Problems the owner saw on the phone (UAR-001–013) | [docs/dev-system/USER_APP_REPORTS.md](docs/dev-system/USER_APP_REPORTS.md), before any compatibility or performance work |

Then read only the documents your task names. Files in `docs/archive/` are old notes, kept for reference; where one disagrees with a document above, the document above wins.

## Rules

- Do not add proprietary binaries, commercial IPAs, signing certificates, or secrets. Fixtures are SHA-256 plus a directory: `HVM_FIXTURE_ROOT` or `--fixture-root`. The harness does not download binaries, and no fixture id may use a repository path. The three original game IPAs (`angry-birds`, `tiny-tower`, `art-of-glow`) left the tree in #204; they are still in Git history, and rewriting history is an owner decision.
- Do not trade a passing test, or an app the baseline already runs, for a one-off win. Prefer a fix that helps many apps over a special case for one title.
- Do not mark a backlog row, a status line, or a bug resolved without a reproducible run that shows the new result. The issue generator (`python3 tools/hvm_compat.py issues`) is a dry run. It does not file GitHub issues.
- Do not weaken `fulltest`, and do not change the emulator, in order to make a baseline look green. The harness records. A crash that was already in the baseline stays recorded. A new one fails the diff.
- No FairPlay decryption. `CCCrypt` is forwarded to the host platform library (system CommonCrypto on Apple, OpenSSL on Linux); never add cipher code to the emulator. There is no general outbound network by default. Loopback IPv4 TCP exists only when that flag is set. The one exception is the owner-approved (2026-11-12, for preservation) per-game "Allow internet" switch in the app (`ProcessConfig::internetAccess`, `hvm run --internet`): off unless the player turns it on for that game, and then real IPv4 sockets and name lookups. Never turn it on by default or for a game the player did not choose. With the switch on, guest TCP to port 443 goes through the TLS bridge (`src/runtime/libc/TlsBridge.hpp`): the game's old TLS terminates locally and a modern, certificate-checked TLS connection goes to the server, all through the host TLS library (OpenSSL on Linux, Security.framework on the phone).
- A 4 KB Linux result is not a 16 KB iPhone memory-model pass. Reports record `host.pageSize`.
- A passing different app version, or a short Linux smoke run, does not resolve a problem the owner reported. Record scenario-specific evidence without removing the original observation.

## Test Lab is the first gate

Before and after any change under `src/`, run the Test Lab (`TestLab.ipa`, a deterministic 32-bit iOS guest with independently derived expected values) in addition to `hvm_tests fulltest`:

```sh
python3 tools/hvm_testlab.py run --hvm build/hvm --out build/testlab-report   # exit 0 = pass
```

Read [docs/TEST_LAB.md](docs/TEST_LAB.md), especially "Agent guide": what each case covers, how to run one case by hand, the oracle rule (never copy emulator output into an expectation), the blind-spot table (what a green run does *not* prove: shader breadth, threading, keychain, texture formats, perf thresholds, touch/lifecycle), and the bug-class process (every new real-app bug becomes a minimal `TL-X` case that is shown to fail before the fix). A green Test Lab run is necessary, not sufficient: still run the affected real app.

## Build and test

Scripted game smoke harness: `python3 -m unittest discover -s tools/tests -p
test_smoke.py` is part of the existing tools test gate. Run private scenarios
with `python3 -m tools.smoke.run --hvm build/hvm` when `HVM_SMOKE_GAMES` is
available; absent fixtures and screenshot references are skips, never game or
visual passes. See [docs/testing/smoke.md](docs/testing/smoke.md). This does not
replace Test Lab, fulltest or the compatibility baseline.

Linux, Clang, CMake, Ninja. This image needs `libstdc++-14-dev` even when the 13 package is installed. `libsqlite3-dev`, `libssl-dev`, `libicu-dev`, `zlib1g-dev`, `uuid-dev`, `lld`, and `llvm` are also required. The compat workflow installs that set. ICU supplies Unicode predicate regular expressions on Linux; Apple hosts use native Foundation.

```sh
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
ninja -C build hvm hvm_tests hvm_decodecheck hvm_heap_tests
tools/build_tests.sh build/tests

build/hvm_tests selftest
build/hvm_tests fulltest
build/hvm_heap_tests

# One asm guest per file in tests/asm/*.S
build/hvm_tests asm build/tests/<stem>.elf tests/asm/<stem>.S

# Differential C guests. Integer configs use expected_ctests.txt.
# VFP/NEON configs use expected_ftests.txt.
build/hvm_tests c build/tests/ctests_arm.elf build/tests/expected_ctests.txt
build/hvm_tests c build/tests/ftests_vfp_arm_hard.elf build/tests/expected_ftests.txt

python3 -m unittest discover -s tools/tests -p test_verify_ipa.py
python3 tools/test_clash_protocol_probe.py
python3 tools/test_clash_home_state.py

python3 -m unittest discover -s tools/compat_harness/tests -v

python3 tools/hvm_compat.py run \
  --build-dir build \
  --out build/compat-report \
  --baseline docs/dev-system/baselines/linux-headless.json \
  --require-resolved

python3 tools/hvm_compat.py diff \
  docs/dev-system/baselines/linux-headless.json \
  build/compat-report/report.json

python3 tools/hvm_compat.py diff --previous build/compat-report/report.json
python3 tools/hvm_compat.py record build/compat-report/report.json
```

`run` already executes selftest, fulltest, every `tests/asm/*.S` guest, the differential C guests, and those three Python modules, then the manifest smokes. Integer guests: `ctests_arm`, `ctests_arm_os`, `ctests_thumb`, `ctests_thumb_os`, `ctests_thumb_idiv`. VFP/NEON guests: `ftests_vfp_arm_hard`, `ftests_vfp_thumb_softfp`, `ftests_neon_thumb`, `ftests_neon_arm`, `ftests_neon_thumb_os`. A missing required fixture fails the run. Clash Royale is optional, and a skip is not a pass. `--require-resolved` is accepted; the missing-fixture failure does not depend on it. Decoder fuzz stays off unless `--fuzz N` is passed. Do not commit `build/`.

Diff against `docs/dev-system/baselines/linux-headless.json`. Regressions fail the process. MIPS, average frame time, and raw audio sample counts (`frames` and `nonSilentFrames`, ±25% while the mixer stays `active`; a zero baseline is noted when the count is no longer zero) are informational. `diff --previous` compares a report with the prior row in `docs/dev-system/reports/index.json`. Run it on the build report before `record`. After `record`, pass the indexed path that command prints. Passing the build path after `record` is the same comparison: a file equal to the last indexed row is that row, so the previous run is the one before it, not a diff against itself. The first indexed row has no previous report, and `diff --previous` exits 2. That check does not replace the baseline.

`ld64` iOS guests, CoreMark, the simulator, and a device run are not part of this Linux gate. See [COMPAT_HARNESS.md](docs/dev-system/COMPAT_HARNESS.md).

Also part of the gate, and quick:

```sh
python3 tools/android_testlab.py --phone
python3 tools/lint_stubs.py --baseline tools/stub_lint_baseline.json   # 0 new
python3 -m unittest discover -s tools/tests
```

## Parallel-agent rules

1. **Plan first.** Before coding, post a short plan (files, tests, risks) as a comment on the card's issue.
2. **Iteration cap: 8.** Eight edit-build-test cycles per card. If the "done when" line is still false, stop, push what you have as a draft and comment what you learned. Lawson or the coordinator can raise the cap on the issue for that card only.
3. **One editor for hotspot files.** `src/runtime/Process.cpp`, `src/runtime/Process.hpp`, `src/runtime/objc/Runtime.cpp` and `src/runtime/libc/System.cpp` are edited by one agent at a time. The designated agent is named in a `Hotspot editor:` line on the card's issue before parallel work starts. Others wait or rebase after it merges.
4. **Cards that need a game run stay on a runner with the IPAs** (the Gemini VM). Copilot, Codex, Jules and Cursor take code-and-test cards only.
5. **Draft until the gates pass.** Open the PR as a draft, then mark it ready for review once the gates in this file have run and their output is in the PR body. Do not merge it yourself: see [docs/MERGING.md](docs/MERGING.md).

## Ownership

Groups A–E are exclusive. Two agents must not edit the same letter at the same time. The file lists are in [`ARCHITECTURE_MAP.md`](docs/dev-system/ARCHITECTURE_MAP.md) and [`BACKLOG.md`](docs/dev-system/BACKLOG.md).

| Group | Owns | Parallel |
|---|---|---|
| A memory | `GuestArena`, load/store handlers, the fault path, `mprotect` / `vm_protect` in `System.cpp`, `tests/asm/arm_mem.S` | Not with another A change |
| B pixels | `Shader.cpp`, `Shader.hpp`, `OpenGLES.cpp`, the GLES checks in `TestRunner.cpp`. `Raster.cpp` joins when a compositing change shares the framebuffer | Not with another B change. SIMD waits on the near clip |
| C Clash wire | `tools/clash_*.py`, the Clash protocol and home tests, and `Net.cpp` / `Network.hpp` while the peer is in progress | Not with another C change |
| D frameworks | `src/runtime/objc/`, `src/runtime/foundation/`, UIKit class files except `OpenGLES.cpp` | Not with another D change |
| E Apple shell | `app/**` and `app/HydrogenVM/Bridge/HVMEngine.h` | Not with another E change. Linux cannot compile this group |

What may run at the same time, when the edits do not touch the same file: different letters, using the matrix in [`ROADMAP.md`](docs/archive/ROADMAP.md). A may run beside B, C, D (not `System.cpp`), and E while `HVMEngine.h` stays frozen. B may run beside C unless the same patch also edits a dumped shader. C may run beside D if the patch does not edit `Net.cpp`. Audio under `src/runtime/audio/` may run beside B. Do not edit `PlatformStubs.cpp` from two roles at once. The harness and `docs/dev-system/` may run beside a lettered group. `regcomp` and `tmpnam` may run beside D when the patch stays in `src/runtime/libc/` and does not rename Foundation symbols. A loader fix may run beside Group C. It may not run beside a second loader fix. One editor at a time for `LibStdcxx*.cpp`, and for `tools/hvm_report.py` together with `.github/workflows/ci.yml`.

## Workflow

One branch per agent. Open a draft pull request against `main` (a change stacked on an unmerged parent uses that parent as its base until the parent lands). Do not force-push. An independent reviewer, not the author, re-runs the suites in this file, or reads the attached JSON including `host.pageSize`, and checks the group boundaries. [docs/MERGING.md](docs/MERGING.md) says who merges, what has to be green, and what to do afterwards.

## Clash Royale

These are the owner's standing requirements. The work itself is described in [docs/clash-royale/](docs/clash-royale/README.md), and the dated notes that used to open this file are in [its history](docs/clash-royale/HISTORY.md).

- **Clash owner requirement (2026-10-27): preserve the complete original training section**, including all seven trainers' names, decks, AI behavior and tutorial sequence. Authored opponent handles, deck/spending/mana overrides and daily-shop initialization apply only after earned training. Keep training regressions when extending the offline guest; [DAILY_SHOP.md](docs/clash-royale/DAILY_SHOP.md) records the current all-seven AI/sector checks and actual fresh Trainer Earl test.
- **Clash owner priority (2026-10-27): defer advanced/main-opponent AI refinement and modern-bot comparisons until all other game features and bug fixes are ready.** Retain existing bounded native opponents while completing store/progression/results and full UI/save/device/visual/audio/performance audits. See [STORE_PURCHASES.md](docs/clash-royale/STORE_PURCHASES.md) for the newest scoped qualification; never change original training as part of these additions.

## Where to record status

- `docs/dev-system/STATUS.md` — replace the snapshot when a harness run or a merged fix changes the picture. Append to the decision log. Do not rewrite history. Do not commit `build/`.
- `docs/dev-system/BACKLOG.md` — add discovered work here before starting it. Score stays inside the P0–P2 bands. Needs-owner items are not a coding lap.
- Indexed runs: `docs/dev-system/reports/<platform>/<UTC timestamp>-<short sha>.json`, plus `index.json` and `latest.json`. Commit the JSON only. `record` does not replace `docs/dev-system/baselines/linux-headless.json`. Replacing the baseline is a separate owner decision.
