import Foundation

// Which of a game's files matter to its player, and the backups made of them.
// No UI here: tools/tests/swift/FileModelsTests.swift tests it.

enum SaveGroup: String, CaseIterable, Identifiable, Sendable {
    case progress = "Saves"
    case preferences = "Preferences"
    case secure = "Secure storage"
    var id: String { rawValue }

    var explanation: String {
        switch self {
        case .progress: "Newest first."
        case .preferences: "Settings the game remembers. Many games keep progress here too."
        case .secure: "What the game stored in the keychain, such as purchases and accounts."
        }
    }
}

struct SaveEntry: Identifiable, Hashable, Sendable {
    let item: FileItem
    let group: SaveGroup
    /// The folder it is in, from the game's home: "Documents/slot1".
    let folder: String
    var id: URL { item.url }
}

enum SaveCatalog {
    /// Where a file belongs, from its path below the game's home. nil for a file that holds no
    /// progress: pictures, sounds, logs, caches and Android's downloaded game data.
    static func group(path: String, kind: FileKind) -> SaveGroup? {
        let parts = path.split(separator: "/").map(String.init)
        guard let top = parts.first, let name = parts.last, parts.count > 1 else { return nil }
        if parts.contains(where: { $0.hasPrefix(".") }) { return nil }
        if parts.contains("Keychains") || name == "hvm-keychain.plist" { return .secure }
        switch kind {
        case .folder, .image, .sound, .video: return nil
        default: break
        }
        if ["log", "obb"].contains((name as NSString).pathExtension.lowercased()) { return nil }
        if top == "Documents" { return .progress }
        guard top == "Library" else { return nil }
        switch parts[1] {
        case "Preferences", "shared_prefs":
            return .preferences
        case "Caches":
            // Android's shared storage lives in here. Only its obb folder is game data.
            guard parts.count > 3, parts[2] == "sdcard" else { return nil }
            return parts.contains("obb") || parts.contains("cache") ? nil : .progress
        default:
            return .progress
        }
    }

    /// The game's saves, newest first within each group.
    static func scan(home: URL) -> [SaveEntry] {
        var found: [SaveEntry] = []
        for top in ["Documents", "Library"] {
            let root = home.appendingPathComponent(top, isDirectory: true)
            guard let walk = FileManager.default.enumerator(at: root, includingPropertiesForKeys: Array(FileItem.keys),
                                                            options: [.skipsHiddenFiles]) else { continue }
            for case let url as URL in walk {
                let item = FileItem(url: url)
                let path = FilePlace.relativePath(of: url, below: home)
                guard let group = group(path: path, kind: item.kind) else { continue }
                found.append(SaveEntry(item: item, group: group, folder: (path as NSString).deletingLastPathComponent))
            }
        }
        return found.sorted {
            let (a, b) = ($0.item.modified ?? .distantPast, $1.item.modified ?? .distantPast)
            return a == b ? $0.item.url.path < $1.item.url.path : a > b
        }
    }
}

/// The four folders a game has, in words a player knows.
enum FilePlace: String, CaseIterable, Identifiable, Sendable {
    case documents, library, temporary, game
    var id: String { rawValue }

    var title: String {
        switch self {
        case .documents: "Documents"
        case .library: "Library"
        case .temporary: "Temporary"
        case .game: "Game contents"
        }
    }

    var explanation: String {
        switch self {
        case .documents: "Files the game made: saves, levels, photos"
        case .library: "Preferences, databases and caches"
        case .temporary: "Safe to clear"
        case .game: "The game itself. Changing it can break it"
        }
    }

    var symbol: String {
        switch self {
        case .documents: "doc.on.doc"
        case .library: "books.vertical"
        case .temporary: "clock.arrow.circlepath"
        case .game: "shippingbox"
        }
    }

