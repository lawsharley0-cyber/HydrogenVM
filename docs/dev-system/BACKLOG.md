# Backlog

- Owner follow-up, PR #639 — Smash Cops misplaced menu and flickering cars, RETRY black water. Check packed vertices, depth bias and framebuffer copies. Collect current launch traces for Podcasts, iPhoto, Twitter, YouTube, Kindle, Google Earth and iPhone Case. Earlier reports #538 and #353 need fresh comparison.

- November 13 owner IPA queue: Super Hexagon 1.0.0, issue #438,
  `codex/super-hexagon-compat` (retargeted to `main` after Canabalt #437 merged).
  Fresh launch stops at missing `thread_get_exception_ports` before a frame.
  Implement shared checked Mach exception metadata queries/set/swap, label
  undelivered exception-message limitations, and add runner plus TL-AN red/green
  coverage before continuing the playability loop. No app assets in Git.

- Owner IPA queue, November 13: Canabalt 1.4 startup/text-wrapping crash on
  main ea5a6d2e, tracked in [#436](https://github.com/lawsharley0-cyber/HydrogenVM/issues/436).
  Group D, `codex/canabalt-compat`: implement the missing bounded NSString
  character-set search and shared family semantics, real legacy glyph outlines
  for blank labels, positional printf/NSString formats for the song title,
  scalar animation completion BOOL, application-owned windows, and UIKit
  per-turn timer autorelease pools. Each has failing runner/Test Lab coverage;
  latest-main fresh 230 s play earned 553 m and relaunch preserved scores.
  Integrated gates pass (806 fulltest, 39 Test Lab, 14 available must-launch);
  see `docs/games/canabalt.md`. Linux playable with frame
  outlier/device notes; draft for independent review, not merged by Codex.
  No game assets or saves
  in Git; no hotspot edit planned.
- Owner priority override, November 13: Desktop/IPA/Get these working comes
  before the earlier game queue. First: Angry Birds Hatchery Island HD1.7.0,
  issue #442, branch `codex/angry-birds-island-compat`, GroupD single editor.
  iPad-only UIDeviceFamily[2] currently gets a phone idiom and 320x480 screen,
  clipping menu artwork/controls. Shared tablet profile plus legacy location
  query now pass runner/TL-AO/AP coverage and the six-minute Linux playability
  loop: earned clear, save/relaunch, audio, drag/pinch and average 21.15 ms.
  Fulltest805/TestLab35 and all available launch gates pass. See
  `docs/games/angry-birds-island.md` for outlier/device notes.
  No game assets or save edits; parked Super Hexagon stays on its own branch.

Latest owner-prioritized modding continuation: [MOD_LAB.md](../clash-royale/MOD_LAB.md) records the guest editor prototype, native wallet/relaunch/backup checks, reversible unit tuning and 45 focused tests. Custom cards and independent weapon/projectile visual size remain pending. The owner confirms the iPhone keyboard never appears; current main's custom UIKeyInput gap is documented for a shared-runtime fix. This supersedes earlier modding-after-playability scheduling; original training stays protected.

November 6 owner override: start the in-game Mod Lab now (per-unit/card tuning,
custom variants and account currency editing), retaining reversible profiles
and a pre-mod save. Diagnose Clash text focus not opening the iPhone keyboard.
This supersedes the earlier schedule placing modding after playability. Do not
advertise a control until its gameplay/render effect has been qualified.

Latest November 6 draw continuation: [DRAW_CHECKPOINTS.md](../clash-royale/DRAW_CHECKPOINTS.md)
records the new native draw save path, battle-avatar wallet correction, 41
focused checks and a controlled original 0–0 draw followed by two unchanged
production relaunches. Natural/nonzero-crown draws and partial-crown losses
remain unqualified; all-six-arena and remaining full-game audit limits still
apply. Active draft PR is #366; optional modding remains after playability.

November 6 owner continuation: finish the guest's Arena 3–6 content/entry/result
and persistence qualification, then draw/partial-crown accounting, clan events
and complete UI/save/device/visual/audio/performance audits. The owner wants
modding considered **after** the offline game is reliably playable and bugs are
addressed; it is not part of the current restoration implementation. Original
training remains unchanged and advanced battle-AI refinement remains deferred.

Newest continuation after `5040611`: [Arena 2 progression](../clash-royale/ARENA_PROGRESSION.md)
adds original Bone Pit sectors, legal Arena-2 card pools, native thresholds and
entry/result/return checks; 38 focused tests and 43 private sector comparisons.
Boundary trophies are component fixtures, not an earned climb; Arenas 3–6,
draw/partial-crown accounting and full audits remain open. The owner's new
[random clan-event request](../clash-royale/CLAN_EVENTS_PLAN.md) is recorded as planned
multi-bot social work after core arena/results. Training remains original and
advanced battle-AI refinement remains deferred. No shared src or device pass.

Newest October 27 continuation after `f8505aa`: [STORE_PURCHASES.md](../clash-royale/STORE_PURCHASES.md)
supersedes the shop chest/currency backlog below. Original Silver/Golden/Magical
chests and all three Gem-for-Gold packs now have scoped native purchase/reveal/
relaunch evidence. Controlled before/after checkpoint interruption preserves
payment/reward accounting; three invalid pending records reject unchanged.
37 focused tests, actual fresh original training and retained clan checks pass.
Higher-cost component fixtures were explicitly funded; original earned and
phone-failing saves remain intact. All seven original trainers stay unchanged.
The owner defers advanced opponent AI refinement until every other feature and
bug fix is ready. Next: later-arena progression/results/profile accounting,
then full button/save/device/visual/audio/performance audits. This guest-only
stage changes no shared engine code and establishes no new iPhone or audio-
quality/performance verdict. Earlier chronological evidence follows.

## Active owner-directed Clash continuation (2026-10-23)

Owner addition October 27: [offline clan events](../clash-royale/CLAN_EVENTS_PLAN.md)
after the current arena/result stage: occasional bot joins/leaves, conversations,
friendly challenges and real requests/donations, with separate retained identities,
finite economies, bounded saved timing and respected kick/leader controls. This
is planned, not implemented. Current arena task: remove the explicit Arena-1-only
matchmaking limit using pinned CSV arena/location/unlock/tower data and qualify
native results across arena boundaries. Keep advanced battle-AI work deferred.

After `45f5a97` (Group C): daily **card** shop now has original offers, native
purchase/price/limit behavior, durable bought counts and calendar rotation.
36 tests and actual UI/return/calendar/limit/guard evidence are scoped in
[DAILY_SHOP.md](../clash-royale/DAILY_SHOP.md). Preserve all seven original
training names/decks/AI/tutorials; post-training policies must never alter them.
Next complete interaction: shop chest/currency offers and native pending-reward
recovery, then later arenas/results/profile counters and full UI/device/visual/
audio/performance work. Daily cards do not make every Store button qualified.

After `b638b88` (Group C): authored post-training names, source-validated varied
Arena 1 decks and bounded native AI spending profiles now have actual battle/
result/return evidence and persisted nonrepetition. 33 focused tests, private
25-sector oracle, original trainer/clan return and two unchanged-file GBO1
guards pass; read [ARENA_OPPONENTS.md](../clash-royale/ARENA_OPPONENTS.md).
Next complete interaction: original daily shop selection/rollover and actual
purchase/relaunch, then later arena-specific progression/results and full
UI/device/visual/audio/performance audits. Autonomous NPC supply remains an
optional extension; no fabricated stock, battle wins or historical scores.

Post-d213fdf invitation/weekly work (Group C): expose a clearly local NPC profile
through a persistent native chat message, original Invite14322/ack24322 and
original209/create=false rejoin on the retained actor. Preserve kick/donation
cooldowns, stock and original permissions. Track new weighted donation points
in the native member/header fields with a documented local Monday00:00 UTC
week (the retired server's exact reset clock is absent from the pinned data).
Do not assign legacy lifetime donations to invented historical weeks or clear
lifetime totals. Qualify actual invite/rejoin, common/rare scores and rollover.

Qualified: CLAN_COMMUNITY.md records actual native Invite/rejoin/two returns,
preserved cooldown and stock, exact native join-achievement+1, real weekly
roster11/1/header12, reset-only weekly fixture and three unchanged bad saves.
29 tests pass. NPC supply is already supported through real player donations;
autonomous earned NPC supply remains an extension. Next owner work: authored
post-training names, arena-legal varied decks/native AI styles and original shop,
then later arenas/results and full button/device/visual/audio/performance audits.

Reciprocal donation UI now qualified aftera51c68e (Group C): original524 NPC
requests/native cooldown,14310 player Donate, original capacity/reward rules,
common/rare UI, actual spent-Arrows replenishment and repeated returns. GNR1
and GNI1 commit with both actors; Kick retires requests while retaining stock.
Read RECIPROCAL_DONATIONS.md for27 tests and exact final-build evidence.
Next implement explicit local invitation/rejoin with retained NPC inventory,
further legitimate supply and weekly stats, then the unchanged owner queue of
post-training names, legal varied decks/styles, daily shop and later audits.

Post-3c07405 reciprocal donations (Group C): create the actual local NPC's
request with original524 and native cooldown/eligibility, preserve it beside
human requests/chat/friendly history with a separate stream namespace, then
qualify native Donate click14310 and actual203/211 inventory/reward changes.
Keep both actor snapshots and request/delivery proof atomic; no per-login
stock refills, duplicate grants or erased failing saves. Retired NPCs must not
request/receive. Research pinned original code before choosing response schemas.

Inventory prerequisite is implemented in DONOR_INVENTORY.md: conserved six-card
GNI1 provenance, strict legacy adoption, required-child detection and native
receive/relaunch regression. Original524 NPC cooldown/eligibility is proven in
a detached diagnostic only. Durable namespace3 NPC requests and actual14310
player Donate handling, with received-counter updates, remain to implement.

Post-127ad31 clan controls (Group C): qualify native Promote/Demote/leadership
handoff and Kick on the actual Local Donor profile. Preserve native rank/rights,
one leader, both actor snapshots and prior donation proof in one atomic file.
Kicked NPCs need a durable tombstone, not a per-login rejoin/refill. Support
GDN1-v1 migration only after full validation; keep every malformed file intact.
Then implement reciprocal finite-stock requests/donations. No shared src edits
are currently needed; the qualified unchanged runtime remains912a87e.

Qualified follow-up: actual1→3→4→2 and4→3→1, native526 full-turn Kick,
one-leader handoff, saved retirement/no reseed, Co-leader chat,25 tests,
16 unchanged-file negatives and four pre/post-commit abort cases pass. Read
CLAN_CONTROLS.md before touching GDN1-v2/GCL1's required-child marker. Next:
reciprocal native NPC requests/player donations, explicit invite/rejoin with
retained stock, real supply/weekly stats; keep the later owner queue unchanged.

Donation component (Group C, after 0be234d) now persists an explicitly Local
Donor through original join command209/create=false and binds its finite native
inventory to the human checkpoint. Roster/profile, same-save returns,
settings/leave/re-create and corrupt-file retention are qualified in synthetic
King-3 fixtures. It includes native NPC-to-human transfers, one synchronous
two-actor/request atomic commit, real common/rare UI, exhausted stock and
pre/post-checkpoint abort recovery. See DONATIONS.md for qualified scopes.
Review also reproduced a legacy-clan migration rewriting a bad inbox before
semantic rejection; the fix validates inbox before all migrations/refresh
writes and retains the bad file.
Reciprocal NPC requests, role/kick controls, supply and weekly stats remain next.

October 26 donation continuation (Group C): native common/rare actor transfers
and empty-stock failure are reproducible with the explicit builder probe.
Original 203 returns zero on both success and failure; require actual native
state deltas. Next implement an honest persisted local donor, finite stock,
same-file two-actor recovery intent, native 211 delivery/echo and DonateStream
UI. Qualify interruption/corruption/replacement/leave and later upgrades before
claiming fulfillment. Exact research, limits and diagnostic usage:
[DONATIONS.md](../clash-royale/DONATIONS.md). No shared runtime change is needed
by the qualified primitive experiment.

October 26 post-Kimi integration checks (Group C, source 96003cb): verify later
native Gold transactions/relaunch after a terminal friendly challenge. Current
GFR1 validation compares every later wallet to historical friendly balances;
only active intent/accepted battle must retain its exact protected wallet.
Also qualify chat/friendly stream-ID collisions before adding donor actors;
both currently allocate (0,sequence) independently. Preserve Kimi's verified
friendly lifecycle and all original economy/bounds checks while fixing these
cross-feature cases. Donation fulfillment remains the next feature afterwards.

October 25 UI/stability follow-up (same branch, Group C): owner requests a
clickable-control audit, Settings Help/Support crash fixes, post-upgrade relaunch
recovery, and measured stutter investigation. Phone v19 report identifies
unsupported native command 516 after king level-up, host 6884670, 16 KB pages.
Record coverage and unavailable/locked scenarios explicitly; local tests do not
close phone reports. Shared framework fixes, if necessary, also reserve Group D
and require pre/post Test Lab and fulltest. Preserve the earned/failing saves.

October 26 Arena-1 control audit (Group C): v31's ranking button reproduces
an abort on unported read-only request 14403. Port the original empty-list
schemas for global/local player/clan rankings, without fabricated online
players. Qualify every ranking tab/close against the earned saved player.
Shop opens but has no daily cards and displays a zero-second refresh timer;
shop generation/purchases remain a separate unfinished economy feature.

Next guest core task (Group C): bind a versioned, checksummed wall-clock stamp
to the atomic native checkpoint and reward journal. Migrate unstamped CRG1
without guessing historical elapsed time; use original relative-time APIs,
subtract already-accounted native ticks, defer pending-reward time effects,
and reject corrupt metadata without resetting saves. Qualify closed/repeated
Silver/free timers and interrupted-journal recovery on preserved QA data.

Owner's October 26 ordered extension (continue the current timer/recovery and
control audit first):

1. Local offline clans: the original Clans tab must allow creating a persistent
   clan and interacting with it. No invented online players or remote service;
   distinguish local simulation from actual multiplayer. Inspect the original
   membership/creation/chat/donation schemas and native King-level gate before
   defining which interactions the pinned client can support.
2. Post-training opponent names: research plausible player-handle patterns and
   randomize names for each arena match; retain all original training names.
   Use authored synthetic handles, not harvested private player identities.
3. Arena bots: use cards unlocked at the actual arena and vary decks/playstyle
   across rounds. Research comparable projects and inspect the pinned original
   native bot code; compare actual decision behavior rather than label-only
   difficulty changes. Preserve reproducible seeds/evidence and native combat.
4. Daily store: research this early 2.1306.1 client's original cards/items,
   prices, rarity/count/rotation rules, then implement daily local refresh and
   persistent purchases using actual native economy APIs. Modern store rules
   are not this archived client's reference. Never invent successful IAPs.

Record research, exact behavior/limits and tests in docs/clash-royale so another
agent can continue. Original user audio/visual/stutter reports remain open.

Observed during the v33 original profile audit: 65 trophies/three-crown-win
stat/cards persist, but displayed Wins is 0 while NPC wins is 9 (seven training,
two paid arena wins). Qualify native offline arena profile counters separately;
never label a captured incorrect statistic a functional pass or invent results.

Clans prerequisite (same owner-authorized branch, Groups D/E): source review
finds no queued host/CLI text input or native keyboard bridge; UITextField/
UITextView lack UIKeyInput insert/delete methods. Native names/search/chat
need shared input, delegate veto/UTF-16 ranges, editing notifications, focus
and lifetime safety. Add minimal TL-R fail-before/pass-after and run pre/post
fulltest/TestLab; test actual clan fields, with no hardcoded-name workaround.

The owner's explicit request resumes offline Clash development despite the
master plan's earlier recommendation to park it. Group C owner:
`codex/clash-offline-continuation`. Restore the pinned NPC sector, native VInt
codec and desktop/headless loopback integration on current main, preserve GPU
rendering and audio, then verify native tutorial completion, one NPC win and
earned-state relaunch. Unsupported read-only turn metadata must be reported
without disconnecting an otherwise valid session. No turn replay or invented
checksum acknowledgments. Initial arena rendering is not battle completion.
Reproduction evidence and remaining blockers belong in `docs/clash-royale/`.

Priorities follow the 2026-10-21 audit of `main` at `07fabbb`. Scope added on top of that audit: Clash Royale past the 65% load, and performance items discovered while improving frame time. Those discovered items are listed under B-105 and are not a blank check to rewrite the rasterizer early.

Score is `impact * severity / complexity`.

- Impact and severity are 1–5. Higher means more of the product breaks, or breaks harder.
- Complexity is 1 straightforward, 2 medium, 3 hard. A hard item scores lower so a small crash fix is not buried under a research project, but the P0/P1/P2 band still comes first. Score only sorts inside a band.
- Needs owner items stay in their band. They are not pulled into a coding lap.

Groups A–E are exclusive. Two tasks with the same letter do not run together. An empty group may run beside the lettered work if the files do not overlap. The matrix is in `ROADMAP.md`.

## P0

| ID | Item | Impact | Sev | Cx | Score | Group | Depends on | Parallel | State |
|---|---|---:|---:|---:|---:|---|---|---|---|
| B-001 | Make GitHub Actions execute and publish a report for `HEAD`. The empty-step failure on `07fabbb` (run 39633887764) was real. Linux CI on `6af9976` published `runs/20261021-175201-39646696896-linux` (run 39646696896), and the compat harness passed (run 39646706013). | 5 | 5 | 1 | 25.0 | — | — | Yes, except another edit of the same workflow | Operational as of `6af9976`. macOS CI remains conditional |
| B-002 | Run `fulltest`, the Python protocol tests, and a 3 second smoke of the three in-repo IPAs on `main`. | 5 | 4 | 1 | 20.0 | — | — | Yes, as its own workflow file | Operational. The compat job is green on `6af9976` and runs `fulltest`. Folding the same suites into `hvm_report.py` (default `--only` is still `cpu,ios,bench`) is Planned. macOS CI was not part of that green run |
| B-003 | Reconcile `docs/ARCHITECTURE.md`, `docs/archive/HANDOFF.md`, and `docs/DEVELOPMENT_AND_RELEASE.md` with the code. Preserve documented shader limits and `CCCrypt` policy; homogeneous clipping is now merged in PR #4. | 4 | 3 | 1 | 12.0 | — | None | Yes | Planned |
| B-004 | One Mac compile of current `app/`. `06a7b16` changed the file browser, was marked `[mac]`, and Actions never started. | 4 | 4 | 2 | 8.0 | E | B-001 if no local Mac | Not with another `app/**` edit | Unsigned device IPA and simulator build/launch verified via Codemagic in PR #7. Signed iPhone guest gameplay remains unverified |
| B-211 | Owner-priority file saving overhaul: verified writes, rolling backups, buffered SQLite, staged snapshots and reachable guarded Save controls. | 5 | 5 | 3 | 8.33 | E | None | Not with another app/** edit | Implemented in PR #18; Mac persistence, five UI tests, native compile and Linux gate pass on d3085f3. |

## P1

- UAR-002 startup (Group D, `PlatformStubs.cpp`): AVPlayerItem must report
  Unknown initially and publish readiness after player construction. TL-X fails
  on the old implementation and passes with the deferred status KVO transition.
  Goat Simulator 1.0.3 reaches the menu and interactive world on Linux/Mesa;
  movement, camera and jump respond. Longer gameplay hit a host SIGSEGV outside
  the guest arena; stability, save/relaunch and physical iPhone remain open.
  This does not resolve the owner's original device report.
- **Memory stability investigation (2026-10-27, Codex):** P1, Clash 2.1306.1 on iPhone18,2. Branch `codex/memory-stability-diagnostics`; initial scope is host/guest/audio diagnostics and a ranked report. Graphics/presentation ownership remains with #33; guest transport/checkpoint ownership remains with draft #138. No cache eviction or gameplay changes without allocation evidence. See `docs/investigations/MEMORY_STABILITY_2026-10-27.md`.

Player continuation on `codex/player-viewport-hud` (stacked on draft #18):

- B-212 / UX-2 (Group E): guest-oriented viewport, display scaling/filtering,
  inverse touch mapping and device-axis acceleration mapping. Implemented in Group E;
  collapsible floating HUD pill and manual orientation override completed.
- B-213 / UX-3 (Group E): lifecycle pause/resume and stop-before-inspect controls.
  Implemented in Group E; direct Save & Files Inspector sheet trigger and status badges completed.

| ID | Item | Impact | Sev | Cx | Score | Group | Depends on | Parallel | State |
|---|---|---:|---:|---:|---:|---|---|---|---|
| B-101 | Enforce guest 4 KB permissions on loads and stores, including the 16 KB host-page case. | 5 | 5 | 3 | 8.33 | A | None, but one owner for the whole group | Not with B-102, B-201, or B-208 | I6 PR (2026-11-18): host `mprotect` per host page where its guest pages agree; split 16 KB pages keep the union (unchecked); host-code writes lift the page; real `mprotect` and `vm_protect(VM_PROT_NONE)`. Split-page shadow check still open |
| B-102 | Precise fault PC. Do not `siglongjmp` out of an HLE frame that has live C++ objects. | 4 | 5 | 3 | 6.67 | A | Same owner as B-101, after or inside that design | Not with B-101 | Precise PC done in the I6 PR (fault context matched to the block's ops, block start as fallback). The HLE-frame `siglongjmp` for unmapped pages is still open |
| B-103 | Homogeneous near-plane clip. `OpenGLES.cpp:2320` is only a zero-W guard. Lines 2449–2452 rasterize the bbox of already-projected vertices; there is no near-plane clip. | 4 | 4 | 3 | 5.33 | B | None | Not with B-104, B-105, or B-111 | Merged in PR #4 on main; homogeneous view-volume clipping is implemented. Follow-ups still share Group B |
| B-104 | Widen the GLSL ES 1.00 subset only against a checked-in shader corpus. No guessed sampler roles. | 5 | 4 | 3 | 6.67 | B | B-103. Dump with `HVM_DUMP_SHADERS` first | Not with other B | Initial translator and bounded execution merged in PRs #8/#9. PRs #11/#12 are merged; retain corpus/unsupported-syntax coverage |
| B-105 | Raster and composite cost: SIMD triangles, threaded slices, dirty-rect present, upload-time texture conversion. Plus CPU-side ideas in `docs/PERFORMANCE.md` that are not Group A (those are B-201). | 5 | 3 | 3 | 5.0 | B | B-103 | Not with other B | Planned |
| B-106 | Clash Royale past 65% load: 21903 sector state, then the next message the pinned client actually sends. Do not invent sector payloads. | 5 | 4 | 3 | 6.67 | C | Pinned IPA hash `29269ede…` | Not with edits to `src/runtime/libc/Net.cpp` | Planned. Fetching the third-party URL is Needs owner |
| B-107 | Instruction oracle for encodings Clang does not emit. Put `tools/decode_fuzz.py` on a weekly job at the documented sample size. | 3 | 3 | 2 | 4.5 | Shares A if decoders change | None for a pure oracle | Beside B and C | Planned. `--fuzz N` on the harness runs it on demand |
| B-108 | `regcomp` / `regexec` / `regerror` / `regfree` (Art of Glow). | 3 | 3 | 2 | 4.5 | — if the patch stays in `src/runtime/libc/` | None | Beside D | Merged in PR #5 on main; current gate no longer reports these imports missing |
| B-109 | `CGFontCopyTableForTag` and the `CGFontGet*` queries Tiny Tower hits. `CGFontCopyTableForTag` is not a getter. | 3 | 3 | 1 | 9.0 | D | Text stack | Not with another D change | Implemented; verified with TestLab TL-B |
| B-110 | `tmpnam` (Angry Birds). | 2 | 2 | 1 | 4.0 | — | None | Yes | Merged in PR #5 on main; current gate no longer reports tmpnam missing |
| B-111 | `glPointSizePointerOES` (Tiny Tower). | 3 | 3 | 1 | 9.0 | B | None, but the file is `OpenGLES.cpp` | Not while B-103 is in progress | Implemented; verified with TestLab TL-H |
| B-112 | Stop adding commercial IPAs to git. Hashes plus an external store. | 3 | 4 | 1 | 12.0 | — | Owner picks the store | Yes | Harness side Operational. Removing the three committed files is Needs owner |
| B-114 | Shared PCM decoder: valid 64-bit float samples reach a 32-bit shift, NaN reaches integer conversion, and unsupported sample widths reach unchecked shifts. Add synthetic WAV/CAF regression coverage before a focused decoder fix. Owner music reports UAR-003/004 remain unresolved. | 3 | 4 | 1 | 12.0 | Audio (`Decode.cpp` only) | None | Beside B; no PlatformStubs changes | Merged in PR #16; clean cloud `031b16d`: 42 targeted checks and Linux gate pass |
| B-115 | ZIP64 extra-field lengths must be checked against the enclosing directory record before reading replacement sizes/offsets. Synthetic malformed IPA import reads outside its metadata buffer. Rejected construction also needs exception-safe file ownership. | 3 | 4 | 1 | 12.0 | Loader (`Zip.cpp`) | None | No other loader editor; beside B/C | Implemented in PR #17: clean cloud `cb3509e`, 58 targeted checks plus Linux gate pass; owner app reports unresolved |
| B-116 | Find the engine teardown stage that prevents `onExit` after graceful and forced close. Minecraft Story Mode left its arena alive and later games then reported reservation failures. | 5 | 5 | 2 | 12.5 | E with A diagnostics | New device teardown report | Not with another E or GuestArena edit | Instrumented 2026-10-26: stage logs, live arena count, explicit process destruction, and batch timeout containment. Root cause remains open; containment is not a shutdown fix |
| B-117 | RemoteIO AudioUnit output never invokes the registered render callback, leaving games that use this path silent. Reproduce with non-silent LPCM callbacks, add TL-O, and verify Angry Birds and Hungry Shark audio separately from their other failures. | 5 | 4 | 2 | 10.0 | D / Audio | `PlatformStubs.cpp` single editor | Not with another D change | Locally implemented 2026-10-26: TL-O/Q and fulltest green; measured non-silent music in both games. Effects, clean close, relaunch and device speaker output remain unverified |
| B-118 | Minecraft Story Mode GLSL ES 3 output/texture aliases and cross-thread program lifetime/table safety. | 5 | 4 | 3 | 6.67 | B | None | Not with another B change | Locally implemented 2026-10-26: red-first fulltest coverage; opening legal screen and music verified. Gameplay and timing-dependent timed-stop host crash remain open |

## P2

- UAR-002 asset I/O (Group D plus libc file opens; impact 2, severity 2,
  complexity 2, score 2): bounded bundle resource lookup caching and best-effort
  UE3 asset read-ahead, with isolated path/descriptor regressions. Investigation
  on `codex/ue3-asset-io`; the reported Goat black screen remains unresolved.

| ID | Item | Impact | Sev | Cx | Score | Group | Depends on | Parallel | State |
|---|---|---:|---:|---:|---:|---|---|---|---|
| B-201 | CPU fusion and `preserve_none` follow-ups. Linux Clang 18 does not emit `preserve_none`. | 2 | 2 | 3 | 1.33 | After A | B-101 landed | Not with A | Planned |
| B-202 | libc++ slice for Minecraft Story Mode (`std::__1`). | 2 | 3 | 3 | 2.0 | Guest frameworks, exclusive on `LibStdcxx*.cpp` | None | Not with B-207 | Planned |
| B-203 | Android APK / `armeabi-v7a`. ELF load exists; no Android framework. | 2 | 2 | 3 | 1.33 | — | A stable | Independent of UIKit | Needs owner |
| B-204 | `CCCrypt` (AES/DES). The code returns `kCCUnimplemented` on purpose. Digests and HMAC stay. | 2 | 3 | 2 | 3.0 | — | — | Yes | Operational 2026-10-23: forwarded to host CommonCrypto / OpenSSL (`HostCrypto.cpp`), fulltest NIST vectors |
| B-205 | `NSNotificationQueue` coalescing. No in-repo app was shown to hit it. | 1 | 2 | 1 | 2.0 | D | None | Not with other D | Planned |
| B-206 | Positional `printf` (`%1$d`). | 1 | 2 | 1 | 2.0 | — | None | Yes if `Format.cpp` is free | Planned |
| B-207 | libstdc++ file-stream virtuals that throw "not supported yet". | 2 | 2 | 2 | 2.0 | Exclusive on `LibStdcxx.cpp` | None | Not with B-202 | Planned |
| B-208 | `GuestArena::findFree` linear scan. | 2 | 2 | 1 | 4.0 | A if mapping locks change | None | Not with other A | Planned |
| B-209 | ASan/UBSan and a coverage build. `siglongjmp` fights ASan. | 3 | 2 | 2 | 3.0 | — | B-102's fault-path decision | Not while A is rewriting the fault path | Planned |

## B-105 children (discovered performance work)

These are planned follow-ups, not separate roles. B-103 is merged in PR #4; active Group B ownership still applies.

| ID | Item | Where the audit or the perf notes put it |
|---|---|---|
| B-105a | SIMD barycentric raster and depth test | `writeFragment` / `rasterizeTriangle` |
| B-105b | Threaded framebuffer slices | same functions |
| B-105c | Dirty-rect compositing | UIKit present path, `Raster.cpp` only if compositing changes |
| B-105d | Convert textures to host RGBA on upload | `glTexImage2D` |
| B-105e | Further CPU ideas that are not fusion: return stack, superblocks, inlined guest memory routines | `docs/PERFORMANCE.md`. Superblocks and handler changes wait for Group A even if they look like speed work |

## B-106 children (Clash past 65%)

| ID | Item | State |
|---|---|---|
| B-106a | Peer answers 21903 with sector state the pinned client already accepts | Planned |
| B-106b | Each later message, recorded in the restoration doc before the code changes | Planned, filled in as the probe shows them |
| B-106c | Two-launch native probe inside the harness when the IPA is in the fixture root | Planned. Today the manifest entry is optional and skips. Absence is not a pass |
| B-106d | 107-file IMA corpus vs libsndfile | Planned, needs the unpacked client and libsndfile. Not run by the default harness |
| B-106e | Native free-chest command 518 and reward journaling | Reproduced in `free-observed`: original UI enters collection, backend reports unsupported 518/538 and has no reward to deliver. Preserve pre-claim native state, use original source-2 reward command, verify actual collection and interrupted replay. |
| B-106f | Decode native home echoes 500/525/538 | Native deck swap, spell-page list and achievement refresh can share a turn with a requested chest. Decode their exact schemas before dispatching; native checkpoint capture remains authoritative. Unknown/truncated commands must still reject the entire turn. |
| B-106g | Arena reward ledger/native avatar agreement | Corrected-combat win exposes native ChestOrderIndex left at zero while the host cycle advances; NPC result shows Wooden but earned cycle gives Gold. Native NPC mode also skips StarCount. Persist earned cycle and actual native tower crowns with the battle transaction; let original getNextWinnerChest and home crown transfer use that state. Never infer past crowns from win count. |
| B-106h | Combined gem speed-up and claim (506) | Actual Silver Open Now spends native gems and enters collection, but no 503 follows. Journal the native post-cost/unlocked pre-grant checkpoint and source-1 reward atomically, preserving the charge on interruption. |
| B-106i | Original tower facing vectors | Owner reports wrong princess angles and unanchored cannon. Native spawnObject 0x13fe8..0x13ffc sets direction Y +256 for owner 0, -256 otherwise; full sector currently overwrites all six directions with zero. Restore that initialization; independently verify cannon motion afterward. |
| B-106j | Real elapsed home timers across closure/battles | Timestamp complete native home checkpoints, bind elapsed time to the decoded delivered home, and call original LogicClientHome::fastForward(seconds,-1). Preserve reward journal atomicity; old untimestamped saves start measuring prospectively, without invented historical elapsed time. |
| B-106k | Native arena match cost | Arena UI shows its CSV cost, but original command 537 does not deduct it. Commit validated sector plus serialized Gold debit before delivery, using native FreeGold=min(previousFreeGold,newGold) semantics. Prevent an old home snapshot or duplicate pending request from undoing/repeating the debit; preserve the cost when a started match is abandoned. |
| B-106l | Crown-chest command 523/source-3 journal | Original UI creates its chest at ten crowns, but collection stalls on unsupported 523. Add native source-3 randomization/execution/recovery, and flush current source state before claim commands so newly available chests cannot race the periodic checkpoint. Isolated ten-crown fixtures do not prove earned progression to ten. |

## No-parallel groups

- **A, memory model.** `src/core/memory/GuestArena.*`, load/store in `src/core/cpu/Handlers.hpp`, fault path in `src/core/cpu/Engine.cpp`, `mprotect` / `vm_protect` in `src/runtime/libc/System.cpp`, `tests/asm/arm_mem.S`. One owner.
- **B, pixels.** `src/runtime/graphics/Shader.cpp`, `Shader.hpp`, `src/runtime/uikit/OpenGLES.cpp`, the GLES checks in `tests/runner/TestRunner.cpp`. `src/runtime/graphics/Raster.cpp` joins this group when compositing changes. One owner. SIMD waits on the clipper.
- **C, Clash wire.** `tools/clash_wire.py`, `clash_home_state.py`, `clash_protocol_probe.py`, `clash_home_probe.py`, `clash_royale_probe.py`, `test_clash_protocol_probe.py`, `test_clash_home_state.py`, and loopback policy in `src/runtime/libc/Net.cpp` plus `Network.hpp`. One owner.
- **D, guest object model.** `src/runtime/objc/`, `src/runtime/foundation/` collections and forwarding, UIKit that calls them (`UIWidgets.cpp`, `Nib.cpp`, `UIView.cpp`, and the rest of `src/runtime/uikit/` except `OpenGLES.cpp`). One owner at a time.
- **E, Apple shell.** `app/**` and the public surface `HVMEngine.mm` uses (`app/HydrogenVM/Bridge/HVMEngine.h`, and `Process` signatures that header calls). C++ and Swift land together. Only a Mac can compile them.

`src/loader/**` is the app-compatibility role but it is not group C. A loader fix may run beside the Clash peer. It may not run beside a second loader fix.

## Scheduling notes

### Owner-reported investigation queue (unresolved)

Source of truth: [USER_APP_REPORTS.md](USER_APP_REPORTS.md). Preserve its UAR IDs and original observations; exact builds, hosts and app hashes remain unspecified. These are reports to reproduce, not verified root causes or resolved defects.

| Queue | UAR IDs | Required scenario | Ownership after diagnosis |
|---|---|---|---|
| Startup crashes | UAR-001, UAR-009, UAR-011, UAR-012 | Loading transition / first failure, guest PC and reached API | Loader/runtime/framework group established by evidence |
| Later crashes | UAR-006, UAR-010 | Minecraft PE world load; Talking Larry click | Runtime/framework group established by evidence |
| Freeze | UAR-007 | Pocket Ants beyond 10 seconds, execution/frame/audio/input liveness | Establish from hang capture |
| Black output | UAR-002, UAR-005 | Goat Sim scene transition; identify Minecraft 1.1 separately | Coordinate active Group B before graphics edits |
| Performance | UAR-003, UAR-008 | Jetpack Joyride gameplay; Retry's reported 4–15 FPS | Profile first; coordinate measured hot path |
| Music with working effects | UAR-003, UAR-004 | Gameplay music, decoder/queue/loop/output evidence | Audio; preserve Mega Jump's positive performance control |
| Relaunch crash | UAR-013 | Tiny Tower launch, close, failing relaunch, next launch in the same sandbox | Shutdown/persistence/runtime, after reproduction |

- B-210 (P1, impact 4, severity 4, complexity 1, score 16): reject aligned-allocation size overflow and invalid alignments before touching the heap. Owned by `codex/aligned-allocation-safety` (`Heap.cpp`, libc `Stdlib.cpp`, separate heap regression executable). Reproduced on `39904cb`: `allocAligned(0xfffffff0, 4096)` returns a block with only 4080 usable bytes. Draft PR #15: six new checks pass in Release and targeted sanitizers; four fail on original main. Full Linux gate has zero regressions (see STATUS.md/indexed JSON). This shared corruption risk is not attributed to any observed game crash. Does not change Group A mappings, locks, handlers or fault behavior.

- B-001 is operational for Linux as of `6af9976`. The compat job runs the harness. Teaching `hvm_report.py` to run `fulltest` is still open and does not reopen B-001. The `07fabbb` empty-step failure (run 39633887764) stays on the record.
- B-111 shares `OpenGLES.cpp` with B-103. If the clipper is open, point-size waits.
- B-109 shares Group D with any Foundation or UIKit class change. Regex and `tmpnam` do not, if they stay in libc.
- A 4 KB-page green harness run does not close B-101.
- The three in-repo smokes already have unimplemented imports. The diff fails when a **new** load-time import appears. It does not fail on the imports already in the baseline. Whether a brand-new import should fail even the first time it shows up in a longer run is owner question 9 from the audit; the harness treats runtime-only misses as attention, not a hard failure, because a 3 second smoke is not a full playthrough.

October 26 v42 scoped update: the solo-clan core now has actual creation,
chat/edit/search/info/leave/re-create and owned interruption/corruption evidence
in explicit synthetic King-3 fixtures. The remaining clan controls above still
need real implementations; do not close this owner feature. Natural Silver
completion now grants once on the actual earned player (Gold 147/gems 87).
v46 adds original local clan mail/Inbox/cooldown, with forced-stop recovery
and eight damaged-checkpoint trials. v48 adds actual unfulfilled card requests,
native eight-hour cooldown and forced-stop recovery, with eight GCR1 fault
trials. v64 qualifies the local-NPC Friendly Battle subset, including paid
cancel/refund, recovery, abandonment, native combat/result and malformed-save
retention; 15 guest tests pass. Donor fulfillment remains open; mailbox removal
UI and real cooldown expiry are unqualified.
Post-training names, arena deck/AI variation/research and original daily shop
remain next in the owner's order. See LOCAL_CLANS for save/version limits.

## Left over from the review of the rules, caught pictures and the offline village (#634, December 28)

Small or rare, none of them seen in a game yet:

- `NumberFinder`/`NumberRules`: unsigned bytes over 127 and halfwords over 32767 are clamped as signed ones.
- `NumberRules`: a store that moves its address afterwards, together with another thread's change, can pass as a match.
- `VillageOffline`: up to half a second before the game closes isn't kept, and a last save that fails is only in the log.
- `PictureCatcher`: its own program isn't deleted when the work throws; a mip level that was uploaded without data isn't
  replaced; mipmaps that the game makes stay old when it turns the filter on after a picture was swapped.
- `PlayDirector`: the player isn't told when a present can't be saved after several tries, and hears of one that failed.
- The walk's stand-in app for the player has iOS 26's glass bars, on which our small buttons show as "…". The real app
  doesn't: `UIDesignRequiresCompatibility` is in its Info.plist, and could be in the stand-in's.

## BADLAND 1.0 startup (Codex, November 12)

P1, Group D, [#423](https://github.com/lawsharley0-cyber/HydrogenVM/issues/423): Crashlytics startup calls the missing NSString range-to-byte conversion method before presenting a frame. Implement shared conversion semantics with fail-before runtime/Test Lab coverage, then continue the owner-requested Linux playability loop. Fixture SHA-256 `bd67dbc3af4c67190f5b87887773535619343c922101807e08df8d616c3866c1`; private files stay outside Git. No playability claim yet.
