import Foundation

/// A save as one .zip: to give to someone else, or to keep somewhere outside this phone. It has the save's files as they lie
/// in the game's folders, a picture if there is one, and a label.
///
///     save.json              the label: which game, when, and what a .zip can't hold (links, empty folders)
///     picture.jpg            what the game looked like when it was left
///     Documents/, Library/   the save
///     .home/                 a file of the game's that has the name of one of the first two
///
/// Coming back it is a stranger's file, whoever sent it: it is checked like a mod, and only ever becomes a backup in the
/// list. The player decides whether to put that in, which backs up the current save first, like every other restore.
enum SavePackage {
    struct Label: Codable, Equatable, Sendable {
        struct Game: Codable, Equatable, Sendable { var id: String; var name: String; var version: String }
        var format = SavePackage.format
        var schema = 1
        var game: Game
        /// What the backup was called.
        var name: String
        var created: Date
        /// Links between the save's own folders, from and to, both from the game's home.
        var links: [String: String]?
        /// Folders without a file. A game that made one once may count on it.
        var folders: [String]?
    }
    static let format = "hydrogenvm-save", labelFile = "save.json", pictureFile = "picture.jpg"
    /// Where a file of the game's lies in the .zip. No game has a hidden folder in its home.
    private static func packed(_ path: String) -> String { path == labelFile || path == pictureFile ? ".home/" + path : path }
    private static func unpacked(_ path: String) -> String { [labelFile, pictureFile].first { path == ".home/" + $0 } ?? path }

    /// What to pack.
    enum Kind {
        case mine      // all of the save, for the player's own copies
        case toShare   // without what the game keeps in secure storage, such as accounts, and without cookies
    }

    enum Trouble: LocalizedError, Equatable {
        case noSave, otherGame(String), tooNew, tooManyFolders
        var errorDescription: String? {
            switch self {
            case .noSave: "There is no save in this .zip."
            case .otherGame(let name): "This save is from another game (\(name))."
            case .tooNew: "This save was made with a newer version of HydrogenVM."
            case .tooManyFolders: "This save has too many empty folders and links to fit into a .zip."
            }
        }
    }

    private static var encoder: JSONEncoder {
        let encoder = JSONEncoder()
        encoder.dateEncodingStrategy = .iso8601
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
        return encoder
    }
    private static var decoder: JSONDecoder {
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        return decoder
    }

    /// Whether a file of a save is nobody else's business.
    private static func isPrivate(_ path: String) -> Bool {
        let path = path.lowercased()
        return path.hasPrefix("library/cookies/") || path.hasSuffix(".binarycookies") || path.split(separator: "/").contains("keychains") || path.hasSuffix("/hvm-keychain.plist")
    }
    /// Where a save really has such things, from its home. A game can keep a folder elsewhere, under another name, and have a
    /// link in its place.
    private static func privatePlaces(_ places: [SaveSnapshotStore.Moved], in snapshot: URL) -> Set<String> {
        var found: Set<String> = [], before = -1
        // A Library that is a link into the Documents has its cookies there.
        let library = snapshot.appendingPathComponent("Library").resolvingSymlinksInPath()
        if let real = FolderWalk.path(of: library, below: snapshot) {
            let inside = (try? FileManager.default.contentsOfDirectory(atPath: library.path)) ?? []
            found.formUnion(inside.filter { $0.lowercased() == "cookies" }.map { real + "/" + $0 })
        }
        // Either name tells, and so does the folder around it. Private folders can have links of their own, hence again.
        func tells(_ path: String) -> Bool { isPrivate(path) || isPrivate(path + "/file") || isIn(path, found) }
        while found.count > before {
            before = found.count
            for place in places {
                if tells(place.link) || tells(place.real) { found.insert(place.real) }
                FolderWalk.files(below: snapshot.appendingPathComponent(place.real), of: [.typeSymbolicLink]) { path, _ in
                    guard tells(place.link + "/" + path) || tells(place.real + "/" + path),
                          let real = FolderWalk.path(of: snapshot.appendingPathComponent(place.real + "/" + path).resolvingSymlinksInPath(), below: snapshot) else { return }
                    found.insert(real)
                }
            }
        }
        return found
    }
    private static func isIn(_ path: String, _ places: Set<String>) -> Bool { places.contains { path == $0 || path.hasPrefix($0 + "/") } }