    func url(home: URL, bundle: URL) -> URL {
        switch self {
        case .documents: home.appendingPathComponent("Documents", isDirectory: true)
        case .library: home.appendingPathComponent("Library", isDirectory: true)
        case .temporary: home.appendingPathComponent("tmp", isDirectory: true)
        case .game: bundle
        }
    }

    /// "Documents/slot1/save.dat" for a file below `home`; the file's name when it isn't below it.
    static func relativePath(of url: URL, below home: URL) -> String { FolderWalk.path(of: url, below: home) ?? url.lastPathComponent }

    /// "Documents › slot1", as shown above a folder's files. The game's own folder reads
    /// "Game contents" instead of "Name.app"; that folder need not be in the home (a save with mods).
    static func trail(to folder: URL, home: URL, bundle: URL) -> String {
        let path = FolderWalk.path(of: folder, below: home) ?? FolderWalk.path(of: folder, below: bundle.deletingLastPathComponent()) ?? folder.lastPathComponent
        var parts = path.split(separator: "/").map(String.init)
        if parts.first == bundle.lastPathComponent { parts[0] = FilePlace.game.title }
        if parts.first == "tmp" { parts[0] = FilePlace.temporary.title }
        return parts.joined(separator: " › ")
    }
}

/// One backup of a game's Documents and Library.
struct SaveBackup: Identifiable, Hashable, Sendable {
    let url: URL
    let created: Date
    var id: URL { url }
    var name: String { Self.displayName(url.lastPathComponent) }

    /// The player's backups and the automatic ones, newest first.
    static func all(of save: GameSave) -> [SaveBackup] {
        (backups(in: save.backups) + backups(in: save.automatic)).sorted { $0.created > $1.created }
    }

