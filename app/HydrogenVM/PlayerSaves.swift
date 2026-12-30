import Foundation

/// One of a game's saves, by the name of whoever plays it. The first is the one the game was imported with.
struct PlayerSave: Identifiable, Hashable, Sendable {
    /// Its folder, or "" for the first.
    let id: String
    let name: String
    let save: GameSave
    var isFirst: Bool { id.isEmpty }
}

/// All saves of one game, and whose turn it is. Kept in a folder of the app's own, which no game can reach:
///
///     first.json          the name of the first save, and which save is played now
///     <save>/about.json   a further save: its name
///     <save>/home/        its Documents, Library and tmp
///     <save>/backups/, <save>/automatic/, <save>/picture.jpg, <save>/trophies.plist
///
/// The folders themselves are the list: there is no other one that could lose a save. A new save is made under another name
/// first, so it is there completely or not at all, and one that is deleted is moved aside before its files go.
struct PlayerSaves: Sendable {
    let first: GameSave
    let folder: URL

    enum Trouble: LocalizedError, Equatable {
        case noName, nameTaken(String), firstStays, playing(String), inUse
        var errorDescription: String? {
            switch self {
            case .noName: "The save needs a name."
            case .nameTaken(let name): "There is already a save called \u{201C}\(name)\u{201D}."
            case .firstStays: "The game's first save can't be deleted. You can start it over with Reset."
            case .playing(let name): "\u{201C}\(name)\u{201D} is being played. Close the game first."
            case .inUse: "The game is still open, or just closing, and would write its own save over this change. Nothing was changed. Close it, wait a moment and try again. If that doesn't help, close HydrogenVM and open it again."
            }
        }
    }

    static let firstName = "First save", longestName = 40

    private struct First: Codable { var name: String?; var current: String? }
    private struct About: Codable { var name: String?; var made: Date? }
    private var firstFile: URL { folder.appendingPathComponent("first.json") }
    private func readFirst() -> First { (try? JSONDecoder().decode(First.self, from: Data(contentsOf: firstFile))) ?? First() }
    private func write<Value: Encodable>(_ value: Value, to file: URL) throws {
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONEncoder().encode(value).write(to: file, options: .atomic)
    }

    private func place(_ id: String) -> URL { folder.appendingPathComponent(id, isDirectory: true) }
    private func save(_ id: String) -> GameSave { Self.save(in: place(id)) }
    private static func save(in own: URL) -> GameSave {
        GameSave(home: own.appendingPathComponent("home", isDirectory: true), backups: own.appendingPathComponent("backups", isDirectory: true),
                        automatic: own.appendingPathComponent("automatic", isDirectory: true))
    }

    /// The first save, then the others, oldest first.
    var all: [PlayerSave] {
        let names = (try? FileManager.default.contentsOfDirectory(atPath: folder.path)) ?? []
        let others = names.filter { UUID(uuidString: $0) != nil }.map { id -> (Date, PlayerSave) in
            let about = (try? JSONDecoder().decode(About.self, from: Data(contentsOf: place(id).appendingPathComponent("about.json")))) ?? About()
            return (about.made ?? .distantPast, PlayerSave(id: id, name: about.name ?? "Save", save: save(id)))
        }
        return [PlayerSave(id: "", name: readFirst().name ?? Self.firstName, save: first)] + others.sorted { ($0.0, $0.1.id) < ($1.0, $1.1.id) }.map(\.1)
    }

    /// The one that is played next. The first, if the chosen one is gone.
    var current: PlayerSave {
        let all = all, chosen = readFirst().current
        return all.first { $0.id == chosen } ?? all[0]
    }

    func choose(_ save: PlayerSave) throws {
        var first = readFirst()
        first.current = save.id
        try write(first, to: firstFile)
    }

    private func checked(_ name: String, besides id: String?) throws -> String {
        let name = String(name.trimmingCharacters(in: .whitespacesAndNewlines).prefix(Self.longestName)).trimmingCharacters(in: .whitespaces)
        guard !name.isEmpty else { throw Trouble.noName }
        if let same = all.first(where: { $0.id != id && $0.name.compare(name, options: [.caseInsensitive, .diacriticInsensitive]) == .orderedSame }) { throw Trouble.nameTaken(same.name) }
        return name
    }

    func rename(_ save: PlayerSave, to name: String) throws {
        let name = try checked(name, besides: save.id)
        if save.isFirst {
            var first = readFirst()
            first.name = name
            return try write(first, to: firstFile)
        }
        let file = place(save.id).appendingPathComponent("about.json")
        var about = (try? JSONDecoder().decode(About.self, from: Data(contentsOf: file))) ?? About()
        about.name = name
        try write(about, to: file)
    }

    /// A new save, played from now on: an empty one, or a copy of `original` that goes its own way from here. Either way it
    /// gets the data that belongs to an Android game. On iOS that costs no storage, as with the copies for mods.
    @discardableResult
    func add(_ name: String, copyOf original: GameSave? = nil) throws -> PlayerSave {
        try make(name) { new in
            guard let original else { return try SaveSnapshotStore.createEmpty(new.home, withDataOf: first.home) }
            try SaveSnapshotStore.create(home: original.home, destination: new.home, .everything)
            try? FileManager.default.copyItem(at: original.picture, to: new.picture)
        }
    }

