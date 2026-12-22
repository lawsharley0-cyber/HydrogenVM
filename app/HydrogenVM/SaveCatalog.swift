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

    /// Puts this backup back. What it replaces is kept as a backup of its own first.
    func restore(home: URL) throws {
        try Self.create(home: home, label: "Before restore")
        try SaveSnapshotStore.restore(snapshot: url, home: home)
    }

    func rename(to label: String) throws {
        let name = Self.folderName(label: try FileChanges.checked(label), date: created)
        try FileManager.default.moveItem(at: url, to: url.deletingLastPathComponent().appendingPathComponent(name, isDirectory: true))
    }

    func delete() throws { try FileManager.default.removeItem(at: url) }
}
