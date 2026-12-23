import Foundation

/// One save of a game, the game's own or the one it has with mods, and where the backups of it are.
struct GameSave: Hashable, Sendable {
    /// Documents, Library and tmp. The game can change and delete whatever is in here.
    let home: URL
    /// The backups that the player makes.
    let backups: URL
    /// The ones that the app makes and deletes by itself. Never in a home: a game has no say in which ones go.
    let automatic: URL
}

/// Copies, puts back and clears a game's Documents and Library as a whole.
enum SaveSnapshotStore {
    /// One at a time, whichever page or game start asks: a save isn't copied while it is put back, cleared or deleted.
    static let working = NSRecursiveLock()

    /// What the player asks for on any page, done in that order. The lock alone lets whoever comes by first through:
    /// Start Over could overtake a backup that still waits, and the progress would be gone. Call it right at the tap, not
    /// from a task: its place in line is taken before this returns.
    static func inTurn<Answer: Sendable>(_ work: @escaping @Sendable () -> Answer, then done: @escaping @MainActor (Answer) -> Void) {
        asked.async {
            let answer = work()
            Task { @MainActor in done(answer) }
        }
    }
    private static let asked = DispatchQueue(label: "HydrogenVM.saves", qos: .userInitiated)

    private static let roots = ["Documents", "Library"]
    /// An Android game's imported .obb files: part of the game, up to gigabytes, so they are in no
    /// backup and survive a restore and a reset.
    private static let gameData = "Library/Caches/sdcard/Android/obb"

    /// What lies in Documents and Library but is no save: the emulator's own recordings and code cache, the
    /// game's caches (an Android game's card is in there too, and is a save), and an Android game's data.
    static func notSaved(home: URL) -> Set<String> {
        let caches = (try? FileManager.default.contentsOfDirectory(atPath: home.appendingPathComponent("Library/Caches").path)) ?? []
        return Set(caches.filter { $0 != "sdcard" }.map { "Library/Caches/" + $0 } + ["Library/HydrogenVM", gameData])
    }

    enum Kind {
        case everything     // the save that a modded game starts with
        case backup         // all but an Android game's data
        case saveOnly       // an automatic backup: no recordings and caches either
    }
    /// A file in every `saveOnly` copy. Without it, one of a game that had no caches yet looks like a full backup.
    /// Whoever makes the copy can leave a note in it, which is there as soon as the copy is.
    private static let saveOnlyMark = ".save-only"
    static func note(in snapshot: URL) -> Data? { try? Data(contentsOf: snapshot.appendingPathComponent(saveOnlyMark)) }

