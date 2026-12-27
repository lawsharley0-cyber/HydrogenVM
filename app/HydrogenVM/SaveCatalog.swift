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
        if kind == .folder || parts.contains(where: { $0.hasPrefix(".") }) { return nil }
        if parts.contains("Keychains") || name == "hvm-keychain.plist" { return .secure }
        switch kind {
        case .image, .sound, .video: return nil
        default: break
        }
        if ["log", "obb"].contains((name as NSString).pathExtension.lowercased()) { return nil }
        if top == "Documents" { return .progress }
        guard top == "Library" else { return nil }
        switch parts[1] {
        case "Preferences", "shared_prefs":
            return .preferences
        case "HydrogenVM":
            return nil   // the emulator's own recording of the last session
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
        // By where it really is: a game can keep all of an Android card in its Documents, with the game's data on it.
        let leftOut = SaveSnapshotStore.leftOut(in: home)
        func add(_ url: URL, _ path: String) {
            // A link is shown as what it leads to, once: that is in one of the folders below too.
            guard (try? url.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink) != true else { return }
            let item = FileItem(url: url)
            guard let group = group(path: path, kind: item.kind) else { return }
            found.append(SaveEntry(item: item, group: group, folder: (path as NSString).deletingLastPathComponent))
        }
        // What the game moved elsewhere is shown where its link is.
        for place in ["Documents", "Library"].map({ SaveSnapshotStore.Moved(link: $0, real: $0) }) + SaveSnapshotStore.movedPlaces(in: home, leavingOut: leftOut) {
            let root = home.appendingPathComponent(place.real)
            add(root, place.link)
            guard (try? FileManager.default.attributesOfItem(atPath: root.path))?[.type] as? FileAttributeType == .typeDirectory,
                  let walk = FileManager.default.enumerator(at: root, includingPropertiesForKeys: Array(FileItem.keys), options: [.skipsHiddenFiles]) else { continue }
            for case let url as URL in walk {
                let path = FilePlace.relativePath(of: url, below: root)
                if leftOut.contains(place.real + "/" + path) { walk.skipDescendants() } else { add(url, place.link + "/" + path) }
            }
        }
        return found.sorted {
            let (a, b) = ($0.item.modified ?? .distantPast, $1.item.modified ?? .distantPast)
            return a == b ? $0.item.url.path < $1.item.url.path : a > b
        }
    }
}

extension SaveCatalog {
    /// When the game last wrote one of its saves or settings. That says "it wrote a file", not that all progress is in it.
    static func lastSaved(in entries: [SaveEntry], now: Date = Date()) -> Date? {
        // A file can be from another day than the player's: a game may date it, and it can come from a .zip.
        entries.filter { $0.group != .secure }.compactMap(\.item.modified).filter { $0 <= now.addingTimeInterval(60) }.max()
    }

    /// Whether the game has saved anything, whatever day that is from.
    static func hasSave(in entries: [SaveEntry]) -> Bool { entries.contains { $0.group != .secure } }

