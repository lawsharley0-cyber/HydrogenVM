import Foundation
import zlib

/// One added mod. The list's order decides who wins when two change the same file: the lower one.
struct Mod: Codable, Identifiable, Equatable, Sendable {
    var id: String          // its folder under packages
    var info: ModInfo
    var versions: [String]? // the versions of the game it is for, when it says so
    var isOn: Bool
    var files: Int
    /// A mod made in the museum (Workshop.swift): what the player changed in each file.
    var changes: [String: [String]]?
    /// Files among them that still hold something of the game's own: the figures that were put back on them, or "" for all
    /// that wasn't changed.
    var gamesOwn: [String: [String]]?
    /// The version of the game that it was last changed with.
    var madeWith: String?
    /// The game's own files behind the changed ones, each as `ModStore.mark` knows it: whether a change still fits an updated game.
    var originals: [String: String]?
    /// A mod that "Remix" made: how.
    var remix: Remix?
    /// A mod of "Game tweaks": what the player wants changed.
    var tweaks: Tweaks?

    /// Everything in it is the player's own. What came as a .zip has a source of its own.
    var isOwnWork: Bool { changes != nil && (gamesOwn ?? [:]).isEmpty }
}

/// A game's mods, kept in a folder of the app's own. Not in the game's home, where a game can change what it likes: the
/// list decides what is started, and with which save.
///
///     list.json                   the mods, in order, which are on, and the copy and the save that go with them
///     packages/<id>/              a mod's files, laid out as in the game's folder
///     games/<copy>/<Game>.app     a copy of the game with the mods that are on
///     homes/<save>/               the modded game's own Documents and Library
///     backups/, automatic/        the backups of that save. They stay when the player starts it over
///
/// The game and its saves are only ever read. Every change makes a new copy (starting the save over: a new save), and
/// counts from the moment the list names it: whatever fails or is interrupted before that leaves the old list with
/// what it names. Folders that the list doesn't name are deleted, but never those of a running game. When the game's own
/// files change (an update, or an edit under Files & Saves), the copy no longer fits: the original starts until the
/// player applies the mods again. The copy costs no storage on iOS (APFS clones a file until one of the two changes),
/// and is made when the player changes a switch, not when a game starts.
struct ModStore: Sendable {
    let home: URL
    let bundle: URL
    let gameID: String
    /// Where all this is kept.
    let folder: URL

    private struct List: Codable { var mods: [Mod] = []; var built: String?; var copy: String?; var home: String? }

    private var listFile: URL { folder.appendingPathComponent("list.json") }
    private var games: URL { folder.appendingPathComponent("games", isDirectory: true) }
    private func game(_ copy: String) -> URL {
        games.appendingPathComponent(copy, isDirectory: true).appendingPathComponent(bundle.lastPathComponent, isDirectory: true)
    }
    private var homes: URL { folder.appendingPathComponent("homes", isDirectory: true) }
    private func save(_ list: List) -> GameSave? {
        guard let name = list.home, FileManager.default.fileExists(atPath: homes.appendingPathComponent(name).path) else { return nil }
        return GameSave(home: homes.appendingPathComponent(name, isDirectory: true),
                        backups: folder.appendingPathComponent("backups", isDirectory: true),
                        automatic: folder.appendingPathComponent("automatic", isDirectory: true))
    }
    /// The modded game's own save, once it has one.
    var moddedSave: GameSave? { save(read()) }
    private var packages: URL { folder.appendingPathComponent("packages", isDirectory: true) }
    func package(_ mod: Mod) -> URL { packages.appendingPathComponent(mod.id, isDirectory: true) }

    /// One change at a time, from reading the list to writing it: two pages can show the same game.
    private static let changing = NSLock()
    /// What games run from now. It is neither deleted nor replaced, whatever is changed meanwhile. A game that was
    /// closed is still saving for a moment, while the player may already start it again.
    private static let runningLock = NSLock()
    nonisolated(unsafe) private static var running: [Launch] = []
    /// Packages that are on their way into the list.
    nonisolated(unsafe) private static var arriving: Set<String> = []
    private func whileArriving<Result>(_ id: String, _ work: () throws -> Result) rethrows -> Result {
        Self.runningLock.withLock { _ = Self.arriving.insert(id) }
        defer { Self.runningLock.withLock { _ = Self.arriving.remove(id) } }
        return try work()
    }

