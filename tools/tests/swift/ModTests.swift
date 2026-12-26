import Foundation
import zlib

/// Mods: which .zip files are refused, where files land, and that the game and its save are never
/// touched. Compiled with ModPackage.swift, ModStore.swift and SaveSnapshotStore.swift; needs no phone.
@main
struct ModTests {
    nonisolated(unsafe) static var checks = 0

    static func check(_ condition: Bool, _ message: String) {
        checks += 1
        if !condition { print("FAILED: \(message)"); exit(1) }
    }

    static func error(_ work: () throws -> Void) -> ModError? {
        do { try work(); return nil } catch { return error as? ModError }
    }

    struct File {
        var path: String, data = Data(), deflate = false, link = false, encrypted = false
        /// What the .zip claims, when that is a lie.
        var size: Int?, crc: UInt32?
    }

    /// A .zip written from the format's description (PKWARE APPNOTE), not with the code under test.
    static func zip(_ files: [File], comment: String = "") -> Data {
        var out = Data(), directory = Data()
        func u16(_ value: Int, _ data: inout Data) { data.append(UInt8(value & 0xFF)); data.append(UInt8(value >> 8 & 0xFF)) }
        func u32(_ value: Int, _ data: inout Data) { u16(value & 0xFFFF, &data); u16(value >> 16 & 0xFFFF, &data) }
        for file in files {
            let name = Data(file.path.utf8), offset = out.count
            let packed = file.deflate ? deflated(file.data) : file.data
            let crc = Int(file.crc ?? UInt32(file.data.withUnsafeBytes { crc32(0, $0.bindMemory(to: Bytef.self).baseAddress, uInt(file.data.count)) }))
            func common(_ data: inout Data) {
                u16(20, &data); u16(file.encrypted ? 1 : 0, &data); u16(file.deflate ? 8 : 0, &data); u32(0, &data)
                u32(crc, &data); u32(packed.count, &data); u32(file.size ?? file.data.count, &data); u16(name.count, &data)
            }
            u32(0x0403_4B50, &out); common(&out); u16(0, &out); out.append(name); out.append(packed)
            u32(0x0201_4B50, &directory); u16(0x0314, &directory); common(&directory)
            u16(0, &directory); u16(0, &directory); u16(0, &directory); u16(0, &directory)
            u32((file.link ? 0o120777 : 0o100644) << 16, &directory); u32(offset, &directory); directory.append(name)
        }
        let start = out.count
        out.append(directory)
        u32(0x0605_4B50, &out); u32(0, &out); u16(files.count, &out); u16(files.count, &out)
        u32(directory.count, &out); u32(start, &out); u16(comment.utf8.count, &out); out.append(Data(comment.utf8))
        return out
    }

    static func deflated(_ data: Data) -> Data {
        var length = compressBound(uLong(data.count))
        var out = Data(count: Int(length))
        _ = out.withUnsafeMutableBytes { target in
            data.withUnsafeBytes { compress(target.bindMemory(to: Bytef.self).baseAddress, &length, $0.bindMemory(to: Bytef.self).baseAddress, uLong(data.count)) }
        }
        return out.prefix(Int(length)).dropFirst(2).dropLast(4)   // without zlib's own header and checksum
    }

