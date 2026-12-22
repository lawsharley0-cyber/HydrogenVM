import Foundation

/// One added mod. The list's order decides who wins when two change the same file: the lower one.
struct Mod: Codable, Identifiable, Equatable, Sendable {
    var id: String          // its folder under Mods/packages
    var info: ModInfo
    var versions: [String]? // the versions of the game it is for, when it says so
    var isOn: Bool
    var files: Int
}

/// A game's mods, kept in `Mods` next to the game:
///
///     Mods/list.json                   the mods, in order, which are on, and which copy was made from them
///     Mods/packages/<id>/              a mod's files, laid out as in the game's folder
///     Mods/games/<copy>/<Game>.app     a copy of the game with the mods that are on
///     Mods/home/                       the modded game's own Documents and Library
///
/// The game and its saves are only ever read. Every change makes a new copy, and counts from the moment the list
/// names it: whatever fails or is interrupted before that leaves the old list with the old copy. When the game's own
/// files change (an update, or an edit under Files & Saves), the copy no longer fits: the original starts until the
/// player applies the mods again. The copy costs no storage on iOS (APFS clones a file until one of the two changes),
/// and is made when the player changes a switch, not when a game starts.
struct ModStore: Sendable {
    let home: URL
    let bundle: URL
    let gameID: String
    let gameVersion: String

    private struct List: Codable { var mods: [Mod] = []; var built: String?; var copy: String? }

    private var root: URL { home.appendingPathComponent("Mods", isDirectory: true) }
    private var listFile: URL { root.appendingPathComponent("list.json") }
    private var games: URL { root.appendingPathComponent("games", isDirectory: true) }
    private func game(_ copy: String) -> URL {
        games.appendingPathComponent(copy, isDirectory: true).appendingPathComponent(bundle.lastPathComponent, isDirectory: true)
    }
    var moddedHome: URL { root.appendingPathComponent("home", isDirectory: true) }
    func package(_ mod: Mod) -> URL { root.appendingPathComponent("packages", isDirectory: true).appendingPathComponent(mod.id, isDirectory: true) }

    /// One change at a time, from reading the list to writing it: two pages can show the same game.
    private static let changing = NSLock()
    /// The copy that the game on screen runs from. It is not deleted, whatever is changed meanwhile.
    private static let runningLock = NSLock()
    nonisolated(unsafe) private static var running: String?

