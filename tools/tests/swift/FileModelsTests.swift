import Foundation

/// The rules behind the Files screens: what a file is, which files are saves, sorting, safe changes
/// and backups. Compiled with FileModels.swift, SaveCatalog.swift, SaveSnapshotStore.swift and
/// SaveCompression.swift; needs no phone.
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
        try safety.restore(to: birds)
        check(try Data(contentsOf: folder.appendingPathComponent("new.dat")) == Data("changed".utf8), "so a restore can be undone")
        try backup.rename(to: "Level 5", of: birds)
        check(SaveBackup.all(of: birds).contains { $0.name == "Level 5" }, "rename a backup")
        check(!SaveCatalog.scan(home: home).contains { $0.item.url.path.contains("SaveBackups") }, "backups are not listed as saves")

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

        print("file model tests passed: \(checks) checks")
    }
}
