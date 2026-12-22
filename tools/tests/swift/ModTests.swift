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
        try put("My Game.app/Info.plist", PropertyListSerialization.data(fromPropertyList: ["CFBundleExecutable": "Game"], format: .binary, options: 0))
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

        let store = ModStore(home: home, bundle: bundle, gameID: "com.example.game", gameVersion: "1.4")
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
        let packages = home.appendingPathComponent("Mods/packages")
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
        func progress() -> String? { text(store.moddedHome.appendingPathComponent("Documents/game.sav")) }
        func copies() -> Int { ((try? fm.contentsOfDirectory(atPath: home.appendingPathComponent("Mods/games").path)) ?? []).count }
        try store.setOn(true, first.mod)
        check(now().bundle.lastPathComponent == "My Game.app" && now().bundle.path != bundle.path, "the copy has the game's name")
        check(now().mods == ["Night sky"], "and says which mods are in it")
        check(modded("sky.png") == "night", "with the mod's file")
        check(try Data(contentsOf: now().bundle.appendingPathComponent("Game")) == code, "and the game's own program")
        check(progress() == "level 7", "it starts from the player's save")
        check(text(now().home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/main.obb")) == "big", "an Android game's data is there")
        try Data("level 9".utf8).write(to: store.moddedHome.appendingPathComponent("Documents/game.sav"))
        try store.setOn(true, full)
        check(modded("sky.png") == "dusk", "of two mods the lower one wins")
        check(store.conflicts().map(\.path) == ["sky.png"] && store.conflicts()[0].mods == ["Night sky", "Dusk"], "and the app can say so")
        try store.move(full, by: -1)
        check(modded("sky.png") == "night" && now().mods == ["Dusk", "Night sky"], "the order can be changed")
        check(modded("New/extra.png") == "new", "both stay on")
        try store.move(full, by: -1)
        check(store.mods.map(\.info.name) == ["Dusk", "Night sky"], "the first can't move further up")

        // MARK: A change while a game starts or runs
        let playing = now()
        ModStore.started(playing)
        try store.setOn(false, full)
        try store.setOn(true, full)
        try store.setOn(false, full)
        store.removeOldCopies()
        check(text(playing.bundle.appendingPathComponent("New/extra.png")) == "new", "the copy a game runs from stays, whatever is changed meanwhile")
        check(modded("New/extra.png") == nil, "a mod that is off leaves nothing")
        ModStore.started(nil)
        store.removeOldCopies()
        check(copies() == 1 && modded("sky.png") == "night", "afterwards only the copy in use is left")
        for _ in 0..<20 {   // two pages of the same game
            DispatchQueue.concurrentPerform(iterations: 2) { try? store.setOn($0 == 0, $0 == 0 ? full : first.mod) }
            check(now().mods == ["Dusk"] && modded("sky.png") == "dusk", "two changes at once both count")
            DispatchQueue.concurrentPerform(iterations: 2) { try? store.setOn($0 == 1, $0 == 0 ? full : first.mod) }
            check(now().mods == ["Night sky"] && modded("sky.png") == "night", "whichever comes first")
        }
        check(progress() == "level 9", "progress made with mods stays")
        try store.resetSave()
        check(progress() == "level 7", "until the player starts it over")
        check(text(store.moddedHome.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/main.obb")) == "big", "with the Android game's data")
        check(original() == before, "the game and its save are byte for byte the same")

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
        let update = ModStore(home: home, bundle: bundle, gameID: "com.example.game", gameVersion: "1.5")
        try put("My Game.app/level.dat", Data("1.5".utf8))
        check(error { try update.rebuild() } == .outdated("Dusk"), "a mod for 1.4 is not applied to 1.5")
        try update.setOn(false, full)
        check(now().mods == ["Night sky"], "and the others work once it is off")
        try put("My Game.app/New/extra.png", code)
        check(error { try store.setOn(true, full) } == .outdated("Dusk"), "nor may it replace what is a program since the update")
        try fm.removeItem(at: bundle.appendingPathComponent("New"))
        try fm.removeItem(at: level)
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
            let obb = home.appendingPathComponent("Library/Caches/sdcard/Android/obb/com.x/main.obb"), folder = home.appendingPathComponent("Mods")
            func locked(_ url: URL, _ work: () throws -> Void) throws {
                let mode = try fm.attributesOfItem(atPath: url.path)[.posixPermissions]!
                try fm.setAttributes([.posixPermissions: url == obb ? 0 : 0o500], ofItemAtPath: url.path)
                defer { try? fm.setAttributes([.posixPermissions: mode], ofItemAtPath: url.path) }
                try work()
            }
            try Data("level 8".utf8).write(to: store.moddedHome.appendingPathComponent("Documents/game.sav"))
            try locked(folder) { fails("a list that can't be written") { try store.setOn(true, full) } }
            try locked(obb) { fails("starting over without the game's data") { try store.resetSave() } }
            check(progress() == "level 8", "so the old progress isn't lost for nothing")
            try store.setOn(false, first.mod)
            try fm.removeItem(at: store.moddedHome)
            try locked(obb) { fails("a first start without the game's data") { try store.setOn(true, first.mod) } }
            check(!fm.fileExists(atPath: store.moddedHome.path), "and no half-made save is left for the next try")
            try store.setOn(true, first.mod)
            check(progress() == "level 7", "which works")
        }
        try fm.removeItem(at: store.moddedHome)
        check(store.launch == nil && store.needsRebuild, "without its own save the copy is not started")
        try store.rebuild()
        check(progress() == "level 7", "applying the mods again makes one")

        try store.remove(first.mod)
        store.removeOldCopies()
        check(store.launch == nil && copies() == 0, "with no mod on, the copy is gone")
        check(original() == before, "and the original is still the same")
        check(try fm.contentsOfDirectory(atPath: home.appendingPathComponent("Mods").path).allSatisfy { !$0.hasPrefix(".") }, "no half-made copies are left")

        print("mod tests passed: \(checks) checks")
    }
}
