# Ideas for player features

Written 2026-12-21. What other emulators offer their players, what HydrogenVM already has, and what to
add next, with the mod loader worked out first. Built since then: automatic save backups and the first
version of the mod loader (2026-12-22, not yet tried on a phone). Nothing else here is built. Efforts are
estimates. "Checked" means the code was read, not that the feature was tried.

## Already in the app

Higher resolution (up to 3x), Fill the screen, Unlock frame rate, game controllers and a placeable
on-screen controller, a save editor with a value scanner, hand-made save snapshots with restore and
export, Home Screen icons, per-game internet switch, stand-ins for some closed game servers, and Test
All Games. Quick save has engine code (E4) but no button.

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
- Android data (`.obb`) that is imported later reaches the modded copy when it next starts, file by file. If a file can't be
  copied then (no storage left), the game starts with what it has, which can be some new files and some old ones, and the
  console says so. The next start copies the ones that are still missing or older. A file that the game itself has
  written since counts as newer and stays; importing the data once more replaces that one too.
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
- **Upscaling with MetalFX** would suit 320x480 games that ignore Higher resolution. Not researched yet.
- **Achievements** need a list per game that someone has to write. Not worth it until the library is steady.

## Sources

- [Riivolution patch format](https://riivolution.github.io/wiki/Patch_Format): games, options, patches, save redirection
- [Dolphin progress report, September and October 2021](https://dolphin-emu.org/blog/6B) and
  [launching a game with Riivolution](https://wikiwiki.jp/gcwiiemu/Tips_Launch_Game_with_Riivolution):
  known only from search summaries, the pages themselves were not read
- PPSSPP: [using texture packs](https://www.ppsspp.org/docs/reference/use-texture-replacement/) and
  [making them](https://www.ppsspp.org/docs/reference/texture-replacement)
- [Delta on the App Store](https://apps.apple.com/us/app/delta-game-emulator/id1048524688)
- [Other emulators compared](research/COMPARABLE_PROJECTS.md), the project's own earlier study