    /// A copy that is complete the moment it appears at `destination`.
    static func create(home: URL, destination: URL, _ kind: Kind = .backup, note: Data = Data()) throws {
        working.lock()
        defer { working.unlock() }
        let fm = FileManager.default
        // A page can still show a save that was started over since. That is no empty save.
        guard fm.fileExists(atPath: home.path) else { throw CocoaError(.fileNoSuchFile, userInfo: [NSFilePathErrorKey: home.path]) }
        var leavingOut: Set<String> = switch kind { case .everything: []; case .backup: [gameData]; case .saveOnly: notSaved(home: home) }
        // Where a game keeps its card in another of its folders and has a link to that.
        if kind != .everything, let data = FolderWalk.path(of: home.appendingPathComponent(gameData).resolvingSymlinksInPath(), below: home) { leavingOut.insert(data) }
        let parent = destination.deletingLastPathComponent()
        try fm.createDirectory(at: parent, withIntermediateDirectories: true)
        let stage = parent.appendingPathComponent(".snapshot-\(UUID().uuidString)")
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: stage) }
        for name in roots {
            let source = home.appendingPathComponent(name)
            let target = stage.appendingPathComponent(name)
            if fm.fileExists(atPath: source.path) { try copy(name, from: home, to: stage, leavingOut: leavingOut) }
            else { try fm.createDirectory(at: target, withIntermediateDirectories: false) }
        }
        try detachLinks(in: stage, copiedFrom: home)
        if kind == .saveOnly { try note.write(to: stage.appendingPathComponent(saveOnlyMark)) }
        try fm.moveItem(at: stage, to: destination)
    }

    /// A link that a game made with a full path leads into `home`, so from the copy back into the save that was copied.
    /// It becomes a relative one, which stays in the copy, wherever that goes. Relative ones do that already.
    private static func detachLinks(in copy: URL, copiedFrom home: URL) throws {
        let fm = FileManager.default
        var links: [String] = []
        FolderWalk.files(below: copy, of: [.typeSymbolicLink]) { path, _ in links.append(path) }
        for path in links {
            let link = copy.appendingPathComponent(path).path, target = try fm.destinationOfSymbolicLink(atPath: link)
            guard target.hasPrefix("/"), let inside = FolderWalk.path(of: URL(fileURLWithPath: target), below: home) else { continue }
            try fm.removeItem(atPath: link)
            try fm.createSymbolicLink(atPath: link, withDestinationPath: String(repeating: "../", count: path.split(separator: "/").count - 1) + inside)
        }
    }

    /// Puts a finished file in its place, over an older one if there is one: whoever looks finds a whole file.
    private static func put(_ file: URL, at place: URL) throws {
        guard rename(file.path, place.path) == 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
    }

    /// Fails if `folder`, in a game's `home`, is a link that the game made to somewhere else, such as another game's save.
    private static func checkInside(_ folder: URL, _ home: URL) throws {
        guard folder.resolvingSymlinksInPath().path.hasPrefix(home.resolvingSymlinksInPath().path + "/")
        else { throw CocoaError(.fileWriteNoPermission, userInfo: [NSFilePathErrorKey: folder.path]) }
    }
    /// Where the game data at `path` belongs. The folders on the way are made if they aren't there. Each one is checked
    /// before the next is made in it, so nothing is made behind such a link either.
    private static func place(for path: String, in home: URL) throws -> URL {
        let fm = FileManager.default
        try fm.createDirectory(at: home, withIntermediateDirectories: true)
        var folder = home
        for name in (gameData + "/" + path).split(separator: "/").dropLast() {
            folder.appendPathComponent(String(name))
            if !fm.fileExists(atPath: folder.path) { try fm.createDirectory(at: folder, withIntermediateDirectories: false) }
            try checkInside(folder, home)
        }
        return folder.appendingPathComponent((path as NSString).lastPathComponent)
    }

    /// The game has the imported file, but the same game with mods, which has a save of its own, doesn't.
    struct NotWithMods: LocalizedError {
        let reason: Error
        var errorDescription: String? {
            "The game has this data now, but the game with mods couldn't get it. Import it again, or choose Start Over on its Mods page. (\(reason.localizedDescription))"
        }
    }

    /// Moves an imported file to `path` in a game's data, and a copy into the data of the game with mods (`copy`), if it has
    /// a save of its own. The game itself never misses out for something that is wrong there. `copy` is only asked when it
    /// is this import's turn: an import can wait long, and Start Over gives the game with mods a new save.
    static func importGameData(_ file: URL, to path: String, home: URL, copy: () -> URL? = { nil }) throws {
        // While a save is put back, the file would be in a folder that is thrown away right after.
        working.lock()
        defer { working.unlock() }
        try put(file, at: place(for: path, in: home))
        try shareGameData(path, of: home, copy: copy)
    }

    /// Gives the game with mods a copy of what the game has at `path` in its data.
    static func shareGameData(_ path: String, of home: URL, copy: () -> URL?) throws {
        working.lock()
        defer { working.unlock() }
        guard let copy = copy() else { return }
        do {
            let fm = FileManager.default, second = try place(for: path, in: copy)
            // Outside the game's folders, where any name can be the game's own. And always the same one, so what is left
            // when the app is closed halfway makes room for the next try.
            let stage = fm.temporaryDirectory.appendingPathComponent("HydrogenVM-game-data")
            try? fm.removeItem(at: stage)
            defer { try? fm.removeItem(at: stage) }
            try fm.copyItem(at: home.appendingPathComponent(gameData + "/" + path), to: stage)
            try put(stage, at: second)
        } catch { throw NotWithMods(reason: error) }
    }

    /// Copies `path`. What is left out is never copied, so nothing has to be removed again afterwards.
    private static func copy(_ path: String, from home: URL, to stage: URL, leavingOut: Set<String>) throws {
        let fm = FileManager.default
        let source = home.appendingPathComponent(path), target = stage.appendingPathComponent(path)
        guard leavingOut.contains(where: { $0.hasPrefix(path + "/") }),
              try fm.attributesOfItem(atPath: source.path)[.type] as? FileAttributeType == .typeDirectory
        else { return try fm.copyItem(at: source, to: target) }
        try fm.createDirectory(at: target, withIntermediateDirectories: false)
        for name in try fm.contentsOfDirectory(atPath: source.path) where !leavingOut.contains(path + "/" + name) {
            try copy(path + "/" + name, from: home, to: stage, leavingOut: leavingOut)
        }
    }

    /// Prepare every replacement first. Old folders remain available until all
    /// replacements succeed, and are moved back if installation fails.
    static func restore(snapshot: URL, home: URL) throws {
        working.lock()
        defer { working.unlock() }
        let fm = FileManager.default
        let stage = home.appendingPathComponent(".restore-\(UUID().uuidString)")
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        var preserveRecovery = false
        defer { if !preserveRecovery { try? fm.removeItem(at: stage) } }
        // Under their own names, so that a link from one folder to the other leads there while they are in here too.
        let fresh = stage.appendingPathComponent("new"), old = stage.appendingPathComponent("old")
        for folder in [fresh, old] { try fm.createDirectory(at: folder, withIntermediateDirectories: false) }
        for name in roots {
            let source = snapshot.appendingPathComponent(name)
            let values = try source.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
            guard values.isDirectory == true, values.isSymbolicLink != true else { throw CocoaError(.fileReadCorruptFile) }
            try fm.copyItem(at: source, to: fresh.appendingPathComponent(name))
        }
        // What the backup left out stays as it is now. A game may keep things in its caches that it can't download again.
        let saveOnly = fm.fileExists(atPath: snapshot.appendingPathComponent(saveOnlyMark).path)
        for path in notSaved(home: home) where saveOnly || !path.hasPrefix("Library/Caches/") || path == gameData {
            let current = home.appendingPathComponent(path), kept = fresh.appendingPathComponent(path)
            guard fm.fileExists(atPath: current.path) else { continue }
            if fm.fileExists(atPath: kept.path) {
                guard path == gameData else { continue }
                try fm.removeItem(at: kept)   // from an older backup. This isn't part of the save, and can have been updated since.
            }
            try fm.createDirectory(at: kept.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.copyItem(at: current, to: kept)
        }
        var movedOld: [String] = []
        var installed: [String] = []
        do {
            for name in roots {
                let target = home.appendingPathComponent(name)
                if fm.fileExists(atPath: target.path) {
                    try fm.moveItem(at: target, to: old.appendingPathComponent(name))
                    movedOld.append(name)
                }
                try fm.moveItem(at: fresh.appendingPathComponent(name), to: target)
                installed.append(name)
            }
        } catch {
            let installError = error
            do {
                for name in installed.reversed() { try fm.removeItem(at: home.appendingPathComponent(name)) }
                for name in movedOld.reversed() {
                    try fm.moveItem(at: old.appendingPathComponent(name), to: home.appendingPathComponent(name))
                }
            } catch {
                preserveRecovery = true
                throw NSError(domain: "HydrogenVM.Snapshot", code: 1,
                    userInfo: [NSLocalizedDescriptionKey: "Restore failed: \(installError.localizedDescription). Recovery files remain at \(stage.path): \(error.localizedDescription)"])
            }
            throw installError
        }
    }

    /// Removes everything the game has saved, as if it was just imported.
    static func reset(home: URL) throws {
        working.lock()
        defer { working.unlock() }
        let kept = gameData.split(separator: "/").map(String.init)
        for name in roots + ["tmp"] {
            try clear(home.appendingPathComponent(name), keeping: name == kept[0] ? kept.dropFirst() : [])
        }
    }

    /// Empties `folder` except for `path` below it.
    private static func clear(_ folder: URL, keeping path: ArraySlice<String>) throws {
        let fm = FileManager.default
        guard fm.fileExists(atPath: folder.path) else { return }
        for item in try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil) {
            if item.lastPathComponent != path.first {
                try fm.removeItem(at: item)
            } else if path.count > 1 {
                try clear(item, keeping: path.dropFirst())
            }
        }
    }

    #if canImport(Darwin)   // the file coordinator does the zipping
    /// Export the whole snapshot folder as a zip file.
    static func exportZip(snapshot: URL, destination: URL) throws {
        let coordinator = NSFileCoordinator()
        var coordinateError: NSError?
        var zipError: Error?

        coordinator.coordinate(readingItemAt: snapshot, options: .forUploading, error: &coordinateError) { url in
            do {
                if FileManager.default.fileExists(atPath: destination.path) {
                    try FileManager.default.removeItem(at: destination)
                }
                try FileManager.default.copyItem(at: url, to: destination)
            } catch {
                zipError = error
            }
        }

        if let error = zipError ?? coordinateError {
            throw error
        }
    }
    #endif
}

