import Foundation

/// The bridge to the engine has the real one.
enum HVMLogLevel { case error, stderr, warning, debug, stdout, info }

/// The rules behind the Files screens: what a file is, which files are saves, sorting, safe changes
/// and backups. Compiled with FileModels.swift, SaveCatalog.swift, SaveSnapshotStore.swift,
/// SaveCompression.swift and ConsoleReport.swift; needs no phone.
@main
struct FileModelsTests {
    nonisolated(unsafe) static var checks = 0

    static func check(_ condition: Bool, _ message: String) {
        checks += 1
        if !condition { print("FAILED: \(message)"); exit(1) }
    }

    static func fails(_ work: () throws -> Void) -> Bool {
        do { try work(); return false } catch { return true }
    }

    static func main() throws {
        let fm = FileManager.default
        let root = fm.temporaryDirectory.appendingPathComponent("hvm-files-\(UUID().uuidString)", isDirectory: true)
        let home = root.appendingPathComponent("com.example.birds", isDirectory: true)
        defer { try? fm.removeItem(at: root) }

        @discardableResult
        func write(_ path: String, _ bytes: Data = Data("x".utf8), age: TimeInterval = 0) throws -> URL {
            let url = home.appendingPathComponent(path)
            try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try bytes.write(to: url)
            try fm.setAttributes([.modificationDate: Date(timeIntervalSince1970: 1_700_000_000 - age)], ofItemAtPath: url.path)
            return url
        }

        // MARK: What a file is
        func kind(_ name: String, _ text: String) -> FileKind { FileKind.kind(extension: name, head: Data(text.utf8)) }
        check(kind("dat", "SQLite format 3\0") == .sqlite, "a database is found by its contents")
        check(kind("txt", "SQLite format 3\0") == .sqlite, "contents win over the extension")
        check(kind("sav", "bplist00") == .plist, "a binary property list")
        check(kind("sav", "<?xml version=\"1.0\"?><!DOCTYPE plist") == .plist, "an XML property list")
        check(kind("sav", " {\"coins\": 5}") == .json, "JSON without the extension")
        check(kind("sav", "{ not json") == .text, "a brace alone is not JSON")
        check(kind("cfg", "a=1") == .ini && kind("", "level 3") == .text, "config and text")
        check(FileKind.kind(extension: "sav", head: Data([0x78, 0x9C, 1, 0])) == .compressed, "zlib data")
        check(FileKind.kind(extension: "sav", head: Data([1, 0, 0, 0])) == .binary, "plain data")
        check(FileKind.kind(extension: "sav", head: Data()) == .text, "an empty file opens as text")
        // The first 4096 bytes can end inside a character: 1 letter + 1365 three-byte characters = 4096.
        let japanese = Data(("ab" + String(repeating: "あ", count: 2000)).utf8)
        check(FileKind(url: try write("Documents/ja.sav", japanese), isDirectory: false) == .text, "long Japanese text is text")
        check(FileKind(url: try write("Documents/bad.sav", Data([0xC3, 0x28, 0xA0, 0xA1, 0x41, 0x42])), isDirectory: false) == .binary,
              "bytes that are no text stay data")
        try fm.removeItem(at: home)

        // MARK: Which files are saves
        func group(_ path: String, _ kind: FileKind = .binary) -> SaveGroup? { SaveCatalog.group(path: path, kind: kind) }
        check(group("Documents/slot1/save.dat") == .progress, "Documents")
        check(group("Library/Application Support/game.db", .sqlite) == .progress, "Application Support")
        check(group("Library/files/save.json", .json) == .progress, "an Android game's own folder")
        check(group("Library/Caches/sdcard/Android/data/com.x/files/s.dat") == .progress, "an Android game's shared storage")
        check(group("Library/Caches/sdcard/Android/obb/com.x/main.1.com.x.obb") == nil, "Android game data is no save")
        check(group("Library/Caches/sdcard/Android/data/com.x/cache/a.dat") == nil, "an Android cache is no save")
        check(group("Library/Caches/com.x/a.dat") == nil, "caches are no saves")
        check(group("Library/Preferences/com.x.plist", .plist) == .preferences, "iOS preferences")
        check(group("Library/shared_prefs/com.x.prefs", .text) == .preferences, "Android preferences")
        check(group("Library/Keychains/hvm-keychain.plist", .plist) == .secure, "the keychain")
        check(group("Library/HydrogenVM/last-session.hvmrec") == nil, "the emulator's own recording is no save")
        check(group("Documents/shot.png", .image) == nil && group("Documents/a.log", .text) == nil, "pictures and logs")
        check(group("Documents/.hidden/a.dat") == nil && group("tmp/a.dat") == nil && group("save.dat") == nil, "hidden, temporary, outside")

        try write("Documents/old.dat", age: 500)
        try write("Documents/new.dat", age: 5)
        try write("Documents/art/title.png")
        try write("Library/Preferences/com.x.plist", Data("bplist00".utf8), age: 50)
        try write("Library/Caches/skip.dat")
        let saves = SaveCatalog.scan(home: home)
        check(saves.map(\.item.name) == ["new.dat", "com.x.plist", "old.dat"], "newest first, nothing else: \(saves.map(\.item.name))")
        check(saves[1].folder == "Library/Preferences" && saves[1].group == .preferences, "the folder is kept")
        check(FilePlace.relativePath(of: URL(fileURLWithPath: "/private/var/a/b"), below: URL(fileURLWithPath: "/var/a")) == "b",
              "/private and no /private are one place")
        check(FilePlace.relativePath(of: URL(fileURLWithPath: "/Games/Birds2/x"), below: URL(fileURLWithPath: "/Games/Birds")) == "x",
              "a folder with a longer name is another folder")

        let game = home.appendingPathComponent("Birds.app", isDirectory: true)
        func trail(_ path: String) -> String { FilePlace.trail(to: home.appendingPathComponent(path), home: home, bundle: game) }
        check(trail("Documents/slot1") == "Documents › slot1" && trail("Birds.app/Data") == "Game contents › Data"
              && trail("tmp") == "Temporary", "where a folder is, in words")
        // The modded save's home is somewhere else than the game.
        let modded = root.appendingPathComponent("kept/homes/A")
        check(FilePlace.trail(to: modded.appendingPathComponent("Documents/slot1"), home: modded, bundle: game) == "Documents › slot1"
              && FilePlace.trail(to: game.appendingPathComponent("Data"), home: modded, bundle: game) == "Game contents › Data", "also for the save with mods")

        // MARK: Folders
        let folder = home.appendingPathComponent("Documents", isDirectory: true)
        try write("Documents/file10.dat", Data(count: 10), age: 20)
        try write("Documents/file2.dat", Data(count: 900), age: 30)
        func names(_ sort: FolderSort) throws -> [String] { FolderListing.sorted(try FolderListing.load(folder), by: sort).map(\.name) }
        check(try names(.name) == ["art", "file2.dat", "file10.dat", "new.dat", "old.dat"], "folders first, 2 before 10")
        check(try names(.newest) == ["art", "new.dat", "file10.dat", "file2.dat", "old.dat"], "newest first")
        check(try Array(names(.largest).prefix(3)) == ["art", "file2.dat", "file10.dat"], "largest first")
        check(FolderListing.search("FILE", in: [folder]).count == 2, "search ignores case")
        check(FolderListing.search("title", in: [folder]).map(\.name) == ["title.png"], "search looks inside folders")
        check(FolderListing.search("e", in: [folder], limit: 2).count == 2, "search stops at its limit")
        let total = FolderListing.total(of: folder)
        check(total == .init(files: 5, bytes: 913), "folder size: \(total)")

        // MARK: Changes never replace a file
        try FileChanges.duplicate(folder.appendingPathComponent("old.dat"))
        try FileChanges.duplicate(folder.appendingPathComponent("old.dat"))
        check(fm.fileExists(atPath: folder.appendingPathComponent("old copy.dat").path)
              && fm.fileExists(atPath: folder.appendingPathComponent("old copy 2.dat").path), "copies are numbered")
        try FileChanges.rename(folder.appendingPathComponent("old copy.dat"), to: " kept.dat ")
        check(fm.fileExists(atPath: folder.appendingPathComponent("kept.dat").path), "rename trims spaces")
        check(fails { try FileChanges.rename(folder.appendingPathComponent("kept.dat"), to: "new.dat") }, "rename never replaces")
        for bad in ["", "  ", ".", "..", "a/b", "../up"] {
            check(fails { try FileChanges.rename(folder.appendingPathComponent("kept.dat"), to: bad) }, "refused name '\(bad)'")
        }
        try FileChanges.copy([folder.appendingPathComponent("kept.dat")], into: folder)
        check(fm.fileExists(atPath: folder.appendingPathComponent("kept 2.dat").path), "importing a taken name numbers it")
        try FileChanges.newFolder("art", in: folder)
        try FileChanges.newFile("note.txt", in: folder)
        check(fm.fileExists(atPath: folder.appendingPathComponent("art 2").path), "a new folder never replaces one")
        try FileChanges.delete([folder.appendingPathComponent("art 2"), folder.appendingPathComponent("note.txt")])
        check(!fm.fileExists(atPath: folder.appendingPathComponent("art 2").path), "delete")

        // MARK: Backups
        let birds = GameSave(home: home, backups: home.appendingPathComponent("SaveBackups"), automatic: root.appendingPathComponent("kept/AutomaticBackups"))
        check(SaveBackup.displayName(SaveBackup.folderName(label: "Before the boss")) == "Before the boss", "a label survives")
        check(SaveBackup.displayName("Snapshot 1 (2026-10-29T18-22-01Z)-0A1B2C3D") == "Snapshot 1", "an older backup's name")
        check(SaveBackup.displayName("2026-10-29T18-22-01Z-0A1B2C3D") == "Backup", "an older backup without a label")
        check(SaveBackup.displayName("Before restore-6F9619FF-8B86-D011-B42D-00C04FC964FF") == "Before a restore", "an older safety copy")
        check(SaveBackup.all(of: birds).isEmpty, "no backups yet")
        let backup = try SaveBackup.create(of: birds)
        try Data("changed".utf8).write(to: folder.appendingPathComponent("new.dat"))
        try backup.restore(to: birds)
        check(try Data(contentsOf: folder.appendingPathComponent("new.dat")) == Data("x".utf8), "restore puts the save back")
        let all = SaveBackup.all(of: birds)
        check(all.count == 2 && all.contains { $0.name == "Before a restore" }, "a restore keeps what it replaced: \(all.map(\.name))")
        let safety = all.first { $0.name == "Before a restore" }!
        // A number that was looked for in the save that goes says nothing about the one that comes.
        try fm.createDirectory(at: birds.numberSearch.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: birds.numberSearch)
        try safety.restore(to: birds)
        check(!fm.fileExists(atPath: birds.numberSearch.path), "a restore ends the search for a number")
        check(try Data(contentsOf: folder.appendingPathComponent("new.dat")) == Data("changed".utf8), "so a restore can be undone")
        try backup.rename(to: "Level 5", of: birds)
        check(SaveBackup.all(of: birds).contains { $0.name == "Level 5" }, "rename a backup")
        check(!SaveCatalog.scan(home: home).contains { $0.item.url.path.contains("SaveBackups") }, "backups are not listed as saves")

        // MARK: A report about a game with many mods
        check(ConsoleReport(lines: [("line", .info)]).markdown(limit: -200).isEmpty, "a report with no room left for the console leaves it out")

        // MARK: An Android game's imported .obb files are part of the game, not of its saves
        let obb = "Library/Caches/sdcard/Android/obb/com.x/main.1.com.x.obb"
        let shared = "Library/Caches/sdcard/Android/data/com.x/files/s.dat"
        try write(obb, Data("game".utf8))
        try write(shared, Data("level 1".utf8))
        func text(_ path: String) -> String? { (try? Data(contentsOf: home.appendingPathComponent(path))).map { String(decoding: $0, as: UTF8.self) } }
        let android = try SaveBackup.create(of: birds, label: "Android")
        check(fm.fileExists(atPath: android.url.appendingPathComponent(shared).path), "a backup has the shared-storage save")
        check(!fm.fileExists(atPath: android.url.appendingPathComponent(obb).path), "a backup leaves out the .obb")
        try write(shared, Data("level 9".utf8))
        try android.restore(to: birds)
        check(text(shared) == "level 1" && text(obb) == "game", "restoring keeps the .obb")
        try write("tmp/a.dat")
        try write("Documents/Caches/sdcard/Android/obb/a.dat")
        try write("Documents/Library/Caches/sdcard/Android/obb/a.dat")
        try SaveSnapshotStore.reset(home: home)
        check(text(obb) == "game", "a reset keeps the .obb")
        check(text(shared) == nil && text("Documents/new.dat") == nil && text("Library/Preferences/com.x.plist") == nil
              && text("tmp/a.dat") == nil, "a reset removes the saves")
        check(try fm.contentsOfDirectory(atPath: folder.path).isEmpty, "and everything in Documents")
        check(SaveBackup.all(of: birds).contains { $0.name == "Android" }, "a reset keeps the backups")
        try SaveSnapshotStore.reset(home: home.appendingPathComponent("never-played"))

        // MARK: Automatic backups
        let played = home.appendingPathComponent("played", isDirectory: true), kept = root.appendingPathComponent("kept/com.x/AutomaticBackups")
        let ours = GameSave(home: played, backups: played.appendingPathComponent("SaveBackups"), automatic: kept)
        func save(_ path: String, _ text: String, day: Double) throws {
            let url = played.appendingPathComponent(path)
            try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data(text.utf8).write(to: url)
            try fm.setAttributes([.modificationDate: Date(timeIntervalSince1970: 1_700_000_000.25 + day * 86400)], ofItemAtPath: url.path)
        }
        func automatic() -> [SaveBackup] { SaveBackup.automaticOnes(of: ours) }
        check(try SaveBackup.automatic(of: ours) == nil, "a game that was never played needs no backup")
        try save("Library/HydrogenVM/last-session.hvmrec", "recording", day: 0)
        try save("Library/Caches/pictures/a.png", "cache", day: 0)
        check(try SaveBackup.automatic(of: ours) == nil, "recordings and caches are no save")
        try save("Documents/game.sav", "level 1", day: 0)
        try save("Library/Caches/sdcard/Android/data/com.x/files/s.dat", "level 1", day: 0)
        let first = try SaveBackup.automatic(of: ours)
        check(first?.name == "Automatic", "the first session with a save makes a backup")
        check(!fm.fileExists(atPath: first!.url.appendingPathComponent("Library/HydrogenVM").path), "without the emulator's recordings")
        check(try fm.contentsOfDirectory(atPath: first!.url.appendingPathComponent("Library/Caches").path) == ["sdcard"], "and without the game's caches")
        check(try SaveBackup.automatic(of: ours) == nil, "an unchanged save is not copied again")
        try first!.delete()
        check(try SaveBackup.automatic(of: ours) != nil, "but it is when the player deleted that backup")
        try save("Library/HydrogenVM/last-session.hvmrec", "another recording", day: 1)
        try save("Library/Caches/pictures/b.png", "cache", day: 1)
        check(try SaveBackup.automatic(of: ours) == nil, "nor when only recordings and caches changed")
        try save("Library/Caches/sdcard/Android/data/com.x/files/s.dat", "level 2", day: 1)
        check(try SaveBackup.automatic(of: ours) != nil, "an Android game's save on its card counts, even at the same size")
        let mine = try SaveBackup.create(of: ours, label: "Before the boss")
        for day in 2...9 {
            try save("Documents/game.sav", "level \(day)", day: Double(day))
            check(try SaveBackup.automatic(of: ours) != nil, "a changed save is copied (day \(day))")
        }
        check(automatic().count == SaveBackup.automaticCount, "only the last five automatic ones stay: \(automatic().count)")
        check(fm.fileExists(atPath: mine.url.path), "the player's own backup is never removed for them")
        let saved = Set(automatic().compactMap { try? String(contentsOf: $0.url.appendingPathComponent("Documents/game.sav"), encoding: .utf8) })
        check(saved == ["level 5", "level 6", "level 7", "level 8", "level 9"], "and they are the newest: \(saved)")
        try automatic().first { (try? String(contentsOf: $0.url.appendingPathComponent("Documents/game.sav"), encoding: .utf8)) == "level 7" }!.restore(to: ours)
        check(try String(contentsOf: played.appendingPathComponent("Documents/game.sav"), encoding: .utf8) == "level 7", "one can be put back")
        check(try String(contentsOf: played.appendingPathComponent("Library/HydrogenVM/last-session.hvmrec"), encoding: .utf8) == "another recording"
              && fm.fileExists(atPath: played.appendingPathComponent("Library/Caches/pictures/b.png").path), "and what it left out stays as it is")
        // A backup with caches brings those back, and nothing newer.
        try save("Library/Caches/pictures/c.png", "newer", day: 1)
        try save("Library/Caches/newer/d.png", "newer", day: 1)
        try mine.restore(to: ours)
        check(try fm.contentsOfDirectory(atPath: played.appendingPathComponent("Library/Caches/pictures").path).sorted() == ["a.png", "b.png"]
              && !fm.fileExists(atPath: played.appendingPathComponent("Library/Caches/newer").path), "a backup's own caches replace the present ones")
        // Which of the two a backup is doesn't depend on whether the game had caches when it was made.
        try fm.removeItem(at: played.appendingPathComponent("Library/Caches"))
        let mineWithout = try SaveBackup.create(of: ours, label: "No caches yet")
        try save("Documents/game.sav", "level 10", day: 10)
        guard let without = try SaveBackup.automatic(of: ours) else { print("FAILED: a backup without caches"); exit(1) }
        try save("Library/Caches/later/e.png", "later", day: 10)
        try without.restore(to: ours)
        check(fm.fileExists(atPath: played.appendingPathComponent("Library/Caches/later/e.png").path), "an automatic backup never takes the caches away")
        try mineWithout.restore(to: ours)
        check(!fm.fileExists(atPath: played.appendingPathComponent("Library/Caches/later").path), "the player's own puts back that there were none")
        // The player's own backups never make room, whatever the player calls them.
        try fm.setAttributes([.creationDate: Date(timeIntervalSince1970: 1), .modificationDate: Date(timeIntervalSince1970: 1)], ofItemAtPath: SaveBackup.create(of: ours, label: "Automatic").url.path)
        try SaveBackup.create(of: ours, label: "Mine").rename(to: " Automatic ", of: ours)
        try automatic().last!.rename(to: "Level 4", of: ours)
        try automatic().last!.rename(to: "Automatic", of: ours)
        let own = Set(SaveBackup.all(of: ours).map(\.url)).subtracting(automatic().map(\.url))
        for day in 11...17 {
            try Data("level \(day)".utf8).write(to: played.appendingPathComponent("Documents/game.sav"))
            try SaveBackup.automatic(of: ours)
        }
        check(own.filter { SaveBackup(url: $0, created: Date()).name == "Automatic" }.count == 3 && own.allSatisfy { fm.fileExists(atPath: $0.path) },
              "the player's own stay, also those called Automatic, and so do renamed automatic ones")
        check(automatic().count == SaveBackup.automaticCount, "the automatic ones are still counted")

        /// The next session, after `text` was saved.
        func session(_ text: String, _ save: GameSave = ours) throws -> SaveBackup? {
            try Data(text.utf8).write(to: save.home.appendingPathComponent("Documents/game.sav"))
            return try SaveBackup.automatic(of: save)
        }
        // A game can write what it likes in its own folder, but nothing in there says which backups are deleted.
        check(automatic().allSatisfy { !$0.url.path.hasPrefix(played.path + "/") }, "automatic backups are not in the game's own folder")
        let target = own.first!.lastPathComponent
        for name in [".automatic.json", ".save-only"] {
            try Data("{\"folders\": [\"\(target)\"], \"stamps\": {}, \"number\": 0, \"files\": {}}".utf8).write(to: ours.backups.appendingPathComponent(name))
            try Data("{\"number\": 0, \"files\": {}}".utf8).write(to: own.first!.appendingPathComponent(name))
        }
        for turn in 1...7 { _ = try session("turn \(turn)") }
        check(own.allSatisfy { fm.fileExists(atPath: $0.path) }, "a game can't have the player's backups deleted")
        // The app was closed in the middle of a copy, and before the oldest ones were deleted.
        try fm.createDirectory(at: kept.appendingPathComponent(".snapshot-half/Documents"), withIntermediateDirectories: true)
        for number in 1...3 { try fm.copyItem(at: automatic().last!.url, to: kept.appendingPathComponent("Automatic \(number)")) }
        check(automatic().count == SaveBackup.automaticCount + 3, "as many as an interruption can leave")
        check(try session("after it") != nil && automatic().count == SaveBackup.automaticCount, "the next start tidies that up")
        check(try fm.contentsOfDirectory(atPath: kept.path).count == SaveBackup.automaticCount, "and leaves nothing half copied")
        for number in 1...3 { try fm.copyItem(at: automatic().last!.url, to: kept.appendingPathComponent("Automatic \(number)")) }
        check(try SaveBackup.automatic(of: ours) == nil && automatic().count == SaveBackup.automaticCount, "also when nothing was played since")
        // Some games are played by setting the clock ahead. What was backed up then is not the newest for ever.
        let back = try session("the clock is right again")
        for backup in automatic() where backup.url.lastPathComponent != back?.url.lastPathComponent {
            // A copy is younger, on systems where a folder's date of creation can't be set.
            let later = kept.appendingPathComponent(SaveBackup.folderName(label: "Automatic"))
            try fm.copyItem(at: backup.url, to: later)
            try fm.setAttributes([.creationDate: Date.distantFuture, .modificationDate: Date.distantFuture], ofItemAtPath: later.path)
            try fm.removeItem(at: backup.url)
        }
        check(back != nil && SaveBackup.all(of: ours).first?.url.lastPathComponent != back?.url.lastPathComponent, "going by the date, others are newer")
        check(automatic().first?.url.lastPathComponent == back?.url.lastPathComponent, "a clock that was ahead doesn't cost the newest backup")
        check(try SaveBackup.automatic(of: ours) == nil, "nor is the same save copied at every start")

        // MARK: The save that a game has with mods
        let mods = GameSave(home: root.appendingPathComponent("kept/com.x/Mods/homes/A"), backups: root.appendingPathComponent("kept/com.x/Mods/backups"),
                            automatic: root.appendingPathComponent("kept/com.x/Mods/automatic"))
        try SaveSnapshotStore.create(home: played, destination: mods.home, .everything)
        let normal = SaveBackup.all(of: ours).count
        guard let moddedOne = try session("modded 1", mods) else { print("FAILED: a modded save has automatic backups"); exit(1) }
        _ = try session("modded 2", mods)
        try SaveBackup.create(of: mods, label: "By hand")
        check(SaveBackup.all(of: mods).count == 3 && SaveBackup.all(of: ours).count == normal, "it has backups of its own")
        try moddedOne.restore(to: mods)
        func progress(_ save: GameSave) -> String? { try? String(contentsOf: save.home.appendingPathComponent("Documents/game.sav"), encoding: .utf8) }
        check(progress(mods) == "modded 1" && progress(ours) == "the clock is right again", "and going back to one leaves the normal save alone")

        // MARK: Links that a game made in its save
        // By their full path, as NSFileManager used to keep them, or relative; to a file, a folder and nothing.
        let links = played.appendingPathComponent("Documents/links/deep")
        try fm.createDirectory(at: links, withIntermediateDirectories: true)
        let targets = ["full": played.appendingPathComponent("Documents/game.sav").path, "relative": "../../game.sav", "folder": played.appendingPathComponent("Library").path,
                       "nothing": played.appendingPathComponent("Documents/none").path, "system": "/etc/hosts"]
        for (name, target) in targets { try fm.createSymbolicLink(atPath: links.appendingPathComponent(name).path, withDestinationPath: target) }
        func link(_ name: String, in home: URL) -> URL { home.appendingPathComponent("Documents/links/deep/" + name) }
        for (kind, name) in [(SaveSnapshotStore.Kind.everything, "all"), (.backup, "backup"), (.saveOnly, "save")] {
            let copy = root.appendingPathComponent("linked/" + name)
            try SaveSnapshotStore.create(home: played, destination: copy, kind)
            for name in ["full", "relative"] {   // written as a game does it: through the link
                let file = try FileHandle(forWritingTo: link(name, in: copy))
                try file.truncate(atOffset: 0); try file.write(contentsOf: Data(name.utf8)); try file.close()
                check(try String(contentsOf: copy.appendingPathComponent("Documents/game.sav"), encoding: .utf8) == name && progress(ours) == "the clock is right again",
                      "a \(name) link in a copy leads to the copy (\(kind))")
            }
            try Data("new".utf8).write(to: link("folder", in: copy).appendingPathComponent("new.txt"))
            check(fm.fileExists(atPath: copy.appendingPathComponent("Library/new.txt").path) && !fm.fileExists(atPath: played.appendingPathComponent("Library/new.txt").path),
                  "and so does one to a folder")
            check(try fm.destinationOfSymbolicLink(atPath: link("nothing", in: copy).path) == "../../../Documents/none"
                  && fm.destinationOfSymbolicLink(atPath: link("system", in: copy).path) == "/etc/hosts", "one that leads nowhere yet, and one out of the save")
        }
        try SaveBackup(url: root.appendingPathComponent("linked/backup"), created: Date()).restore(to: ours)
        check(progress(ours) == "relative" && (try? String(contentsOf: link("full", in: played), encoding: .utf8)) == "relative", "a restored link leads to the restored file")
        // Some games keep two saves and a link to the one that counts.
        try SaveBackup.automatic(of: ours)
        check(try SaveBackup.automatic(of: ours) == nil, "links that stayed the same are no reason for a backup")
        try fm.removeItem(at: link("relative", in: played))
        try fm.createSymbolicLink(atPath: link("relative", in: played).path, withDestinationPath: "../../other.sav")
        check(try SaveBackup.automatic(of: ours) != nil, "a link that leads to another file now is one")

        // MARK: A save that is gone, and imported data
        // A page can still show the modded save that was just started over.
        try fm.removeItem(at: mods.home)
        let there = SaveBackup.all(of: mods).count
        check(fails { try SaveBackup.create(of: mods) } && fails { try moddedOne.restore(to: mods) } && SaveBackup.all(of: mods).count == there
              && !fm.fileExists(atPath: mods.home.path), "a save that is gone gives no empty backup, and isn't half put back")
        let imported = root.appendingPathComponent("main.obb"), data = "Library/Caches/sdcard/Android/obb/com.x/main.obb", copy = root.appendingPathComponent("linked/all")
        func importData(_ text: String, also: URL? = nil) throws {
            try Data(text.utf8).write(to: imported)
            try fm.setAttributes([.modificationDate: Date(timeIntervalSince1970: 1)], ofItemAtPath: imported.path)   // it keeps the date of the download
            try SaveSnapshotStore.importGameData(imported, to: "com.x/main.obb", home: played) { also.map { [.init(home: $0)] } ?? [] }
        }
        func dataIn(_ home: URL) -> String? { try? String(contentsOf: home.appendingPathComponent(data), encoding: .utf8) }
        try importData("version 1", also: copy)
        check(dataIn(played) == "version 1" && dataIn(copy) == "version 1" && !fm.fileExists(atPath: imported.path), "imported data is moved in, also for the game with mods")
        for file in [played, copy].map({ $0.appendingPathComponent(data) }) { try fm.setAttributes([.modificationDate: Date(timeIntervalSinceNow: 86400)], ofItemAtPath: file.path) }
        // A file that the game downloaded, under any name, and what is left when the app was closed in the middle of the last try.
        let half = fm.temporaryDirectory.appendingPathComponent("HydrogenVM-game-data"), its = copy.appendingPathComponent(data).deletingLastPathComponent()
        try Data("downloaded".utf8).write(to: its.appendingPathComponent(".new-main.obb"))
        try Data("half".utf8).write(to: half)
        try importData("version 2", also: copy)
        check(dataIn(played) == "version 2" && dataIn(copy) == "version 2", "whatever date the data has that is there")
        check(try fm.contentsOfDirectory(atPath: its.path).sorted() == [".new-main.obb", "main.obb"] && !fm.fileExists(atPath: half.path), "nothing half copied stays, and nothing of the game's goes")
        let fresh = root.appendingPathComponent("fresh"), freshCopy = root.appendingPathComponent("fresh, with mods")
        try Data("first".utf8).write(to: imported)
        try SaveSnapshotStore.importGameData(imported, to: "com.x/main.obb", home: fresh)
        check(dataIn(fresh) == "first" && !fm.fileExists(atPath: freshCopy.path), "and for a game without any data yet, or without mods")
        // Two imports of the same file at once: the game and its copy end up with the same one.
        try fm.createDirectory(at: freshCopy, withIntermediateDirectories: true)
        for turn in 0..<200 {
            let done = DispatchSemaphore(value: 0)
            DispatchQueue.concurrentPerform(iterations: 2) {
                let file = root.appendingPathComponent("import-\($0).obb")
                try? Data("turn \(turn), import \($0)".utf8).write(to: file)
                if (try? SaveSnapshotStore.importGameData(file, to: "com.x/main.obb", home: fresh) { [.init(home: freshCopy)] }) != nil { done.signal() }
            }
            check((0..<2).allSatisfy { _ in done.wait(timeout: .now()) == .success }, "two imports at the same time both work (turn \(turn))")
            check(dataIn(fresh)?.hasPrefix("turn \(turn), import ") == true && dataIn(fresh) == dataIn(freshCopy), "and come one after the other (turn \(turn))")
        }
        // Nor does one get lost in the folders of a save that is being put back. It comes when the old data has just been copied
        // for the new folders. The game's caches are copied too, so that there is some time left then.
        let earlier = root.appendingPathComponent("fresh, earlier")
        for n in 0..<100 { try fm.createDirectory(at: fresh.appendingPathComponent("Library/Caches/\(n)"), withIntermediateDirectories: true) }
        try fm.createDirectory(at: fresh.appendingPathComponent("Documents"), withIntermediateDirectories: true)
        try SaveSnapshotStore.create(home: fresh, destination: earlier, .saveOnly)
        var during = 0, turns = 0
        while during < 20, turns < 200 {
            turns += 1
            let file = root.appendingPathComponent("import.obb"), ended = DispatchSemaphore(value: 0), restored = DispatchSemaphore(value: 0)
            try Data("turn \(turns)".utf8).write(to: file)
            DispatchQueue.global().async {
                if (try? SaveSnapshotStore.restore(snapshot: earlier, home: fresh)) != nil { restored.signal() }
                ended.signal()
            }
            var seen = false, over = false
            while !seen, !over {
                let stage = try fm.contentsOfDirectory(atPath: fresh.path).first { $0.hasPrefix(".restore-") }
                seen = stage.map { fm.fileExists(atPath: fresh.appendingPathComponent($0 + "/new/" + data).path) } ?? false
                over = ended.wait(timeout: .now()) == .success
            }
            try SaveSnapshotStore.importGameData(file, to: "com.x/main.obb", home: fresh)
            if !over { ended.wait() }
            during += over ? 0 : 1   // or it was put back before anyone looked, which says nothing
            check(restored.wait(timeout: .now()) == .success && dataIn(fresh) == "turn \(turns)", "an import while a save is put back is there afterwards (turn \(turns))")
        }
        check(during == 20, "and it really came in the middle (\(during) of \(turns))")
        // The game's copy with mods can be another one by the time that a long import gets there.
        try Data("version 3".utf8).write(to: imported)
        let waited = DispatchSemaphore(value: 0)
        try SaveSnapshotStore.importGameData(imported, to: "com.x/main.obb", home: played) {
            DispatchQueue.global().async { if !SaveSnapshotStore.working.try() { waited.signal() } else { SaveSnapshotStore.working.unlock() } }
            check(waited.wait(timeout: .now() + 5) == .success, "nothing starts over between looking for the copy and importing")
            return [.init(home: copy)]
        }
        check(dataIn(played) == "version 3" && dataIn(copy) == "version 3", "an import reaches the copy that the game has now")
        // A folder of that name is in the way in the game with mods.
        let taken = copy.appendingPathComponent(data)
        try fm.removeItem(at: taken)
        try fm.createDirectory(at: taken.appendingPathComponent("its own"), withIntermediateDirectories: true)
        func onlyWithoutMods(_ body: () throws -> Void) -> Bool {
            do { try body(); return false } catch {
                guard let trouble = error as? SaveSnapshotStore.NotEverywhere else { return false }
                return trouble.localizedDescription.hasPrefix("The game has this data now, but the game with mods couldn't get it.") && trouble.localizedDescription.contains(trouble.reason.localizedDescription)
            }
        }
        check(onlyWithoutMods { try importData("version 4", also: copy) } && dataIn(played) == "version 4", "what is wrong in the game with mods doesn't keep the data from the game, and is told")
        check(fm.fileExists(atPath: taken.appendingPathComponent("its own").path) && !fm.fileExists(atPath: half.path), "nothing is lost or left there")
        try fm.removeItem(at: taken)
        // The other way round nothing has changed yet.
        let itsPlace = played.appendingPathComponent(data)
        try importData("version 3", also: copy)
        try fm.removeItem(at: itsPlace)
        try fm.createDirectory(at: itsPlace, withIntermediateDirectories: false)
        check(fails { try importData("version 4", also: copy) } && !onlyWithoutMods { try importData("version 4", also: copy) } && dataIn(copy) == "version 3" && fm.fileExists(atPath: imported.path),
              "an import that the game can't have changes nothing")
        try fm.removeItem(at: itsPlace)
        try importData("version 3", also: copy)
        // A game can make the folder a link to where it isn't let in itself.
        let other = root.appendingPathComponent("other-game/Documents")
        try fm.createDirectory(at: other, withIntermediateDirectories: true)
        for (home, linked) in [(copy, "Library/Caches/sdcard"), (played, "Library/Caches/sdcard"), (copy, "Library/Caches/sdcard/Android/obb/com.x"), (played, "Library/Caches/sdcard/Android/obb/com.x")] {
            let folder = home.appendingPathComponent(linked), aside = root.appendingPathComponent("aside")
            try fm.moveItem(at: folder, to: aside)
            defer { try? fm.removeItem(at: folder); try? fm.moveItem(at: aside, to: folder) }
            try fm.createSymbolicLink(at: folder, withDestinationURL: other)
            check(fails { try importData("version 4", also: copy) } && (try? fm.contentsOfDirectory(atPath: other.path))?.isEmpty == true, "game data is never written through a link that leads out of the game's folder")
            check(home == copy ? dataIn(played) == "version 4" : dataIn(copy) == "version 3" && fm.fileExists(atPath: imported.path), "the game gets its data whatever the one with mods did, and that one only with it")
        }

        // A game can also keep all of that in another of its own folders, and only have a link to it.
        let linkedHome = root.appendingPathComponent("card"), card = linkedHome.appendingPathComponent("Documents/card/Android")
        let progress = card.appendingPathComponent("data/s.dat"), linkedData = linkedHome.appendingPathComponent(data)
        for folder in ["Documents", "Library/Caches", "tmp"] { try fm.createDirectory(at: linkedHome.appendingPathComponent(folder), withIntermediateDirectories: true) }
        for (kind, withData) in [(SaveSnapshotStore.Kind.backup, true), (.saveOnly, true), (.backup, false), (.saveOnly, false)] {
            try? fm.removeItem(at: card)
            try? fm.removeItem(at: linkedHome.appendingPathComponent("Library/Caches/sdcard"))
            try fm.createDirectory(at: progress.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.createSymbolicLink(atPath: linkedHome.appendingPathComponent("Library/Caches/sdcard").path, withDestinationPath: "../../Documents/card")
            try Data("level 1".utf8).write(to: progress)
            func putData(_ version: String) throws {
                try fm.createDirectory(at: linkedData.deletingLastPathComponent(), withIntermediateDirectories: true)
                try Data(version.utf8).write(to: linkedData)
            }
            if withData { try putData("game") }
            let recording = linkedHome.appendingPathComponent("Library/HydrogenVM/log")
            try fm.createDirectory(at: recording.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data("1".utf8).write(to: recording)
            let snapshot = root.appendingPathComponent("card \(kind) \(withData)")
            try SaveSnapshotStore.create(home: linkedHome, destination: snapshot, kind)
            check(!fm.fileExists(atPath: snapshot.appendingPathComponent("Documents/card/Android/obb").path), "an Android game's data is in no backup, also where a link leads to it (\(kind), \(withData))")
            // As in a backup from before that was so.
            if withData { try fm.copyItem(at: card.appendingPathComponent("obb"), to: snapshot.appendingPathComponent("Documents/card/Android/obb")) }
            let modded = root.appendingPathComponent("card modded \(kind) \(withData)")
            try SaveSnapshotStore.create(home: linkedHome, destination: modded, .everything)
            check((dataIn(modded) == "game") == withData, "the save that a modded game starts with has the game's data, also where a link leads to it")
            try putData("game 2")
            try Data("2".utf8).write(to: recording)
            try Data("level 2".utf8).write(to: progress)
            try SaveSnapshotStore.restore(snapshot: snapshot, home: linkedHome)
            check((try? String(contentsOf: progress, encoding: .utf8)) == "level 1" && (try? String(contentsOf: linkedData, encoding: .utf8)) == "game 2" &&
                  (try? fm.destinationOfSymbolicLink(atPath: linkedHome.appendingPathComponent("Library/Caches/sdcard").path)) == "../../Documents/card",
                  "a save with a link from one of its folders to another can be put back (\(kind), \(withData))")
            check((try? String(contentsOf: recording, encoding: .utf8)) == (kind == .backup ? "1" : "2"), "what a backup has besides an Android game's data is put back, and the rest stays (\(kind))")
            guard withData else { continue }
            try fm.removeItem(at: linkedData)
            try SaveSnapshotStore.restore(snapshot: snapshot, home: linkedHome)
            check(dataIn(linkedHome) == "game", "data that only an older backup has comes back with it (\(kind))")
            // As in a backup from before links were made to stay in it.
            let link = snapshot.appendingPathComponent("Library/Caches/sdcard")
            try fm.removeItem(at: link)
            try fm.createSymbolicLink(at: link, withDestinationURL: linkedHome.appendingPathComponent("Documents/card"))
            try putData("game 3")
            try Data("level 3".utf8).write(to: progress)
            try SaveSnapshotStore.restore(snapshot: snapshot, home: linkedHome)
            check((try? String(contentsOf: progress, encoding: .utf8)) == "level 1" && dataIn(linkedHome) == "game 3", "a backup with a link into the save it is put over is put back whole, and the data stays (\(kind))")
            // And one with a link to somewhere else.
            try fm.removeItem(at: link)
            try fm.createSymbolicLink(at: link, withDestinationURL: other)
            try Data("level 3".utf8).write(to: progress)
            check(fails { try SaveSnapshotStore.restore(snapshot: snapshot, home: linkedHome) } && (try? String(contentsOf: progress, encoding: .utf8)) == "level 3" && dataIn(linkedHome) == "game 3" &&
                  (try? fm.contentsOfDirectory(atPath: other.path))?.isEmpty == true, "one that would put the data into another game changes nothing (\(kind))")
        }
        // New data for the game is no change to its save, and Start Over keeps it.
        let linkedSave = GameSave(home: linkedHome, backups: root.appendingPathComponent("card backups"), automatic: root.appendingPathComponent("card automatic"))
        let beforeNewData = try SaveBackup.automatic(of: linkedSave)
        try Data("game 4".utf8).write(to: linkedData)
        let afterNewData = try SaveBackup.automatic(of: linkedSave)
        check(beforeNewData != nil && afterNewData == nil, "new data for a game makes no automatic backup, also where a link leads to it")
        try SaveSnapshotStore.reset(home: linkedHome)
        check(!fm.fileExists(atPath: progress.path) && dataIn(linkedHome) == "game 4", "a save is cleared and the game's data stays, also where a link leads to it")
        // A backup from before the game moved its card.
        let unmoved = root.appendingPathComponent("card unmoved")
        for folder in ["Documents", "Library/Caches/sdcard/Android/data"] { try fm.createDirectory(at: unmoved.appendingPathComponent(folder), withIntermediateDirectories: true) }
        try SaveSnapshotStore.restore(snapshot: unmoved, home: linkedHome)
        check(dataIn(linkedHome) == "game 4" && !fm.fileExists(atPath: linkedHome.appendingPathComponent("Documents/card").path), "the data goes, once, where the backup has the card")
        // Where a game made the data folder itself a link, it keeps the data in its save.
        let inSave = root.appendingPathComponent("data in the save"), itsFolder = inSave.appendingPathComponent("Documents/obb/com.x"), dataLink = inSave.appendingPathComponent("Library/Caches/sdcard/Android/obb")
        for folder in [itsFolder, dataLink.deletingLastPathComponent()] { try fm.createDirectory(at: folder, withIntermediateDirectories: true) }
        try fm.createSymbolicLink(atPath: dataLink.path, withDestinationPath: "../../../../Documents/obb")
        let save = GameSave(home: inSave, backups: root.appendingPathComponent("its backups"), automatic: root.appendingPathComponent("its automatic"))
        for automatic in [false, true] {
            func put(_ text: String) throws {
                try Data(text.utf8).write(to: imported)
                try SaveSnapshotStore.importGameData(imported, to: "com.x/main.obb", home: inSave)
            }
            try put("then \(automatic)")
            let backup = automatic ? try SaveBackup.automatic(of: save) : try SaveBackup.create(of: save)
            try put("now \(automatic)")
            try backup?.restore(to: save)
            check(dataIn(inSave) == "then \(automatic)", "data that a game keeps in its save is put back with it (automatic: \(automatic))")
            let before = SaveBackup.all(of: save).first { $0.name == "Before a restore" }
            try before?.restore(to: save)
            check(dataIn(inSave) == "now \(automatic)" && before != nil, "and what was there before isn't lost (automatic: \(automatic))")
            for old in SaveBackup.all(of: save) { try old.delete() }
        }
        // A backup from when that link led nowhere yet.
        try fm.removeItem(at: itsFolder.deletingLastPathComponent())
        let early = try SaveBackup.create(of: save)
        try fm.removeItem(at: dataLink)
        try importData("a folder", also: inSave)
        try early.restore(to: save)
        check(dataIn(inSave) == "a folder", "a link that leads nowhere doesn't take the place of the data")
        // Where a game has put a link in the place of one of its folders. It can lead to another game, or nowhere.
        func at(_ path: String) -> URL { root.appendingPathComponent("swapped/" + path) }
        func fill(_ path: String, _ text: String = "x") throws {
            try fm.createDirectory(at: at(path).deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data(text.utf8).write(to: at(path))
        }
        func link(_ path: String, to target: String) throws {
            try fm.createDirectory(at: at(path).deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.createSymbolicLink(atPath: at(path).path, withDestinationPath: target)
        }
        func holds(_ path: String) -> String? { try? String(contentsOf: at(path), encoding: .utf8) }
        func isThere(_ path: String) -> Bool { (try? fm.attributesOfItem(atPath: at(path).path)) != nil }
        for folder in ["Documents", "Library", "tmp"] {
            try fill("other/\(folder)/Caches/theirs.dat", "theirs")
            for name in ["Documents", "Library", "tmp"] { try fill("\(folder) game/\(name)/mine.dat") }
            try fm.removeItem(at: at("\(folder) game/\(folder)"))
            try link("\(folder) game/\(folder)", to: "../other/\(folder)")
            try SaveSnapshotStore.reset(home: at("\(folder) game"))
            check(holds("other/\(folder)/Caches/theirs.dat") == "theirs", "clearing a game's save leaves another game's alone, also where its \(folder) is a link to that")
            check(!isThere("\(folder) game/\(folder)") && !["Documents", "Library", "tmp"].contains { isThere("\(folder) game/\($0)/mine.dat") }, "that link goes, and the rest of its save (\(folder))")
        }
        for (name, links) in [("the whole Library", ["Library/Caches/sdcard": "../../Library"]),
                              ("a link to a link", ["Library/Caches/sdcard": "../../Documents/card", "Documents/card": "../Library"])] {
            for (path, target) in links { try link("\(name)/\(path)", to: target) }
            for number in 0..<8 { try fill("\(name)/Library/Caches/\(number)/a.dat") }
            try fill("\(name)/Library/Android/obb/com.x/main.obb", "game")
            for path in ["Library/Android/data/s.dat", "Documents/s.dat", "tmp/a.dat"] { try fill("\(name)/\(path)") }
            try SaveSnapshotStore.reset(home: at(name))
            check(holds("\(name)/\(data)") == "game", "the game still finds its data after its save was cleared, where its card is \(name)")
            check(!["Library/Android/data", "Documents/s.dat", "tmp/a.dat", "Library/Caches/0", "Library/Caches/7"].contains { isThere("\(name)/\($0)") }, "and all else is cleared (\(name))")
            try fm.removeItem(at: at("\(name)/Library/Android"))
            try SaveSnapshotStore.reset(home: at(name))
            check(!isThere("\(name)/Library/Caches"), "without data such a link goes too (\(name))")
        }
        for folder in ["Documents", "Library"] { try fm.createDirectory(at: at("backup/" + folder), withIntermediateDirectories: true) }
        try fill("backup/.save-only", "")
        try fill("backup/Documents/s.dat", "saved")
        try fill("restored/tmp/a.dat")
        try link("restored/Documents", to: "nowhere")
        try link("restored/Library", to: "../other/Library")
        try SaveSnapshotStore.restore(snapshot: at("backup"), home: at("restored"))
        check(holds("restored/Documents/s.dat") == "saved", "a backup is put back in the place of a link that leads nowhere")
        check(!isThere("restored/Library/Caches/theirs.dat") && holds("other/Library/Caches/theirs.dat") == "theirs", "and brings nothing from another game")

        print("file model tests passed: \(checks) checks")
    }
}
