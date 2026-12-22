import Foundation

/// One added mod. The list's order decides who wins when two change the same file: the lower one.
struct Mod: Codable, Identifiable, Equatable, Sendable {
    var id: String          // its folder under Mods/packages
    var info: ModInfo
    var isOn: Bool
    var files: Int
}

/// A game's mods, kept in `Mods` next to the game:
///
///     Mods/list.json            the mods, in order, and which are on
///     Mods/packages/<id>/       a mod's files, laid out as in the game's folder
///     Mods/game/<Game>.app      a copy of the game with the mods that are on
///     Mods/home/                the modded game's own Documents and Library
///
/// The game and its saves are only ever read. When the game's own files change (an update, or an edit under
/// Files & Saves), the copy no longer fits: the original starts until the player applies the mods again. The copy
/// costs no storage on iOS (APFS clones a file until one of the two changes), and is made when the player
/// changes a switch, not when a game starts.
struct ModStore: Sendable {
    let home: URL
    let bundle: URL

    private struct List: Codable { var mods: [Mod] = []; var built: String? }

    private var root: URL { home.appendingPathComponent("Mods", isDirectory: true) }
    private var listFile: URL { root.appendingPathComponent("list.json") }
    private var game: URL { root.appendingPathComponent("game", isDirectory: true) }
    private var moddedBundle: URL { game.appendingPathComponent(bundle.lastPathComponent, isDirectory: true) }
    var moddedHome: URL { root.appendingPathComponent("home", isDirectory: true) }
    func package(_ mod: Mod) -> URL { root.appendingPathComponent("packages", isDirectory: true).appendingPathComponent(mod.id, isDirectory: true) }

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

    /// Where to start the game from: the modded copy and its own saves, or nil for the original.
    var launch: (bundle: URL, home: URL)? {
        let list = read()
        guard list.mods.contains(where: \.isOn), list.built == recipe(list.mods),
              FileManager.default.fileExists(atPath: moddedBundle.path) else { return nil }
        return (moddedBundle, moddedHome)
    }

    /// Mods are on but the copy no longer fits, because the game was updated or its files were edited since.
    var needsRebuild: Bool { mods.contains(where: \.isOn) && launch == nil }

    /// Adds a mod, switched off. Answers it and how many files in the .zip have no place in the game.
    @discardableResult
    func add(_ zip: URL, gameID: String, gameVersion: String) throws -> (mod: Mod, skipped: Int) {
        let id = UUID().uuidString
        let folder = root.appendingPathComponent("packages", isDirectory: true).appendingPathComponent(id, isDirectory: true)
        let result = try ModPackage.unpack(zip, for: bundle, gameID: gameID, gameVersion: gameVersion, into: folder)
        let mod = Mod(id: id, info: result.info, isOn: false, files: result.files)
        var list = read()
        list.mods.append(mod)
        do { try write(list) } catch { try? FileManager.default.removeItem(at: folder); throw error }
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

    /// The modded game starts over from the original game's current save.
    func resetSave() throws {
        let fm = FileManager.default
        if fm.fileExists(atPath: moddedHome.path) { try fm.removeItem(at: moddedHome) }
        try prepareHome()
    }

    /// Files that more than one switched-on mod replaces, with the names of those mods, last one winning.
    func conflicts() -> [(path: String, mods: [String])] {
        var owners: [String: [String]] = [:]
        for mod in mods where mod.isOn { for path in Self.files(in: package(mod)) { owners[path, default: []].append(mod.info.name) } }
        return owners.filter { $0.value.count > 1 }.map { ($0.key, $0.value) }.sorted { $0.0 < $1.0 }
    }

    /// Makes the change real first, and only then writes it down: when the copy can't be made (no
    /// storage left, say) the list and the old copy are as they were.
    private func change(_ edit: (inout [Mod]) -> Void) throws {
        var list = read()
        edit(&list.mods)
        let wanted = recipe(list.mods)
        if !list.mods.contains(where: \.isOn) {
            list.built = nil
            try write(list)
            try? FileManager.default.removeItem(at: game)
            return
        }
        if list.built != wanted || !FileManager.default.fileExists(atPath: moddedBundle.path) {
            try build(list.mods)
            try prepareHome()
            list.built = wanted
        }
        try write(list)
    }

    private func build(_ mods: [Mod]) throws {
        let fm = FileManager.default
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        let stage = root.appendingPathComponent(".game-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: stage) }
        let copy = stage.appendingPathComponent(bundle.lastPathComponent, isDirectory: true)
        try fm.copyItem(at: bundle, to: copy)
        let inside = copy.resolvingSymlinksInPath().path + "/"
        for mod in mods where mod.isOn {
            for path in Self.files(in: package(mod)) {
                let target = copy.appendingPathComponent(path), folder = target.deletingLastPathComponent()
                try fm.createDirectory(at: folder, withIntermediateDirectories: true)
                // A link inside the game must not lead a mod's file out of the copy.
                guard (folder.resolvingSymlinksInPath().path + "/").hasPrefix(inside) else { throw ModError.unsafePath(path) }
                if (try? target.checkResourceIsReachable()) == true || (try? fm.destinationOfSymbolicLink(atPath: target.path)) != nil {
                    try fm.removeItem(at: target)
                }
                try fm.copyItem(at: package(mod).appendingPathComponent(path), to: target)
            }
        }
        if fm.fileExists(atPath: game.path) { try fm.removeItem(at: game) }
        try fm.moveItem(at: stage, to: game)
    }

    /// The modded game's own saves, copied from the real ones the first time.
    private func prepareHome() throws {
        let fm = FileManager.default
        guard !fm.fileExists(atPath: moddedHome.path) else { return }
        try SaveSnapshotStore.create(home: home, destination: moddedHome)
        // An Android game's .obb is part of the game: the snapshot leaves it out, the modded game needs it.
        let obb = "Library/Caches/sdcard/Android/obb"
        let source = home.appendingPathComponent(obb), target = moddedHome.appendingPathComponent(obb)
        if fm.fileExists(atPath: source.path) {
            try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.copyItem(at: source, to: target)
        }
    }

    /// Paths of the regular files below a folder, sorted.
    static func files(in folder: URL) -> [String] {
        var paths: [String] = []
        FolderWalk.files(below: folder) { path, _ in paths.append(path) }
        return paths.sorted()
    }
}