    private func read() -> List { (try? readToChange()) ?? List() }
    /// A list that is there but can't be read is no empty list: everything would be deleted as something that it doesn't name.
    private func readToChange() throws -> List {
        guard FileManager.default.fileExists(atPath: listFile.path) else { return List() }
        return try JSONDecoder().decode(List.self, from: Data(contentsOf: listFile))
    }
    private func write(_ list: List) throws {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try JSONEncoder().encode(list).write(to: listFile, options: .atomic)
    }

    var mods: [Mod] { read().mods }

    /// What the modded copy was made from: the game itself and the mods that are on, in order.
    private func recipe(_ mods: [Mod]) -> String {
        guard mods.contains(where: \.isOn) else { return "" }
        // One number for every file's path, size and time (FNV-1a), added up so the order doesn't matter.
        var stamp: UInt64 = 0, count = 0
        FolderWalk.files(below: bundle) { path, attributes in
            let size = (attributes[.size] as? NSNumber)?.int64Value ?? 0
            let time = (attributes[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0
            var hash: UInt64 = 0xcbf2_9ce4_8422_2325
            for byte in "\(path)/\(size)/\(time)".utf8 { hash = (hash ^ UInt64(byte)) &* 0x100_0000_01b3 }
            stamp &+= hash
            count += 1
        }
        return (["\(count)/\(stamp)"] + mods.filter(\.isOn).map(\.id)).joined(separator: "\n")
    }

    struct Launch: Sendable {
        let bundle: URL, save: GameSave, mods: [String]
        fileprivate let id = UUID()
        fileprivate var copyName: String { bundle.deletingLastPathComponent().lastPathComponent }
        fileprivate var homeName: String { save.home.lastPathComponent }
    }

    /// Where to start the game from: the modded copy and its own saves, or nil for the original.
    var launch: Launch? {
        let list = read()
        guard list.mods.contains(where: \.isOn), let copy = list.copy, let save = save(list), list.built == recipe(list.mods),
              FileManager.default.fileExists(atPath: game(copy).path) else { return nil }
        return Launch(bundle: game(copy), save: save, mods: list.mods.filter(\.isOn).map(\.info.name))
    }

    /// What the game looked like last. With mods on it goes on in a save of its own, so that one's picture comes first.
    func lastPictures(of own: GameSave) -> [URL] { [launch?.save.picture, own.picture].compactMap { $0 } }

    /// The game starts now, from this. Until `ended`, its folders stay as they are.
    func start() -> Launch? {
        Self.runningLock.withLock {
            let launch = launch
            if let launch { Self.running.append(launch) }
            return launch
        }
    }
    static func ended(_ launch: Launch?) { runningLock.withLock { running.removeAll { $0.id == launch?.id } } }

    /// Mods are on but the copy no longer fits, because the game was updated or its files were edited since.
    var needsRebuild: Bool { mods.contains(where: \.isOn) && launch == nil }

    /// Adds a mod, switched off. Answers it and how many files in the .zip have no place in the game.
    @discardableResult
    func add(_ zip: URL) throws -> (mod: Mod, skipped: Int) {
        let id = UUID().uuidString
        let package = packages.appendingPathComponent(id, isDirectory: true)
        return try whileArriving(id) {
            let result = try ModPackage.unpack(zip, for: bundle, gameID: gameID, into: package)
            let mod = Mod(id: id, info: result.info, versions: result.versions, isOn: false, files: result.files)
            do {
                try Self.changing.withLock {
                    var list = try readToChange()
                    list.mods.append(mod)
                    try write(list)
                }
            } catch { try? FileManager.default.removeItem(at: package); throw error }
            return (mod, result.skipped)
        }
    }

    func setOn(_ isOn: Bool, _ mod: Mod) throws {
        try change(takingOff: !isOn) { list in
            guard let index = list.firstIndex(where: { $0.id == mod.id }) else { return }
            list[index].isOn = isOn
        }
    }

    func move(_ mod: Mod, by offset: Int) throws {
        try change { list in
            guard let index = list.firstIndex(where: { $0.id == mod.id }), list.indices.contains(index + offset) else { return }
            list.swapAt(index, index + offset)
        }
    }

    func remove(_ mod: Mod) throws {
        try change(takingOff: true) { $0.removeAll { $0.id == mod.id } }
    }

    func rebuild() throws { try change { _ in } }

    /// One mod at a time is made in the app, from reading what is there to the list naming the new one.
    private static let making = NSLock()
    private var workplace: URL { folder.appendingPathComponent(".making", isDirectory: true) }

    /// A mod made in the app: `fill` puts its files into a folder, which starts with those of the mod whose place it takes
    /// (nil: none yet) and answers what the list should say about it, or nil when nothing is left of it. Then it is on.
    /// Nothing changes when this throws. `goOn`: whether the player still wants it, asked until the list names it.
    func make(replacing old: (Mod) -> Bool, atTop: Bool, goOn: () -> Bool = { true }, fill: (URL, Mod?) throws -> Mod?) throws {
        try Self.making.withLock {
            let fm = FileManager.default, id = UUID().uuidString, workplace = workplace
            try? fm.removeItem(at: workplace)   // left by an app that was closed meanwhile
            defer { try? fm.removeItem(at: workplace) }
            let making = workplace.appendingPathComponent(id, isDirectory: true), before = mods.first(where: old)
            try fm.createDirectory(at: workplace, withIntermediateDirectories: true)
            if let before { try fm.copyItem(at: package(before), to: making) } else { try fm.createDirectory(at: making, withIntermediateDirectories: true) }
            guard var new = try fill(making, before) else {
                if let before { try remove(before) }
                return
            }
            new.id = id
            new.isOn = true
            new.files = Self.files(in: making).count
            try fm.createDirectory(at: package(new).deletingLastPathComponent(), withIntermediateDirectories: true)
            try whileArriving(id) {
                try fm.moveItem(at: making, to: package(new))
                do {
                    try change(goOn: goOn) { list in
                        if let index = list.firstIndex(where: { $0.id == before?.id }) { list[index] = new } else { list.insert(new, at: atTop ? 0 : list.count) }
                    }
                } catch { try? fm.removeItem(at: package(new)); throw error }
            }
        }
    }

    // MARK: The game was updated

    /// Tells one file from another: its size and its checksum. nil: there is none.
    static func mark(_ file: URL) -> String? {
        guard let data = try? Data(contentsOf: file, options: .mappedIfSafe) else { return nil }
        let sum = data.withUnsafeBytes { bytes in crc32(0, bytes.bindMemory(to: UInt8.self).baseAddress, uInt(bytes.count)) }
        return "\(data.count)/\(sum)"
    }
    /// The player's own mod without what an updated game has no place for. A picture that is all theirs stays. An old sheet
    /// with the game's figures on it goes when the new version has another one, or they would be in the wrong places.
    func fitting(_ mod: Mod) -> Mod {
        guard mod.changes != nil, let originals = mod.originals, mod.madeWith != GameFolder.version(of: bundle) else { return mod }
        var mod = mod
        for path in originals.keys {
            let now = Self.mark(bundle.appendingPathComponent(path))
            if now == originals[path] || (now != nil && mod.gamesOwn?[path] == nil) { continue }
            mod.changes?[path] = nil
            mod.gamesOwn?[path] = nil
            mod.originals?[path] = nil
        }
        return mod
    }

    /// A mod as a .zip that others can add, called `name`, in a folder of its own: an earlier one may still be on its way.
    func share(_ mod: Mod, as name: String, into parent: URL) throws -> URL {
        let fm = FileManager.default, folder = parent.appendingPathComponent("Mod-" + UUID().uuidString, isDirectory: true)
        let files = folder.appendingPathComponent("files", isDirectory: true)
        try fm.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: files) }
        do { return try share(mod, as: name, copying: files, into: folder) } catch { try? fm.removeItem(at: folder); throw error }
    }
    private func share(_ mod: Mod, as name: String, copying files: URL, into folder: URL) throws -> URL {
        // As it is now, and all of it from one moment: it can be changed or removed while it is packed.
        let mod = try Self.changing.withLock {
            guard let now = read().mods.first(where: { $0.id == mod.id }) else { throw ModError.gone }
            guard now.isOwnWork else { throw ModError.gamesOwn(now.info.name) }
            try FileManager.default.copyItem(at: package(now), to: files)
            return now
        }
        var safe = name.map { "/\\:\0\n".contains($0) ? "-" : String($0) }.joined()
        while safe.utf8.count > 200 { safe.removeLast() }   // a file's name has 255 bytes at the most
        let url = folder.appendingPathComponent((safe.isEmpty ? "Mod" : safe) + ".zip")
        let writer = try ZipWriter(url: url)
        // A game may say nothing about its version. Then the mod is for those that say nothing either.
        let about = ModInfo.Manifest(format: "hydrogenvm-mod", schema: 1, name: name, author: mod.info.author, version: mod.info.version,
                                     game: .init(id: gameID, versions: [mod.madeWith ?? GameFolder(bundle: bundle).version]), files: "files/")
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try writer.add("mod.json", data: encoder.encode(about))
        for path in Self.files(in: files) { try writer.add("files/" + path, file: files.appendingPathComponent(path)) }
        try writer.finish()
        return url
    }

