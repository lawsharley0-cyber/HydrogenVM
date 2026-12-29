# Handoff: home screen pages, the bar at the top, improvement packs

Written 2026-12-28 for whoever takes over next, with or without the chat it came from. The owner asked for all three on that
day. **State on 2026-12-29:** #637 is merged; 1 and 2 are written and have to pass GitHub's checks (see the newest pull
request from `claude/gifted-cray-1zj9v2`); 3 isn't started. Read `CLAUDE.md` and `AGENTS.md` first (roles, limits, gates); how to merge is in
[MERGING.md](MERGING.md), how to build the app in [HEAD_ENGINEER_HANDOFF.md](HEAD_ENGINEER_HANDOFF.md) §4.

What the owner said:

> improve the layout of the apps to have the layout screen of 5 stacks of 4 apps and you have to scroll through the home
> screen just like iOS 6, also make the UI at the top of the app like iOS with the WiFi symbol battery etc.

And "Sure" to finishing improvement packs, so that a pack can be opened in the app.

## 0. First: finish #637

**Merged on 2026-12-29.** What is left: the link to the app for the owner, and their answer about Clash Royale (steps 3 and 4).

Pull request #637 (branch `claude/gifted-cray-1zj9v2`) holds two fixes and this document:

- **#635, Clash of Clans 1.70:** `getnameinfo` was missing for iOS games. On the Linux bench it now reaches its village
  without `--keep-going`.
- **#636, Clash Royale guest:** `mendClashGuest` in `src/runtime/offline/ClashOffline.cpp`. Only tried with a small stand-in;
  the real game has to be tried on the owner's phone. The pull request doesn't close #636 by itself, for that reason.

Left to do:

1. Wait for its checks. If one fails, find out why.
2. Merge it, and run `ipa.yml` on `main`.
3. Give the owner the link once that build has succeeded. Tell them to install over the old app and not to delete it first:
   that would delete games and saves.
4. Ask how Clash Royale's first training battle went, then close #636.

Lesson from #635: a game was called playable after runs with `--keep-going`, which goes on after a missing function. The phone
stops there. Always run a game without that switch too.

## 1. Home screen: pages of 4 across and 5 down

**Wanted:** like the Home screen of an iPhone 5 with iOS 6. Four icons in a row, five rows, so 20 games on a page. Swipe
sideways for the next page, with dots under the icons.

**Now:** `iconGrid` in `app/HydrogenVM/LibraryView.swift` is one long page that scrolls up and down: a `LazyVGrid` with
`.adaptive(minimum: 80)`. Other parts:

| Part | Where |
|---|---|
| Icon and name of a game | `LibraryAppRow` in `LibraryView.swift` (`tile: true`) |
| Shelf of recent games (`RecentShelf`), and `LibraryLegend` | `LibrarySpringboard.swift` |
| Background | `WallpaperView.swift` |
| Colours, fonts, buttons, bars | `GlossTheme.swift`, `GlossBars.swift` |
| Icons or list | `LibrarySettings.layoutKey`; the list stays as it is |

**Written:** `HomePages.swift` (the sums, with `tools/tests/swift/HomePagesTests.swift`), `HomeScreenPages.swift` (pages and
dots), and `testHomeScreenPages`, which runs by itself after the others with 19 more games. Not looked at yet: a phone as
small as the iPhone SE.

**The way it was planned:**

1. Put the sums into a small file without SwiftUI (`HomePages.swift`): games in, pages of 20 out, and which page is valid
   after a game was deleted. Test it in `tools/tests/swift/` (0, 1, 20, 21 and 40 games).
2. Show pages with a horizontal paging `ScrollView` (`.scrollTargetBehavior(.paging)`) or a `TabView` with
   `.tabViewStyle(.page(indexDisplayMode: .never))`, and dots of our own. Four fixed columns
   (`GridItem(.flexible())`), five rows spread over the height that is there.
3. Keep `RecentShelf` as the dock below the dots. It stays put while the pages move. iOS 6 has four icons there.
4. The search was the page to the left of the first one in iOS 6. The search field at the top may stay; what it finds can be
   one page that scrolls.

**Watch out for:**

- **Small screens and large text.** Five rows, the dots, the dock, the tab bar and the search field have to fit. Make icons a
  little smaller before a row gets lost. With accessibility text sizes a page may scroll, or the list can be used. Never cut
  a name in half.
- **Landscape.** The app also turns sideways, where five rows don't fit. Suggestion: keep 20 to a page, and let that page
  scroll up and down.
