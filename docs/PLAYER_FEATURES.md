# Ideas for player features

Written 2026-12-21. What other emulators offer their players, what HydrogenVM already has, and what to
add next, with the mod loader worked out first. Built since then: automatic save backups and the first
version of the mod loader (2026-12-22, not yet tried on a phone). Nothing else here is built. Efforts are
estimates. "Checked" means the code was read, not that the feature was tried. Added 2026-12-25: what is
[agreed for the next version](#agreed-for-the-next-version), [ten more ideas](#ten-more-ideas) and
[ten for files, enhancements and mods](#ten-ideas-for-files-enhancements-and-mods).

## Already in the app

Higher resolution (up to 3x), Fill the screen, Unlock frame rate, game controllers and a placeable
on-screen controller, a save editor with a value scanner, hand-made save snapshots with restore and
export, Home Screen icons, per-game internet switch, stand-ins for some closed game servers, and Test
All Games. Quick save has engine code (E4) but no button.

## Agreed for the next version

The owner said yes on 2026-12-25 to the first two below, and to **ideas 1 to 8** of the
[ten more ideas](#ten-more-ideas). The third is an open point from the review of #627. The same day the owner left the
choice among [ideas 11 to 20](#ten-ideas-for-files-enhancements-and-mods) to the head engineer, and asked for a merge
and a new app when they are in. All ten are chosen, in two rounds, so that there is something to play sooner and a
fault is easier to trace:

- **Round 1:** the three below, ideas 1 to 8, and 11, 12, 13 and 18. The first three of these belong to saves, which
  idea 2 changes anyway.
- **Round 2:** 14, 15, 16, 17, 19 and 20, in an app of their own. 17 needs 16, and 19 starts from 14.

| What | What it does | Good to know |
|---|---|---|
| **"Saved 2 minutes ago"** | A game's page and the Library say when the game last wrote its save | Checked: the page shows how many save files there are and when the last backup was made, not when the game saved. `SaveCatalog` already reads the times. It means "the game wrote a file", not "all your progress is in it"; some games write at every start |
| **A quick check of backups and mods** | Whether saves are safe is known in minutes, not after the 42-minute `editor` check | Measured on 2026-12-25: these tests take about 30 seconds of it. A check of its own would still wait for a free Mac, as `editor` did for over five hours. So run them on Linux as well (they already pass there) and first in every Mac check: the big one had a Mac five hours before `editor`. Letting a check that never got a Mac restart by itself would help too, but changes the "re-run it once" rule in [MERGING.md](MERGING.md) |
| **Saves that a game moved** | Backups and Reset include them | A game can move its `Library` into another of its folders and leave a link. The progress in there is in no backup, and Reset leaves it. Following the link must never reach `SaveBackups` or the game's program |

## Ten more ideas

From 2026-12-25, chosen because they are fun or bring back something the games once had. **1 to 8 are agreed**,
9 and 10 are open, and none is built yet. The order is a suggestion. The size compares them with each other:
*small* stands on its own, *medium* reaches into several parts of the engine and the app, *big* needs a trial
first.

| # | Idea | What the player gets | Size |
|---|---|---|---|
| 1 | **Feel the game** | Crashes and hits buzz again, in the hand and in a controller | small |
| 2 | **A save for each player** | Family and friends each have their own progress in the same game; also good for a second run | medium |
| 3 | **Trophy room** | The achievements and high scores that the games already have, collected on one page | medium |
| 4 | **Save that!** | One tap keeps the last 15 seconds as a video to share | small |
| 5 | **Time machine** | Pick the date a game sees: Christmas levels in July, or an Advent calendar day by day | small |
| 6 | **Old phone look** | The game plays inside a drawn old phone, whose round button pauses, with the fine pixel grid of early screens | small |
| 7 | **Games in your language** | Choose one of the languages a game brings along; later, translate a paused screen | small, then medium |
| 8 | **The iPad version inside** | Games made for iPhone and iPad bring an iPad version with larger pictures and more room, unused until now | medium |
| 9 | **On the TV** | The game on the big screen, the phone as the controller | medium |
| 10 | **Two phones, one game** | Play against a friend in the same room, as in 2010 | big |

What is there already, and the catch:

1. **Feel the game.** Checked: when an iOS game asks for the vibration, `ss_play` finds no sound with that
   number and does nothing; Android games are told that there is no vibrator. Old iPhones had one fixed buzz, so
   iOS games can't ask for more. It needs an off switch, and only a real phone can show how it feels.
2. **A save for each player.** Checked: a game already starts from one folder with its save in another, and mods
   use that for a save of their own. Android's big data files have to be shared with every save, as they are with
   the modded one, and deleting a game must say how many saves go with it.
3. **Trophy room.** Checked: games hand over scores and achievements, and `GameKit.cpp` answers "not signed in"
   and drops them. Games normally ask first whether the player is signed in, so there has to be a player who exists
   only on this phone. That can change how a game behaves, so it starts as a switch per game. The games know
   only short names such as `level10_done`; the titles and pictures were on Apple's servers, so readable names
   need a list, which an improvement pack could bring. iOS games first: nothing for Google's version is there.
4. **Save that!** iOS can keep the last 15 seconds and write them to a file; 15 is Apple's limit. The tool for it
   is ScreenCaptureKit from iOS 27 and ReplayKit on iOS 26. Recording all the time costs some speed and battery, so
   it is off by default and has to be measured on a phone.
5. **Time machine.** Checked: iOS games get the date from one function, `guestWallNowNs`, which replays already
   shift. On Android a few places read the phone's clock directly. A clock that goes back can confuse a game
   ("last played tomorrow"), so make a backup first, or use a second save (idea 2).
6. **Old phone look.** The Library already looks like an old Home Screen, and "Integer Pixels" keeps pixels sharp.
   The frame has to be our own drawing, without Apple's name or logo. The picture gets smaller, so it is a choice
   per game.
7. **Games in your language.** Checked: every game is told that the phone is English (about 20 places in the code), and
   `chooseLanguage` takes the English files. The list can offer the `.lproj` folders of a game; some games keep
   their languages elsewhere, so it needs "other" too. Translating uses Apple's text recognition and
   translation, both on the phone. It can't be tried in the simulator, and fancy lettering may not be recognised.
8. **The iPad version inside.** Checked: a game made for both always starts as on an iPhone (`tabletOnly`), while
   games made only for iPad already run on an iPad-sized screen. The squarer picture leaves bars on a long phone,
   text can get small, more pixels cost speed, and the two versions may not understand each other's saves.
9. **On the TV.** Checked: the game's picture is a view of its own (`EmulatorScreen`), so it can move to a second
   screen. The finger is then no longer on the picture, so the phone has to show where it is; a real controller is
   better. AirPlay adds a delay. From iOS 27 an app has to ask for the second screen in a new way.
10. **Two phones, one game.** Checked: games that look for a nearby player are told that nobody is there
    (`NSNetServiceBrowser`, `GKSession`), and offline their messages never leave the phone. Apple's Network framework
    could carry them (Multipeer Connectivity, the older one for nearby devices, is being retired). Plain broadcasts
    need a special permission from Apple, so both ways in which games find each other have to be rebuilt. It takes
    two iPhones to test. It gets a switch of its own, off by default, that reaches only the other phone; "Allow
    internet" stays off.

**Start with 1, 2 and 3.** The first can be felt in every game that asks for it, the second builds on what
mods already use, and the third is a reason to go back to every old game.

## Ten ideas for files, enhancements and mods

Also from 2026-12-25, for the three parts of the app that grew last: Files & Saves, the picture settings and
the mod loader. Numbered on from the first ten, so that every idea has one number. All are
[agreed](#agreed-for-the-next-version), in two rounds.

| # | Idea | What the player gets | Size |
|---|---|---|---|
| | **Files & Saves** | | |
| 11 | **Swap saves** | Open a save that a friend sent, or bring your own over from another iPhone | small |
| 12 | **Backups that outlive the phone** | Choose a folder once, in iCloud Drive for example, and every backup is copied there too | small |
| 13 | **Backups with a picture** | Each backup shows where you were in the game, so you know which one you want | small |
| 14 | **Game museum** | All pictures, sounds and songs of a game on one page, as a gallery and a playlist | medium |
| | **Enhancements** | | |
| 15 | **Enhance for me** | One tap tries the picture settings and keeps the best ones that this iPhone runs smoothly | medium |
| 16 | **Sharper 2D games** | Pictures drawn for the small screens of 2009 get clean edges on a big one | medium |
| 17 | **Looks** | Vivid colours, old TV, comic, help for colour-blind players, and a line to drag between before and after | small, after 16 |
| 18 | **Your music, the game's sounds** | One slider for music and one for effects; a game's own music stops when you play yours | small |
| | **Mods** | | |
| 19 | **Mod workshop** | Tap a picture or sound and put in your own photo, drawing or recording. The app makes the mod | medium |
| 20 | **Remix** | The app makes mods by itself: night, black and white, comic, big pixels, all sounds mixed up | medium |

What is there already, and the catch:

11. **Swap saves.** Checked: a backup can be shared as a `.zip`, but nothing in the app opens one again. The `.zip`
    doesn't say which game it is from, so it needs a label first. A save from someone else is a file from a
    stranger and gets the checks that mods get. What the player has now is backed up before it is replaced.
12. **Backups that outlive the phone.** Checked: all backups are inside the app, so deleting HydrogenVM deletes
    them, and deleting a game deletes its own. iOS lets an app remember a folder that the player picked. The
    folder can be out of reach for a while, so a copy has to be able to wait. Getting one back needs number 11.
13. **Backups with a picture.** Checked: a backup has a name and a date, and five automatic ones look the same. The
    picture has to be taken when the player leaves the game and stay with the save it shows. For games drawn by
    the graphics chip, the app can't read the picture back yet (`PlayerViewport.swift`), so that comes first.
14. **Game museum.** Checked: in Files every picture is a line with the same symbol. The app may already use the
    engine's decoder, which also reads the squeezed pictures in iPhone apps. Android's `.ogg` sounds can't be played
    in Files yet, and games that pack their art into a few big files (Unity) have little to show. Later it could
    fill up while you play, as one function sees every file that a game asks for (`Process::hostPath`).
15. **Enhance for me.** Checked: Fill the screen, Higher resolution and Unlock frame rate are off in every game, each
    with a warning that the player has to judge. The engine already counts slow frames. It can measure speed, but
    not see whether a game looks right or runs too fast, so it ends with one question. It has to measure while
    playing, not in the menu.
16. **Sharper 2D games.** Checked: Higher resolution makes the edges of 3D shapes sharper, while pictures are only
    stretched, softly or in blocks. AMD's FSR 1 is free to use (MIT license), Apple has MetalFX. Both need the
    finished picture before it is shown, and today it goes straight to the screen. Edges get cleaner; detail that was
    never drawn doesn't appear.
17. **Looks.** Uses the same last step before the screen as number 16. PPSSPP has a few such effects, scanlines for
    example. Off by default, and one choice per game.
18. **Your music, the game's sounds.** Checked: the mixer already tells music from effects, for its statistics only.
    Games ask iOS whether other music is playing and always hear "no" (`isOtherAudioPlaying`), so both play at once.
    Games that mix everything into one stream can't be taken apart.
19. **Mod workshop.** Checked: the photo picker, the mod list and the safe copy of the game are there. iOS can cut a
    person or a pet out of a photo. The new picture is brought to the size of the old one. Many games keep all
    figures in one big picture, so the workshop has to show which part is replaced. It starts from the museum (14).
20. **Remix.** Checked: a mod is only a folder with the changed files, so the app can write one, and iOS brings the
    filters. Text and buttons have to stay readable. It takes time and storage for each picture that changes, and
    like every mod it can't change Unity games on Android yet.

**Start with 11, 12 and 13:** they are small, and they protect or share what a player has achieved. 14, 19 and 20
belong together: see what is in a game, change it, and let the app change it.

## What to add, in order

| # | Feature | What the player gets | Effort | Seen in |
|---|---|---|---|---|
| 1 | **Automatic save backups** (built) | A session starts with a copy of the save if it changed; the last five are in Files & Saves | done | Delta makes backup save states by itself |
| 2 | **Mod loader** (first version built) | Add a `.zip`, switch it on, play; the original game and save stay as they were | steps 4 and 5 below are left | Dolphin (Riivolution) |
| 3 | **Mod maker's export** | "Copy this game's pictures and sounds to Files" to edit and re-import | 2 days, after 2 | PPSSPP saves textures while you play |
| 4 | **Speed control** | Slow motion for hard parts, fast forward for grinding | about 1 week | Most emulators |
| 5 | **Texture packs** | Sharper pictures even for games that pack their art into one big file | 1–2 weeks | Dolphin, PPSSPP |
| 6 | **Sharing small files** | Send a friend your controller layout, a mod, or settings that make a game work | 2–3 days | Delta's controller skins |
| 7 | **Quick save and resume** | Stop anywhere and continue exactly there | 2–3 weeks (card E4) | Nearly every emulator |

Number 1 comes first because it is small and it protects people: phone reports #540, #542 and #549 are
all about a game being stopped before it finished saving. A backup can't rescue the last minute of play,
but it means a damaged save is never the only one.

## The mod loader

### How Dolphin does it

- A mod is a folder with an XML file next to it. The game's own disc file is not rebuilt.
- The XML names the game it is for, down to region and version, and gives the player **options with
  choices** (one choice per option; the last one used is remembered).
- A choice switches on patches: replace a **file**, replace a **folder**, **redirect the save** so that the
  original can't be damaged, or write a value into **memory**.
- Dolphin starts it from the game's menu, "Start with Riivolution Patches", on desktop and Android.

### Why it is easier here

- **Old iPhone games are folders of ordinary files.** An `.ipa` or `.apk` is unpacked when it is
  imported, and pictures, sounds and level lists often lie there as `.png`, `.caf`, `.plist` or `.json`.
  A mod can be nothing more than the files that differ. (Unity games are the exception: their art is
  packed into a few large files. Those need number 5.)
- **The app already starts a game from one folder with its saves in another** (checked:
  `HVMSession(bundlePath:homePath:)`, `RunView.swift`). So the first version needs no engine change.
- **iOS copies files without using more storage** until one of the copies changes (APFS clones), so a
  modded copy of a 500 MB game should cost only the size of the mod. To be confirmed on a phone.

### How it would work

1. **Add a mod:** open a `.zip` from Files or the share sheet. HydrogenVM reads `mod.json`, finds the game
   it belongs to, and says so if the version doesn't match.
2. **Switch it on** on the game's page, under a new **Mods** section. Several can be on; the order decides
   who wins when two change the same file, and the app names the file.
3. **Play.** Before launch the app builds a modded copy: a clone of the game with the mod's files on top.
   It is rebuilt only when the list of mods changes.
4. **Saves:** a modded game gets its own save, copied from the real one the first time.
5. **Switch it off** and the untouched original starts again, with the original save.

```json
{
  "format": "hydrogenvm-mod",
  "schema": 1,
  "name": "Night levels",
  "author": "someone",
  "version": "1.0",
  "game": { "id": "com.example.game", "versions": ["1.0", "1.1"] },
  "options": [
    { "name": "Sky", "choices": [
      { "name": "Stars", "files": "sky-stars/" },
      { "name": "Moon",  "files": "sky-moon/" } ] }
  ],
  "files": "files/"
}
```

### Rules for the first version

- **Data only.** A mod can't replace the program itself, native libraries (`.dylib`, `.so`) or Java code
  (`.dex`). A mod is a file from a stranger, and this keeps it from being a program from a stranger.
- **It stays inside the game's folder.** Paths with `..`, absolute paths and links are refused, and there
  is a limit on unpacked size.
- **No game content in this repository,** and mods should carry their author's own work. HydrogenVM hosts
  no mods.
- **Not for getting paid content free.** No changes to purchases or licence checks. That is the rule
  server packs already have.
- **Problem reports say which mods were on,** so a broken mod isn't mistaken for an emulator bug.

### What the first version does

`ModPackage.swift` reads, checks and unpacks a mod; `ModStore.swift` keeps the ordered list, builds the
modded copy and gives it its own save; `ModsView.swift` is the **Mods** page. `tools/tests/swift/ModTests.swift`
feeds them bad mods and shows that the game and its save stay byte for byte the same.

- A plain `.zip` without a `mod.json` works too, as long as its files match the game's by path, or by a
  name that exists only once.
- The copy is made when a switch changes, not when the game starts, so starting stays fast. After a game
  update, or an edit of the game's own files, the mods are off until the player applies them again. A mod that
  no longer fits can be switched off or removed on its own, also when several don't fit.
- A mod's file can replace a file or be a new one. It never takes the place of a folder or a link of the game.
- "Start Over" copies the real save first and only then lets go of the modded one, so an interruption loses
  neither. It is refused while the modded game runs. The backups of the modded save stay.
- A game can change everything in its own folder, so the list of mods, the modded copy and the automatic
  backups are kept in the app's Application Support folder instead (`InstalledApp.keptDir`). Otherwise a game
  could decide what is started next time, or which backups are deleted. The engine keeps a game out of there
  (`Process::fenced`), and a modded game out of the original's folder.
- A link that a game made in its save leads to the same file in the copy, not back into the original save.
- Android data (`.obb`) that is imported, by itself or with an update, goes to the game and to its modded copy. When only
  the modded copy can't take it, the game has it anyway and the player is told. What one of the two downloads or changes
  itself stays its own.
- One file may be up to 500 MB, all together 2 GB and 20,000 files.
- A mod with `options` is refused as "needs a newer version": choices are not built yet.
- Unity games on Android read their files from `base.apk`, which a mod can't replace, so mods can't change
  those games yet.

### Steps

1. Done: read, check and unpack a mod.
2. Done: the list, the modded copy, the separate save.
3. Done: the **Mods** page, with a file picker. Left: opening a mod `.zip` from the Files app or the share
   sheet, and `options`.
4. `hvm run --mod <folder>` and the same in `tools/desktop.py`, so mods can be tried on a PC.
5. The export from number 3, and a page on making a mod.

**Done when:** on a phone, a picture in one iOS game and one Android game is replaced by a mod, switching
it off brings back the original, and the original save is byte-for-byte unchanged.

## Notes on the others

- **Texture packs.** The picture is recognised by a fingerprint of its pixels when the game hands it to
  the GPU (checked: `hg_glTexImage2D` and `hg_glCompressedTexImage2D` in `HostGL.cpp`). PPSSPP's guide
  warns about what goes wrong: a fast fingerprint can hit the wrong picture, sprite sheets and fonts drawn
  letter by letter keep changing theirs, and plain PNGs use a lot of memory. So: a strong fingerprint from
  day one, and compressed textures (ASTC) for big packs.
- **Speed control.** The engine reads the time in about 25 files (checked). They have to go through one
  clock first; that is most of the work, and it also helps record and replay. Sound is muted or pitched
  while the speed is not 1x.
- **Automatic backups** (built). `SaveBackup.automatic` runs before a session. It leaves out caches, recordings
  and Android game data, keeps the last five, and never removes a backup the player made or renamed. Restoring
  one leaves alone whatever it left out; a backup the player made has the game's caches, and brings those
  back. A modded copy's own save gets them too, and has a Files & Saves page of its own, opened from the Mods page.
- **Upscaling with MetalFX** would suit 320x480 games that ignore Higher resolution: now part of idea 16.
- **New achievements** need a list per game that someone has to write. Not worth it until the library is steady.
  Bringing back the ones the games already have is number 3 of the ten more ideas.

## Sources

- [Riivolution patch format](https://riivolution.github.io/wiki/Patch_Format): games, options, patches, save redirection
- [Dolphin progress report, September and October 2021](https://dolphin-emu.org/blog/6B) and
  [launching a game with Riivolution](https://wikiwiki.jp/gcwiiemu/Tips_Launch_Game_with_Riivolution):
  known only from search summaries, the pages themselves were not read
- PPSSPP: [using texture packs](https://www.ppsspp.org/docs/reference/use-texture-replacement/) and
  [making them](https://www.ppsspp.org/docs/reference/texture-replacement)
- [Delta on the App Store](https://apps.apple.com/us/app/delta-game-emulator/id1048524688)
- [Other emulators compared](research/COMPARABLE_PROJECTS.md), the project's own earlier study

For the ten more ideas (read on 2026-12-25):

- Apple: [keeping the last seconds](https://developer.apple.com/documentation/screencapturekit/scclipbufferingoutput)
  and [its older version](https://developer.apple.com/documentation/replaykit/rpscreenrecorder),
  [translating on the phone](https://developer.apple.com/documentation/translation/translationsession),
  [a second screen](https://developer.apple.com/documentation/uikit/presenting-content-on-a-connected-display),
  [who may send broadcasts](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.developer.networking.multicast),
  [nearby devices](https://developer.apple.com/documentation/technotes/tn3213-moving-from-multipeer-connectivity-to-network-framework)
- [Angry Birds Seasons](https://en.wikipedia.org/wiki/Angry_Birds_Seasons) had 25 Christmas levels, one for each day
- Local play over Wi-Fi or Bluetooth:
  [Flight Control](https://www.pocketgamer.com/features/top-10-best-multiplayer-iphone-games-2011) and
  [Real Racing](https://www.iphonelife.com/blog/87/iphoneipod-touch-multiplayer-gaming-bible)

For the ten ideas for files, enhancements and mods (read on 2026-12-25):

- Apple: [using a folder that the player picked](https://developer.apple.com/documentation/uikit/providing-access-to-directories),
  [cutting out a person or pet](https://developer.apple.com/documentation/vision/vngenerateforegroundinstancemaskrequest),
  [the comic filter](https://developer.apple.com/documentation/coreimage/cifilter-swift.class/comiceffect()),
  [the upscaler](https://developer.apple.com/documentation/metalfx/mtlfxspatialscaler),
  [muting a game's music while other music plays](https://developer.apple.com/documentation/avfaudio/avaudiosession/secondaryaudioshouldbesilencedhint)
- [The license of AMD's FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR/blob/master/license.txt)
- [PPSSPP's picture settings](https://www.ppsspp.org/docs/settings/graphics/)
