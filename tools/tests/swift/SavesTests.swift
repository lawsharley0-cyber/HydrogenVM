import Foundation

/// The bridge to the engine has the real one.
enum HVMLogLevel { case error, stderr, warning, debug, stdout, info }

/// Saves of more than one player, saves as a file to give away, copies in a folder outside the app, pictures in backups, and
/// saves that a game moved elsewhere. Needs no phone.
@main
struct SavesTests {
    nonisolated(unsafe) static var checks = 0

    static func check(_ condition: Bool, _ message: String) {
        checks += 1
        if !condition { print("FAILED: \(message)"); exit(1) }
    }
    static func trouble(_ work: () throws -> Void) -> Error? {
        do { try work(); return nil } catch { return error }
    }

    static var fm: FileManager { .default }
    static let top = fm.temporaryDirectory.appendingPathComponent("hvm-saves-\(UUID().uuidString)", isDirectory: true)

    static func put(_ text: String, _ url: URL, age: TimeInterval? = nil) throws {
        try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data(text.utf8).write(to: url)
        if let age { try fm.setAttributes([.modificationDate: Date(timeIntervalSinceNow: -age)], ofItemAtPath: url.path) }
    }
    static func text(_ url: URL) -> String? { try? String(contentsOf: url, encoding: .utf8) }
    static func link(_ url: URL, to target: String) throws {
        try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try fm.createSymbolicLink(atPath: url.path, withDestinationPath: target)
    }
    static func isThere(_ url: URL) -> Bool { (try? fm.attributesOfItem(atPath: url.path)) != nil }
    /// Every file, folder and link below a folder, with what is in it.
    static func all(_ folder: URL) -> [String: String] {
        var found: [String: String] = [:]
        FolderWalk.files(below: folder, of: [.typeRegular, .typeDirectory, .typeSymbolicLink]) { path, facts in
            let url = folder.appendingPathComponent(path)
            found[path] = switch facts[.type] as? FileAttributeType {
            case .typeDirectory?: "folder"
            case .typeSymbolicLink?: "-> " + ((try? fm.destinationOfSymbolicLink(atPath: url.path)) ?? "?")
            default: (try? Data(contentsOf: url))?.base64EncodedString() ?? "?"
            }
        }
        return found
    }
    static func game(_ name: String) -> GameSave {
        let home = top.appendingPathComponent(name + "/home", isDirectory: true), kept = top.appendingPathComponent(name + "/kept", isDirectory: true)
        return GameSave(home: home, backups: home.appendingPathComponent("SaveBackups"), automatic: kept.appendingPathComponent("AutomaticBackups"))
    }