    /// "Saved 2 minutes ago", for a game's page and the library.
    static func savedText(_ date: Date?, now: Date = Date()) -> String? {
        guard let date else { return nil }
        let seconds = max(0, now.timeIntervalSince(date))
        func ago(_ count: Double, _ unit: String) -> String { "Saved \(Int(count)) \(unit)\(Int(count) == 1 ? "" : "s") ago" }
        switch seconds {
        case ..<60: return "Saved just now"
        case ..<3600: return ago(seconds / 60, "minute")
        case ..<86_400: return ago(seconds / 3600, "hour")
        case ..<(30 * 86_400): return ago(seconds / 86_400, "day")
        case ..<(365 * 86_400): return ago(seconds / (30 * 86_400), "month")
        default: return ago(seconds / (365 * 86_400), "year")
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
    /// What the game looked like then, if there is a picture.
    var picture: URL { SaveSnapshotStore.picture(in: url) }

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
        var label = label.trimmingCharacters(in: .whitespacesAndNewlines).replacingOccurrences(of: "/", with: "-")
        while label.utf8.count > 200 { label.removeLast() }   // a name can have 255 bytes, and what follows needs its share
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
        try SaveSnapshotStore.create(home: save.home, destination: target, picture: save.picture)
        return SaveBackup(url: target, created: Date())
    }

    // MARK: Automatic backups

    static let automaticKey = "saves.autoBackup"
    static var automaticIsOn: Bool { UserDefaults.standard.object(forKey: automaticKey) as? Bool ?? true }
    /// How many automatic backups a save keeps. The player's own are never deleted for them.
    static let automaticCount = 5

    /// The note in an automatic backup: its number, and what `saveStamps` says of the save it is a copy of. The numbers
    /// go up. A date can't tell which backup is the newest, as some players set the clock back and forth. They start from
    /// one again when there is none to go on from, as in a game that was deleted and installed again: `series` tells those
    /// apart. Backups from before there was one have none, and the next goes on without.
    private struct Note: Codable { var number = 0; var files: [String: String] = [:]; var series: String? }
    private var note: Note { (SaveSnapshotStore.note(in: url).flatMap { try? JSONDecoder().decode(Note.self, from: $0) }) ?? Note() }
    var place: (series: String, number: Int) { let note = note; return (note.series ?? "", note.number) }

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
            let note = try JSONEncoder().encode(Note(number: (last?.number ?? 0) + 1, files: now, series: last.map { $0.series ?? "" } ?? UUID().uuidString))
            try SaveSnapshotStore.create(home: save.home, destination: made.url, .saveOnly, note: note, picture: save.picture)
            makeRoom()
            return made
        }
    }

    /// By path, size and time of every file that can be part of a save, and where every link in it leads.
    private static func saveStamps(_ home: URL, leavingOut: Set<String>) -> [String: String] {
        var stamps: [String: String] = [:]
        func stamp(_ path: String, _ facts: [FileAttributeKey: Any]) {
            if facts[.type] as? FileAttributeType == .typeSymbolicLink {
                stamps[path] = "-> " + ((try? FileManager.default.destinationOfSymbolicLink(atPath: home.appendingPathComponent(path).path)) ?? "")
                return
            }
            let size = (facts[.size] as? NSNumber)?.int64Value ?? 0
            stamps[path] = "\(size)/\((facts[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0)"
        }
        for root in ["Documents", "Library"] + SaveSnapshotStore.movedPlaces(in: home, leavingOut: leavingOut).map(\.real) {
            let folder = home.appendingPathComponent(root)
            // The game can have a link in a folder's place, or a single file elsewhere.
            if let own = try? FileManager.default.attributesOfItem(atPath: folder.path), own[.type] as? FileAttributeType != .typeDirectory { stamp(root, own); continue }
            FolderWalk.files(below: folder, of: [.typeRegular, .typeSymbolicLink], skipping: { leavingOut.contains(root + "/" + $0) }) { stamp(root + "/" + $0, $1) }
        }
        return stamps
    }

    /// Puts this backup back. What it replaces is kept as a backup of its own first, unless there is nothing to lose.
    func restore(to save: GameSave, keepingCurrent: Bool = true) throws {
        SaveSnapshotStore.working.lock()
        defer { SaveSnapshotStore.working.unlock() }
        if keepingCurrent { try Self.create(of: save, label: "Before restore") }
        let search = try? Data(contentsOf: save.numberSearch)
        try save.forgetNumberSearch()
        do { try SaveSnapshotStore.restore(snapshot: url, home: save.home) } catch {
            try? search?.write(to: save.numberSearch, options: .atomic)   // its save is still there
            throw error
        }
        // The picture goes with the save it shows.
        let fm = FileManager.default
        try? fm.removeItem(at: save.picture)
        if fm.fileExists(atPath: picture.path) {
            try? fm.createDirectory(at: save.picture.deletingLastPathComponent(), withIntermediateDirectories: true)
            try? fm.copyItem(at: picture, to: save.picture)
        }
    }

    /// An automatic backup that gets a name is one of the player's from then on.
    func rename(to label: String, of save: GameSave) throws {
        let label = try FileChanges.checked(label)
        try FileManager.default.createDirectory(at: save.backups, withIntermediateDirectories: true)
        try FileManager.default.moveItem(at: url, to: save.backups.appendingPathComponent(Self.folderName(label: label, date: created), isDirectory: true))
    }

    func delete() throws { try FileManager.default.removeItem(at: url) }
}
