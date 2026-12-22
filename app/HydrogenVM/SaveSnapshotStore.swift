import Foundation

/// Copies, puts back and clears a game's Documents and Library as a whole.
enum SaveSnapshotStore {
    private static let roots = ["Documents", "Library"]
    /// An Android game's imported .obb files: part of the game, up to gigabytes, so they are in no
    /// backup and survive a restore and a reset.
    private static let gameData = "Library/Caches/sdcard/Android/obb"

    static func create(home: URL, destination: URL) throws {
        let fm = FileManager.default
        let parent = destination.deletingLastPathComponent()
        try fm.createDirectory(at: parent, withIntermediateDirectories: true)
        let stage = parent.appendingPathComponent(".snapshot-\(UUID().uuidString)")
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: stage) }
        for name in roots {
            let source = home.appendingPathComponent(name)
            let target = stage.appendingPathComponent(name)
            if fm.fileExists(atPath: source.path) { try fm.copyItem(at: source, to: target) }
            else { try fm.createDirectory(at: target, withIntermediateDirectories: false) }
        }
        let gameData = stage.appendingPathComponent(gameData)
        if fm.fileExists(atPath: gameData.path) { try fm.removeItem(at: gameData) }
        try fm.moveItem(at: stage, to: destination)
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
        let gameData = home.appendingPathComponent(gameData), kept = stage.appendingPathComponent("new-" + Self.gameData)
        if fm.fileExists(atPath: gameData.path), !fm.fileExists(atPath: kept.path) {
            try fm.createDirectory(at: kept.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.copyItem(at: gameData, to: kept)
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