    /// The modded game starts over from the original game's current save. The old one goes when the list names the new one.
    func resetSave() throws {
        try Self.changing.withLock {
            // A backup of the old save that is still being made or put back is finished first.
            SaveSnapshotStore.working.lock()
            defer { SaveSnapshotStore.working.unlock() }
            let new = UUID().uuidString
            var list = try readToChange()
            let old = list.home
            list.home = new
            do {
                try SaveSnapshotStore.create(home: home, destination: homes.appendingPathComponent(new), .everything)
                // A game that was started meanwhile plays on in the old save, so that one stays.
                try Self.runningLock.withLock {
                    if let old, Self.running.contains(where: { $0.homeName == old }) { throw ModError.playing }
                    try write(list)
                }
            } catch { try? FileManager.default.removeItem(at: homes.appendingPathComponent(new)); throw error }
            removeAll(but: list)
        }
    }

    /// Files that more than one switched-on mod replaces, with the names of those mods, last one winning.
    func conflicts() -> [(path: String, mods: [String])] {
        var owners: [String: [String]] = [:]
        for mod in mods where mod.isOn { for path in Self.files(in: package(mod)) { owners[path, default: []].append(mod.info.name) } }
        return owners.filter { $0.value.count > 1 }.map { ($0.key, $0.value) }.sorted { $0.0 < $1.0 }
    }