    static func main() throws {
        try fm.createDirectory(at: top, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: top) }
        try movedSaves()
        try lastSaved()
        try pictures()
        try players()
        let base = game("timeline")
        let saves = PlayerSaves(first: base, folder: top.appendingPathComponent("timeline/kept/Saves"))
        let original = base.home.appendingPathComponent("Documents/score")
        try put("10", original)
        let checkpoint = try SaveBackup.create(of: base)
        try put("20", original)
        let branch = try saves.branch("Second try", at: checkpoint)
        check(saves.current == branch && text(branch.save.home.appendingPathComponent("Documents/score")) == "10" && text(original) == "20", "branch loads checkpoint without overwriting newer progress")
        try zipFiles()
        try packages()
        try strangers()
        try copies()
        print("save tests passed: \(checks) checks")
    }

    // MARK: A game that keeps its save in another of its folders

    static func movedSaves() throws {
        for (name, linked, target) in [("the Library", "Library", "Data/Library"), ("a folder of it", "Library/Application Support", "../Data/support"),
                                       ("one file", "Documents/game.sav", "../Data/game.sav"), ("by a full path", "Library", "/Data/Library")] {
            let save = game("moved " + name), home = save.home
            let isFull = target.hasPrefix("/"), real = home.appendingPathComponent(target.replacingOccurrences(of: "../", with: "").trimmingCharacters(in: ["/"]))
            let file = linked.hasSuffix(".sav") ? real : real.appendingPathComponent("progress.sav")
            func level(_ text: String) throws { try put(text, file) }
            try level("level 1")
            for folder in ["Documents", "Library", "tmp"] where folder != linked { try fm.createDirectory(at: home.appendingPathComponent(folder), withIntermediateDirectories: true) }
            try link(home.appendingPathComponent(linked), to: isFull ? home.path + target : target)
            try put("program", home.appendingPathComponent("Game.app/Game"))
            try put("caches", home.appendingPathComponent("Unlinked/file"))

            let shown = SaveCatalog.scan(home: home)
            check(shown.count == 1 && shown[0].item.url.lastPathComponent == file.lastPathComponent && shown[0].folder == (linked.hasSuffix(".sav") ? "Documents" : linked),
                  "\(name): the save is in the list, where the game's link is (\(shown.map(\.folder)))")
            let backup = try SaveBackup.create(of: save), copied = try SaveBackup.automatic(of: save)
            check(try copied != nil && SaveBackup.automatic(of: save) == nil, "\(name): an automatic backup is made once")
            check(!isThere(backup.url.appendingPathComponent("Unlinked")) && !isThere(backup.url.appendingPathComponent("Game.app")), "\(name): nothing but the save is in a backup")
            try level("level 2, which is longer")
            check(try SaveBackup.automatic(of: save) != nil, "\(name): and again when that save has changed")
            for backup in [backup, copied!] {
                try level("level 3")
                try backup.restore(to: save)
                check(text(file) == "level 1", "\(name): what is in a backup is what the game had")
                let through = home.appendingPathComponent(linked.hasSuffix(".sav") ? linked : linked + "/progress.sav")
                check(text(through) == "level 1" && isThere(home.appendingPathComponent(linked)), "\(name): and the game finds it through its link")
                // Written through the link in the backup, as a game does. It must not reach the one that is played.
                let own = backup.url.appendingPathComponent(linked.hasSuffix(".sav") ? linked : linked + "/progress.sav")
                check(text(own) == "level 1" && own.resolvingSymlinksInPath().path.hasPrefix(backup.url.resolvingSymlinksInPath().path + "/"), "\(name): the backup's link stays in the backup")
            }
            let before = SaveBackup.all(of: save).filter { $0.name == "Before a restore" }
            check(before.count == 2 && text(before[0].url.appendingPathComponent(FolderWalk.path(of: file, below: home)!)) == "level 3", "\(name): what a restore replaced is a backup too")
            try SaveSnapshotStore.reset(home: home)
            check(!isThere(file) && SaveCatalog.scan(home: home).isEmpty, "\(name): Reset clears it")
            check(text(home.appendingPathComponent("Game.app/Game")) == "program" && text(home.appendingPathComponent("Unlinked/file")) == "caches" && SaveBackup.all(of: save).count == 5,
                  "\(name): and nothing else")
            try backup.restore(to: save)
            check(text(file) == "level 1", "\(name): a backup brings it back after that")
        }

        // Links that must not be followed: to the backups, the program, out of the game's folder, to the home itself.
        let save = game("traps"), home = save.home, other = top.appendingPathComponent("other game/Documents")
        try put("theirs", other.appendingPathComponent("theirs.sav"))
        try put("mine", home.appendingPathComponent("Documents/mine.sav"))
        try put("program", home.appendingPathComponent("Game.app/Game"))
        try fm.createDirectory(at: home.appendingPathComponent("Library"), withIntermediateDirectories: true)
        let first = try SaveBackup.create(of: save)
        for (name, target) in [("backups", "../SaveBackups"), ("in small letters", "../savebackups"), ("program", "../Game.app"), ("binary", "../Game.app/Game"), ("other", other.path), ("up", ".."), ("self", "self"), ("nothing", "../nowhere")] {
            try link(home.appendingPathComponent("Documents/" + name), to: target)
        }
        check(SaveSnapshotStore.movedPlaces(in: home).isEmpty, "no link leads to the backups, the program, another game or the whole home")
        let second = try SaveBackup.create(of: save), copy = all(second.url)
        check(!copy.keys.contains { $0.contains("SaveBackups/") || $0.contains("Game.app/") || $0.contains("theirs") }, "so none of that is in a backup")
        try first.restore(to: save)
        try second.restore(to: save)
        try SaveSnapshotStore.reset(home: home)
        check(text(other.appendingPathComponent("theirs.sav")) == "theirs" && text(home.appendingPathComponent("Game.app/Game")) == "program" && SaveBackup.all(of: save).count == 4,
              "and a restore and Reset leave it alone")

        // A Library that is in the Documents.
        let within = game("moved into the Documents"), there = within.home.appendingPathComponent("Documents/all/Library/a.sav")
        try put("1", there)
        try link(within.home.appendingPathComponent("Library"), to: "Documents/all/Library")
        try put("cache", within.home.appendingPathComponent("Library/Caches/c.dat"))
        for backup in try [SaveBackup.create(of: within), SaveBackup.automatic(of: within)!] {
            try put("2", there)
            check(trouble { try backup.restore(to: within) } == nil && text(there) == "1" && text(within.home.appendingPathComponent("Library/a.sav")) == "1" && text(within.home.appendingPathComponent("Library/Caches/c.dat")) == "cache",
                  "a Library that the game keeps in its Documents comes back, too")
        }

        // The backup is from before the game moved its save, and the other way round.
        let late = game("moved later"), sav = late.home.appendingPathComponent("Library/a.sav")
        try put("early", sav)
        try fm.createDirectory(at: late.home.appendingPathComponent("Documents"), withIntermediateDirectories: true)
        let unmoved = try SaveBackup.create(of: late)
        try fm.createDirectory(at: late.home.appendingPathComponent("Data"), withIntermediateDirectories: true)
        try fm.moveItem(at: late.home.appendingPathComponent("Library"), to: late.home.appendingPathComponent("Data/Library"))
        try link(late.home.appendingPathComponent("Library"), to: "Data/Library")
        try put("late", sav)
        let moved = try SaveBackup.create(of: late)
        try unmoved.restore(to: late)
        check(text(sav) == "early" && (try? fm.destinationOfSymbolicLink(atPath: late.home.appendingPathComponent("Library").path)) == nil && !isThere(late.home.appendingPathComponent("Data/Library/a.sav")),
              "a backup from before the move puts the save back where it was")
        try moved.restore(to: late)
        check(text(sav) == "late" && text(late.home.appendingPathComponent("Data/Library/a.sav")) == "late", "and a later one where it is now")
        // Caches that are in the moved Library are no save either.
        try put("cache", late.home.appendingPathComponent("Library/Caches/c.dat"))
        let last = try SaveBackup.automatic(of: late)!
        check(!isThere(last.url.appendingPathComponent("Data/Library/Caches/c.dat")) && isThere(last.url.appendingPathComponent("Data/Library/a.sav")), "caches in a moved Library are in no automatic backup")
        try put("late 2", sav)
        try last.restore(to: late)
        check(text(sav) == "late" && text(late.home.appendingPathComponent("Library/Caches/c.dat")) == "cache", "and stay when it is put back")

        // The caches themselves are elsewhere, and so is a folder that the save and the caches share.
        let cached = game("moved caches"), place = cached.home, big = place.appendingPathComponent("Data/caches/c.dat"), shared = place.appendingPathComponent("Data/shared/s.sav")
        try put("save", place.appendingPathComponent("Documents/a.sav"))
        try put("cache", big)
        try put("shared", shared)
        try link(place.appendingPathComponent("Library/Caches"), to: "../Data/caches")
        try link(place.appendingPathComponent("Documents/shared"), to: "../Data/shared")
        try link(big.deletingLastPathComponent().appendingPathComponent("shared"), to: "../shared")
        let pictures = place.appendingPathComponent("Data/pictures/p.dat")
        try put("picture", pictures)
        try link(big.deletingLastPathComponent().appendingPathComponent("pictures"), to: "../pictures")
        let small = try SaveBackup.automatic(of: cached)!
        check(!all(small.url).keys.contains { $0.hasPrefix("Data/caches/") || $0.hasPrefix("Data/pictures") } && text(small.url.appendingPathComponent("Data/shared/s.sav")) == "shared", "moved caches are in no automatic backup, but what the save links to is")
        try put("a cache that is longer now", big)
        try put("a picture that is longer now", pictures)
        check(try SaveBackup.automatic(of: cached) == nil, "nor do they ask for a new one")
        try put("save 2", place.appendingPathComponent("Documents/a.sav"))
        try put("shared 2", shared)
        try small.restore(to: cached)
        check(text(place.appendingPathComponent("Documents/a.sav")) == "save" && text(shared) == "shared" && text(place.appendingPathComponent("Library/Caches/c.dat")) == "a cache that is longer now"
              && text(place.appendingPathComponent("Library/Caches/pictures/p.dat")) == "a picture that is longer now",
              "and a restore leaves them where they are")
        // The same for an Android game's data, which no backup has.
        let packs = game("moved packs"), pack = packs.home.appendingPathComponent("Data/packs/one.obb")
        try put("save", packs.home.appendingPathComponent("Documents/a.sav"))
        try fm.createDirectory(at: packs.home.appendingPathComponent("Library"), withIntermediateDirectories: true)
        try put("pack", pack)
        try link(packs.home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x"), to: "../../../../../Data/packs")
        let full = try SaveBackup.create(of: packs)
        check(!all(full.url).keys.contains { $0.hasPrefix("Data") }, "game data that the game moved is in no backup")
        try full.restore(to: packs)
        check(text(pack) == "pack" && text(packs.home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/one.obb")) == "pack", "and a restore leaves that where it is, too")
    }

    // MARK: "Saved 2 minutes ago"

    static func lastSaved() throws {
        let now = Date(), home = game("times").home
        func shown() -> String? { SaveCatalog.savedText(SaveCatalog.lastSaved(in: SaveCatalog.scan(home: home), now: now), now: now) }
        func hasSave() -> Bool { SaveCatalog.hasSave(in: SaveCatalog.scan(home: home)) }
        check(shown() == nil, "a game that never saved says nothing")
        try put("x", home.appendingPathComponent("Library/hvm-keychain.plist"), age: 1)
        check(shown() == nil && !hasSave(), "nor one that only has the emulator's own files")
        // From a phone whose clock was ahead: nothing to say about when, but a save.
        try put("x", home.appendingPathComponent("Documents/future.sav"), age: -86_400)
        check(shown() == nil && hasSave(), "a save of tomorrow is one")
        try put("x", home.appendingPathComponent("Documents/a.sav"), age: 3 * 86_400 + 5)
        check(shown() == "Saved 3 days ago", "the time of a save")
        try put("x", home.appendingPathComponent("Library/Preferences/p.plist"), age: 125)
        check(shown() == "Saved 2 minutes ago", "the newest counts, also if it is a setting")
        try put("x", home.appendingPathComponent("Library/Caches/c.dat"), age: 1)
        check(shown() == "Saved 2 minutes ago", "caches don't count, and a date in the future says nothing")
        let words: [(TimeInterval, String)] = [(-30, "just now"), (59, "just now"), (60, "1 minute ago"), (3599, "59 minutes ago"), (3600, "1 hour ago"), (86_399, "23 hours ago"),
            (86_400, "1 day ago"), (29 * 86_400, "29 days ago"), (30 * 86_400, "1 month ago"), (364 * 86_400, "12 months ago"), (366 * 86_400, "1 year ago"), (800 * 86_400, "2 years ago")]
        for (age, expected) in words { check(SaveCatalog.savedText(now.addingTimeInterval(-age), now: now) == "Saved " + expected, "\(age) seconds are \"\(expected)\"") }
    }

    // MARK: A picture of the game goes with its save

    static func pictures() throws {
        let save = game("pictures"), sav = save.home.appendingPathComponent("Documents/a.sav")
        try put("1", sav)
        try fm.createDirectory(at: save.home.appendingPathComponent("Library"), withIntermediateDirectories: true)
        let without = try SaveBackup.create(of: save)
        try put("picture 1", save.picture)
        let one = try SaveBackup.create(of: save), automatic = try SaveBackup.automatic(of: save)!
        try put("2", sav)
        try put("picture 2", save.picture)
        check(!isThere(without.picture) && text(one.picture) == "picture 1" && text(automatic.picture) == "picture 1", "a backup has the picture of its time, if there was one")
        try one.restore(to: save)
        check(text(save.picture) == "picture 1" && text(SaveBackup.all(of: save).first { $0.name == "Before a restore" }!.picture) == "picture 2", "which comes back with it")
        check(!all(save.home).keys.contains { !$0.hasPrefix("SaveBackups") && $0.contains("picture") }, "and is never among the game's files")
        try without.restore(to: save)
        check(!isThere(save.picture), "a backup without one leaves none that shows something else")
        try put("picture 3", save.picture)
        try put("scores", save.trophies)
        try put("{}", save.numberSearch)
        try save.startOver()
        check(!isThere(save.picture) && !isThere(sav) && text(save.trophies) == "scores", "a game that starts over has no picture, and keeps its trophies")
        check(!isThere(save.numberSearch), "and what was looked for in the old save is forgotten")
        // It can't be: whoever comes to the new save would go on with it. So the old one stays.
        try put("9", sav)
        let last = try SaveBackup.create(of: save)
        try put("10", sav)
        try put("in its way", save.numberSearch.appendingPathComponent("file"))
        check((try? save.startOver()) == nil && text(sav) == "10", "a search that stays keeps the save from starting over")
        check((try? last.restore(to: save, keepingCurrent: false)) == nil && text(sav) == "10", "and a backup from taking its place")
        try FileManager.default.removeItem(at: save.numberSearch)
        try last.restore(to: save, keepingCurrent: false)
        check(text(sav) == "9", "until it is out of the way")
    }

    // MARK: A save for each player

    static func players() throws {
        let first = game("players"), data = "Library/Caches/sdcard/Android/obb/com.x/main.obb"
        try put("mine", first.home.appendingPathComponent("Documents/a.sav"))
        try put("game data", first.home.appendingPathComponent(data))
        try put("picture", first.picture)
        let store = PlayerSaves(first: first, folder: top.appendingPathComponent("players/kept/Saves"))
        check(store.all.count == 1 && store.current.isFirst && store.current.save == first && store.current.name == "First save" && !isThere(store.folder), "a game has one save, and asking makes nothing")

        let before = all(first.home)
        let anna = try store.add("  Anna ")
        check(store.all.map(\.name) == ["First save", "Anna"] && store.current == anna && anna.save.home != first.home, "a new save is played next")
        check(SaveCatalog.scan(home: anna.save.home).isEmpty && text(anna.save.home.appendingPathComponent(data)) == "game data" && !isThere(anna.save.picture), "it is empty, but has the game's data")
        check(["Documents", "Library", "tmp"].allSatisfy { isThere(anna.save.home.appendingPathComponent($0)) }, "and the folders that a game counts on")
        let ben = try store.add("Ben", copyOf: first)
        check(text(ben.save.home.appendingPathComponent("Documents/a.sav")) == "mine" && text(ben.save.home.appendingPathComponent(data)) == "game data" && text(ben.save.picture) == "picture", "a copy starts where the other one is")
        try put("Ben's", ben.save.home.appendingPathComponent("Documents/a.sav"))
        try SaveBackup.create(of: ben.save)
        check(all(first.home) == before, "nothing any of them does reaches the first save")

        // Corruption Mode plays on a copy.
        try store.fillGlitched(from: first)
        let broken = store.glitched.home.appendingPathComponent("Documents/a.sav")
        check(text(broken) == "mine" && text(store.glitched.home.appendingPathComponent(data)) == "game data", "Corruption Mode begins where the player is")
        try put("garbage", broken)
        check(all(first.home) == before && store.all.map(\.name) == ["First save", "Anna", "Ben"], "its glitches stay out of the real save, and it is no save of the player's")
        try store.fillGlitched(from: ben.save)
        check(text(broken) == "Ben's", "the next time it is a fresh copy, of the save that is played then")
        check(trouble { try store.fillGlitched(from: game("nobody")) } != nil && !isThere(broken) && isThere(store.glitched.home.appendingPathComponent("Documents")), "without a save to copy the game begins anew")

        check(trouble { try store.add(" ") } as? PlayerSaves.Trouble == .noName && trouble { try store.add("ANNA") } as? PlayerSaves.Trouble == .nameTaken("Anna")
              && trouble { try store.rename(ben, to: "ánna") } as? PlayerSaves.Trouble == .nameTaken("Anna"), "each needs a name of its own")
        try store.rename(ben, to: "ben")
        try store.rename(store.all[0], to: "Me")
        try store.choose(anna)
        check(store.all.map(\.name) == ["Me", "Anna", "ben"] && store.current.name == "Anna", "names can be changed, also the first one's")
        check(try store.add(String(repeating: "x", count: 99)).name.count == 40, "a long name is cut")
        try store.delete(store.all[3])
        check(store.current.isFirst && store.all.count == 3, "after the one that was next is deleted, the first is")

        try store.choose(ben)
        check(store.startCurrent().save == ben.save && PlayerSaves.started(ben.save), "the game starts with who is next")
        PlayerSaves.ended(ben.save)
        check(trouble { try store.delete(ben) } as? PlayerSaves.Trouble == .playing("Ben") && isThere(ben.save.home), "one that is played stays")
        check(trouble { try PlayerSaves.change(ben.save) { check(false, "the game has it") } } as? PlayerSaves.Trouble == .inUse, "and nobody changes its files")
        check(try PlayerSaves.change(anna.save) { "changed" } == "changed", "those of another one are free")
        PlayerSaves.ended(ben.save)
        check(trouble { try store.delete(store.all[0]) } as? PlayerSaves.Trouble == .firstStays, "and so does the first")
        // A game that is started in the middle of a change gets the save when that is done.
        final class Order: @unchecked Sendable {
            private let lock = NSLock()
            private(set) var all: [String] = []
            func add(_ one: String) { lock.withLock { all.append(one) } }
        }
        let order = Order(), ready = DispatchSemaphore(value: 0), begun = DispatchGroup()
        try PlayerSaves.change(ben.save) {
            DispatchQueue.global().async(group: begun) { ready.signal(); PlayerSaves.started(ben.save); order.add("played") }
            ready.wait()
            usleep(100_000)
            order.add("changed")
        }
        begun.wait()
        check(order.all == ["changed", "played"], "no game starts with a save that is half changed: \(order.all)")
        PlayerSaves.ended(ben.save)
        check(trouble { try PlayerSaves.change(ben.save) { throw CocoaError(.fileWriteOutOfSpace) } } is CocoaError && trouble { try PlayerSaves.change(ben.save) {} } == nil, "a change that fails doesn't keep it")
        try store.delete(ben)
        check(store.all.map(\.name) == ["Me", "Anna"] && !isThere(ben.save.home) && all(first.home) == before, "the others can go")
        check(try fm.contentsOfDirectory(atPath: store.folder.path).allSatisfy { !$0.hasPrefix(".") }, "and leave nothing behind")
        check(!PlayerSaves.started(ben.save), "one that is gone can't be played any more")
        // The new save can't be written down as the next one: a folder is in the way of that file.
        let blocked = PlayerSaves(first: game("blocked"), folder: top.appendingPathComponent("blocked/kept/Saves"))
        try put("x", blocked.folder.appendingPathComponent("first.json/x"))
        check(trouble { try blocked.add("Zoe") } != nil && blocked.all.count == 1, "a save that can't be played next isn't there either")
        check(try fm.contentsOfDirectory(atPath: blocked.folder.path) == ["first.json"], "nor half of it")

        // What is left when the app was closed in the middle, or a file can't be read.
        try put("half", store.folder.appendingPathComponent(".new-1/home/x"))
        try put("half", store.folder.appendingPathComponent(".old-1/home/x"))
        try put("not JSON", store.folder.appendingPathComponent("first.json"))
        check(store.all.map(\.name) == ["First save", "Anna"] && store.current.isFirst, "half a save is none, and without the list's file all saves are still there")
        try put("not JSON", store.folder.appendingPathComponent(anna.id + "/about.json"))
        check(store.all.map(\.name) == ["First save", "Save"], "also one whose name is lost")
        try store.rename(store.all[1], to: "Anna")
        let kim = try store.add("Kim")
        check(store.all.map(\.name) == ["First save", "Anna", "Kim"] && !isThere(store.folder.appendingPathComponent(".new-1")) && !isThere(store.folder.appendingPathComponent(".old-1")), "and it can be named again")
        check(trouble { try store.add("Lea", copyOf: game("no such game")) } != nil && store.all.count == 3 && store.current == kim, "a copy that fails leaves nothing")

        // An Android game's data comes to every save, also when one of them can't take it.
        let file = top.appendingPathComponent("main.obb")
        try put("newer data", file)
        try fm.removeItem(at: anna.save.home.appendingPathComponent("Library/Caches/sdcard"))
        try link(anna.save.home.appendingPathComponent("Library/Caches/sdcard"), to: top.path)
        let failure = trouble {
            try SaveSnapshotStore.importGameData(file, to: "com.x/main.obb", home: first.home) { store.all.dropFirst().map { .init(home: $0.save.home, player: $0.name) } }
        }
        check(failure?.localizedDescription.contains("the save \u{201C}Anna\u{201D} couldn't get it. Import it again.") == true, "data that doesn't fit into one save is told by name (\(failure?.localizedDescription ?? "nothing"))")
        check(text(first.home.appendingPathComponent(data)) == "newer data" && text(kim.save.home.appendingPathComponent(data)) == "newer data" && !isThere(top.appendingPathComponent("Android")), "the others have it")

        try put("a second", first.home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/patch.obb"))
        try put("newest data", first.home.appendingPathComponent(data))
        let half = trouble {
            try SaveSnapshotStore.shareGameData(["com.x/main.obb", "com.x/patch.obb"], of: first.home) { store.all.dropFirst().map { .init(home: $0.save.home, player: $0.name) } }
        }
        check(half != nil && text(kim.save.home.appendingPathComponent(data)) == "newest data" && text(kim.save.home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/patch.obb")) == "a second", "a save that can't take an update doesn't keep its other files from the rest")

        // The whole game is deleted while its update is shared out.
        let gone = top.appendingPathComponent("gone/Saves/1/home")
        try SaveSnapshotStore.shareGameData(["com.x/main.obb"], of: first.home) { [.init(home: gone, player: "Gone")] }
        check(!isThere(top.appendingPathComponent("gone")), "a save that is gone doesn't come back with only the game's data")

        // Where the game keeps its card elsewhere, and with a link that leads out.
        let card = game("card")
        try put("card data", card.home.appendingPathComponent("Documents/card/Android/obb/com.x/main.obb"))
        try link(card.home.appendingPathComponent("Library/Caches/sdcard"), to: "../../Documents/card")
        let cardStore = PlayerSaves(first: card, folder: top.appendingPathComponent("card/kept/Saves"))
        check(try text(cardStore.add("A").save.home.appendingPathComponent(data)) == "card data", "a new save has the data wherever the game keeps it")
        try fm.removeItem(at: card.home.appendingPathComponent("Library/Caches/sdcard"))
        try put("theirs", top.appendingPathComponent("their card/Android/obb/com.x/main.obb"))
        try link(card.home.appendingPathComponent("Library/Caches/sdcard"), to: top.appendingPathComponent("their card").path)
        check(try !isThere(cardStore.add("B").save.home.appendingPathComponent(data)), "but not that of another game")

        // One that has a link for the data's own folder keeps it with its save. A new save starts without anyone's save.
        let mixed = game("mixed")
        try put("mine", mixed.home.appendingPathComponent("Documents/packs/com.x/main.obb"))
        try link(mixed.home.appendingPathComponent("Library/Caches/sdcard/Android/obb"), to: "../../../../Documents/packs")
        check(text(mixed.home.appendingPathComponent(data)) == "mine", "the game finds it there")
        check(try !isThere(PlayerSaves(first: mixed, folder: top.appendingPathComponent("mixed/kept/Saves")).add("A").save.home.appendingPathComponent(data)), "and not what is in the first save")
    }

    // MARK: Writing a .zip

    static func zipFiles() throws {
        let url = top.appendingPathComponent("a.zip"), zip = try ZipWriter(url: url)
        var noise = Data(count: 700_000), state: UInt64 = 88172645463325252
        for i in noise.indices { state ^= state << 13; state ^= state >> 7; state ^= state << 17; noise[i] = UInt8(truncatingIfNeeded: state) }
        let large = top.appendingPathComponent("large"), zeros = Data(count: 3_000_000)
        try noise.write(to: large)
        try zip.add("empty", data: Data())
        try zip.add("Dokumente/größe ü.txt", data: Data("hello".utf8), modified: Date(timeIntervalSince1970: 1_700_000_000))
        try zip.add("noise", file: large)
        try zip.add("zeros", data: zeros)
        try zip.finish()
        let reader = try ZipReader(url: url)
        check(reader.entries.map(\.path) == ["empty", "Dokumente/größe ü.txt", "noise", "zeros"], "every file is in the .zip, under its name")
        check(try reader.entries.map(reader.contents) == [Data(), Data("hello".utf8), noise, zeros] && reader.entries[3].packed < 10_000, "with all that was in it, packed")
        // Without this mark other programs read the names in an alphabet of their own: "gr├Â├ƒe".
        check(try Data(contentsOf: url)[6..<8] == Data([0, 8]), "names say that they are UTF-8")
        // The system's own tool has to like it too, where there is one.
        for tool in ["/usr/bin/unzip", "/usr/bin/python3"] where fm.isExecutableFile(atPath: tool) {
            let process = Process()
            process.executableURL = URL(fileURLWithPath: tool)
            process.arguments = tool.hasSuffix("unzip") ? ["-tq", url.path] : ["-m", "zipfile", "-t", url.path]
            process.standardOutput = FileHandle.nullDevice
            try process.run()
            process.waitUntilExit()
            check(process.terminationStatus == 0, "\(tool) finds nothing wrong with it")
        }
        check(trouble { _ = try ZipReader(url: large) } as? ModError == .notAZip, "a file that is no .zip is told apart")
    }

    // MARK: A save as a file

    static let label = SavePackage.Label.Game(id: "com.example.birds", name: "Birds", version: "1.2")

    static func packages() throws {
        let from = game("sender"), to = game("receiver"), home = from.home
        try put("level 9", home.appendingPathComponent("Documents/slot 1/a.sav"))
        try put("coins", home.appendingPathComponent("Library/Preferences/com.example.birds.plist"))
        try put("password", home.appendingPathComponent("Library/Keychains/k.plist"))
        try put("password", home.appendingPathComponent("Library/hvm-keychain.plist"))
        try put("session", home.appendingPathComponent("Library/Cookies/Cookies.binarycookies"))
        try put("cache", home.appendingPathComponent("Library/Caches/c.dat"))
        try put("recording", home.appendingPathComponent("Library/HydrogenVM/log"))
        try put("game data", home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/main.obb"))
        try put("card", home.appendingPathComponent("Library/Caches/sdcard/save.dat"))
        try put("moved", home.appendingPathComponent("Data/more/m.sav"))
        try fm.createDirectory(at: home.appendingPathComponent("Documents/empty/deeper"), withIntermediateDirectories: true)
        try link(home.appendingPathComponent("Library/more"), to: "../Data/more")
        try link(home.appendingPathComponent("Documents/latest"), to: "slot 1/a.sav")
        try link(home.appendingPathComponent("Documents/out"), to: "/etc")
        try put("picture", from.picture)
        // Made a while ago.
        let backup = SaveBackup(url: try SaveBackup.create(of: from, label: "Level 9").url, created: Date(timeIntervalSince1970: 1_700_000_000)), untouched = all(backup.url)
        try fm.createDirectory(at: to.home, withIntermediateDirectories: true)

        let shared = top.appendingPathComponent("shared.zip"), mine = top.appendingPathComponent("mine.zip")
        try SavePackage.write(backup, of: label, .toShare, to: shared)
        try SavePackage.write(backup, of: label, .mine, to: mine)
        check(all(backup.url) == untouched, "packing a backup changes nothing in it")
        let names = try ZipReader(url: shared).entries.map(\.path), own = try ZipReader(url: mine).entries.map(\.path)
        check(names == ["save.json", "picture.jpg", "Data/more/m.sav", "Documents/slot 1/a.sav", "Library/Caches/sdcard/save.dat", "Library/Preferences/com.example.birds.plist"],
              "a save for someone else has the progress, and no accounts, cookies, caches, recordings or game data (\(names))")
        check(Set(own).subtracting(names) == ["Library/Keychains/k.plist", "Library/hvm-keychain.plist", "Library/Cookies/Cookies.binarycookies"], "a copy for the player has the secure storage too")

        let incoming = try SavePackage.read(shared, for: label.id)
        check(incoming.label?.game == label && incoming.name == "Level 9" && incoming.files == 4 && incoming.bytes == 21 && incoming.picture == Data("picture".utf8)
              && abs(incoming.label!.created.timeIntervalSince(backup.created)) < 1, "the label says what it is before anything is written")
        check(!isThere(to.backups), "and nothing was")
        let (added, leftOut) = try SavePackage.add(incoming, to: to)
        check(try abs((fm.attributesOfItem(atPath: added.url.appendingPathComponent("Documents/slot 1/a.sav").path)[.modificationDate] as? Date ?? .now).timeIntervalSince(backup.created)) < 1,
              "its files keep the day the save was made, so the page doesn't say \"saved just now\"")
        check(leftOut == 0 && added.name == "Level 9, from a file" && SaveBackup.all(of: to).map(\.url.lastPathComponent) == [added.url.lastPathComponent] && text(added.picture) == "picture",
              "it becomes a backup in the list, with its picture")
        check(all(to.home).keys.allSatisfy { $0.hasPrefix("SaveBackups") }, "and the save that is played is as it was")

        try put("my own", to.home.appendingPathComponent("Documents/slot 1/a.sav"))
        try put("my cache", to.home.appendingPathComponent("Library/Caches/mine.dat"))
        try added.restore(to: to)
        check(text(to.home.appendingPathComponent("Documents/latest")) == "level 9" && text(to.home.appendingPathComponent("Library/more/m.sav")) == "moved" && text(to.home.appendingPathComponent("Library/Caches/sdcard/save.dat")) == "card",
              "put in, the game finds everything, also through links")
        check(isThere(to.home.appendingPathComponent("Documents/empty/deeper")) && !isThere(to.home.appendingPathComponent("Documents/out")) && text(to.home.appendingPathComponent("Library/Caches/mine.dat")) == "my cache",
              "with its empty folders, no link out of the game, and the caches that were there")
        let kept = SaveBackup.all(of: to).first { $0.name == "Before a restore" }
        check(text(kept!.url.appendingPathComponent("Documents/slot 1/a.sav")) == "my own" && text(to.picture) == "picture", "what the player had is a backup (\(kept.map { all($0.url).keys.sorted() } ?? []), \(isThere(to.picture)))")
        let listed = SaveCatalog.scan(home: to.home)
        check(listed.count == 4 && !listed.contains { $0.item.isDirectory }, "and the page lists its four files, not the folder that its accounts were in (\(listed.map(\.item.url.lastPathComponent)))")
        #if canImport(Darwin)   // Foundation on Linux gives a copied file a new date.
        check(listed.allSatisfy { abs($0.item.modified!.timeIntervalSince(backup.created)) < 2 }, "with the date of the save")
        #endif

        // As a save of its own.
        do {
            let players = PlayerSaves(first: to, folder: top.appendingPathComponent("players", isDirectory: true)), before = all(to.home)
            let own = try players.add("From Lea", from: incoming)
            check(players.current == own && players.all.map(\.name) == [PlayerSaves.firstName, "From Lea"], "a save from a file can be one of its own, and plays next")
            check(text(own.save.home.appendingPathComponent("Documents/slot 1/a.sav")) != nil && text(own.save.home.appendingPathComponent("Documents/latest")) == "level 9" && text(own.save.picture) == "picture",
                  "the game goes on where the other player was, with the picture")
            check(SaveBackup.all(of: own.save).map(\.name) == ["Level 9, from a file"], "what came is its first backup, and there is none of the empty save")
            check(all(to.home) == before, "the player's own save is as it was")
            check(trouble { try players.add("From Lea", from: incoming) } as? PlayerSaves.Trouble == .nameTaken("From Lea") && players.all.count == 2, "not twice under one name")
            try players.choose(players.all[0])
            try fm.removeItem(at: shared)
            check(trouble { try players.add("Gone", from: incoming) } != nil && players.all.count == 2 && players.current.isFirst, "if the file is gone by then, no empty save stays, and the same player is next")
            let untouched = PlayerSaves(first: to, folder: top.appendingPathComponent("untouched players"))
            check(trouble { try untouched.add("Gone", from: incoming) } != nil && !isThere(untouched.folder.appendingPathComponent("first.json")), "nor was it ever chosen, in case the app is closed right then")
            try SavePackage.write(backup, of: label, .toShare, to: shared)
        }

        // A backup that has a link for a whole folder.
        let moved = game("sender 2"), target = game("receiver 2")
        try put("far", moved.home.appendingPathComponent("Data/Library/a.sav"))
        try fm.createDirectory(at: moved.home.appendingPathComponent("Documents"), withIntermediateDirectories: true)
        try link(moved.home.appendingPathComponent("Library"), to: "Data/Library")
        try SavePackage.write(SaveBackup.create(of: moved), of: label, .toShare, to: shared)
        try fm.createDirectory(at: target.home, withIntermediateDirectories: true)
        try SavePackage.add(SavePackage.read(shared, for: label.id), to: target).backup.restore(to: target)
        check(text(target.home.appendingPathComponent("Library/a.sav")) == "far", "a Library that the game moved can be sent too")
        try privateThings()
        try privateThingsInDocuments()
        try sameNamesAsOurs()
        try oneFileElsewhere()

        // Backups that older versions shared: everything in one folder, no label.
        let older = try ZipWriter(url: shared)
        for (path, contents) in [("Backup/Documents/a.sav", "old"), ("Backup/Library/HydrogenVM/log", "recording"), ("Backup/.save-only", ""), ("__MACOSX/Backup/._a", "x")] { try older.add(path, data: Data(contents.utf8)) }
        try older.finish()
        let unlabelled = try SavePackage.read(shared, for: label.id)
        check(unlabelled.label == nil && unlabelled.files == 1 && unlabelled.name == "shared", "a backup from an older version can be opened, and the player is told that it has no label")
        check(try text(SavePackage.add(unlabelled, to: target).backup.url.appendingPathComponent("Documents/a.sav")) == "old", "it becomes a backup as well")
    }

    /// Accounts and cookies that the game keeps elsewhere, under a name that says nothing.
    static func privateThings() throws {
        let from = game("secrets"), to = game("secrets, received"), home = from.home, shared = top.appendingPathComponent("secrets.zip")
        try put("progress", home.appendingPathComponent("Documents/a.sav"))
        try put("cookie", home.appendingPathComponent("Data/one/c.dat"))
        try put("key", home.appendingPathComponent("Data/two/k.plist"))
        try put("deeper", home.appendingPathComponent("Data/three/d.dat"))
        try put("one key", home.appendingPathComponent("Data/file.plist"))
        try put("cookie 2", home.appendingPathComponent("Documents/jar/x.dat"))
        try put("deepest", home.appendingPathComponent("Data/four/f.dat"))
        try put("another key", home.appendingPathComponent("Data/five/k.plist"))
        try put("in the Library", home.appendingPathComponent("Library/stuff/s.dat"))
        try link(home.appendingPathComponent("Documents/Keychains"), to: "../Data/five")
        try link(home.appendingPathComponent("Data/five/stuff"), to: "../../Library/stuff")
        try link(home.appendingPathComponent("Library/stuff/far"), to: "../../Data/four")
        try put("near", home.appendingPathComponent("Data/one more/n.sav"))
        try fm.createDirectory(at: home.appendingPathComponent("Library"), withIntermediateDirectories: true)
        try link(home.appendingPathComponent("Library/Cookies"), to: "../Data/one")
        try link(home.appendingPathComponent("Library/Keychains"), to: "../Data/two")
        try link(home.appendingPathComponent("Data/two/more"), to: "../three")
        try link(home.appendingPathComponent("Library/hvm-keychain.plist"), to: "../Data/file.plist")
        try link(home.appendingPathComponent("Data/two/jar"), to: "../../Documents/jar")
        try link(home.appendingPathComponent("Documents/near"), to: "../Data/one more")
        try link(home.appendingPathComponent("Documents/friendly name"), to: "../Data/one")
        let backup = try SaveBackup.create(of: from)
        try SavePackage.write(backup, of: label, .toShare, to: shared)
        let names = try ZipReader(url: shared).entries.map(\.path)
        check(names == ["save.json", "Data/one more/n.sav", "Documents/a.sav"], "accounts and cookies stay here, wherever the game keeps them (\(names))")
        try fm.createDirectory(at: to.home, withIntermediateDirectories: true)
        try SavePackage.add(SavePackage.read(shared, for: label.id), to: to).backup.restore(to: to)
        try put("new", to.home.appendingPathComponent("Library/Cookies/new.dat"))
        check(text(to.home.appendingPathComponent("Data/one/new.dat")) == "new" && text(to.home.appendingPathComponent("Documents/near/n.sav")) == "near", "the folders for them are there, for the game to fill again")
        try SavePackage.write(backup, of: label, .mine, to: shared)
        check(try ZipReader(url: shared).entries.count == 11, "and the player's own copy has everything")
    }

    /// The game has put its whole Library into its Documents: then its cookies are in there, under a path that says nothing.
    static func privateThingsInDocuments() throws {
        let from = game("secrets inside"), shared = top.appendingPathComponent("secrets inside.zip")
        try put("progress", from.home.appendingPathComponent("Documents/lib/a.sav"))
        try put("cookie", from.home.appendingPathComponent("Documents/lib/Cookies/c.dat"))
        try put("biscuit", from.home.appendingPathComponent("Documents/Cookies/recipe.dat"))
        try link(from.home.appendingPathComponent("Library"), to: "Documents/lib")
        let backup = try SaveBackup.create(of: from)
        try SavePackage.write(backup, of: label, .toShare, to: shared)
        let names = try ZipReader(url: shared).entries.map(\.path)
        check(names == ["save.json", "Documents/Cookies/recipe.dat", "Documents/lib/a.sav"], "cookies stay here also when the whole Library is among the documents (\(names))")
        try SavePackage.write(backup, of: label, .mine, to: shared)
        check(try ZipReader(url: shared).entries.count == 4, "and the player's own copy has them")
    }

    /// The game's own files can have the names that the label and the picture have in a .zip.
    static func sameNamesAsOurs() throws {
        let from = game("same names"), to = game("same names, received"), shared = top.appendingPathComponent("same names.zip")
        try put("the game's", from.home.appendingPathComponent("save.json"))
        try put("the game's picture", from.home.appendingPathComponent("picture.jpg"))
        try link(from.home.appendingPathComponent("Documents/latest"), to: "../save.json")
        try link(from.home.appendingPathComponent("Library/photo"), to: "../picture.jpg")
        try put("ours", from.picture)
        for kind in [SavePackage.Kind.mine, .toShare] {
            try SavePackage.write(SaveBackup.create(of: from), of: label, kind, to: shared)
            let names = try ZipReader(url: shared).entries.map(\.path)
            check(Set(names).count == names.count, "every name is there once (\(names))")
            try fm.createDirectory(at: to.home, withIntermediateDirectories: true)
            let backup = try SavePackage.add(SavePackage.read(shared, for: label.id), to: to).backup
            check(text(backup.picture) == "ours", "our picture is ours")
            try backup.restore(to: to)
            check(text(to.home.appendingPathComponent("Documents/latest")) == "the game's" && text(to.home.appendingPathComponent("Library/photo")) == "the game's picture", "and the game's files come back to where they were")
            try SaveSnapshotStore.reset(home: to.home)
        }
    }

    /// A save that is a single file in the game's home, and one that is only folders so far.
    static func oneFileElsewhere() throws {
        let from = game("one file"), to = game("one file, received"), shared = top.appendingPathComponent("one file.zip")
        try put("all of it", from.home.appendingPathComponent("game.sav"))
        try link(from.home.appendingPathComponent("Documents/game.sav"), to: "../game.sav")
        try fm.createDirectory(at: from.home.appendingPathComponent("Library"), withIntermediateDirectories: true)
        try SavePackage.write(SaveBackup.create(of: from), of: label, .toShare, to: shared)
        try fm.createDirectory(at: to.home, withIntermediateDirectories: true)
        let incoming = try SavePackage.read(shared, for: label.id)
        try SavePackage.add(incoming, to: to).backup.restore(to: to)
        check(incoming.files == 1 && text(to.home.appendingPathComponent("Documents/game.sav")) == "all of it", "a save that is one file right in the game's folder can be sent")

        let empty = game("only folders"), other = game("only folders, received")
        for folder in ["Documents/slots", "Library"] { try fm.createDirectory(at: empty.home.appendingPathComponent(folder), withIntermediateDirectories: true) }
        try SavePackage.write(SaveBackup.create(of: empty), of: label, .mine, to: shared)
        try put("mine", other.home.appendingPathComponent("Documents/a.sav"))
        try SavePackage.add(SavePackage.read(shared, for: label.id), to: other).backup.restore(to: other)
        check(isThere(other.home.appendingPathComponent("Documents/slots")) && !isThere(other.home.appendingPathComponent("Documents/a.sav")), "a save without a file yet can be opened again too")

        // What is written can be read again. A label that is too long for that isn't written.
        for (count, fits) in [(2_000, true), (4_000, false)] {
            let many = game("many folders \(count)"), long = String(repeating: "x", count: 190)
            for one in 0..<count { try fm.createDirectory(at: many.home.appendingPathComponent("Documents/\(long)/\(long)/\(long)/\(one)"), withIntermediateDirectories: true) }
            try? fm.removeItem(at: shared)
            let error = trouble { try SavePackage.write(SaveBackup(url: many.home, created: Date()), of: label, .mine, to: shared) }
            check(fits ? (try? SavePackage.read(shared, for: label.id)) != nil : error as? SavePackage.Trouble == .tooManyFolders && !isThere(shared), "a save with \(count) empty folders (\(error.map { "\($0)" } ?? "written"))")
            try fm.removeItem(at: many.home)
        }
        // A new player's save, before the first game.
        let fresh = game("fresh")
        for name in ["Documents", "Library"] { try fm.createDirectory(at: fresh.home.appendingPathComponent(name), withIntermediateDirectories: true) }
        try SavePackage.write(SaveBackup.create(of: fresh), of: label, .mine, to: shared)
        let nothing = try SavePackage.add(SavePackage.read(shared, for: label.id), to: fresh).backup
        check(all(nothing.url).filter { !$0.key.hasPrefix(".") } == ["Documents": "folder", "Library": "folder"], "a save in which there is nothing yet is one, too")
    }

    // MARK: A save is a stranger's file

    static func strangers() throws {
        let save = game("careful"), url = top.appendingPathComponent("evil.zip")
        try put("mine", save.home.appendingPathComponent("Documents/a.sav"))
        try put("program", save.home.appendingPathComponent("Game.app/Game"))
        let before = all(top)
        func zip(_ files: [(String, String)], label json: String? = nil) throws {
            let zip = try ZipWriter(url: url)
            if let json { try zip.add("save.json", data: Data(json.utf8)) }
            for (path, contents) in files { try zip.add(path, data: Data(contents.utf8)) }
            try zip.finish()
        }
        func json(id: String = "com.example.birds", schema: Int = 1, _ more: String = "") -> String {
            #"{"format":"hydrogenvm-save","schema":\#(schema),"name":"x","created":"2026-01-01T00:00:00Z","game":{"id":"\#(id)","name":"Fish","version":"1"}\#(more)}"#
        }
        let good = ("Documents/a.sav", "new")
        func refused() -> Error? { trouble { try SavePackage.add(SavePackage.read(url, for: "com.example.birds"), to: save) } }

        try zip([good], label: json(id: "com.example.fish"))
        check(refused() as? SavePackage.Trouble == .otherGame("Fish"), "a save of another game is told by name")
        try zip([good], label: json(schema: 2))
        check(refused() as? SavePackage.Trouble == .tooNew, "a newer kind of file too")
        try zip([good], label: "{}")
        check(refused() as? SavePackage.Trouble == .noSave, "a label that isn't ours is none")
        try zip([good], label: #"{"format":"hydrogenvm-save"}"#)
        check(refused() as? ModError == .damaged, "half a label is damage")
        for files in [[("readme.txt", "hello")], [("Pictures/a.png", "x"), ("Music/b.mp3", "x")], [(".hidden/a", "x")]] {
            try zip(files)
            check(refused() as? SavePackage.Trouble == .noSave, "a .zip without a save is refused (\(files[0].0))")
        }
        for path in ["Documents/../../x", "/Documents/x", "Documents//x", "Documents/./x", "Documents\\x", "../x", "SaveBackups/x/Documents/a", "savebackups/x", "Game.app/Game", "game.APP/Info.plist", ".restore-1/x", "Documents/a\0b"] {
            try zip([good, (path, "bad")], label: json())
            let error = refused()
            check(path.hasPrefix(".restore") ? error == nil : error is ModError, "\(path) is refused (\(error.map { "\($0)" } ?? "nothing"))")
        }
        for links in [#""Documents/l":"/etc""#, #""Documents/l":"../other""#, #""Documents/l":"SaveBackups""#, #""Documents/l":"Game.app/Game""#, #""../l":"Documents""#, #""SaveBackups/l":"Documents""#,
                      #""Documents/l":"Documents/l""#, #""Documents/l":"Documents/l/deeper""#, #""Documents/a.sav":"Library/x""#, #""Documents":"Data""#] {
            try zip([good], label: json(#","links":{\#(links)}"#))
            check(refused() is ModError, "a link \(links) is refused")
        }
        for folder in ["../x", "/x", "Game.app/x", "SaveBackups/x"] {
            try zip([good], label: json(#","folders":["\#(folder)"]"#))
            check(refused() is ModError, "a folder \(folder) is refused")
        }
        // Two links, one over the other: the second must not be made outside.
        for links in [#""Library":"Data","Library/l":"Documents""#, #""Documents/a/b":"Library","Documents/a/b/escape":"Documents","Documents/a/b/escape/injected/link":"Documents""#] {
            try zip([good, ("Data/x", "x")], label: json(#","links":{\#(links)}"#))
            check(refused() is ModError, "a link that leads through another one is refused")
        }
        try zip([good, good], label: json())
        check(refused() is ModError, "and a file that is there twice")
        for backup in SaveBackup.all(of: save) { try backup.delete() }
        try? fm.removeItem(at: url)
        try? fm.removeItem(at: save.backups)
        check(all(top) == before, "nothing of all that was written anywhere")

        try zip([good, ("Documents/lib.so", "\u{7F}ELF code"), ("Library/HydrogenVM/code.cache", "x"), ("library/hydrogenvm/code.cache", "x")], label: json())
        let (backup, leftOut) = try SavePackage.add(SavePackage.read(url, for: "com.example.birds"), to: save)
        check(leftOut == 1 && all(backup.url).keys.sorted() == [".save-only", "Documents", "Documents/a.sav", "Library"], "program code and the emulator's own files never come along (\(all(backup.url).keys.sorted()))")
        let damaged = try Data(contentsOf: url)
        try damaged.prefix(damaged.count / 2).write(to: url)
        check(refused() is ModError && SaveBackup.all(of: save).count == 1, "half a file is refused")
    }

    // MARK: Copies in a folder of the player's choice

    static func copies() throws {
        let main = game("copied"), folder = top.appendingPathComponent("iCloud"), store = BackupCopies(record: top.appendingPathComponent("record.json"))
        try put("1", main.home.appendingPathComponent("Documents/a.sav"))
        let players = PlayerSaves(first: main, folder: top.appendingPathComponent("copied/kept/Saves")), anna = try players.add("Anna")
        try put("a", anna.save.home.appendingPathComponent("Documents/a.sav"))
        var games: [BackupCopies.Game] { [.init(id: "com.example.birds", name: "Birds: Rio/2", version: "1", saves: players.all.map { (id: $0.id, player: $0.isFirst ? nil : $0.name, save: $0.save) })] }
        func files() -> [String] { ModStoreFiles(folder) }
        func ModStoreFiles(_ folder: URL) -> [String] { all(folder).filter { $0.value != "folder" }.keys.sorted() }

        let mine = try SaveBackup.create(of: main, label: "Before the boss"), automatic = try SaveBackup.automatic(of: main)!, hers = try SaveBackup.create(of: anna.save)
        check(store.waiting(games, in: "one") == 3, "three backups wait")
        try put("", top.appendingPathComponent("a file"))
        check(trouble { try store.copy(games, to: top.appendingPathComponent("a file/no folder"), name: "one") } != nil && store.waiting(games, in: "one") == 3, "a folder out of reach costs nothing")
        check(try store.copy(games, to: folder, name: "one") == 3 && store.waiting(games, in: "one") == 0, "all are copied once it is there")
        check(files() == ["Birds- Rio-2/\(mine.url.lastPathComponent).zip", "Birds- Rio-2/\(automatic.url.lastPathComponent).zip", "Birds- Rio-2/Anna/\(hers.url.lastPathComponent).zip"].sorted(), "each game has a folder, and each player (\(files()))")
        let incoming = try SavePackage.read(folder.appendingPathComponent("Birds- Rio-2/\(mine.url.lastPathComponent).zip"), for: "com.example.birds")
        check(incoming.name == "Before the boss", "a copy can be opened like any shared save")
        let once = all(folder)
        check(try store.copy(games, to: folder, name: "one") == 0 && all(folder) == once, "nothing is copied twice")

        // Automatic ones make room, in the folder too. All else stays.
        try put("someone's", folder.appendingPathComponent("Birds- Rio-2/Automatic (2020-01-01T00-00-00Z)-AAAAAAAA.zip"))
        for turn in 0..<7 {
            try put("turn \(turn), " + String(repeating: "x", count: turn), main.home.appendingPathComponent("Documents/a.sav"))
            try SaveBackup.automatic(of: main)
            try store.copy(games, to: folder, name: "one")
        }
        check(files().filter { $0.contains("/Automatic") }.count == 6 && files().contains { $0.contains("AAAAAAAA") } && !files().contains { $0.contains(automatic.url.lastPathComponent) },
              "five automatic copies of this phone are kept, and one that another phone made stays")
        try mine.delete()
        try players.delete(anna)
        try store.copy(games, to: folder, name: "one")
        check(files().contains { $0.contains(mine.url.lastPathComponent) } && files().contains { $0.contains(hers.url.lastPathComponent) }, "a backup or save that is deleted here stays there")
        for backup in SaveBackup.all(of: main) { try backup.delete() }
        try store.copy(games, to: folder, name: "one")
        try store.copy([], to: folder, name: "one")
        check(files().filter { $0.contains("/Automatic") }.count == 6, "also when all are, or the whole game")

        try SaveBackup.create(of: main)
        check(try store.copy(games, to: folder, name: "one") == 1 && store.waiting(games, in: "two") == 1, "a folder that is chosen later has nothing yet")
        check(try store.copy(games, to: top.appendingPathComponent("stick"), name: "two") == 1 && ModStoreFiles(top.appendingPathComponent("stick")).count == 1, "and gets everything")
        // Something of that name is there already: an older copy makes room in one step, and what isn't a copy stays.
        let taken = top.appendingPathComponent("taken/one.zip"), backup = SaveBackup.all(of: main)[0], birds = SavePackage.Label.Game(id: "com.example.birds", name: "Birds", version: "1")
        try put("older", taken)
        try SavePackage.write(backup, of: birds, .mine, to: taken)
        check((try? SavePackage.read(taken, for: birds.id)) != nil && ModStoreFiles(top.appendingPathComponent("taken")) == ["one.zip"], "a copy takes the place of an older one")
        try fm.removeItem(at: taken)
        try put("someone's", taken.appendingPathComponent("notes.txt"))
        check(trouble { try SavePackage.write(backup, of: birds, .mine, to: taken) } != nil && ModStoreFiles(top.appendingPathComponent("taken")) == ["one.zip/notes.txt"], "but never of a folder")

        check(BackupCopies.fileName(" ..") == "Game" && BackupCopies.fileName("a:b/c\nd.") == "a-b-c-d", "names fit any file system")

        // Two players whose names are the same for a file system. One goes, and the other plays on.
        let slash = try players.add("A/B"), colon = try players.add("A:B")
        for one in [slash, colon] { try put(one.name, one.save.home.appendingPathComponent("Documents/a.sav")); _ = try SaveBackup.automatic(of: one.save) }
        let gone = SaveBackup.all(of: colon.save)[0].url.lastPathComponent
        try store.copy(games, to: folder, name: "three")
        check(files().contains { $0.contains("A-B/" + gone) }, "both have a copy")
        try players.delete(colon)
        try put("on", slash.save.home.appendingPathComponent("Documents/a.sav"))
        try SaveBackup.automatic(of: slash.save)
        try store.copy(games, to: folder, name: "three")
        check(files().contains { $0.contains("A-B/" + gone) }, "the copy of a deleted save stays, also when another player's folder has the same name")

        // The folder was out of reach while newer backups took the old one's place, and then those can't be read.
        let ben = try players.add("Ben")
        try put("0", ben.save.home.appendingPathComponent("Documents/a.sav"))
        let first = try SaveBackup.automatic(of: ben.save)!
        try store.copy(games, to: folder, name: "three")
        for turn in 1..<7 { try put("turn \(turn)" + String(repeating: "x", count: turn), ben.save.home.appendingPathComponent("Documents/a.sav")); try SaveBackup.automatic(of: ben.save) }
        check(!isThere(first.url), "it has made room")
        var turn = 0
        // The player deletes the save while the copies are made.
        try store.copy(games, to: folder, name: "three", while: { turn += 1; if turn == 1 { try? players.delete(ben) }; return true })
        check(files().contains { $0.contains("Ben/" + first.url.lastPathComponent) }, "the last copy stays until a newer one is there (\(files().filter { $0.contains("Ben") }))")

        // The player deletes the newest one here. An older one is no replacement for it.
        let eva = try players.add("Eva")
        var newest = ""
        for turn in 0..<2 { try put("eva" + String(repeating: "x", count: turn), eva.save.home.appendingPathComponent("Documents/a.sav")); newest = try SaveBackup.automatic(of: eva.save)!.url.lastPathComponent }
        try store.copy(games, to: folder, name: "three")
        try SaveBackup.automaticOnes(of: eva.save)[0].delete()
        try SaveBackup.create(of: eva.save)
        try store.copy(games, to: folder, name: "three")
        check(files().contains { $0.contains("Eva/" + newest) } && files().filter { $0.contains("Eva/") }.count == 3, "the copy of the newest stays when only an older one is left here")
        // The newest ones were copied, and then they went from the folder: the one that is left makes no room for them.
        let zoe = try players.add("Zoe")
        for turn in 0..<6 {
            try put("zoe" + String(repeating: "x", count: turn), zoe.save.home.appendingPathComponent("Documents/a.sav"))
            try SaveBackup.automatic(of: zoe.save)
            var asked = 0   // at the last one the player stops it before the oldest makes room
            try store.copy(games, to: folder, name: "three", while: { asked += 1; return turn < 5 || asked <= 2 })
        }
        let zoes = files().filter { $0.contains("Zoe/") }, here = Set(SaveBackup.all(of: zoe.save).map(\.url.lastPathComponent))
        let oldest = zoes.filter { file in !here.contains { file.contains($0) } }
        for file in zoes where !oldest.contains(file) { try fm.removeItem(at: folder.appendingPathComponent(file)) }
        try store.copy(games, to: folder, name: "three")
        check(zoes.count == 6 && oldest.count == 1 && files().filter { $0.contains("Zoe/") } == oldest, "the last copy in the folder stays when the newer ones are gone from there (\(oldest.count) of \(zoes.count))")
        // The same, but folders have taken the place of the newer ones.
        let ida = try players.add("Ida")
        for turn in 0..<6 {
            try put("ida" + String(repeating: "x", count: turn), ida.save.home.appendingPathComponent("Documents/a.sav"))
            try SaveBackup.automatic(of: ida.save)
            var asked = 0
            try store.copy(games, to: folder, name: "three", while: { asked += 1; return turn < 5 || asked <= 2 })
        }
        let idas = files().filter { $0.contains("Ida/") }, idasHere = Set(SaveBackup.all(of: ida.save).map(\.url.lastPathComponent))
        let only = idas.filter { file in !idasHere.contains { file.contains($0) } }
        for file in idas where !only.contains(file) { try fm.removeItem(at: folder.appendingPathComponent(file)); try fm.createDirectory(at: folder.appendingPathComponent(file), withIntermediateDirectories: true) }
        try store.copy(games, to: folder, name: "three")
        check(idas.count == 6 && only.count == 1 && files().filter { $0.contains("Ida/") } == only, "or when folders have their names")
        for file in idas where !only.contains(file) { try fm.removeItem(at: folder.appendingPathComponent(file)) }

        // A game is deleted here and installed again. Its backups count from one again, and no copy went out until they had passed the old ones.
        let wren = GameSave(home: top.appendingPathComponent("wren"), backups: top.appendingPathComponent("wren/SaveBackups"), automatic: top.appendingPathComponent("wren kept/AutomaticBackups"))
        let wrens = [BackupCopies.Game(id: "com.example.wren", name: "Wren", version: "1", saves: [(id: "", player: nil, save: wren)])]
        func play(_ turns: Range<Int>, _ what: String) throws { for turn in turns { try put(what + String(repeating: "x", count: turn), wren.home.appendingPathComponent("Documents/a.sav")); try SaveBackup.automatic(of: wren) } }
        try play(0..<2, "first")
        try store.copy(games + wrens, to: folder, name: "three")
        let firstTime = files().filter { $0.contains("Wren/") }
        for one in [wren.home, wren.automatic] { try fm.removeItem(at: one) }
        try play(0..<4, "again")
        try store.copy(games + wrens, to: folder, name: "three")
        var inFolder = files().filter { $0.contains("Wren/") }
        check(firstTime.count == 2 && inFolder.count == 6 && Set(inFolder).isSuperset(of: firstTime), "the copies of a game that was deleted stay when it is installed again (\(inFolder.count))")
        try play(4..<8, "again")
        try store.copy(games + wrens, to: folder, name: "three")
        inFolder = files().filter { $0.contains("Wren/") }
        check(inFolder.count == 7 && Set(inFolder).isSuperset(of: firstTime), "and the new game's own still make room (\(inFolder.count))")

        // The player stops it while older ones make room.
        for turn in 2..<10 { try put("eva" + String(repeating: "x", count: turn), eva.save.home.appendingPathComponent("Documents/a.sav")); try SaveBackup.automatic(of: eva.save); if turn == 6 { try store.copy(games, to: folder, name: "three") } }
        let full = files().filter { $0.contains("Eva/") }.count
        var left = 0
        for limit in 4..<12 {   // two questions for each of the three new ones, then one for each that goes
            var asked = 0
            let own = top.appendingPathComponent("eva \(limit)")
            try fm.copyItem(at: folder, to: own)
            try fm.copyItem(at: top.appendingPathComponent("record.json"), to: own.appendingPathExtension("json"))
            try BackupCopies(record: own.appendingPathExtension("json")).copy(games, to: own, name: "three", while: { asked += 1; return asked <= limit })
            left = max(left, Set(files()).subtracting(ModStoreFiles(own)).count)
            check(Set(files()).subtracting(ModStoreFiles(own)).count <= max(0, limit - 6), "stopped after \(limit) questions, no more goes than was asked for")
        }
        check(left == 3 && full == 6, "three make room in the end (\(left) of \(full))")

        // The player deletes the newest two here, and the next ones get their numbers again.
        let lia = try players.add("Lia")
        func liaPlays(_ turns: Range<Int>, _ what: String) throws {
            for turn in turns { try put(what + String(repeating: "x", count: turn), lia.save.home.appendingPathComponent("Documents/a.sav")); try SaveBackup.automatic(of: lia.save); try store.copy(games, to: folder, name: "three") }
        }
        try liaPlays(0..<5, "lia")
        for one in SaveBackup.automaticOnes(of: lia.save).prefix(2) { try one.delete() }
        try liaPlays(0..<3, "more")
        let lias = files().filter { $0.contains("Lia/") }.count
        check(lias == 5, "no more than five stay when numbers come again (\(lias))")
        // One can't be looked at for a moment. A file in its place stands for that.
        let old = SaveBackup.automaticOnes(of: lia.save)[3].url, aside = top.appendingPathComponent("aside")
        try fm.moveItem(at: old, to: aside)
        try put("x", old)
        try store.copy(games, to: folder, name: "three")
        check(files().contains { $0.contains("Lia/" + old.lastPathComponent) }, "the copy of a backup that is still here stays")
        try fm.removeItem(at: old)
        try fm.moveItem(at: aside, to: old)

        // The app was closed while it packed one.
        let packing = fm.temporaryDirectory.appendingPathComponent("HydrogenVM-copies")
        try put("half", packing.appendingPathComponent(".new-1"))
        try store.copy(games, to: folder, name: "three")
        check(!isThere(packing), "what an interrupted copy left behind goes with the next one")

        // The folder can be slow. A game that starts makes a backup on another thread, and doesn't wait for it. The second
        // question comes once the copy has been sent, right before it appears.
        try SaveBackup.create(of: main)
        var free = 0, questions = 0
        try store.copy(games, to: folder, name: "three", while: {
            questions += 1
            let one = DispatchSemaphore(value: 0)
            DispatchQueue.global().async { if SaveSnapshotStore.working.try() { SaveSnapshotStore.working.unlock(); one.signal() } }
            if one.wait(timeout: .now() + 1) == .success { free += 1 }
            return true
        })
        check(questions >= 2 && free == questions, "nothing waits for the folder (\(free) of \(questions))")

        // The player stops it in the middle.
        for _ in 0..<3 { try SaveBackup.create(of: main) }
        let stopped = top.appendingPathComponent("stopped"), own = BackupCopies(record: top.appendingPathComponent("stopped.json"))
        var asked = 0
        try own.copy(games, to: stopped, name: "s", while: { asked += 1; return asked <= 3 })   // the second is made, but never put there
        check(ModStoreFiles(stopped).count == 1 && own.waiting(games, in: "s") == SaveBackup.all(of: main).count + players.all.dropFirst().reduce(0) { $0 + SaveBackup.all(of: $1.save).count } - 1, "once the player has stopped it, nothing more is written (\(ModStoreFiles(stopped)))")

        // The same again in a folder that already has them from an earlier time.
        try store.copy(games, to: folder, name: "three")
        let sooner = ModStoreFiles(folder)
        asked = 0
        let kept = folder.appendingPathComponent(sooner[0]), date = { try? fm.attributesOfItem(atPath: kept.path)[.systemFileNumber] as? Int }, was = date()
        try BackupCopies(record: top.appendingPathComponent("again.json")).copy(games, to: folder, name: "again", while: { asked += 1; return asked <= 1 })
        check(ModStoreFiles(folder) == sooner && date() == was, "and a copy that was there before is still the same")

        // Long names, in letters of three bytes too. What tells two backups apart is at their end.
        for name in [String(repeating: "Before the last boss ", count: 9), String(repeating: "最後のボスの前", count: 20)] {
            let long = game("long " + name.prefix(3)), place = top.appendingPathComponent("long names " + name.prefix(3))
            try put("1", long.home.appendingPathComponent("Documents/a.sav"))
            for _ in 0..<2 { try SaveBackup.create(of: long, label: name) }
            let own = BackupCopies(record: place.appendingPathExtension("json")), all = [BackupCopies.Game(id: "x", name: name + name, version: "1", saves: [(id: "first", player: nil, save: long)])]
            check(try own.copy(all, to: place, name: "long") == 2 && ModStoreFiles(place).count == 2, "two backups with the same long name are two files (\(ModStoreFiles(place)))")
            check(try fm.contentsOfDirectory(atPath: place.path).allSatisfy { !$0.hasSuffix(" ") }, "in a folder that Windows can open too")
            check(SaveBackup.all(of: long).allSatisfy { !$0.name.isEmpty && name.hasPrefix($0.name) }, "and the page shows as much of the name as fits")
        }
    }
}
