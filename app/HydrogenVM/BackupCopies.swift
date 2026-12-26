import Foundation

/// Copies of all backups in a folder that the player chose, such as one in iCloud Drive, as the .zip files that every game's
/// Backups page can open again. The folder can be out of reach (no network, a stick that isn't plugged in), so nothing waits
/// for it: whatever isn't there yet is copied the next time.
///
/// Another phone can use the same folder. So this only ever deletes what this phone put there itself: the copy of an
/// automatic backup, once that backup has made room for a newer one here and a copy of a newer one is there. And what the player deletes there stays deleted:
/// each backup is copied once, until the player picks a folder again.
struct BackupCopies: Sendable {
    /// What was copied, by the name of the backup's own folder. Kept outside the chosen folder.
    let record: URL

    struct Game: Sendable {
        let id: String, name: String, version: String
        /// `id` stays the same for a save, whatever it is called. `player`: whose it is, or nil if there is only one.
        var saves: [(id: String, player: String?, save: GameSave)]
        var label: SavePackage.Label.Game { .init(id: id, name: name, version: version) }
    }
    /// `save`: which game and save it is a copy of. Two players' folders can have the same name. For an automatic backup it
    /// also has the series that its `number` is from: only within one do they tell which is newer. So the copies of a game
    /// that was deleted stay for good, also when it is installed again.
    private struct Copied: Codable { var file: String; var save: String; var number: Int? }
    private struct Record: Codable { var folder = ""; var copies: [String: Copied] = [:] }

    private static let working = NSLock()
    private func read() -> Record { (try? JSONDecoder().decode(Record.self, from: Data(contentsOf: record))) ?? Record() }
    private func write(_ value: Record) throws {
        try FileManager.default.createDirectory(at: record.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONEncoder().encode(value).write(to: record, options: .atomic)
    }

    /// How many backups aren't in the folder yet.
    func waiting(_ games: [Game], in folder: String) -> Int {
        let record = read(), done = record.folder == folder ? record.copies : [:]
        return games.reduce(0) { $0 + $1.saves.reduce(0) { $0 + SaveBackup.all(of: $1.save).filter { done[$0.url.lastPathComponent] == nil }.count } }
    }

    /// Copies what isn't there yet, newest first. `folder` is where to, `name` tells it from another one chosen later: then
    /// everything is copied again. Answers how many were copied; what fails is tried the next time. `goOn` is asked before
    /// each, and again when it is ready to be put there or taken away: once the player has stopped it, the folder stays as it is.
    @discardableResult
    func copy(_ games: [Game], to folder: URL, name: String, while goOn: () -> Bool = { true }) throws -> Int {
        // One at a time: the app coming to the front, and a backup that was just made.
        Self.working.lock()
        defer { Self.working.unlock() }
        let fm = FileManager.default
        var record = read()
        if record.folder != name { record = Record(folder: name) }
        var here: Set<String> = [], count = 0, trouble: Error?
        // Always the same folder, so what is left when the app is closed halfway goes with the next one.
        let packing = fm.temporaryDirectory.appendingPathComponent("HydrogenVM-copies"), packed = packing.appendingPathComponent("copy.zip")
        defer { try? fm.removeItem(at: packing) }
        try? fm.removeItem(at: packing)
        try fm.createDirectory(at: packing, withIntermediateDirectories: true)
        for game in games {
            for (id, player, save) in game.saves {
                // Both at the same moment, or a backup made in between would count as one the player made.
                let (backups, automatic) = SaveSnapshotStore.working.withLock { (SaveBackup.all(of: save), SaveBackup.automaticOnes(of: save)) }
                // Also what can't be looked at right now. It is still here, so its copy has to make no room.
                here.formUnion((try? fm.contentsOfDirectory(atPath: save.automatic.path)) ?? [])
                // By name and not by folder: iOS names the same folder with and without /private.
                let places = Dictionary(automatic.map { ($0.url.lastPathComponent, $0.place) }) { a, _ in a }
                for backup in backups {
                    let key = backup.url.lastPathComponent, own = places[key]
                    let place = [Self.fileName(game.name), player.map { Self.fileName($0) }].compactMap { $0 }.joined(separator: "/")
                    here.insert(key)
                    if record.copies[key] != nil { continue }
                    guard goOn() else { return count }
                    let file = place + "/" + Self.fileName(key, keepingEnd: 32) + ".zip"   // the time and the random part, which tell two backups apart
                    do {
                        // Packed on this phone first. A game that starts waits for that, but not for the folder, which can be
                        // slow. A backup can go while this runs: it was only just looked up.
                        let there = try SaveSnapshotStore.working.withLock {
                            guard fm.fileExists(atPath: backup.url.path) else { return false }
                            try SavePackage.write(backup, of: game.label, .mine, to: packed)
                            return true
                        }
                        guard there else { continue }
                        let target = folder.appendingPathComponent(file)
                        try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
                        guard try SavePackage.send(packed, to: target, ifStill: goOn) else { continue }
                        record.copies[key] = Copied(file: file, save: game.id + "/" + id + "/" + (own?.series ?? ""), number: own?.number)
                        count += 1
                        try write(record)
                    } catch { trouble = trouble ?? error }
                }
            }
        }
        // Automatic backups that made room for a newer one, once a copy of a newer one is there: really there, as it can have
        // gone since it was made. Any other copy stays, also when its backup, save or game was deleted here.
        if trouble == nil {
            var newest: [String: Int] = [:]
            for (key, copy) in record.copies where here.contains(key) {
                guard let number = copy.number, (try? fm.attributesOfItem(atPath: folder.appendingPathComponent(copy.file).path))?[.type] as? FileAttributeType == .typeRegular else { continue }
                newest[copy.save] = max(number, newest[copy.save] ?? number)
            }
            for (key, copy) in record.copies where !here.contains(key) {
                // Without a newer copy it is still known the next time: the player may have deleted the newest ones here, and
                // then the next ones get their numbers again.
                guard let number = copy.number, let newer = newest[copy.save], newer > number else { continue }
                guard goOn() else { return count }
                try? fm.removeItem(at: folder.appendingPathComponent(copy.file))
                record.copies[key] = nil
            }
            guard goOn() else { return count }
            try write(record)
        }
        if let trouble { throw trouble }
        return count
    }

    /// Starts over with nothing copied, as when the player stops using the folder. What is in it stays.
    func forget() { try? FileManager.default.removeItem(at: record) }

    /// A name that every file system takes. If it is too long, the middle goes and the last `keepingEnd` characters stay.
    /// Most take 255 bytes, and letters of many languages are three each.
    static func fileName(_ name: String, keepingEnd: Int = 0) -> String {
        let edges = CharacterSet(charactersIn: ". ")
        let clean = String(name.map { "/\\:*?\"<>|\0".contains($0) || $0.isNewline ? "-" : $0 }).trimmingCharacters(in: edges)
        let end = clean.suffix(keepingEnd)
        var start = clean.dropLast(keepingEnd).prefix(100 - end.count)
        while start.utf8.count + end.utf8.count > 200, !start.isEmpty { start.removeLast() }
        return clean.isEmpty ? "Game" : String(start + end).trimmingCharacters(in: edges)
    }
}