- **What must not get lost:** the import banner, the All/iPhone/Android filter, the legend for games that can't run, the
  "new" mark, the long-press menu, pull to refresh (a paging view has none by itself), VoiceOver (each dot page as "page 2 of
  3"), and Reduce Motion.
- **UI tests.** `tools/tests/swiftui/LibraryUITests.swift` finds games by name and swipes up. Only change a test where the
  page really works differently now, and add one with more than 20 games
  (`tools/tests/swiftui/make_library_fixture.py` makes them) that swipes to page 2 and starts a game there.
- Moving icons by hand (wiggle mode) and folders weren't asked for. Offer them as a next step.

**Done when:** 21 games show as a page of 20 and a page of 1; a swipe and the dots agree; the page is kept after coming back
from a game; and pictures of a small phone, a large phone, landscape, light and dark look right.

## 2. The bar at the top, like iOS 6

**Wanted:** the thin black bar with Wi-Fi, clock and battery, drawn like iOS 6.

**Now:** the phone's own status bar shows, in white, over a darker strip: `statusStrip()` and `preferredStatusBarStyle` in
`GlossBars.swift`. `LibraryView` and `SettingsView` use it.

**Written:** `OldStatusBar.swift`, once over the whole app in `HydrogenVMApp.swift`. A phone without a notch keeps its own bar,
since the room at the top goes when that one is hidden. To be tried on a phone: Airplane Mode, a charger, a sheet, and the way
into a game and back.

**The way it was planned:** a `StatusBar6` view of our own, in place of `statusStrip()`, with the system's bar hidden
(`.statusBarHidden()`) on the pages that show ours.

| Item | Where from | Limit |
|---|---|---|
| Clock | `TimelineView(.everyMinute)`, in the player's 12- or 24-hour style | |
| Battery and charging | `UIDevice.current.isBatteryMonitoringEnabled = true`, `batteryLevel`, `batteryState` and their notifications | The Simulator says -1: show no level then |
| Wi-Fi or mobile data | `NWPathMonitor` (`usesInterfaceType(.wifi)` / `.cellular`) | **An app can't read how strong Wi-Fi is** without a special entitlement. Show the full symbol when connected and none when not. Don't make up a strength |
| Carrier and its bars | | Apple no longer gives apps the carrier's name, and never gave the signal. Write "HydrogenVM" or "iPhone" there, and no invented bars |

**Watch out for:**

- **Notch and Dynamic Island.** iOS 6 has the clock in the middle, which is where the Dynamic Island is. Use the two sides:
  clock on the left, Wi-Fi and battery on the right. On a phone without a notch (safe area at the top of about 20 points)
  the clock can be in the middle.
- Draw the symbols ourselves with `Path`/`Canvas`. No Apple artwork or images (rule of the iOS 6 look).
- It belongs to the app's own pages. A running game keeps its own rules for the status bar: don't touch `RunView`.
- Sheets, the file picker and other system pages show the phone's own bar. Check that nothing jumps between the two.
- One label for VoiceOver, such as "14:05, Wi-Fi, battery 80 percent". Low battery needs more than a colour.
- Turn battery watching and the network monitor off when the bar isn't shown.

**Done when:** it changes with Airplane Mode, a charger and the next minute; sits right on a phone with a Dynamic Island, one
with a notch and one without; and nothing it shows is invented.

## 3. Improvement packs that really work

**Now:** `tools/pack_sign.py` signs a pack and checks one. `app/HydrogenVM/ImprovementPackStore.swift` can check a signature
and roll back. **Nothing calls `verify`**, no public key is in the app, nothing opens or downloads a pack, and nothing reads
its sections. Since #637 the text in Settings says so. The plan is H2 in [EXPANSION_PLAN.md](EXPANSION_PLAN.md).

A pack is **data only**. A missing system function, as in #635, always needs a new version of the app.

**Suggested first version** (small and useful):

1. **Open a pack:** a button in Settings and `.hvmp.json` files from the Files app. Show what is in it before it is used.
2. **Key:** the owner makes the key pair with `pack_sign.py` and keeps the private half. Never commit it, and don't put it in
   an issue or a chat. The public half goes into the app. Ask the owner before you set up signing in CI (a GitHub secret).
3. **One section first:** `control_layouts` or `compat_profiles`. See how the app and the engine read their built-in tables,
   and let the pack go over them. The player's own choice for a game always wins over a pack.
4. **After that:** download from this repository's GitHub Releases, only when the player taps "Look for a new pack".

**Watch out for:**

- **The signature may not match between Python and Swift.** `pack_sign.py` signs JSON with `ensure_ascii=True`, so an "é"
  becomes `\u00e9`. Swift's `JSONEncoder` writes the letter itself. Fractions such as `1.0` can differ too. Signing the
  payload's exact bytes (kept as Base64 in the envelope) is safer than writing the JSON anew. No pack is out yet, so the
  format can still change. Test with one pack made by the Python tool that has such a letter and a fraction.
- Refuse: a wrong signature, an unknown section, an older version over a newer one, a file that is far too large. Keep the
  pack that worked if the new one fails.
- A pack must never turn on "Allow internet", unlock paid content or hold game files.
- `activePackVersion` believes a value in the settings. Check the file's signature at each start instead.

**Done when:** a pack made with the tool changes a game's behaviour on the phone at its next start, a changed pack is refused
with a clear message, and "Roll back" brings the built-in tables back.

## Order, checks and habits

Suggested order: #637, then 1 and 2 together in one pull request (both change the same pages), one app build for the owner to
try, then 3 in a pull request of its own.

- The app's pages only compile on GitHub's Macs. Put the label `mac` on the pull request to start the macOS job and the iPhone
  package. The job `editor` runs the UI tests and saves pictures of the pages: look at them.
- App logic on Linux: `tools/tests/swift/run.sh`. All gates: `AGENTS.md`.
- Add a line for the player to `app/HydrogenVM/WhatsNewView.swift`, with an `id` later than the newest one.
- Merge without a round of CodeRabbit for every detail; the owner asked for that. The gates still have to pass.
- To the owner: plain words, what changes for the player, and what to try on the phone.