/// The regular files (or what else is `wanted`) below a folder, by their path inside it.
enum FolderWalk {
    /// Where `url` is below `home`, or nil. iOS names the same folder with and without /private, so both count.
    static func path(of url: URL, below home: URL) -> String? {
        for (path, root) in [(url.path, home.path), (url.path, "/private" + home.path),
                             (url.resolvingSymlinksInPath().path, home.resolvingSymlinksInPath().path)] {
            if path.hasPrefix(root + "/") { return String(path.dropFirst(root.count + 1)) }
        }
        return nil
    }

    /// `skipping` gets each path; a folder it skips is not entered. Paths come from the enumerator itself:
    /// cutting a folder's own path off a file's fails on iOS, where the same place is both
    /// "/var/…" and "/private/var/…".
    static func files(below folder: URL, of wanted: Set<FileAttributeType> = [.typeRegular], skipping: (String) -> Bool = { _ in false },
                      each: (String, [FileAttributeKey: Any]) -> Void) {
        guard let all = FileManager.default.enumerator(atPath: folder.resolvingSymlinksInPath().path) else { return }
        while let path = all.nextObject() as? String {
            let attributes = all.fileAttributes ?? [:]
            let type = attributes[.type] as? FileAttributeType ?? .typeUnknown
            if skipping(path) {
                if type == .typeDirectory { all.skipDescendants() }
            } else if wanted.contains(type) {
                each(path, attributes)
            }
        }
    }
}