    static func main() throws {
        let fm = FileManager.default
        let top = fm.temporaryDirectory.appendingPathComponent("hvm-mods-\(UUID().uuidString)", isDirectory: true)
        defer { try? fm.removeItem(at: top) }
        let home = top.appendingPathComponent("com.example.game", isDirectory: true)
        let bundle = home.appendingPathComponent("My Game.app", isDirectory: true)
        func put(_ path: String, _ data: Data) throws {
            let url = home.appendingPathComponent(path)
            try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try data.write(to: url)
        }
        func text(_ url: URL) -> String? { (try? Data(contentsOf: url)).map { String(decoding: $0, as: UTF8.self) } }
        let code = Data([0xCE, 0xFA, 0xED, 0xFE, 0x0C, 0, 0, 0])
        func install(version: String) throws {
            // As text: the serializer writes the entries in a different order each time.
            try put("My Game.app/Info.plist", Data("<plist version=\"1.0\"><dict><key>CFBundleExecutable</key><string>Game</string><key>CFBundleShortVersionString</key><string>\(version)</string></dict></plist>".utf8))
        }
        try install(version: "1.4")
        try put("My Game.app/Game", code)
        try put("My Game.app/helper", code)
        try put("My Game.app/sky.png", Data("day".utf8))
        try put("My Game.app/Levels/1.plist", Data("level one".utf8))
        try put("My Game.app/Levels/icon.png", Data("a".utf8))
        try put("My Game.app/Menu/icon.png", Data("b".utf8))
        try put("Documents/game.sav", Data("level 7".utf8))
        try put("Library/Caches/sdcard/Android/obb/com.x/main.obb", Data("big".utf8))

        /// Every file of the game and its save, to show that nothing changed.
        func original() -> [String: Data] {
            var all: [String: Data] = [:]
            for root in ["My Game.app", "Documents", "Library"] {
                let folder = home.appendingPathComponent(root)
                for path in ModStore.files(in: folder) { all[root + "/" + path] = try? Data(contentsOf: folder.appendingPathComponent(path)) }
            }
            return all
        }
        let before = original()
        check(before.count == 9, "the made-up game is complete")

        // As in the app: the mods are kept somewhere else than the game.
        let kept = top.appendingPathComponent("Application Support/com.example.game/Mods", isDirectory: true)
        let store = ModStore(home: home, bundle: bundle, gameID: "com.example.game", folder: kept)
        var number = 0
        func add(_ files: [File], name: String = "mod", comment: String = "") throws -> (mod: Mod, skipped: Int) {
            number += 1
            let url = top.appendingPathComponent("zips/\(number)/\(name).zip")
            try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try zip(files, comment: comment).write(to: url)
            return try store.add(url)
        }
        func json(_ text: String) -> File { File(path: "mod.json", data: Data(text.utf8)) }
        let night = File(path: "sky.png", data: Data("night".utf8))

        // MARK: What is refused
        for path in ["../evil.png", "a/../../evil.png", "/etc/evil.png", "a\\..\\evil.png", "./evil.png", "a//evil.png"] {
            check(error { _ = try add([night, File(path: path, data: Data("x".utf8))]) } == .unsafePath(path), "refused path \(path)")
        }
        check(error { _ = try add([File(path: "sky.png", data: Data("/etc/passwd".utf8), link: true)]) } == .unsafePath("sky.png"), "a link")
        for path in ["Game", "helper", "Info.plist", "info.PLIST", "Payload/My Game.app/Game"] {
            let name = path.components(separatedBy: "/").last!
            check(error { _ = try add([File(path: path, data: Data("x".utf8))]) }.map { if case .program = $0 { true } else { false } } == (name == "info.PLIST" ? false : true),
                  "program file \(path)")
        }
        let named = json(#"{"name": "Night", "author": "someone", "version": "2", "game": {"id": "com.example.game"}}"#)
        for path in ["info.PLIST", "GAME", "HELPER", "extra.dylib", "lib/x.so", "classes2.DEX", "base.apk", "Frameworks/a.png", "_CodeSignature/CodeResources"] {
            check(error { _ = try add([named, File(path: path, data: Data("x".utf8))]) } == .program(path), "a mod for this game can't add \(path)")
        }
        for magic: [UInt8] in [[0xCE, 0xFA, 0xED, 0xFE], [0xCF, 0xFA, 0xED, 0xFE], [0xCA, 0xFE, 0xBA, 0xBE], [0x7F, 0x45, 0x4C, 0x46], [0x64, 0x65, 0x78, 0x0A]] {
            check(error { _ = try add([File(path: "sky.png", data: Data(magic + [0, 0]))]) } == .program("sky.png"), "a program that calls itself a picture")
        }
        for path in ["Levels", "Menu"] {
            check(error { _ = try add([named, File(path: path, data: Data("x".utf8))]) } == .notAFile(path), "a file in the place of the game's folder \(path)")
        }
        check(error { _ = try add([json(#"{"game": {"id": "com.other"}}"#), night]) } == .wrongGame("com.other"), "another game's mod")
        check(error { _ = try add([json(#"{"game": {"id": "com.example.game", "versions": ["1.0", "1.1"]}}"#), night]) } == .wrongVersion("1.0, 1.1"), "another version's mod")
        check(error { _ = try add([json(#"{"schema": 2}"#), night]) } == .tooNew, "a newer kind of mod")
        check(error { _ = try add([json(#"{"options": [{"name": "Sky"}]}"#), night]) } == .tooNew, "choices, which are not supported yet")
        check(error { _ = try add([json("not json"), night]) } == .damaged, "a broken mod.json")
        check(error { _ = try add([File(path: "readme.txt", data: Data("hi".utf8))]) } == .nothingFits, "nothing for this game")
        check(error { _ = try add([]) } == .nothingFits, "an empty .zip")
        check(error { _ = try add([File(path: "icon.png", data: Data("x".utf8))]) } == .nothingFits, "a loose file with two places is not guessed")
        let long = Data(repeating: 65, count: 100_000)
        check(error { _ = try add([File(path: "sky.png", data: long, deflate: true, size: 10)]) } == .damaged, "more data than promised")
        check(error { _ = try add([File(path: "sky.png", data: long, deflate: true, size: 200_000)]) } == .damaged, "less data than promised")
        check(error { _ = try add([File(path: "sky.png", data: long, deflate: true, size: 600 << 20)]) } == .tooLarge, "a huge file")
        check(error { _ = try add((0..<5).map { File(path: "\($0).png", size: 450 << 20) }) } == .tooLarge, "too much altogether")
        check(error { _ = try add([File(path: "sky.png", data: long, size: 10)]) } == .damaged, "an unpacked file that is longer than promised")
        check(error { _ = try add([File(path: "sky.png", data: long, crc: 1)]) } == .damaged, "a wrong checksum")
        check(error { _ = try add([File(path: "sky.png", data: long, encrypted: true)]) } == .damaged, "an encrypted file")
        // Cut or changed anywhere, a .zip is read or refused, never a crash.
        let whole = zip([night, File(path: "Levels/1.plist", data: long, deflate: true)])
        let broken = top.appendingPathComponent("broken.zip")
        for at in stride(from: 0, to: whole.count, by: 3) {
            for bytes in [Data(whole.prefix(at)), Data(whole.enumerated().map { $0.offset == at ? ~$0.element : $0.element })] {
                try bytes.write(to: broken)
                _ = error { let reader = try ZipReader(url: broken); for entry in reader.entries { _ = try reader.contents(entry) } }
            }
        }
        check(store.mods.isEmpty, "no refused mod is in the list")
        let packages = kept.appendingPathComponent("packages")
        check(((try? fm.contentsOfDirectory(atPath: packages.path)) ?? []).isEmpty, "and none left files behind")
        check(!fm.fileExists(atPath: top.appendingPathComponent("evil.png").path), "nothing was written outside")

        // MARK: Where files land
        check(store.launch == nil && !store.needsRebuild, "without mods the game itself runs")
        let first = try add([night, File(path: "readme.txt", data: Data("hi".utf8))], name: "Night sky", comment: "a comment")
        check(first.mod.info.name == "Night sky" && first.mod.files == 1 && first.skipped == 1, "a plain .zip is named after its file")
        check(store.launch == nil && !first.mod.isOn, "a new mod starts switched off")
        let wrapped = try add([File(path: "Pack/", data: Data()), File(path: "Pack/Levels/1.plist", data: long, deflate: true), File(path: "__MACOSX/x", data: Data("x".utf8))]).mod
        check(try Data(contentsOf: store.package(wrapped).appendingPathComponent("Levels/1.plist")) == long, "a folder around the files is ignored, and a packed file unpacked")
        try store.remove(wrapped)
        let ipa = try add([File(path: "Payload/My Game.app/sky.png", data: Data("x".utf8))]).mod
        check(ModStore.files(in: store.package(ipa)) == ["sky.png"], "laid out as in an .ipa")
        try store.remove(ipa)
        let loose = try add([File(path: "1.plist", data: Data("x".utf8))]).mod
        check(ModStore.files(in: store.package(loose)) == ["Levels/1.plist"], "a loose file goes where the game has that name")
        try store.remove(loose)
        let full = try add([File(path: "Dusk/mod.json", data: Data(#"{"format": "hydrogenvm-mod", "schema": 1, "name": "Dusk", "author": "someone", "version": "2", "game": {"id": "com.example.game", "versions": ["1.4"]}, "files": "files/"}"#.utf8)),
                            File(path: "Dusk/files/sky.png", data: Data("dusk".utf8)), File(path: "Dusk/files/New/extra.png", data: Data("new".utf8)),
                            File(path: "Dusk/readme.txt", data: Data("hi".utf8))]).mod
        check(full.info == ModInfo(name: "Dusk", author: "someone", version: "2"), "mod.json names the mod")
        check(ModStore.files(in: store.package(full)) == ["New/extra.png", "sky.png"], "and says where its files are; it may add new ones")

        // MARK: On, off, order
        /// What the game would start from right now. Every change makes a new copy.
        func now() -> ModStore.Launch { guard let launch = store.launch else { print("FAILED: the copy should start"); exit(1) }; return launch }
        func modded(_ path: String) -> String? { text(now().bundle.appendingPathComponent(path)) }
        func progress() -> String? { store.moddedSave.flatMap { text($0.home.appendingPathComponent("Documents/game.sav")) } }
        func play(_ save: String) throws { try Data(save.utf8).write(to: store.moddedSave!.home.appendingPathComponent("Documents/game.sav")) }
        func homes() -> Int { ((try? fm.contentsOfDirectory(atPath: kept.appendingPathComponent("homes").path)) ?? []).count }
        func copies() -> Int { ((try? fm.contentsOfDirectory(atPath: kept.appendingPathComponent("games").path)) ?? []).count }
        try store.setOn(true, first.mod)
        check(now().bundle.lastPathComponent == "My Game.app" && now().bundle.path != bundle.path, "the copy has the game's name")
        check(now().mods == ["Night sky"], "and says which mods are in it")
        check(modded("sky.png") == "night", "with the mod's file")
        check(try Data(contentsOf: now().bundle.appendingPathComponent("Game")) == code, "and the game's own program")
        check(progress() == "level 7", "it starts from the player's save")
        check(text(now().save.home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/main.obb")) == "big", "an Android game's data is there")
        try play("level 9")
        try store.setOn(true, full)
        check(modded("sky.png") == "dusk", "of two mods the lower one wins")
        check(store.conflicts().map(\.path) == ["sky.png"] && store.conflicts()[0].mods == ["Night sky", "Dusk"], "and the app can say so")
        try store.move(full, by: -1)
        check(modded("sky.png") == "night" && now().mods == ["Dusk", "Night sky"], "the order can be changed")
        check(modded("New/extra.png") == "new", "both stay on")
        try store.move(full, by: -1)
        check(store.mods.map(\.info.name) == ["Dusk", "Night sky"], "the first can't move further up")

        // MARK: A change while a game starts or runs
        guard let playing = store.start() else { print("FAILED: the modded game should start"); exit(1) }
        try store.setOn(false, full)
        try store.setOn(true, full)
        try store.setOn(false, full)
        store.removeOldCopies()
        check(text(playing.bundle.appendingPathComponent("New/extra.png")) == "new", "the copy a game runs from stays, whatever is changed meanwhile")
        check(modded("New/extra.png") == nil, "a mod that is off leaves nothing")
        check(error { try store.resetSave() } == .playing, "its save is not started over while it runs")
        try Data("level 10".utf8).write(to: playing.save.home.appendingPathComponent("Documents/game.sav"))
        check(progress() == "level 10" && homes() == 1, "so what is played now is kept")
        try play("level 9")
        // The player closes the game and starts it again, while the first one is still saving.
        let next = store.start()
        store.removeOldCopies()
        check(next?.bundle != playing.bundle && fm.fileExists(atPath: playing.bundle.path), "a game that is closing keeps its copy")
        ModStore.ended(playing)
        check(error { try store.resetSave() } == .playing, "the save is in use until the last one has ended")
        try store.setOn(true, full)
        store.removeOldCopies()
        check(next != nil && fm.fileExists(atPath: next!.bundle.path), "the end of one session doesn't let go of the next one's copy")
        try store.setOn(false, full)
        ModStore.ended(next)
        store.removeOldCopies()
        check(copies() == 1 && modded("sky.png") == "night", "afterwards only the copy in use is left")
        for _ in 0..<20 {   // two pages of the same game
            DispatchQueue.concurrentPerform(iterations: 2) { try? store.setOn($0 == 0, $0 == 0 ? full : first.mod) }
            check(now().mods == ["Dusk"] && modded("sky.png") == "dusk", "two changes at once both count")
            DispatchQueue.concurrentPerform(iterations: 2) { try? store.setOn($0 == 1, $0 == 0 ? full : first.mod) }
            check(now().mods == ["Night sky"] && modded("sky.png") == "night", "whichever comes first")
        }
        check(progress() == "level 9", "progress made with mods stays")
        let backups = store.moddedSave!.backups, played = store.moddedSave!.home
        try SaveSnapshotStore.create(home: played, destination: backups.appendingPathComponent("Before the boss"))
        // A backup of it is still being made: that one is finished first.
        SaveSnapshotStore.working.lock()
        let over = DispatchGroup()
        DispatchQueue.global().async(group: over) { try? store.resetSave() }
        check(over.wait(timeout: .now() + 0.3) == .timedOut && store.moddedSave?.home == played && progress() == "level 9", "a save that is being copied isn't taken away")
        SaveSnapshotStore.working.unlock()
        over.wait()
        check(progress() == "level 7", "until the player starts it over")
        // Also a backup that was asked for before, and is only slow to begin.
        try Data("level 8".utf8).write(to: store.moddedSave!.home.appendingPathComponent("Documents/game.sav"))
        let saved = store.moddedSave!.home, late = top.appendingPathComponent("asked for first"), asked = DispatchGroup()
        for turn in 0..<2 {
            asked.enter()
            SaveSnapshotStore.inTurn({
                if turn == 0 { usleep(200_000); try? SaveSnapshotStore.create(home: saved, destination: late, .everything) } else { try? store.resetSave() }
                asked.leave()
            }, then: { _ in })
        }
        asked.wait()
        check(text(late.appendingPathComponent("Documents/game.sav")) == "level 8" && progress() == "level 7", "Start Over doesn't overtake a backup that was asked for first")
        // One that comes in between has all of the save or fails. It never passes off what is still there as all.
        for turn in 0..<40 {
            let home = store.moddedSave!.home, copy = top.appendingPathComponent("between/\(turn)")
            DispatchQueue.concurrentPerform(iterations: 2) {
                if $0 == 0 { try? store.resetSave() } else { usleep(UInt32(turn * 100)); try? SaveSnapshotStore.create(home: home, destination: copy, .everything) }
            }
            check(!fm.fileExists(atPath: copy.path) || (text(copy.appendingPathComponent("Documents/game.sav")) == "level 7" && text(copy.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/main.obb")) == "big"),
                  "a backup made while the save is started over is whole (turn \(turn))")
        }
        check(store.moddedSave!.home != played && store.moddedSave!.backups == backups && text(backups.appendingPathComponent("Before the boss/Documents/game.sav")) == "level 9",
              "its backups stay for the new one")
        check(homes() == 1, "and the old save is gone then")
        let data = "Library/Caches/sdcard/Android/obb/com.x/"
        func moddedData(_ name: String) -> String? { text(store.moddedSave!.home.appendingPathComponent(data + name)) }
        check(moddedData("main.obb") == "big", "with the Android game's data")
        check(original() == before, "the game and its save are byte for byte the same")

        // MARK: Android data that is imported later
        @Sendable func importData(_ name: String, _ text: String, for store: ModStore) throws {
            let file = top.appendingPathComponent("imported " + name)
            try Data(text.utf8).write(to: file)
            try SaveSnapshotStore.importGameData(file, to: "com.x/" + name, home: home) { store.moddedSave.map { [.init(home: $0.home)] } ?? [] }
        }
        try Data("its own".utf8).write(to: store.moddedSave!.home.appendingPathComponent(data + "downloaded.obb"))
        try importData("patch.obb", "patch", for: store)
        try importData("main.obb", "bigger", for: store)
        check(moddedData("main.obb") == "bigger" && moddedData("patch.obb") == "patch", "reaches the modded game too")
        check(text(home.appendingPathComponent(data + "main.obb")) == "bigger" && text(home.appendingPathComponent(data + "patch.obb")) == "patch", "and the game itself")
        check(moddedData("downloaded.obb") == "its own" && progress() == "level 7", "which keeps its save and what it downloaded")
        // What an update of the game brought is in the game already.
        try put(data + "main.obb", Data("updated".utf8))
        try SaveSnapshotStore.shareGameData(["com.x/main.obb"], of: home) { store.moddedSave.map { [.init(home: $0.home)] } ?? [] }
        check(moddedData("main.obb") == "updated" && text(home.appendingPathComponent(data + "main.obb")) == "updated" && moddedData("patch.obb") == "patch", "data that comes with an update too")
        try SaveSnapshotStore.shareGameData(["com.x/main.obb"], of: home) { [] }
        // The first mod is switched on just then: the modded game's save is copied before or after the import, never in between.
        let some = top.appendingPathComponent("some.zip")
        try zip([night]).write(to: some)
        for turn in 0..<40 {
            let other = ModStore(home: home, bundle: bundle, gameID: "com.example.game", folder: top.appendingPathComponent("first/\(turn)")), mod = try other.add(some).mod
            DispatchQueue.concurrentPerform(iterations: 2) {
                if $0 == 0 { try? other.setOn(true, mod) } else { usleep(UInt32(turn * 50)); try? importData("main.obb", "turn \(turn)", for: other) }
            }
            check(text(other.moddedSave!.home.appendingPathComponent(data + "main.obb")) == "turn \(turn)", "data that is imported while the first mod is switched on reaches the modded game (turn \(turn))")
        }
        try put(data + "main.obb", Data("big".utf8))
        try fm.removeItem(at: home.appendingPathComponent(data + "patch.obb"))

        // MARK: A game update, and a copy that can't be made
        try fm.setAttributes([.modificationDate: Date(timeIntervalSince1970: 1_800_000_000)], ofItemAtPath: bundle.appendingPathComponent("Info.plist").path)
        check(store.launch == nil && store.needsRebuild, "after an update the old copy is not started")
        try store.rebuild()
        check(store.launch != nil && !store.needsRebuild, "the player can apply the mods again")
        let level = bundle.appendingPathComponent("level.dat")
        for (edit, what) in [("level 1", "a new file in the game"), ("level 2", "an edit of the game's own file")] {
            try Data(edit.utf8).write(to: level)
            try fm.setAttributes([.modificationDate: Date(timeIntervalSince1970: edit == "level 1" ? 1_800_000_100 : 1_800_000_200)], ofItemAtPath: level.path)
            check(store.launch == nil && store.needsRebuild, "after \(what) the old copy is not started")
            try store.rebuild()
            check(modded("level.dat") == edit, "and applying the mods again takes \(what) along")
        }
        try fm.removeItem(at: level)
        check(store.needsRebuild, "a removed file counts too")
        try store.rebuild()
        try store.setOn(true, full)
        let old = try add([json(#"{"name": "Old", "game": {"id": "com.example.game", "versions": ["1.4"]}}"#), File(path: "Old/x.png", data: Data("old".utf8))]).mod
        try store.setOn(true, old)
        // The page that shows the mods stays open while the update is installed: it is the same `store`.
        try install(version: "1.5")
        check(error { try store.rebuild() } == .outdated("Dusk"), "a mod for 1.4 is not applied to 1.5")
        try store.setOn(false, full)
        check(store.launch == nil && store.needsRebuild && store.mods.filter(\.isOn).map(\.info.name) == ["Night sky", "Old"], "one of two such mods can be switched off while the other is on")
        check(error { try store.setOn(true, full) } == .outdated("Dusk"), "but not on again")
        try store.remove(old)
        check(now().mods == ["Night sky"], "and the others work once both are off")
        // The same when the update has a folder where the mods put a file.
        let pair = try ["One", "Two"].map { try add([json("{\"name\": \"\($0)\"}"), File(path: "Levels/new.dat", data: Data($0.utf8)), File(path: "level.dat", data: Data($0.utf8))]).mod }
        for mod in pair { try store.setOn(true, mod) }
        try put("My Game.app/Levels/new.dat/1.dat", Data("1".utf8))
        check(error { try store.rebuild() } == .notAFile("Levels/new.dat"), "nor a mod whose file is a folder now")
        for mod in pair { try store.setOn(false, mod) }
        check(now().mods == ["Night sky"] && copies() == 1, "both can be switched off")
        for mod in pair { try store.remove(mod) }
        try fm.removeItem(at: bundle.appendingPathComponent("Levels/new.dat"))
        try install(version: "1.4")   // so that only the file is in the way
        try put("My Game.app/New/extra.png", code)
        check(error { try store.setOn(true, full) } == .outdated("Dusk"), "nor may it replace what is a program since the update")
        try fm.removeItem(at: bundle.appendingPathComponent("New"))
        try fm.createDirectory(at: bundle.appendingPathComponent("New/extra.png/Code"), withIntermediateDirectories: true)
        try put("My Game.app/New/extra.png/Code/tool", code)
        check(error { try store.setOn(true, full) } == .notAFile("New/extra.png"), "nor a folder, with all that is in it")
        try fm.removeItem(at: bundle.appendingPathComponent("New"))
        try store.rebuild()

        /// What doesn't work leaves everything as it was.
        func fails(_ what: String, _ expected: ModError? = nil, _ work: () throws -> Void) {
            let list = store.mods, copy = store.launch?.bundle, save = progress()
            var thrown: Error?
            do { try work() } catch { thrown = error }
            check(thrown != nil && (expected == nil || thrown as? ModError == expected), "\(what) is refused: \(String(describing: thrown))")
            check(store.mods == list && store.launch?.bundle == copy && progress() == save, "and after \(what) the mods, the copy and its save are as they were")
        }
        try fm.createSymbolicLink(at: bundle.appendingPathComponent("Out"), withDestinationURL: home.appendingPathComponent("Documents"))
        try fm.createSymbolicLink(atPath: bundle.appendingPathComponent("In").path, withDestinationPath: ".")
        try store.rebuild()
        check(error { _ = try add([named, File(path: "In", data: Data("x".utf8))]) } == .notAFile("In"), "a link in the game is not replaced")
        for path in ["Out/game.sav", "Out/New/game.sav", "In/Game"] {
            let sneaky = try add([named, File(path: path, data: Data("owned".utf8))]).mod
            fails("a mod that follows a link in the game (\(path))", .unsafePath(path)) { try store.setOn(true, sneaky) }
            try store.remove(sneaky)
        }
        check(!fm.fileExists(atPath: home.appendingPathComponent("Documents/New").path), "not even a folder is made outside")
        for name in ["Out", "In"] { try fm.removeItem(at: bundle.appendingPathComponent(name)) }
        try store.rebuild()
        let blocked = try add([named, File(path: "sky.png/x.png", data: Data("x".utf8))]).mod
        fails("a file in the place of a folder") { try store.setOn(true, blocked) }
        try store.remove(blocked)
        if geteuid() != 0 {   // nothing is unreadable for root
            let obb = home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/main.obb")
            func locked(_ url: URL, _ work: () throws -> Void) throws {
                let mode = try fm.attributesOfItem(atPath: url.path)[.posixPermissions]!
                try fm.setAttributes([.posixPermissions: url == obb ? 0 : 0o500], ofItemAtPath: url.path)
                defer { try? fm.setAttributes([.posixPermissions: mode], ofItemAtPath: url.path) }
                try work()
            }
            try play("level 8")
            try locked(kept) { fails("a list that can't be written") { try store.setOn(true, full) } }
            try locked(obb) { fails("starting over without the game's data") { try store.resetSave() } }
            check(progress() == "level 8", "so the old progress isn't lost for nothing")
            try store.setOn(false, first.mod)
            try fm.removeItem(at: store.moddedSave!.home)
            try locked(obb) { fails("a first start without the game's data") { try store.setOn(true, first.mod) } }
            check(store.moddedSave == nil && homes() == 0, "and no half-made save is left for the next try")
            try store.setOn(true, first.mod)
            check(progress() == "level 7", "which works")
        }
        try fm.removeItem(at: store.moddedSave!.home)
        check(store.launch == nil && store.needsRebuild, "without its own save the copy is not started")
        try store.rebuild()
        check(progress() == "level 7", "applying the mods again makes one")

        let two = try add([named, File(path: "Extra", data: Data("x".utf8))]).mod, three = try add([named, File(path: "Extra/x.png", data: Data("x".utf8))]).mod
        try store.setOn(true, three)
        fails("a mod's file in the place of another mod's folder") { try store.setOn(true, two); try store.move(two, by: 1) }
        try store.remove(two); try store.remove(three)

        // What an interrupted change leaves behind.
        func leave(_ path: String, _ data: Data) throws {
            try fm.createDirectory(at: kept.appendingPathComponent(path).deletingLastPathComponent(), withIntermediateDirectories: true)
            try data.write(to: kept.appendingPathComponent(path))
        }
        try leave("homes/HALF/Documents/game.sav", Data("half".utf8))
        try leave("games/HALF/My Game.app/sky.png", Data("half".utf8))
        try leave(".old/HALF/sky.png", Data("half".utf8))
        store.removeOldCopies()
        check(homes() == 1 && copies() == 1 && progress() == "level 7", "half-made copies go, the ones in use stay")

        // The picture on the look page: of the save that the game would start with, then the player's own.
        let own = GameSave(home: home, backups: top.appendingPathComponent("own/backups"), automatic: top.appendingPathComponent("own/automatic"))
        check(store.lastPictures(of: own) == [store.moddedSave!.picture, own.picture] && store.moddedSave!.picture != own.picture, "with mods on their save's picture comes first")
        let on = store.mods.filter(\.isOn)
        for mod in on { try store.setOn(false, mod) }
        check(store.moddedSave != nil && store.lastPictures(of: own) == [own.picture], "with all of them off it isn't shown, though the save is still there")
        for mod in on { try store.setOn(true, mod) }

        try store.remove(first.mod)
        store.removeOldCopies()
        check(store.launch == nil && copies() == 0, "with no mod on, the copy is gone")
        check(original() == before, "and the original is still the same")
        check(try fm.contentsOfDirectory(atPath: home.path).sorted() == ["Documents", "Library", "My Game.app"], "nothing about mods is ever in the game's own folder, where it could change it")
        check(try fm.contentsOfDirectory(atPath: kept.path).allSatisfy { !$0.hasPrefix(".") }, "no half-made copies are left")

        let plain = top.appendingPathComponent("com.example.plain", isDirectory: true)
        try fm.createDirectory(at: plain, withIntermediateDirectories: true)
        let none = top.appendingPathComponent("Application Support/com.example.plain/Mods")
        ModStore(home: plain, bundle: plain.appendingPathComponent("Plain.app"), gameID: "com.example.plain", folder: none).removeOldCopies()
        check(!fm.fileExists(atPath: none.path), "a game without mods gets no folder for them")

        print("mod tests passed: \(checks) checks")
    }
}
