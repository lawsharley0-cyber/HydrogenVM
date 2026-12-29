# Ideas for player features

Written 2026-12-21, brought up to date 2026-12-27. What other emulators offer their players, what HydrogenVM has, and
what comes next. Efforts are estimates. "Checked" means the code was read, not that the feature was tried. **The
owner has played with rounds 1 to 4 on a phone; what came of it is under [round 5](#round-5-what-the-phone-said).**

## Already in the app

- **Picture:** Higher resolution (up to 3x), Sharper 2D, looks, Fill the screen, Unlock frame rate, Old phone look, and
  "Enhance for me", which finds the best of them.
- **Playing:** slow motion and fast forward, a helping finger, game controllers and a placeable on-screen controller,
  vibration, music and effects apart, "Save that!" and photo mode.
- **What the game sees:** its day (Time machine), its language, the iPad version it may bring.
- **Saves:** a save for each player, backups by hand and automatic ones, with a picture; swapping saves; a folder that
  gets a copy of every backup; an easy save editor, and one for every file with a value scanner.
- **Making things:** the **Mod creator** on a game's page: the game museum with its workshop, Remix and its codes, game
  tweaks and captured textures. While playing, Catch pictures can save textures and Game tweaks can capture behavior.
- **More:** the play diary, mods, trophies and scores, Home Screen icons, a per-game internet switch, stand-ins for some closed game
  servers, and Test All Games. Quick save has engine code (E4) but no button.

## Built on 2026-12-25

The owner agreed to ideas 1 to 8 and to "Saved 2 minutes ago" and the quick check, and left the choice among 11 to 20
to the head engineer. All are taken, in two rounds, so that there is something to play sooner and a fault is easier to
trace: round 1 is the first table, [round 2](#round-2) the second.

| # | What | How it works, and its limits |
|---|---|---|
| | **"Saved 2 minutes ago"** on the game's page and in the Library | The time of the newest save file (`SaveCatalog`). It means "the game wrote a file", not "all your progress is in it" |
| | **A quick check of backups and mods** | `tools/tests/swift/run.sh` runs all tests that need no screen, in under a minute: first thing in the Linux check and in `editor`, and by hand on any computer with Swift 6 |
| | **Saves that a game moved** | A game can move its `Library` elsewhere in its folder and leave a link. Backups, Reset and players' saves follow the link, and never out of the game's folder or into `SaveBackups` or the program |
| 1 | **Feel the game** | `ss_play` and Android's `Vibrator` reach the phone, or the controller if it can (`GameHaptics.swift`). iOS games of that time have one fixed buzz. On by default, a switch per game |
| 2 | **A save for each player** | `PlayerSaves.swift`: each has a home, backups and trophies of its own. Android's big data files are shared. While mods are on, the game keeps the one save it has with mods |
| 3 | **Trophy room** | `GameKit.cpp` finds a player who exists only on this phone, and `Trophies.cpp` keeps what the game sends. Off by default, a switch per game, as it can change how a game behaves. The games know only short names such as `level10_done`, so the app makes readable ones out of them. iOS games only |
| 4 | **Save that!** | ReplayKit keeps the last 15 seconds, which is Apple's limit, and the button writes them to Photos (`ClipRecorder.swift`). Off by default: it costs speed and battery, which is still to be measured on a phone |
| 5 | **Time machine** | Every clock that a game can read moves by whole days, on iOS and Android (`ProcessConfig::clockShiftSeconds`). A game that asks its own server for the day still gets the real one |
| 6 | **Old phone look** | `OldPhoneView.swift` draws the phone, without anyone's name or logo; the round button pauses. The picture gets smaller, so it is a choice per game |
| 7 | **Games in your language** | The list offers what the game brings along (`Languages.cpp`). Games that keep their languages elsewhere show no list. Translating a paused screen is left for later |
| 8 | **The iPad version inside** | For games made for both. The panels that iPad apps open beside a button work too (`Popover.cpp`). More pixels cost speed, and the two versions may not understand each other's saves |
| 11 | **Swap saves** | A shared backup is a `.zip` with a label that says which game it is from (`SavePackage.swift`). What comes in gets the checks that mods get, and what was there is backed up first. A save holds the game's settings too, so share it with people you know |
| 12 | **Backups that outlive the phone** | `BackupFolder.swift` copies every backup to a folder of the player's choice, and catches up with those still on the iPhone if it was out of reach. "Add a save" reads them back. A copy is safe once it is there, so deleting a game or one of its saves says so if some of the backups still wait. Of the automatic ones, the last five of each save stay there, and an older one only goes when a newer one is really there. Like an iPhone's own backup, a copy has no caches. The memory card of an Android game, which is kept in that folder too, is copied without the game's own data (`obb`), unless the game keeps that with its save |
| 13 | **Backups with a picture** | Taken when the player leaves the game or opens the controls, and kept with the save |
| 18 | **Your music, the game's sounds** | Two sliders in the player, and a game hears whether the player's own music is on. A game that mixes everything into one stream can't be taken apart |

### Round 2

| # | What | How it works, and its limits |
|---|---|---|
| 14 | **Game museum** | Finds a game's pictures, sounds and songs, and cuts the figures out of its big sheets (`GameMuseum.swift`, `SpriteSheet.swift`; Cocos2d, Sparrow, TexturePacker and Rovio lists). The engine's own decoders open what iOS can't, such as `.ogg`, `.pvr` and `.webp`. Since round 5 it also looks inside the big files of a game: see [round 5](#round-5-what-the-phone-said) |
| 15 | **Enhance for me** | Speed first (made again in round 5, `Enhance.swift`). It starts with a sharper picture and crisp edges, and takes less by itself if this phone is too slow. When everything looked right it offers one thing after the other: 60 pictures a second, a still sharper picture, the whole screen. Each is a question before and one after, and it goes back to what was there after a no, a crash or a slower game. It never turns on the whole screen by itself (the controls of some games are at the edge), nor "Unlock frame rate" (a game can run too fast with it, and only the player sees that) |
| 16 | **Sharper 2D games** | The game's finished picture is enlarged along its edges, with AMD's FSR 1 (`src/runtime/gl/Finish*.cpp`; its license is under Settings, Thanks to). Detail that was never drawn doesn't appear. Only for what the graphics chip draws |
| 17 | **Looks** | The same last step before the screen: strong colors, old TV, comic, and three for players who mix up colors. A page with a line to drag between before and after. The game itself doesn't notice, and its saves don't change |
| 19 | **Mod workshop** | A photo (iOS can cut the person or pet out of it) goes into the place of a picture or of one figure in a sheet; a recording, a file or another sound of the game into the place of a sound (`Workshop.swift`, `ArtFile.cpp`, `SoundFile.cpp`). It all ends up in one mod, "My mod". It can be shared when all of it is the player's own (see below). Compressed textures are written again in their own packing. `.mp3` and `.ogg` sounds only take a file of the same kind |
| 20 | **Remix** | Night, black and white, comic, big pixels and more, over all of a game's pictures, and the sounds mixed up, each with one that is about as long. Writes a mod, which can't be shared, as it is the game's own art in another color. Pictures with letters change too, so small text is harder to read with big pixels. Since round 5 pictures can trade places too, and both can come from other games in the library |

**What can be shared.** Whole pictures and sounds of the player's own can be passed on as a `.zip`, for the version of the
game they were made with. A mod with anything of the game's in it can't: a new figure lies on a sheet with all the others,
and a swapped sound is the game's (`Mod.gamesOwn`). Next step: share only the changed figure, and put it on the friend's own
sheet. The app hosts nothing.

## Round 3: beside other emulators

The owner asked on 2026-12-26 to keep going and to compare with other emulators. What they are liked for, and where
HydrogenVM stood before this round:

| What players like | Who has it | Here |
|---|---|---|
| Fast forward, slow motion, a speed for each game | Delta (up to 8x), PPSSPP, RetroArch, Dolphin | **built** (21) |
| A button that stays down, or fires fast | Delta's Hold Button, "turbo" in most others | **built** (22) |
| Pictures of the game | A screenshot in all of them; a photo mode only in the games of today | **built** (23) |
| How long was it played | Steam and consoles; few emulators | **built** (24) |
| Backups made by themselves, swapping saves | Delta | in the app since round 1 |
| Shaders, texture packs, mods | Dolphin, PPSSPP, RetroArch | looks, Sharper 2D, mods and the workshop; packs for games with one big file are still open |
| Save states, rewind | Nearly all | **open**, and the most asked for. See quick save below |
| Playing together | Dolphin and RetroArch over the internet, PPSSPP and touchHLE nearby | **open**, idea 10 |
| On the TV | Delta, over AirPlay | **open**, idea 9 |
| Cheats | Nearly all | **built** (25) in round 4: any number on the screen, without a list of codes |
| Achievements by the community | RetroAchievements in Delta, Dolphin, PPSSPP, RetroArch | not for these systems; the trophy room keeps the games' own |

| # | What | How it works, and its limits |
|---|---|---|
| 21 | **Slow motion and fast forward** | A quarter, half, twice and four times the speed. Everything in a game that reads the time or waits goes by one clock (`GuestClock.hpp`), so games, films, sounds and timers stay together; sounds get lower and higher with it. Fast forward goes no faster than the phone can run the game: it would skip instead (`SpeedGovernor`). Pictures that the display has no time for are run but not drawn (`beginsPicture` in `HostGL.cpp`), except in games that look at their own screen. A paused game, and one that starts, is at normal speed. A recording keeps every change of speed. A game that asks a server for the time notices |
| 22 | **A helping finger** | Holds one spot, or taps it ten times a second; the spot and the button's place are kept for each game (`PlayerTools.swift`). The game sees a finger like any other, so it does nothing in games that take a single one while the player's own is down |
| 23 | **Photo mode** | The picture is from the moment the controls were opened, as a paused game draws no new one. Looks, zoom, four shapes, two papers with a title (`PhotoPage.swift`); to Photos or to a friend. The camera can't be moved inside a 3D game: every game would need its own way |
| 24 | **Play diary** | The week, days in a row, the time for each game, and the year as a picture (`PlayDiary.swift`). A file on this phone, which the app sends nowhere, with a switch. It starts empty: nothing kept the time before |

## Round 4: change a number

Asked for by the owner on 2026-12-26: an easy way to change the coins, the lives, or any other number on the screen.

| # | What | How it works, and its limits |
|---|---|---|
| 25 | **Change a number** | The game waits, and the player taps the number in its picture (Vision reads it on the phone) or types it. Thousands of places in a game have a 350. Then the player spends a few and comes back with a round "123" button: only the places that went along are left, and those change. A changed number can be locked, changed again or put back |

How the engine finds it (`src/runtime/NumberFinder.*`):

- **Everywhere a game can keep a number.** Its memory, as whole numbers and fractions of each size, also behind a simple key
  (a number stored as `key` and `number XOR key`). And what lives on HydrogenVM's side: number objects, dictionaries, lists
  and settings of iOS, an Android game's preferences, and the fields and arrays of its Java classes.
- **As the screen shows it.** "12.5K" may be 12,512, "2.50" may be 250 cents, and "1:30" is 90 seconds.
- **While the game stands still.** The search runs on the game's own parked thread (`Process::whilePaused`), and only when
  every other thread of the game has come to rest: it stopped in the game's code, or it only waits (`src/runtime/Rest.hpp`).
  None is in the middle of changing a list, and none wakes up before the search is over. If one doesn't come to rest within
  two seconds, the page says "not ready yet". In Tiny Tower on the bench a search takes about 10 milliseconds.
- **Careful with what it writes.** Until the number has moved once, unlikely places stay as they are. A number that doesn't
  fit is refused with the largest one that does. Memory that the game gave back is never written to, not even when the
  same address is in use again for something else (`Heap::track`, and `GuestArena::track` for whole pages). One thing nobody
  tells: some games share out parts of a large piece by themselves. There, only the beginning of an object shows that it
  became something else. And a place in a list is a position: once the list is longer or shorter and another number stands
  there, the number counts as gone from it, for good. Found again, it can be changed again. (Another one that is just the
  same at that moment can't be told from it.)
- **Put back means as it was.** A setting that the player's change made is gone again, and a number that a game keeps as
  text gets its own text back, unless the game keeps it as a number by now. What is put back in a game's settings is saved
  right away. If a place doesn't take it, can't be read for now, can't keep it as it was, or can't be saved, the page says
  so, and the number stays on the list for another try. It is no longer locked then. The next try does only what is left:
  what is back is the game's again. A place that never took the player's number is left as it is.
- **What it can't do.** A Java game's boxed numbers and hash maps, and numbers that a game scrambles in a way of its own.
  Nor a total that a game adds up anew with every picture: the score in Angry Birds 1.0 is the sum of what the blocks, the
  pigs and the birds that are left gave (`updateScore` in its script). After "No, put it back" the page says so. The high
  score there is a number that lasts: it changes at once, brings three stars, and the game saves it.
  Many games draw a number only when it next changes, so the new one may show a little later; the page says so.
- **Not in a game that may use the internet.** Other people play there too. The page says so, and nothing is searched.
- **A report says it.** The log has a line for each change (the player's number and what kind of place has it, but not what
  the game had, nor what it calls its settings), and crash and problem reports say that numbers were changed, so
  that nobody hunts a bug that isn't one. A recording (`hvm run --record`) has them too. A replay can't repeat them: it
  says how many steps it left out. Benches from before this refuse such a recording; from now on, steps that a bench doesn't
  know are left out and counted.
- On the bench: `hvm run --numbers` (see `IPA_PLAYABILITY_LOOP.md`). Tests: `tests/runner/NumberTests.cpp`,
  `tools/tests/swift/NumberTests.swift` and three walks in `PlayerUITests.swift`.

Next steps: find a number that isn't shown (a life bar: "more than before", "less than before"), and keep a found place for
the next start.

## Round 5: what the phone said

The owner played on 2026-12-26 and sent nine logs. What was behind them:

| What happened | Why | Now |
|---|---|---|
| "Change a number" stopped the game, and sometimes the app; other games stopped with `std::bad_alloc` | A closed game's graphics contexts were never given back, so each game left less memory for the next. Reading the numbers in a picture of full size then took the rest, and so did a search that touched pages a game had never used | A game gives back all it had (`HostGL::processEnd`, checked by `hvm_gl_lifetime_tests`); the search leaves untouched pages alone; numbers are read one picture at a time, in a smaller one |
| iPad games in a quarter of the screen with a higher resolution | The game sets its viewport before its framebuffer has the screen's buffer, or copies its screen, and the factor wasn't applied | `LargerPictureTests.cpp` |
| Goat Simulator at 20 pictures a second with "Enhance for me", and its controls off the screen | It drew nine times as many pixels as the game asks for, and "Fill the screen" cut off the edge | "Enhance for me" was made again, see 15. A picture grows only as far as the display has a use for: 1136x640 to twice its size, not to three times |
| Fast forward did nothing in slow games | The governor held every game that comes to fewer than 48 steps a second at normal speed | Up to twice the speed longer steps are fine, and unseen pictures aren't drawn |
| Four times the speed became 1.85x by itself, in every game that runs well | The governor wanted 48 steps in each second of the game: with 89 steps in a second of the phone that is 1.85x | 24 are enough for up to four times the speed, as on a phone of that time that ran the game at 24 pictures a second. The same phone gets 3.7x. A game that moves by the same distance in every step, whatever the clock says, gains less |
| A crash page after closing a game that was still busy | Its time to save was over | It is closed quietly. "Close now" appears after three seconds |
| A story game waits forever at the same place | Not proven without the game. Two threads pass a frame to and fro, and a signal could go to the wrong one | Semaphores wake in order, as iOS does; a freeze report has what the busy threads are doing |
| A game stops at "error loading the texture" | Not known: the log didn't say which file | Pictures that can't be opened are in the report by name |

What the owner wished for on top of that, all of it on this iPhone and without the internet:

| What | How it works, and its limits |
|---|---|
| **The museum finds more** | The engine looks inside a game's larger files (`src/runtime/museum/`): Unity's `.assets` and bundles, archives, sound banks, Supercell's `.sc`, and ordinary pictures and sounds that lie somewhere in a file of the game's own kind. What has a place of fixed size can be changed too, with bytes written over a copy of that file; pictures in packed bundles and in `.sc` can only be looked at. An `.sc` also says which figures lie on its textures and what they are called, so each of them hangs in the museum by itself. Unreal 3 and sounds in FMOD's Vorbis packing stay closed, and the museum says how many there are |
| **Remix with pictures, and from other games** | A figure trades places with others of about the same shape and size. A whole sheet stays where it is, or a game would show slices of it. With "From other games" they come from one game of the player's choice, or from any. The mod holds other games' art, so it can't be shared |
| **Save editor** | The numbers and switches in a save by name, grouped by what they are, with ideas such as 9,999 and "as it was" (`SaveValues.swift`, `ValueFile.swift`; property lists, JSON, XML, `.ini` and Java's preferences, also compressed ones). One without a name is found by playing on: the number that you see now, and the one that you see later. A backup is made before the first change, and nothing is written while the game is open or still closing |
| **Game tweaks** | Many games keep their rules in files: how hard a weapon hits, how long a shield lasts. The app finds these numbers by their names (`GameValues.swift`, `GameTweaks.swift`; the last word says what one is, so an "attack range" is a range and no damage) and makes a mod with them halved, doubled, mixed up or set one by one. A game that keeps them in its program, as Minecraft and most Unity games do, has nothing here to turn: that needs a recipe for that one version. What a price in real money is, or what it buys, is left out |
| **Clash of Clans 1.70 without its server** | The app keeps the village and hands it back, on this device (`src/runtime/offline/VillageOffline.cpp`). The game does all its sums itself, as it always did. Opponents are the villages that came with it, so there are no clans and no chat. [How it works](games/clash-of-clans-1.70.md) |
| **The look of iOS 6** | Glossy bars (`GlossBars.swift`), and grounds of cloth, wood and leather that the app works out by itself (`Surfaces.swift`): no picture of Apple's is in it. The controls over a running game are the blue glass of that time's messages (`GlossGlass.swift`), without the blur of the new system: that is work in every picture for the chip that the game draws with. The Home screen has wallpapers, or a photo of the player's. `UIDesignRequiresCompatibility` in `Info.plist` keeps iOS 26 from laying its glass over the bars. Apple says that iOS 27's SDK ignores that key, so before the app is built with it, the bars need a look |

Next steps: textures in packed bundles, Unreal 3, recipes for single games, and sharing tweaks as a small file.

## Round 6: change the game while it runs

The museum and the tweaks read a game's files. These look at the running game instead, so they also work where its files can't
be read. All of it stays on this iPhone.

| What | How it works, and its limits |
|---|---|
| **Catch pictures** | From the first look on, the engine remembers each picture that the game hands to the graphics chip, by a fingerprint of its pixels (`PictureCatcher.cpp`). The player's own one goes to the chip in its place, now and at every start. Pictures that a game changes all the time, or draws with its own program, can't be caught |
| **Remix codes** | Ten letters: the look, what is mixed, the number that chance starts from, a mark of the game and its version, and a check (`RemixCode.swift`). The friend's app makes the remix from the friend's own copy, so nothing of the game is shared. A remix with other games' art has no code |
| **Focused remix** | Match characters, scenery and other recognized roles by name, shape and size. Music and effects use separate pools. The workshop converts compatible formats and leaves unsupported assets alone. |
| **Captured textures** | Tap Add to museum in Catch pictures. The museum keeps up to 512 textures or 128 MB per game locally. Replacements made from the gallery apply on the next launch. |
| **Live game tweaks** | Open Game tweaks in the player controls. Tap a detected number or enter it, play until it changes, then confirm the new value. Choose Capture behavior, repeat the action and use the floating scope to review and adjust the change. Tweaks are offline only. |

Limits of live game tweaks

- **Enemies may share a line with the player.** Then a rule for "damage" holds for both. The page says so when it sees it.
- **Games that run scripts** (Lua, Flash) write every number with the same few lines, and some games hide theirs. There is no
  rule for those, and the page says that too.
- **A rule fits one version of one game.** After an update that changed the line it is off, and says why.
- **What a game loads isn't always told from what is earned.** Nothing counts before the first picture, and nothing that is much larger than what the rule was made with. A small saved number that a game loads later, with the very line that also adds, does count.
- **The game is slower while the hunt goes on.** Afterwards it isn't.
- **It isn't for purchases.** Nothing here looks at a price or a licence.

Earlier saved numeric tweaks remain available. Automated actions and cross-game rewards no longer run.

## Open ideas

| # | Idea | What the player gets | Size |
|---|---|---|---|
| 9 | **On the TV** | The game on the big screen, the phone as the controller | medium |
| 10 | **Two phones, one game** | Play against a friend in the same room, as in 2010 | big |

9. **On the TV.** Checked: the game's picture is a view of its own (`EmulatorScreen`), so it can move to a second
   screen. The finger is then no longer on the picture, so the phone has to show where it is; a real controller is
   better. AirPlay adds a delay. From iOS 27 an app has to ask for the second screen in a new way.
10. **Two phones, one game.** Checked: games that look for a nearby player are told that nobody is there
    (`NSNetServiceBrowser`, `GKSession`), and offline their messages never leave the phone. Apple's Network framework
    could carry them (Multipeer Connectivity, the older one for nearby devices, is being retired). Plain broadcasts
    need a special permission from Apple, so both ways in which games find each other have to be rebuilt. It takes
    two iPhones to test. It gets a switch of its own, off by default, that reaches only the other phone; "Allow
    internet" stays off.

## What to add, in order

| # | Feature | What the player gets | Effort | Seen in |
|---|---|---|---|---|
| 1 | **Automatic save backups** (built) | A session starts with a copy of the save if it changed; the last five are in Files & Saves | done | Delta makes backup save states by itself |
| 2 | **Mod loader** (first version built) | Add a `.zip`, switch it on, play; the original game and save stay as they were | steps 4 and 5 below are left | Dolphin (Riivolution) |
| 3 | **Mod maker's export** | "Copy this game's pictures and sounds to Files" to edit and re-import | 2 days, after 2 | PPSSPP saves textures while you play |
| 4 | **Speed control** (built) | Slow motion for hard parts, fast forward for grinding | done, see 21 | Most emulators |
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
- **Quick save.** `src/core/cpu/QuickSave.*` keeps a game's memory and registers. What is missing is everything that
  HydrogenVM keeps for the game: open files, threads that wait, sounds, and what the graphics chip holds. The one
  clock of round 3 is a step towards it: every time that a game can read comes from there, so there is one place that has
  to stand still (a paused game's clock still goes on).
- **Automatic backups** (built). `SaveBackup.automatic` runs before a session. It leaves out caches (but not
  an Android game's memory card, which is kept in the same folder), recordings and Android game data, keeps the
  last five, and never removes a backup the player made or renamed. Restoring one leaves alone whatever it
  left out; a backup the player made has the game's caches, and brings those back. A modded copy's own
  save gets them too, and has a Files & Saves page of its own, opened from the Mods page.
- **Upscaling with MetalFX** isn't needed any more: Sharper 2D (16) does it with FSR 1, on every iPhone that runs the app.
- **New achievements** need a list per game that someone has to write. Not worth it until the library is steady.
  Bringing back the ones the games already have is number 3 of the ten more ideas.

## Sources

For the comparison (read on 2026-12-26): [Delta](https://apps.apple.com/us/app/delta-game-emulator/id1048524688),
[PPSSPP 1.20](https://www.ppsspp.org/blog/1-20-release-announcement/),
[touchHLE's releases](https://github.com/touchHLE/touchHLE/releases),
[RetroArch](https://en.wikipedia.org/wiki/RetroArch) and
[Dolphin on Android](https://www.notebookcheck.net/Dolphin-Emulator-Android-update-adds-cross-platform-netplay-and-improved-rumble-amid-AI-attacks.1407268.0.html).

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

## Interaction traces

In Game tweaks, **Trace a counter** starts a search before you act. Try a nonzero ammunition count while offline. Choose the detected number, highlight just the digits, or type the starting value. Next draw a box around the control that fires the weapon. Tap it during play. The game pauses after the touch. If you typed the baseline or the new reading is ambiguous, enter the current value and tap **Narrow matches**.

Repeat on the same control until at most 16 candidate locations remain. **Watch the next action** checks which game instructions change those locations. Inspect the values and direction before saving a rule. Stop tracking to abandon the search. This can miss counters implemented by scripts, values calculated only for display and effects without a numeric counter. A match can also reflect a timer or another event that occurred during the action.

In an offline game open Game tweaks, choose Trace an interaction, and draw a box on the paused frame. Touch inside that box to play the action once. After release the player waits 600 ms, captures a second frame and pauses. The comparison looks across the screen so a hit near the center can affect a health counter in a corner. The results are candidates. Confirm a number by changing it again before adjusting its behavior. For a control without a counter, set up repeated taps or a hold at the captured point. The floating finger starts off. This works in screen coordinates and cannot follow an object that moves or infer its game code.

Focused Remix enables available swaps on selection. It checks names, folders, aspect ratios and up to 2,048 tiny RGBA previews per game, including individual atlas sprites. Untagged textures need a close visual match. Sound roles and duration guide selection. Conversions remain limited to supported formats. There is no guarantee that every asset will have a match.

The Home Screen keeps installed recent games in play order. Swipe between Import and Settings to reach older entries. Games already dropped by the earlier eight-entry list appear after you play them again.

Remix tries up to two other compatible sources when the first conversion fails and alternatives exist. The result lists successful texture and sound replacements against attempted matches. Images receiving only a filter are counted separately. If every attempted swap fails, the previous remix stays in place. Fixed assets and unmatched items are outside the attempted counts. A later mod can still override a remixed file.

## PR 639 device test guide

- On Home, drag to an icon or page dot. Long press a game to assign it to a named folder. Use the same name for more games. Search includes games inside folders. Check that the order survives relaunch.
- Open Game DNA to inspect the current installation, editable records, enabled pack matches and the last 100 local reports grouped by signature for that bundle. Doctor suggestions are based on report text. They are troubleshooting leads, not verified fixes.
- Time Machine makes a new player save from a checkpoint. Switch back in Players. It covers saved progress only. Game date controls the calendar separately.
- Open Game tweaks during offline play and select a tooltip or type the item name. Verify the file and change a single field. A trace can also suggest records whose property equals the observed change. Matches need confirmation. Hard-coded stats and dynamic objects without readable records need an engine adapter.
- In Focused Remix, compare a numbered animation with another sheet. Confirm the action and frame order and try a rotated frame. Studio compares installed changes to originals. Lock and reroll operate per file. Paste a shared same-game recipe into the code field. Recipes carry settings and relative filenames, never file contents.
- The museum uses the app’s standard pinstripes. Deep scan checks additional containers and tries platform image and audio readers. It runs automatically for empty results or reported unread resources. Enable collection for the game, then play and pause at different scenes. Inspect Captured textures and Sounds. The runtime collector saves individual buffered PCM effects and textures seen by the graphics engine. Streams, finished mixes, unvisited levels and unsupported formats may remain absent. No automatic level execution.
- Game Bridge is experimental. Both players opt in from Game tweaks on nearby devices. Host and join use encrypted Multipeer Connectivity. Confirm the displayed player and enable a trigger. Test a tap, a traced change and a return tap on the visiting orb. Only a one-byte event type crosses the link. Slowdown is optional and local. The orb bounces inside the viewport. Transferring real game entities, terrain and cameras still requires engine adapters.

## Classic Home and creative tools

- On iPhone, choose Classic Android in Settings. Search titles or package names, open Apps for the entire library and hold a game for details. Use the top-left grid to return to iPhone Home. On the Android host, swipe through recent games and open Apps for the alphabetical drawer. Launcher changes do not add game runtime support.
- Try a sandbox copy before experimenting. The sandbox separates save data. Game-wide settings and mods are shared. In Game tweaks, compare two readable items and verify the property name and numeric type before copying a value.
- In the museum, try picture similarity, animation previews, sound loops and a small loose Wavefront OBJ model. The model viewer shows wireframes. Focused Remix can limit swaps to selected categories.
- Pick a local visitor picture and preview a bounce in Game Bridge. Marked platforms stay fixed on the screen as the camera moves. Pictures stay on each phone.
- In Photo mode, hide controls to frame a shot and tap Show controls to return. The composition grid only appears in the preview.
