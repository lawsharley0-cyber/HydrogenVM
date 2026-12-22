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
    /// iOS names the same folder with and without /private, so both ways of writing it count.
    static func relativePath(of url: URL, below home: URL) -> String {
        for (path, root) in [(url.path, home.path), (url.path, "/private" + home.path),
                             (url.resolvingSymlinksInPath().path, home.resolvingSymlinksInPath().path)] {
            if path.hasPrefix(root + "/") { return String(path.dropFirst(root.count + 1)) }
        }
        return url.lastPathComponent
    }

    /// "Documents › slot1", as shown above a folder's files. The game's own folder reads
    /// "Game contents" instead of "Name.app".
    static func trail(to folder: URL, home: URL, bundle: URL) -> String {
        var parts = relativePath(of: folder, below: home).split(separator: "/").map(String.init)
        if parts.first == bundle.lastPathComponent { parts[0] = FilePlace.game.title }
        if parts.first == "tmp" { parts[0] = FilePlace.temporary.title }
        return parts.joined(separator: " › ")
    }
}

/// One backup of a game's Documents and Library, kept in the game's SaveBackups folder.
struct SaveBackup: Identifiable, Hashable, Sendable {
    let url: URL
    let created: Date
    var id: URL { url }
    var name: String { Self.displayName(url.lastPathComponent) }

    static func folder(home: URL) -> URL { home.appendingPathComponent("SaveBackups", isDirectory: true) }

    static func all(home: URL) -> [SaveBackup] {
        let keys: Set<URLResourceKey> = [.creationDateKey, .contentModificationDateKey, .isDirectoryKey]
        let urls = (try? FileManager.default.contentsOfDirectory(at: folder(home: home), includingPropertiesForKeys: Array(keys))) ?? []
        return urls.compactMap { url in
            guard !url.lastPathComponent.hasPrefix("."), let values = try? url.resourceValues(forKeys: keys),
                  values.isDirectory == true else { return nil }
            return SaveBackup(url: url, created: values.creationDate ?? values.contentModificationDate ?? .distantPast)
        }.sorted { $0.created > $1.created }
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
    static func create(home: URL, label: String = "Backup") throws -> SaveBackup {
        let target = folder(home: home).appendingPathComponent(folderName(label: label), isDirectory: true)
        try SaveSnapshotStore.create(home: home, destination: target)
        return SaveBackup(url: target, created: Date())
    }

    // MARK: Automatic backups

    static let automaticKey = "saves.autoBackup"
    static var automaticIsOn: Bool { UserDefaults.standard.object(forKey: automaticKey) as? Bool ?? true }
    static let automaticLabel = "Automatic"
    /// How many automatic backups a game keeps. The player's own are never deleted for them.
    static let automaticCount = 5
    var isAutomatic: Bool { name == Self.automaticLabel }

    /// What the save looked like when the last automatic backup was made, and that backup's folder.
    private struct LastAutomatic: Codable { var folder: String; var stamps: [String: String] }

    /// Before a game starts: a backup of its save, unless the last automatic one holds exactly this
    /// save or there is nothing to save yet. The oldest automatic ones make room afterwards, so a
    /// failed copy never costs an older backup.
    @discardableResult
    static func automatic(home: URL) throws -> SaveBackup? {
        let now = saveStamps(home)
        guard !now.isEmpty else { return nil }
        let backups = all(home: home).filter(\.isAutomatic)
        let record = folder(home: home).appendingPathComponent(".last-automatic.json")
        if let last = try? JSONDecoder().decode(LastAutomatic.self, from: Data(contentsOf: record)), last.stamps == now,
           backups.contains(where: { $0.url.lastPathComponent == last.folder }) { return nil }
        let made = try create(home: home, label: automaticLabel)
        // The emulator's own recording and code cache are large and no part of the save.
        try? FileManager.default.removeItem(at: made.url.appendingPathComponent("Library/HydrogenVM"))
        try? JSONEncoder().encode(LastAutomatic(folder: made.url.lastPathComponent, stamps: now)).write(to: record, options: .atomic)
        for old in backups.dropFirst(automaticCount - 1) { try? old.delete() }
        return made
    }

    /// Path, size and time of every file that can be part of a save.
    private static func saveStamps(_ home: URL) -> [String: String] {
        var stamps: [String: String] = [:]
        for root in ["Documents", "Library"] {
            FolderWalk.files(below: home.appendingPathComponent(root), skipping: { inside in
                // The emulator's own files, a game's caches, and Android game data are no saves.
                let path = root + "/" + inside
                let isCache = path.hasPrefix("Library/Caches/") && path != "Library/Caches/sdcard" && !path.hasPrefix("Library/Caches/sdcard/")
                return isCache || path == "Library/HydrogenVM" || path == "Library/Caches/sdcard/Android/obb"
            }) { inside, attributes in
                let size = (attributes[.size] as? NSNumber)?.int64Value ?? 0
                stamps[root + "/" + inside] = "\(size)/\((attributes[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0)"
            }
        }
        return stamps
    }

    /// Puts this backup back. What it replaces is kept as a backup of its own first.
    func restore(home: URL) throws {
        try Self.create(home: home, label: "Before restore")
        try SaveSnapshotStore.restore(snapshot: url, home: home)
    }

    struct ReservedName: LocalizedError {
        var errorDescription: String? {
            "HydrogenVM uses the name \u{201C}\(SaveBackup.automaticLabel)\u{201D} for backups it deletes again when newer ones are made. Choose another name, so this one is kept."
        }
    }

    func rename(to label: String) throws {
        let label = try FileChanges.checked(label)
        // Automatic backups are known by their name, and the oldest of them are deleted.
        guard label != Self.automaticLabel || isAutomatic else { throw ReservedName() }
        let name = Self.folderName(label: label, date: created)
        try FileManager.default.moveItem(at: url, to: url.deletingLastPathComponent().appendingPathComponent(name, isDirectory: true))
    }

    func delete() throws { try FileManager.default.removeItem(at: url) }
}