    /// Where Corruption Mode plays: a copy of a save, made anew each time, so that no glitch ever reaches a real one. It is not
    /// among the saves that the player sees, and has no backups.
    var glitched: GameSave { Self.save(in: folder.appendingPathComponent("glitched", isDirectory: true)) }
    /// Before the game starts. If it can't be copied, the game begins without a save, never with the real one.
    func fillGlitched(from original: GameSave) throws {
        let own = folder.appendingPathComponent("glitched", isDirectory: true), fm = FileManager.default
        try SaveSnapshotStore.working.withLock {
            if fm.fileExists(atPath: own.path) { try fm.moveItem(at: own, to: folder.appendingPathComponent(".old-" + UUID().uuidString)) }
            tidy()
            do { try SaveSnapshotStore.create(home: original.home, destination: glitched.home, .everything) } catch {
                try SaveSnapshotStore.createEmpty(glitched.home, withDataOf: first.home)
                throw error
            }
        }
    }

    /// A new save out of one that came as a file, played from now on. The file's contents stay as its first backup too.
    @discardableResult
    func add(_ name: String, from incoming: SavePackage.Incoming) throws -> PlayerSave {
        try make(name) { new in
            try SaveSnapshotStore.createEmpty(new.home, withDataOf: first.home)
            try SavePackage.add(incoming, to: new).backup.restore(to: new, keepingCurrent: false)
        }
    }

    /// `fill` puts everything into the new save before anyone sees it.
    private func make(_ name: String, fill: (GameSave) throws -> Void) throws -> PlayerSave {
        try SaveSnapshotStore.working.withLock {
            let name = try checked(name, besides: nil), fm = FileManager.default
            tidy()
            let id = UUID().uuidString, stage = folder.appendingPathComponent(".new-" + id, isDirectory: true)
            try fm.createDirectory(at: stage, withIntermediateDirectories: true)
            defer { try? fm.removeItem(at: stage) }
            try fill(Self.save(in: stage))
            try write(About(name: name, made: Date()), to: stage.appendingPathComponent("about.json"))
            try fm.moveItem(at: stage, to: place(id))
            let new = PlayerSave(id: id, name: name, save: save(id))
            // It was announced as played from now on. If that can't be written down, there is no new save either.
            do { try choose(new) } catch { try? fm.moveItem(at: place(id), to: stage); throw error }
            return new
        }
    }

    /// Deletes a save with its backups and trophies. The first one belongs to the game, and one that is played stays too.
    func delete(_ save: PlayerSave) throws {
        guard !save.isFirst else { throw Trouble.firstStays }
        try SaveSnapshotStore.working.withLock {
            try Self.playingLock.withLock {
                guard Self.playing[save.save.home.path] == nil else { throw Trouble.playing(save.name) }
                try FileManager.default.moveItem(at: place(save.id), to: folder.appendingPathComponent(".old-" + UUID().uuidString))
            }
            tidy()
        }
    }

    /// What was left when the app was closed in the middle.
    private func tidy() {
        let fm = FileManager.default
        for name in (try? fm.contentsOfDirectory(atPath: folder.path)) ?? [] where name.hasPrefix(".new-") || name.hasPrefix(".old-") {
            try? fm.removeItem(at: folder.appendingPathComponent(name))
        }
    }

    /// The saves that games run with now. A game that was closed is still saving for a moment.
    private static let playingLock = NSLock()
    nonisolated(unsafe) private static var playing: [String: Int] = [:]
    /// The game starts with whichever save is played next. From here on that one can't be deleted, until `ended`.
    func startCurrent() -> PlayerSave {
        Self.playingLock.withLock {
            let next = current   // a save goes only under this lock, so this one is still there
            Self.playing[next.save.home.path, default: 0] += 1
            return next
        }
    }
    /// The same for a save that isn't a player's, or for a moment. False if it is gone: then there is nothing to end.
    @discardableResult
    static func started(_ save: GameSave) -> Bool {
        playingLock.withLock {
            guard FileManager.default.fileExists(atPath: save.home.path) else { return false }
            playing[save.home.path, default: 0] += 1
            return true
        }
    }
    static func ended(_ save: GameSave) {
        playingLock.withLock {
            let left = (playing[save.home.path] ?? 0) - 1
            playing[save.home.path] = left > 0 ? left : nil
        }
    }
    /// `work` on the files of a save that no game has: one that is played, or is still closing, would write its own over
    /// them, or lose what it wrote last. No game starts with it until `work` is done, so that has to be short.
    static func change<Made>(_ save: GameSave, _ work: () throws -> Made) throws -> Made {
        try playingLock.withLock {
            guard playing[save.home.path] == nil else { throw Trouble.inUse }
            return try work()
        }
    }
}

extension PlayerSaves {
    func branch(_ name: String, at checkpoint: SaveBackup) throws -> PlayerSave {
        try make(name) { new in
            try SaveSnapshotStore.createEmpty(new.home, withDataOf: first.home)
            try checkpoint.restore(to: new, keepingCurrent: false)
        }
    }
}
