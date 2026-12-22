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
        let fm = FileManager.default
        let leavingOut: Set<String> = switch kind { case .everything: []; case .backup: [gameData]; case .saveOnly: notSaved(home: home) }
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
        if kind == .saveOnly { try note.write(to: stage.appendingPathComponent(saveOnlyMark)) }
        try fm.moveItem(at: stage, to: destination)
    }

    /// Brings the Android data that was imported since `copy` was made of `home`. Of a file that both have, the newest
    /// stays, and nothing is taken away: a game can also download its data itself.
    static func addGameData(from home: URL, to copy: URL) throws {
        let fm = FileManager.default
        let source = home.appendingPathComponent(gameData), target = copy.appendingPathComponent(gameData)
        var newer: [String] = []
        FolderWalk.files(below: source) { path, attributes in
            let has = (try? fm.attributesOfItem(atPath: target.appendingPathComponent(path).path))?[.modificationDate] as? Date
            if let has, has >= attributes[.modificationDate] as? Date ?? .distantPast { return }
            newer.append(path)
        }
        for path in newer {
            let place = target.appendingPathComponent(path)
            let stage = place.deletingLastPathComponent().appendingPathComponent(".new-\(UUID().uuidString)")
            defer { try? fm.removeItem(at: stage) }
            try fm.createDirectory(at: place.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.copyItem(at: source.appendingPathComponent(path), to: stage)
            if fm.fileExists(atPath: place.path) { try fm.removeItem(at: place) }
            try fm.moveItem(at: stage, to: place)
        }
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
        let fm = FileManager.default
        let stage = home.appendingPathComponent(".restore-\(UUID().uuidString)")
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        var preserveRecovery = false
        defer { if !preserveRecovery { try? fm.removeItem(at: stage) } }
        for name in roots {
            let source = snapshot.appendingPathComponent(name)
            let values = try source.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
            guard values.isDirectory == true, values.isSymbolicLink != true else { throw CocoaError(.fileReadCorruptFile) }
            try fm.copyItem(at: source, to: stage.appendingPathComponent("new-" + name))
        }
        // What the backup left out stays as it is now. A game may keep things in its caches that it can't download again.
        let saveOnly = fm.fileExists(atPath: snapshot.appendingPathComponent(saveOnlyMark).path)
        for path in notSaved(home: home) where saveOnly || !path.hasPrefix("Library/Caches/") || path == gameData {
            let current = home.appendingPathComponent(path), kept = stage.appendingPathComponent("new-" + path)
            guard fm.fileExists(atPath: current.path), !fm.fileExists(atPath: kept.path) else { continue }
            try fm.createDirectory(at: kept.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.copyItem(at: current, to: kept)
        }
        var movedOld: [String] = []
        var installed: [String] = []
        do {
            for name in roots {
                let target = home.appendingPathComponent(name)
                if fm.fileExists(atPath: target.path) {
                    try fm.moveItem(at: target, to: stage.appendingPathComponent("old-" + name))
                    movedOld.append(name)
                }
                try fm.moveItem(at: stage.appendingPathComponent("new-" + name), to: target)
                installed.append(name)
            }
        } catch {
            let installError = error
            do {
                for name in installed.reversed() { try fm.removeItem(at: home.appendingPathComponent(name)) }
                for name in movedOld.reversed() {
                    try fm.moveItem(at: stage.appendingPathComponent("old-" + name), to: home.appendingPathComponent(name))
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

/// The regular files below a folder, by their path inside it.
enum FolderWalk {
    /// `skipping` gets each path; a folder it skips is not entered. Paths come from the enumerator itself:
    /// cutting a folder's own path off a file's fails on iOS, where the same place is both
    /// "/var/…" and "/private/var/…".
    static func files(below folder: URL, skipping: (String) -> Bool = { _ in false },
                      each: (String, [FileAttributeKey: Any]) -> Void) {
        guard let all = FileManager.default.enumerator(atPath: folder.resolvingSymlinksInPath().path) else { return }
        while let path = all.nextObject() as? String {
            let attributes = all.fileAttributes ?? [:]
            let type = attributes[.type] as? FileAttributeType
            if skipping(path) {
                if type == .typeDirectory { all.skipDescendants() }
            } else if type == .typeRegular {
                each(path, attributes)
            }
        }
    }
}