    /// `takingOff`: the change only takes a mod away. That works even while another mod doesn't fit the updated game (two
    /// such mods would keep each other on). The original starts until the rest can be applied.
    private func change(takingOff: Bool = false, goOn: () -> Bool = { true }, _ edit: (inout [Mod]) -> Void) throws {
        try Self.changing.withLock {
            let fm = FileManager.default, new = UUID().uuidString
            var list = try readToChange()
            edit(&list.mods)
            do {
                let wanted = recipe(list.mods)
                if wanted.isEmpty {
                    (list.built, list.copy) = (nil, nil)
                } else if list.built != wanted || !fm.fileExists(atPath: game(list.copy ?? "").path) {
                    do {
                        try build(list.mods, in: game(new), goOn: goOn)
                        (list.built, list.copy) = (wanted, new)
                    } catch let error as ModError {   // a mod that doesn't fit, not a full disk
                        guard takingOff else { throw error }
                        try? fm.removeItem(at: games.appendingPathComponent(new))
                        (list.built, list.copy) = (nil, nil)
                    }
                }
                // The modded game's save starts as a copy of the real one. Game data that is imported meanwhile waits until
                // the list names it, or it would only reach the real one.
                let first = list.copy != nil && save(list) == nil
                if first { SaveSnapshotStore.working.lock() }
                defer { if first { SaveSnapshotStore.working.unlock() } }
                if first {
                    try SaveSnapshotStore.create(home: home, destination: homes.appendingPathComponent(new), .everything)
                    list.home = new
                }
                guard goOn() else { throw CancellationError() }
                try write(list)
            } catch {
                for folder in [games, homes] { try? fm.removeItem(at: folder.appendingPathComponent(new)) }
                throw error
            }
            removeAll(but: list)
        }
    }