    private static func backups(in folder: URL) -> [SaveBackup] {
        let keys: Set<URLResourceKey> = [.creationDateKey, .contentModificationDateKey, .isDirectoryKey]
        let urls = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: Array(keys))) ?? []
        return urls.compactMap { url in
            guard !url.lastPathComponent.hasPrefix("."), let values = try? url.resourceValues(forKeys: keys),
                  values.isDirectory == true else { return nil }
            return SaveBackup(url: url, created: values.creationDate ?? values.contentModificationDate ?? .distantPast)
        }
    }

    /// A new folder name: the label, the time and a few random characters, so names never clash.
    static func folderName(label: String, date: Date = Date()) -> String {
        let label = label.trimmingCharacters(in: .whitespacesAndNewlines).replacingOccurrences(of: "/", with: "-")
        let stamp = ISO8601DateFormatter().string(from: date).replacingOccurrences(of: ":", with: "-")
        return "\(label.isEmpty ? "Backup" : label) (\(stamp))-\(UUID().uuidString.prefix(8))"
    }

    /// The label back out of a folder name, for new and older backups.
    static func displayName(_ folder: String) -> String {
        if folder.hasPrefix("Before restore") { return "Before a restore" }
        let random = "-[0-9A-F]{8}$", stamp = " ?\\(?[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9-]+Z\\)?$"
        let name = folder.replacingOccurrences(of: random, with: "", options: .regularExpression)
            .replacingOccurrences(of: stamp, with: "", options: .regularExpression)
        return name.isEmpty ? "Backup" : name
    }

    @discardableResult
    static func create(of save: GameSave, label: String = "Backup") throws -> SaveBackup {
        let target = save.backups.appendingPathComponent(folderName(label: label), isDirectory: true)
        try SaveSnapshotStore.create(home: save.home, destination: target)
        return SaveBackup(url: target, created: Date())
    }

    // MARK: Automatic backups

    static let automaticKey = "saves.autoBackup"
    static var automaticIsOn: Bool { UserDefaults.standard.object(forKey: automaticKey) as? Bool ?? true }
    /// How many automatic backups a save keeps. The player's own are never deleted for them.
    static let automaticCount = 5

    /// The note in an automatic backup: its number, and what `saveStamps` says of the save it is a copy of. The numbers
    /// go up. A date can't tell which backup is the newest, as some players set the clock back and forth.
    private struct Note: Codable { var number = 0; var files: [String: String] = [:] }
    private var note: Note { (SaveSnapshotStore.note(in: url).flatMap { try? JSONDecoder().decode(Note.self, from: $0) }) ?? Note() }

    /// The backups the app made by itself, newest first: the only ones it may delete. What makes one automatic is the
    /// folder it is in, which is not one of the game's, and never its name, which the player can give to any backup.
    static func automaticOnes(of save: GameSave) -> [SaveBackup] {
        backups(in: save.automatic).map { (backup: $0, number: $0.note.number) }.sorted { $0.number > $1.number }.map(\.backup)
    }

    /// Before a game starts: a backup of its save, unless the last automatic one holds exactly this
    /// save or there is nothing to save yet. The oldest automatic ones make room afterwards, so a
    /// failed copy never costs an older backup.
    @discardableResult
    static func automatic(of save: GameSave) throws -> SaveBackup? {
        // A game can be started again while the last start is still copying.
        try SaveSnapshotStore.working.withLock {
            let fm = FileManager.default
            // What was half copied when the app was closed.
            for name in (try? fm.contentsOfDirectory(atPath: save.automatic.path)) ?? [] where name.hasPrefix(".") {
                try? fm.removeItem(at: save.automatic.appendingPathComponent(name))
            }
            let now = saveStamps(save.home, leavingOut: SaveSnapshotStore.notSaved(home: save.home))
            let last = automaticOnes(of: save).first?.note
            func makeRoom() { for old in automaticOnes(of: save).dropFirst(automaticCount) { try? old.delete() } }
            guard !now.isEmpty, last?.files != now else { makeRoom(); return nil }
            let made = SaveBackup(url: save.automatic.appendingPathComponent(folderName(label: "Automatic"), isDirectory: true), created: Date())
            let note = try JSONEncoder().encode(Note(number: (last?.number ?? 0) + 1, files: now))
            try SaveSnapshotStore.create(home: save.home, destination: made.url, .saveOnly, note: note)
            makeRoom()
            return made
        }
    }

    /// By path, size and time of every file that can be part of a save, and where every link in it leads.
    private static func saveStamps(_ home: URL, leavingOut: Set<String>) -> [String: String] {
        var stamps: [String: String] = [:]
        for root in ["Documents", "Library"] {
            let folder = home.appendingPathComponent(root)
            FolderWalk.files(below: folder, of: [.typeRegular, .typeSymbolicLink], skipping: { leavingOut.contains(root + "/" + $0) }) { inside, attributes in
                if attributes[.type] as? FileAttributeType == .typeSymbolicLink {
                    stamps[root + "/" + inside] = "-> " + ((try? FileManager.default.destinationOfSymbolicLink(atPath: folder.appendingPathComponent(inside).path)) ?? "")
                    return
                }
                let size = (attributes[.size] as? NSNumber)?.int64Value ?? 0
                stamps[root + "/" + inside] = "\(size)/\((attributes[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0)"
            }
        }
        return stamps
    }

    /// Puts this backup back. What it replaces is kept as a backup of its own first.
    func restore(to save: GameSave) throws {
        SaveSnapshotStore.working.lock()
        defer { SaveSnapshotStore.working.unlock() }
        try Self.create(of: save, label: "Before restore")
        try SaveSnapshotStore.restore(snapshot: url, home: save.home)
    }

    /// An automatic backup that gets a name is one of the player's from then on.
    func rename(to label: String, of save: GameSave) throws {
        let label = try FileChanges.checked(label)
        try FileManager.default.createDirectory(at: save.backups, withIntermediateDirectories: true)
        try FileManager.default.moveItem(at: url, to: save.backups.appendingPathComponent(Self.folderName(label: label, date: created), isDirectory: true))
    }

    func delete() throws { try FileManager.default.removeItem(at: url) }
}