    /// More than any save needs, and little enough to be read from a stranger's file.
    private static let longestLabel = 2 << 20

    /// Packs a backup. The file appears at `destination` only when it is complete.
    static func write(_ backup: SaveBackup, of game: Label.Game, _ kind: Kind, to destination: URL) throws {
        try appear(at: destination) { try pack(backup, of: game, kind, into: $0) }
    }

    /// Copies a packed one to another place in the same way, and only if `ifStill` says yes right before it appears there.
    static func send(_ file: URL, to destination: URL, ifStill: () -> Bool) throws -> Bool {
        try appear(at: destination, ifStill: ifStill) { try FileManager.default.copyItem(at: file, to: $0) }
    }

    @discardableResult
    private static func appear(at destination: URL, ifStill: () -> Bool = { true }, _ make: (URL) throws -> Void) throws -> Bool {
        let stage = destination.deletingLastPathComponent().appendingPathComponent(".new-" + UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: stage) }
        try make(stage)
        guard ifStill() else { return false }
        // In one step: an older copy is there until this one is. A folder of that name isn't ours, and stays.
        guard rename(stage.path, destination.path) == 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        return true
    }

    private static func pack(_ backup: SaveBackup, of game: Label.Game, _ kind: Kind, into file: URL) throws {
        let fm = FileManager.default, snapshot = backup.url
        let zip = try ZipWriter(url: file)
        var label = Label(game: game, name: backup.name, created: backup.created), folders: Set<String> = [], used: Set<String> = []
        var files: [(String, Date)] = [], links: [String: String] = [:]
        let leavingOut = SaveSnapshotStore.notSaved(home: snapshot)
        let places = ["Documents", "Library"].map { SaveSnapshotStore.Moved(link: $0, real: $0) } + SaveSnapshotStore.movedPlaces(in: snapshot, leavingOut: leavingOut)
        let secret = kind == .toShare ? privatePlaces(places, in: snapshot) : []
        for place in places {
            let top = place.real
            func note(_ path: String, _ type: FileAttributeType?, _ modified: Date?) {
                let parent = (path as NSString).deletingLastPathComponent
                switch type {
                case .typeDirectory?: folders.insert(path)
                case .typeSymbolicLink?:
                    let target = snapshot.appendingPathComponent(path).resolvingSymlinksInPath()
                    guard let real = FolderWalk.path(of: target, below: snapshot) else { return }
                    links[path] = real
                default:
                    guard kind == .mine || !(isPrivate(path) || isPrivate(place.link + path.dropFirst(top.count)) || isIn(path, secret)) else { return }
                    files.append((path, modified ?? backup.created))
                }
                used.insert(parent)
            }
            let root = snapshot.appendingPathComponent(top), own = try? fm.attributesOfItem(atPath: root.path)
            guard let type = own?[.type] as? FileAttributeType else { continue }
            note(top, type, own?[.modificationDate] as? Date)
            guard type == .typeDirectory else { continue }
            FolderWalk.files(below: root, of: [.typeRegular, .typeDirectory, .typeSymbolicLink], skipping: { leavingOut.contains(top + "/" + $0) }) { path, facts in
                note(top + "/" + path, facts[.type] as? FileAttributeType, facts[.modificationDate] as? Date)
            }
        }
        label.links = links.isEmpty ? nil : links
        label.folders = folders.subtracting(used).subtracting(["Documents", "Library"]).sorted()
        // First, so that whoever only wants to know what this is doesn't have to read far.
        let about = try encoder.encode(label)
        guard about.count < longestLabel else { throw Trouble.tooManyFolders }
        try zip.add(labelFile, data: about, modified: backup.created)
        if fm.fileExists(atPath: backup.picture.path) { try zip.add(pictureFile, file: backup.picture, modified: backup.created) }
        for (path, modified) in files.sorted(by: { $0.0 < $1.0 }) { try zip.add(packed(path), file: snapshot.appendingPathComponent(path), modified: modified) }
        try zip.finish()
    }

    /// What is in a .zip that someone picked, after all checks and before anything is written.
    struct Incoming: Sendable {
        /// Missing in a backup that was shared by an older version. Nobody knows which game such a file is for.
        let label: Label?
        let files: Int
        let bytes: Int
        let picture: Data?
        fileprivate let url: URL
        fileprivate let plan: [Plan]
        /// What the player reads before saying yes.
        var name: String { label?.name ?? url.deletingPathExtension().lastPathComponent }
    }
    fileprivate struct Plan: Sendable { let index: Int; let path: String }

    static func read(_ url: URL, for gameID: String) throws -> Incoming {
        let reader = try ZipReader(url: url)
        let entries = reader.entries.enumerated().filter { !$0.element.path.hasPrefix("__MACOSX/") && !$0.element.path.hasSuffix(".DS_Store") }
        for (_, entry) in entries { try ModPackage.checkPath(entry) }
        // A .zip that was unpacked and packed again on a computer has one folder around everything, and so do older backups.
        var root = ""
        if !entries.contains(where: { $0.element.path == labelFile || $0.element.path.hasPrefix("Documents/") || $0.element.path.hasPrefix("Library/") }),
           let first = entries.first?.element.path.split(separator: "/").first, entries.allSatisfy({ $0.element.path.hasPrefix(first + "/") }) { root = first + "/" }
        func entry(_ name: String) -> ZipReader.Entry? { entries.first { $0.element.path == root + name }?.element }

        var label: Label?
        if let file = entry(labelFile) {
            struct Kind: Codable { var format: String?; var schema: Int? }
            guard file.size < longestLabel else { throw ModError.damaged }
            let data = try reader.contents(file)
            guard let kind = try? decoder.decode(Kind.self, from: data), kind.format == format else { throw Trouble.noSave }
            guard (kind.schema ?? 1) <= 1 else { throw Trouble.tooNew }
            guard var read = try? decoder.decode(Label.self, from: data) else { throw ModError.damaged }
            read.name = String(read.name.prefix(80)); read.game.name = String(read.game.name.prefix(80)); read.game.id = String(read.game.id.prefix(200))
            guard read.game.id == gameID else { throw Trouble.otherGame(read.game.name.isEmpty ? read.game.id : read.game.name) }
            for (from, to) in read.links ?? [:] { guard isInside(from), isInside(to), to != from, !to.hasPrefix(from + "/") else { throw ModError.unsafePath(from) } }
            for folder in read.folders ?? [] { guard isInside(folder) else { throw ModError.unsafePath(folder) } }
            label = read
        }
        // Where the game's links lead: it can keep a single file elsewhere, also right in its home.
        let linked = Set((label?.links ?? [:]).values)
        var plan: [Plan] = [], bytes = 0
        for (index, entry) in entries where entry.path.hasPrefix(root) {
            let own = String(entry.path.dropFirst(root.count)), path = unpacked(own)
            guard own != labelFile, own != pictureFile else { continue }
            // Backups by older versions have the emulator's own files in them, and a mark.
            guard path.contains("/") || linked.contains(path), !path.hasPrefix(".") else { continue }
            // Without a label there can only be the two folders that every game has.
            guard label != nil || path.hasPrefix("Documents/") || path.hasPrefix("Library/") else { throw Trouble.noSave }
            guard isInside(path) else { throw ModError.unsafePath(path) }
            // The emulator's own code cache and recordings, which no save needs.
            guard !path.lowercased().hasPrefix("library/hydrogenvm/") else { continue }
            plan.append(Plan(index: index, path: path))
            bytes += entry.size
        }
        // With a label it is a save without any file, too: nothing has been played yet.
        guard !plan.isEmpty || label != nil else { throw Trouble.noSave }
        let picture = entry(pictureFile).flatMap { $0.size < 20 << 20 ? try? reader.contents($0) : nil }
        return Incoming(label: label, files: plan.count, bytes: bytes, picture: picture, url: url, plan: plan)
    }

    /// A place that a save can have: below one of the game's folders, not the backups, the game's program or a hidden one.
    private static func isInside(_ path: String) -> Bool {
        let parts = path.split(separator: "/", omittingEmptySubsequences: false)
        return !path.contains("\0") && !path.contains("\\") && !parts.contains(where: { $0.isEmpty || $0 == "." || $0 == ".." }) && SaveSnapshotStore.belongsToGame(path)
    }

    /// Unpacks it as one more backup of `save`. Program code is left out: no save needs it, and it could be anyone's. Answers how much that was.
    @discardableResult
    static func add(_ incoming: Incoming, to save: GameSave) throws -> (backup: SaveBackup, leftOut: Int) {
        let fm = FileManager.default, reader = try ZipReader(url: incoming.url)
        guard incoming.plan.allSatisfy({ reader.entries.indices.contains($0.index) && reader.entries[$0.index].path.hasSuffix($0.path) }) else { throw ModError.damaged }
        let name = SaveBackup.folderName(label: incoming.name + ", from a file")
        let stage = save.backups.appendingPathComponent(".new-" + UUID().uuidString, isDirectory: true)
        try fm.createDirectory(at: stage, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: stage) }
        for folder in ["Documents", "Library"] where incoming.label?.links?[folder] == nil { try fm.createDirectory(at: stage.appendingPathComponent(folder), withIntermediateDirectories: true) }
        for folder in incoming.label?.folders ?? [] { try fm.createDirectory(at: stage.appendingPathComponent(folder), withIntermediateDirectories: true) }
        var leftOut = 0
        for file in incoming.plan {
            let contents = try reader.contents(reader.entries[file.index]), url = stage.appendingPathComponent(file.path)
            guard !ModPackage.isProgram(contents) else { leftOut += 1; continue }
            try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            // Two names that are the same here ("A.sav" and "a.sav") would be one file with half of each.
            guard !fm.fileExists(atPath: url.path) else { throw ModError.damaged }
            try contents.write(to: url)
            if let created = incoming.label?.created { try? fm.setAttributes([.modificationDate: created], ofItemAtPath: url.path) }
        }
        // Last, so that no file above was written through one.
        for (from, to) in (incoming.label?.links ?? [:]).sorted(by: { $0.key < $1.key }) {
            let link = stage.appendingPathComponent(from)
            guard (try? fm.attributesOfItem(atPath: link.path)) == nil else { throw ModError.unsafePath(from) }
            // The folders that it lies in are real ones. Through another link, something would be made outside of here.
            var parent = stage
            for part in from.split(separator: "/").dropLast() {
                parent.appendPathComponent(String(part))
                guard (try? fm.destinationOfSymbolicLink(atPath: parent.path)) == nil else { throw ModError.unsafePath(from) }
                if !fm.fileExists(atPath: parent.path) { try fm.createDirectory(at: parent, withIntermediateDirectories: false) }
            }
            try fm.createSymbolicLink(atPath: link.path, withDestinationPath: String(repeating: "../", count: from.split(separator: "/").count - 1) + to)
        }
        try SaveSnapshotStore.markSaveOnly(stage)
        if let picture = incoming.picture { try picture.write(to: SaveBackup(url: stage, created: Date()).picture) }
        let backup = SaveBackup(url: save.backups.appendingPathComponent(name, isDirectory: true), created: Date())
        try fm.moveItem(at: stage, to: backup.url)
        return (backup, leftOut)
    }
}