    private func build(_ mods: [Mod], in copy: URL, goOn: () -> Bool) throws {
        let fm = FileManager.default
        // Checked when the mod was added, but the game may have been updated since.
        let original = GameFolder(bundle: bundle)
        for mod in mods where mod.isOn {
            if let versions = mod.versions, !versions.isEmpty, !versions.contains(original.version) { throw ModError.outdated(mod.info.name) }
            if let madeWith = mod.madeWith, madeWith != original.version {
                if mod.remix != nil { throw ModError.oldRemix(mod.info.name) }
                if mod.tweaks != nil { throw ModError.oldTweaks(mod.info.name) }
            }
            if Self.files(in: package(mod)).contains(where: original.isProtected) { throw ModError.outdated(mod.info.name) }
        }
        try fm.createDirectory(at: copy.deletingLastPathComponent(), withIntermediateDirectories: true)
        try fm.copyItem(at: bundle, to: copy)
        for mod in mods where mod.isOn {
            let changes = fitting(mod).changes
            for path in Self.files(in: package(mod)) where changes == nil || changes?[path] != nil {
                guard goOn() else { throw CancellationError() }
                // A link inside the game could lead a mod's file out of the copy, or to the program: none is followed.
                var folder = copy
                for part in path.split(separator: "/").dropLast() {
                    folder.appendPathComponent(String(part), isDirectory: true)
                    guard (try? fm.destinationOfSymbolicLink(atPath: folder.path)) == nil else { throw ModError.unsafePath(path) }
                }
                try fm.createDirectory(at: folder, withIntermediateDirectories: true)
                let target = copy.appendingPathComponent(path)
                guard GameFolder.takesFile(target) else { throw ModError.notAFile(path) }
                if fm.fileExists(atPath: target.path) { try fm.removeItem(at: target) }
                try fm.copyItem(at: package(mod).appendingPathComponent(path), to: target)
            }
        }
    }

    /// Deletes what an earlier game ran from, and what an interrupted change left half made.
    func removeOldCopies() {
        guard Self.changing.try() else { return }   // a change is being made, and does this too
        defer { Self.changing.unlock() }
        if Self.making.try() {
            try? FileManager.default.removeItem(at: workplace)
            Self.making.unlock()
        }
        if let list = try? readToChange() { removeAll(but: list) }
    }

    private func removeAll(but list: List) {
        let fm = FileManager.default, bin = folder.appendingPathComponent(".old", isDirectory: true)
        // Moved away first, which is quick, so that `start` doesn't wait and never answers a folder that is going.
        Self.runningLock.withLock {
            for (folder, kept) in [(games, [list.copy] + Self.running.map(\.copyName)), (homes, [list.home] + Self.running.map(\.homeName)),
                                   (packages, list.mods.map(\.id) + Array(Self.arriving))] as [(URL, [String?])] {
                for name in (try? fm.contentsOfDirectory(atPath: folder.path)) ?? [] where !kept.contains(name) {
                    try? fm.createDirectory(at: bin, withIntermediateDirectories: true)
                    try? fm.moveItem(at: folder.appendingPathComponent(name), to: bin.appendingPathComponent(UUID().uuidString))
                }
            }
        }
        try? fm.removeItem(at: bin)
    }

    /// Paths of the regular files below a folder, sorted.
    static func files(in folder: URL) -> [String] {
        var paths: [String] = []
        FolderWalk.files(below: folder) { path, _ in paths.append(path) }
        return paths.sorted()
    }
}
