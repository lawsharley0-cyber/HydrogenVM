import SwiftUI

/// What changed for the player, newest first. Add an entry at the top with every update players get.
struct WhatsNew: Identifiable, Equatable {
    struct Item: Identifiable, Equatable { let icon: String; let title: String; let text: String; var id: String { title } }
    /// The day, as year-month-day; also remembers which updates were seen.
    let id: String
    let date: String
    let items: [Item]

    static let seenKey = "whatsNew.seen"

    static let all: [WhatsNew] = [
        WhatsNew(id: "2027-01-15", date: "All 44 test games start", items: [
            Item(icon: "sparkles", title: "Every test game gets going", text: "We test with 44 free Android games on a computer. On Android\u{2019}s own system all of them now start. Two of them then ask for data of their own, and big ones take a while to load."),
            Item(icon: "textformat", title: "Flutter and Go games", text: "Many newer games are made with Flutter, Go or Compose. They find their fonts, draw their screens and hear your taps now."),
            Item(icon: "iphone.radiowaves.left.and.right", title: "Vibration, copy and paste", text: "Games on Android\u{2019}s own system can vibrate, and you can copy a seed or a code from one and paste it again."),
            Item(icon: "externaldrive.fill.badge.checkmark", title: "Files read right", text: "Some games that read their saves through code of their own stopped with an error. They load now, whichever way you run them.")
        ]),
        WhatsNew(id: "2027-01-14", date: "Newer Android games", items: [
            Item(icon: "shippingbox", title: "Games from newer tools", text: "Games built for Android 6 to 8 store their code in a smaller form. HydrogenVM reads it now, so more of them get to start."),
            Item(icon: "ladybug", title: "An old crash is gone", text: "Games that run their rules in LuaJIT could jump to the wrong place and close. That mistake was HydrogenVM\u{2019}s, and it is fixed."),
            Item(icon: "speaker.wave.3", title: "Sound in newer games", text: "Games that mix their sound in decimals, as most newer ones do, can be heard.")
        ]),
        WhatsNew(id: "2027-01-13", date: "Games on real Android", items: [
            Item(icon: "cpu", title: "Two ways to run a game", text: "Your Android games can now run on Android\u{2019}s own system, built from its open source. In our test of 40 free games, 37 show a picture there and 29 on HydrogenVM\u{2019}s. If a game doesn\u{2019}t start, its next start tries the other one by itself. You can also choose: open the game\u{2019}s page and look for Runs on, under Fix a problem."),
            Item(icon: "externaldrive.fill.badge.checkmark", title: "The same save on both", text: "Change between them whenever you like. Your progress, backups and edited saves go along."),
            Item(icon: "wrench.and.screwdriver", title: "Fewer stops in big games", text: "Games in C++ that bring their own runtime can handle their own errors again instead of closing, and numbers they pass to Java arrive as they are.")
        ]),
        WhatsNew(id: "2027-01-12", date: "An Android tab", items: [
            Item(icon: "rectangle.split.2x1", title: "Android has its own tab now", text: "Tap Android next to iPhone in the library and Android starts, with all your Android games on its home screen. Its HydrogenVM icon leads back to their pages. Settings can turn this off."),
            Item(icon: "wrench.and.screwdriver", title: "Boot into Android works", text: "It stopped at \u{201C}Directory not empty\u{201D} on the iPhone. That is fixed, and nothing has to be deleted.")
        ]),
        WhatsNew(id: "2027-01-11", date: "A whole Android", items: [
            Item(icon: "house.fill", title: "Home keeps your game open", text: "Press Home in a game that you opened from Android and it waits where you left it. Tap its icon, or find it in Android\u{2019}s list of recent apps, and play on."),
            Item(icon: "bell.fill", title: "Status bar and notifications", text: "Android\u{2019}s own bar shows the time, your battery and what your games want to tell you. Pull it down, tap a message to open its game, or clear them all."),
            Item(icon: "keyboard", title: "Android\u{2019}s keyboard", text: "Tap any text field in Android\u{2019}s apps and the original keyboard slides up. It doesn\u{2019}t suggest words yet."),
            Item(icon: "square.grid.2x2.fill", title: "Widgets and wallpapers", text: "Put the clock widget on your home screen, and choose another of Android\u{2019}s wallpapers."),
            Item(icon: "gearshape.fill", title: "Android\u{2019}s Settings", text: "Wallpaper, size of the letters, keyboard, time and date. Only pages that really do something are there."),
            Item(icon: "alarm.fill", title: "Alarms that ring", text: "Set one in the Clock and it goes off while Android\u{2019}s home screen or one of its apps is open."),
            Item(icon: "arrow.uturn.backward", title: "The way back", text: "The HydrogenVM icon on Android\u{2019}s home screen takes you back to your library."),
        ]),
        WhatsNew(id: "2027-01-10", date: "Boot into Android", items: [
            Item(icon: "power", title: "Android\u{2019}s own home screen", text: "Choose Boot into Android in Settings, or Boot Android in the app drawer. This is Android 4 itself, built from its open source: your Android games are on it, next to the real Calculator and Clock. Close a game and you are back on the home screen."),
            Item(icon: "play.fill", title: "Or just play", text: "Nothing changes for games that you start from the library. Android only loads when you ask for it."),
            Item(icon: "hammer", title: "Still growing", text: "Its notifications, settings and other apps come next. It can\u{2019}t take phone calls or texts: iOS lets no app do that.")
        ]),
        WhatsNew(id: "2027-01-09", date: "Like the originals", items: [
            Item(icon: "tornado", title: "Corruption Mode", text: "Break a game on purpose, as in the corruption videos: stretched shapes, swapped pictures, wrong colors and broken sound. Switch it on from a game\u{2019}s page, choose how wild it gets, and share the seed so that a friend sees the same mess. It plays on a copy of your save."),
            Item(icon: "square.grid.3x3.fill", title: "Two real home screens", text: "iOS 6 and Android 4 are built again from the ground up, much closer to the phones of 2012. Android has its original icons and eleven of its wallpapers. Pull down from the top, open the drawer, swipe a recent game away."),
            Item(icon: "speaker.wave.2", title: "Android\u{2019}s own sounds", text: "The made-up theme sounds are gone. The Android look plays Android\u{2019}s own clicks; you can switch them off in Settings under Home screen. Pick one of its alarms, ringtones or notification sounds there, too."),
            Item(icon: "square.stack.3d.up", title: "More Android games start", text: "Timers, background work and lists now behave as games expect. Many still don\u{2019}t start; that is what comes next.")
        ]),
        WhatsNew(id: "2027-01-08", date: "Follow a game action", items: [
            Item(icon: "scope", title: "Trace a counter", text: "Open Game tweaks offline. Highlight a number or enter its value, then mark the spot you tap. Repeat the action to narrow the results. Review any matches before saving a rule."),
            Item(icon: "gearshape", title: "Android Settings", text: "Classic Android now carries its dark panels and blue accents into Settings."),
            Item(icon: "square.stack.3d.up", title: "Older apps and graphics", text: "This build supports more startup calls and adds software rendering for overlapping surfaces, packed positions and screen copies.")
        ]),
        WhatsNew(id: "2027-01-07", date: "Two ways home", items: [
            Item(icon: "square.grid.3x3.fill", title: "Classic Android", text: "Pick Classic Android in Settings for a blue Home screen with search, recent games and an Apps drawer. Hold a game for details."),
            Item(icon: "magnifyingglass", title: "Explore the museum", text: "Find similar pictures, preview animation frames, loop sounds and rotate supported OBJ models."),
            Item(icon: "scope", title: "Compare items", text: "Inspect two items in Game tweaks and copy matching properties. Try changes in a separate sandbox save."),
            Item(icon: "person.crop.square", title: "Game Bridge visitors", text: "Choose a visitor picture in the museum, mark a platform and try a bounce on your screen."),
            Item(icon: "grid", title: "Photo composition", text: "Turn on a framing grid or hide the controls. Guides stay out of saved photos.")
        ]),
        WhatsNew(id: "2027-01-06", date: "Explore your games", items: [
            Item(icon: "scope", title: "Inspect an item", text: "Select a tooltip in Game tweaks or search by name. Check matching properties before making a mod."),
            Item(icon: "rectangle.stack", title: "Remix Studio", text: "Focused remixes keep numbered sprite frames together. Compare results, lock files and reroll individual matches."),
            Item(icon: "waveform", title: "Asset discovery", text: "In the museum, try Deep scan or turn on collection. Play through a level and pause to save loaded textures. Individual sound clips are collected as they play."),
            Item(icon: "clock.arrow.circlepath", title: "Time Machine", text: "Start a new save from an earlier checkpoint. The calendar setting is now called Game date."),
            Item(icon: "bolt.circle", title: "Try Game Bridge", text: "Open Game tweaks on two nearby phones. Host on one and join from the other to exchange live pulses."),
            Item(icon: "folder", title: "Organize Home", text: "Drag games between icons or onto page dots. Hold a game to move it to a folder. Open Game DNA for compatibility advice.")
        ]),
        WhatsNew(id: "2027-01-05", date: "Trace an interaction", items: [
            Item(icon: "viewfinder", title: "Trace an object", text: "Open Game tweaks while playing offline. Mark an area, touch the object and review changes. Use the floating finger to hold or repeat the touch."),
            Item(icon: "shuffle", title: "Closer matches", text: "Focused Remix switches on available swaps. It compares texture previews, names and shapes, and looks for similar sounds by purpose and length. Failed conversions try other matches. The results show how many swaps worked."),
            Item(icon: "clock", title: "All your recent games", text: "Swipe between Import and Settings to find games you played. The book by the page dots opens your Play Diary.")
        ]),
        WhatsNew(id: "2027-01-04", date: "Make the game yours", items: [
            Item(icon: "square.grid.2x2", title: "A glass dock", text: "Open the diary, import games, play recent games or open Settings from the dock. Tap the magnifying glass by the page dots to search."),
            Item(icon: "shuffle", title: "Focused remix", text: "Try swapping characters with characters and songs with songs. Choose Random for a surprise."),
            Item(icon: "photo.stack", title: "Captured textures", text: "Open Catch pictures during play and tap Add to museum. You can revisit those textures even when the museum cannot open the original game files."),
            Item(icon: "scope", title: "Live game tweaks", text: "Choose Game tweaks in the controls. Find a number, watch it change, then adjust how much you gain or lose. This replaces My rules. Cross-game gifts have been retired."),
        ]),
        WhatsNew(id: "2027-01-03", date: "Improvement packs", items: [
            Item(icon: "shippingbox", title: "Community improvement packs", text: "Open a community pack in Settings to preview rendering, resolution and control changes for your games. You can roll back at any time."),
        ]),
        WhatsNew(id: "2027-01-02", date: "Home screen", items: [
            Item(icon: "square.grid.3x3.fill", title: "Swipe between pages", text: "Each page holds 20 games. Use the glass dock to import games, open your diary, play recent games or change settings. The black bar shows the time, connection and battery."),
        ]),
        WhatsNew(id: "2027-01-01", date: "Christmas 2026, part eight", items: [
            Item(icon: "house.lodge", title: "Clash of Clans 1.70 starts", text: "It stopped before it reached its village. Now it goes in, without the internet."),
            Item(icon: "crown", title: "Clash Royale gets past its first battle", text: "The offline version crashed at every start after you had left the first training battle. You don\u{2019}t have to build it again, and your save stays."),
        ]),
        WhatsNew(id: "2026-12-31", date: "Christmas 2026, part seven", items: [
            Item(icon: "photo.on.rectangle.angled", title: "Catch pictures", text: "Play until you see something you want to change, open the controls and tap \u{201C}Catch pictures\u{201D}. Everything the game has drawn is there: tap one, and put in a photo or another picture of the game. It works in games that the museum can\u{2019}t open, too."),
            Item(icon: "keyboard", title: "Remix codes", text: "Ten letters say how your remix was made. A friend with the same version of the game types them in, and plays the very same one."),
        ]),
        WhatsNew(id: "2026-12-30", date: "Christmas 2026, part six", items: [
            Item(icon: "square.grid.3x3.fill", title: "The look of 2012", text: "Glossy bars, linen, wood and felt, as on the phones that these games were made for, and blue glass for the controls over a game. Rain or a night sky behind your games? Choose a wallpaper in Settings, or take a photo of yours."),
            Item(icon: "building.columns", title: "A bigger museum", text: "It now looks inside the large files that many games pack their pictures and sounds into, and into Unity games too."),
            Item(icon: "shuffle", title: "Remix with everything", text: "Mix up the pictures as well as the sounds, or bring in those of your other games: one you choose, or a surprise."),
            Item(icon: "pencil.and.list.clipboard", title: "Save editor", text: "Coins, lives and levels by name: tap one, and choose what it should be. Can\u{2019}t find it? Tell the app the number you see, play on a little, and tell it again. Your save is backed up first."),
            Item(icon: "slider.horizontal.below.rectangle", title: "Game tweaks", text: "Stronger weapons, longer shields, or all of it mixed up, in games that keep these numbers in files that can be read. It is a mod, so you can switch it off."),
            Item(icon: "hammer.fill", title: "The mod creator", text: "The museum, Remix and the tweaks are together now, on the page of each game. What you make there is a mod: switch it on and off as you like."),
            Item(icon: "forward.fill", title: "Closer to four times", text: "Fast forward no longer gives up so early. Games that run well get much nearer to 4\u{D7} now."),
            Item(icon: "flag.fill", title: "Clash of Clans is back", text: "Version 1.70 needed a server that is long gone. Now the app keeps your village: build, train, beat the goblins, and look for a match. You fight the villages that came with the game, since nobody else is there."),
        ]),
        WhatsNew(id: "2026-12-29", date: "Christmas 2026, part five", items: [
            Item(icon: "memorychip", title: "More room for games", text: "A game that you closed gives all its memory back now. Before, the third or fourth game of an evening could stop for no reason, and \u{201C}Change a number\u{201D} most of all."),
            Item(icon: "sparkles", title: "Enhance for me, made again", text: "Speed comes first. You get a sharp picture right away, and after a good round the app asks if you want more: 60 pictures a second, an even sharper one, or the whole screen. Didn\u{2019}t like it? It goes back."),
            Item(icon: "ipad", title: "iPad games fill the screen", text: "With a higher resolution some of them were drawn in a corner. No more."),
            Item(icon: "forward", title: "Faster fast forward", text: "The app no longer draws pictures that go by too fast to be seen, and slow games speed up too."),
            Item(icon: "xmark.circle", title: "Closing means closing", text: "A game that takes long to save is no longer reported as a crash. If you don\u{2019}t want to wait for it, tap \u{201C}Close now\u{201D}."),
            Item(icon: "shuffle", title: "Kinder mixed-up sounds", text: "Remix swaps a sound with one that is about as long, so a footstep stays short."),
        ]),
        WhatsNew(id: "2026-12-28", date: "Christmas 2026, part four", items: [
            Item(icon: "textformat.123", title: "Change a number", text: "350 coins? Make it 9,999. While you play, open the controls and tap \u{201C}Change a number\u{201D}. Tap the number in the picture, spend a few coins, tell the app what it says then, and type what you want."),
            Item(icon: "lock", title: "Keep it that way", text: "Lock a number, and the game can\u{2019}t take anything off it: lives that never run out. Or put it back as it was."),
        ]),
        WhatsNew(id: "2026-12-27", date: "Christmas 2026, part three", items: [
            Item(icon: "gauge.with.needle", title: "Slow motion and fast forward", text: "Play a hard part at half the speed, or get through a long wait four times as fast. A round button over the game switches, or works for as long as you hold it."),
            Item(icon: "hand.tap", title: "A helping finger", text: "It holds one spot of the game for you, or taps it ten times a second. For games that want more fingers than you can spare."),
            Item(icon: "camera", title: "Photo mode", text: "Open the controls at the right moment, and tap the camera. Pick a look, choose a part, print it as an instant photo or a postcard."),
            Item(icon: "chart.bar", title: "Play diary", text: "What you played this week, how many days in a row, and your year in games as a picture to share. The app sends it nowhere."),
            Item(icon: "slider.horizontal.3", title: "Tidier controls", text: "While you play, the controls are on four pages: Play, Picture, Sound and More."),
        ]),
        WhatsNew(id: "2026-12-26", date: "Christmas 2026, part two", items: [
            Item(icon: "building.columns", title: "Game museum", text: "All pictures, figures, sounds and songs of a game, to look at and listen to. It is on the game\u{2019}s page."),
            Item(icon: "hammer", title: "Mod workshop", text: "Tap a figure in the museum and put in your own photo, or record a sound yourself. It becomes a mod that you can switch off."),
            Item(icon: "shuffle", title: "Remix", text: "Night, comic, big pixels, all sounds mixed up: the app makes the mod for you."),
            Item(icon: "sparkles", title: "Enhance for me", text: "One tap, then just play. The app finds the best picture that this iPhone draws smoothly."),
            Item(icon: "wand.and.stars", title: "Sharper 2D and looks", text: "Crisp edges for games drawn for small screens. Old TV, comic, strong colors, and three looks that help if you mix up colors."),
        ]),
        WhatsNew(id: "2026-12-25", date: "Christmas 2026", items: [
            Item(icon: "person.2", title: "Who plays?", text: "Everyone gets a save of their own in the same game. Or copy yours, and try something without a risk."),
            Item(icon: "square.and.arrow.up", title: "Swap saves", text: "Share a backup, and open one that a friend sent. Yours is backed up first."),
            Item(icon: "icloud", title: "Backups that last", text: "Choose a folder in Settings, in iCloud Drive for example. It gets a copy of every backup. And each backup now shows where you were in the game."),
            Item(icon: "calendar", title: "Time machine", text: "Pick the day that a game sees: Christmas levels in July, or a day in 2012."),
            Item(icon: "trophy", title: "Trophies", text: "Your achievements and high scores on one page, kept on this iPhone. Switch it on for a game, under Trophies."),
            Item(icon: "iphone.radiowaves.left.and.right", title: "Feel the game", text: "The phone buzzes when a game wants it to, and so does a controller that can."),
            Item(icon: "iphone.gen1", title: "Old phone look", text: "Play inside an early phone, with fine pixels and a round button that pauses."),
            Item(icon: "globe", title: "Language and iPad version", text: "Many games bring other languages, and some a whole iPad version. You find both on the game\u{2019}s page."),
            Item(icon: "music.note", title: "Your music, the game\u{2019}s sounds", text: "Music and effects have a slider each while you play. If you listen to your own music, a game can leave its music out."),
            Item(icon: "record.circle", title: "Save that!", text: "One tap keeps the last 15 seconds as a video in Photos. Switch it on in Settings."),
        ]),
        WhatsNew(id: "2026-12-22", date: "December 2026", items: [
            Item(icon: "paintbrush", title: "Mods", text: "Give a game new pictures, sounds or levels from a .zip. Your game and your save stay as they were."),
            Item(icon: "clock.arrow.circlepath", title: "Automatic backups", text: "When a game starts, its save is copied first. Go back any time from Files & Saves."),
            Item(icon: "arrow.down.app", title: "Safer updates", text: "A game\u{2019}s save stays where it is while the game is updated. Before, an Android update that came with its own data file could remove it."),
            Item(icon: "folder", title: "A new Files screen", text: "Backups first, then your saves. Search, sort, select several files, and share a backup."),
            Item(icon: "square.grid.2x2", title: "A simpler app", text: "Two tabs, Library and Settings, and one page for each game."),
            Item(icon: "gamecontroller", title: "More games run", text: "Hundreds of system functions were added, so fewer games stop with \u{201C}Missing function\u{201D}. Random levels now come out as on a real phone."),
        ]),
    ]

    /// Shown by itself once after an update, and never on a first install: nothing is new then.
    static func shouldShow(seen: String, hasGames: Bool) -> Bool { hasGames && seen < (all.first?.id ?? "") }
}

struct WhatsNewView: View {
    var body: some View {
        List {
            ForEach(WhatsNew.all) { update in
                GlossSection(update.date) {
                    ForEach(update.items) { item in
                        Label {
                            VStack(alignment: .leading, spacing: 3) {
                                Text(item.title).foregroundStyle(Gloss.ink)
                                Text(item.text).font(.old(14)).foregroundStyle(Gloss.inkSoft)
                            }
                        } icon: { Image(systemName: item.icon).foregroundStyle(Gloss.link) }
                        .padding(.vertical, 4)
                        .accessibilityElement(children: .combine)
                    }
                }
                .listRowBackground(Gloss.card)
            }
        }
        .glossList()
        .navigationTitle("What's New")
        .navigationBarTitleDisplayMode(.inline)
    }
}

/// `WhatsNewView` by itself after an update.
struct WhatsNewSheet: View {
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        NavigationStack {
            WhatsNewView().toolbar { ToolbarItem(placement: .confirmationAction) { Button("Done") { dismiss() }.barButton(.done) } }
        }
    }
}