    private func read() -> List { (try? JSONDecoder().decode(List.self, from: Data(contentsOf: listFile))) ?? List() }
    private func write(_ list: List) throws {
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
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

    struct Launch: Sendable { let bundle: URL, home: URL, mods: [String] }

    /// Where to start the game from: the modded copy and its own saves, or nil for the original.
    var launch: Launch? {
        let list = read(), fm = FileManager.default
        guard list.mods.contains(where: \.isOn), let copy = list.copy, list.built == recipe(list.mods),
              fm.fileExists(atPath: game(copy).path), fm.fileExists(atPath: moddedHome.path) else { return nil }
        return Launch(bundle: game(copy), home: moddedHome, mods: list.mods.filter(\.isOn).map(\.info.name))
    }

    /// The game starts from this copy, or from the original.
    static func started(_ launch: Launch?) {
        runningLock.withLock { running = launch?.bundle.deletingLastPathComponent().lastPathComponent }
    }

    /// Mods are on but the copy no longer fits, because the game was updated or its files were edited since.
    var needsRebuild: Bool { mods.contains(where: \.isOn) && launch == nil }

    /// Adds a mod, switched off. Answers it and how many files in the .zip have no place in the game.
    @discardableResult
    func add(_ zip: URL) throws -> (mod: Mod, skipped: Int) {
        let id = UUID().uuidString
        let folder = root.appendingPathComponent("packages", isDirectory: true).appendingPathComponent(id, isDirectory: true)
        let result = try ModPackage.unpack(zip, for: bundle, gameID: gameID, gameVersion: gameVersion, into: folder)
        let mod = Mod(id: id, info: result.info, versions: result.versions, isOn: false, files: result.files)
        do {
            try Self.changing.withLock {
                var list = read()
                list.mods.append(mod)
                try write(list)
            }
        } catch { try? FileManager.default.removeItem(at: folder); throw error }
        return (mod, result.skipped)
    }

    func setOn(_ isOn: Bool, _ mod: Mod) throws {
        try change { list in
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
        try change { $0.removeAll { $0.id == mod.id } }
        try? FileManager.default.removeItem(at: package(mod))
    }

    func rebuild() throws { try change { _ in } }

    /// The modded game starts over from the original game's current save. The old one goes when the new one is ready.
    func resetSave() throws {
        try Self.changing.withLock {
            let fm = FileManager.default
            let new = root.appendingPathComponent(".home-\(UUID().uuidString)"), old = root.appendingPathComponent(".old-\(UUID().uuidString)")
            try SaveSnapshotStore.create(home: home, destination: new, leavingOut: [])
            defer { for folder in [new, old] { try? fm.removeItem(at: folder) } }
            let hadOne = fm.fileExists(atPath: moddedHome.path)
            if hadOne { try fm.moveItem(at: moddedHome, to: old) }
            do { try fm.moveItem(at: new, to: moddedHome) } catch {
                if hadOne { try? fm.moveItem(at: old, to: moddedHome) }
                throw error
            }
        }
    }

    /// Files that more than one switched-on mod replaces, with the names of those mods, last one winning.
    func conflicts() -> [(path: String, mods: [String])] {
        var owners: [String: [String]] = [:]
        for mod in mods where mod.isOn { for path in Self.files(in: package(mod)) { owners[path, default: []].append(mod.info.name) } }
        return owners.filter { $0.value.count > 1 }.map { ($0.key, $0.value) }.sorted { $0.0 < $1.0 }
    }

    private func change(_ edit: (inout [Mod]) -> Void) throws {
        try Self.changing.withLock {
            let fm = FileManager.default
            var list = read()
            removeOld(but: list.copy)
            edit(&list.mods)
            guard list.mods.contains(where: \.isOn) else {
                (list.built, list.copy) = (nil, nil)
                return try write(list)
            }
            let wanted = recipe(list.mods), new = UUID().uuidString, hadHome = fm.fileExists(atPath: moddedHome.path)
            do {
                if list.built != wanted || !fm.fileExists(atPath: game(list.copy ?? "").path) {
                    try build(list.mods, in: game(new))
                    (list.built, list.copy) = (wanted, new)
                }
                // The modded game's saves start as a copy of the real ones.
                if !hadHome { try SaveSnapshotStore.create(home: home, destination: moddedHome, leavingOut: []) }
                try write(list)
            } catch {
                try? fm.removeItem(at: games.appendingPathComponent(new))
                if !hadHome { try? fm.removeItem(at: moddedHome) }   // the next try copies the save as it is then
                throw error
            }
        }
    }

    private func build(_ mods: [Mod], in copy: URL) throws {
        let fm = FileManager.default
        // Checked when the mod was added, but the game may have been updated since.
        let original = GameFolder(bundle: bundle)
        for mod in mods where mod.isOn {
            if let versions = mod.versions, !versions.isEmpty, !versions.contains(gameVersion) { throw ModError.outdated(mod.info.name) }
            if Self.files(in: package(mod)).contains(where: original.isProtected) { throw ModError.outdated(mod.info.name) }
        }
        try fm.createDirectory(at: copy.deletingLastPathComponent(), withIntermediateDirectories: true)
        try fm.copyItem(at: bundle, to: copy)
        for mod in mods where mod.isOn {
            for path in Self.files(in: package(mod)) {
                // A link inside the game could lead a mod's file out of the copy, or to the program: none is followed.
                var folder = copy
                for part in path.split(separator: "/").dropLast() {
                    folder.appendPathComponent(String(part), isDirectory: true)
                    guard (try? fm.destinationOfSymbolicLink(atPath: folder.path)) == nil else { throw ModError.unsafePath(path) }
                }
                try fm.createDirectory(at: folder, withIntermediateDirectories: true)
                let target = copy.appendingPathComponent(path)
                if (try? target.checkResourceIsReachable()) == true || (try? fm.destinationOfSymbolicLink(atPath: target.path)) != nil {
                    try fm.removeItem(at: target)
                }
                try fm.copyItem(at: package(mod).appendingPathComponent(path), to: target)
            }
        }
    }

    /// Deletes the copies of earlier changes. A change leaves the one before it, as a game may just be starting from it.
    func removeOldCopies() {
        guard Self.changing.try() else { return }   // a change is being made, and does this too
        defer { Self.changing.unlock() }
        removeOld(but: read().copy)
    }

    private func removeOld(but copy: String?) {
        let fm = FileManager.default, running = Self.runningLock.withLock { Self.running }
        for name in (try? fm.contentsOfDirectory(atPath: games.path)) ?? [] where name != copy && name != running {
            try? fm.removeItem(at: games.appendingPathComponent(name))
        }
        // What an interrupted change left half made.
        for name in (try? fm.contentsOfDirectory(atPath: root.path)) ?? [] where name.hasPrefix(".") {
            try? fm.removeItem(at: root.appendingPathComponent(name))
        }
    }

    /// Paths of the regular files below a folder, sorted.
    static func files(in folder: URL) -> [String] {
        var paths: [String] = []
        FolderWalk.files(below: folder) { path, _ in paths.append(path) }
        return paths.sorted()
    }
}
