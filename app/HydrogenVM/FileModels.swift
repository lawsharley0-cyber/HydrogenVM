import Foundation

// What the Files screens know about files: what each one is, how a folder is listed, and the
// changes a player can make. No UI here, so tools/tests/swift/FileModelsTests.swift can test it.

/// What a file is, from its name and its first bytes.
enum FileKind: Hashable, Sendable {
    case folder, image, sound, video, plist, sqlite, json, ini, text, compressed, binary

    private static let images: Set<String> = ["png", "jpg", "jpeg", "gif", "bmp", "tif", "tiff"]
    private static let sounds: Set<String> = ["caf", "m4a", "mp3", "wav", "aif", "aiff", "aac"]
    private static let videos: Set<String> = ["mp4", "m4v", "mov"]
    private static let databases: Set<String> = ["sqlite", "sqlite3", "db", "sqlitedb", "db3"]
    private static let configs: Set<String> = ["ini", "cfg", "conf", "properties", "strings"]
    private static let texts: Set<String> = [
        "txt", "xml", "lua", "js", "csv", "yml", "yaml", "log", "html", "htm", "css",
        "md", "sh", "lst", "tsv", "fnt", "atlas", "glsl", "vsh", "fsh",
    ]

    init(url: URL, isDirectory: Bool) {
        if isDirectory { self = .folder; return }
        let ext = url.pathExtension.lowercased()
        if Self.images.contains(ext) { self = .image }
        else if Self.sounds.contains(ext) { self = .sound }
        else if Self.videos.contains(ext) { self = .video }
        else if Self.databases.contains(ext) { self = .sqlite }
        else { self = Self.kind(extension: ext, head: Self.head(of: url)) }
    }

    /// The contents decide first: games give saves any extension they like.
    static func kind(extension ext: String, head: Data) -> FileKind {
        if head.starts(with: Array("SQLite format 3".utf8)) { return .sqlite }
        if ext == "plist" || looksLikePlist(head) { return .plist }
        if ext == "json" || looksLikeJSON(head) { return .json }
        if configs.contains(ext) { return .ini }
        if texts.contains(ext) || looksLikeText(head) { return .text }
        return SaveCompressionFormat.detect(head) == .none ? .binary : .compressed
    }

    var symbol: String {
        switch self {
        case .folder: "folder.fill"
        case .image: "photo"
        case .sound: "waveform"
        case .video: "film"
        case .plist: "list.bullet.rectangle.portrait"
        case .sqlite: "cylinder.split.1x2.fill"
        case .json: "curlybraces.square"
        case .ini: "slider.horizontal.3"
        case .text: "doc.text"
        case .compressed: "archivebox.fill"
        case .binary: "memorychip"
        }
    }

    var label: String {
        switch self {
        case .folder: "Folder"
        case .image: "Picture"
        case .sound: "Sound"
        case .video: "Video"
        case .plist: "Property list"
        case .sqlite: "Database"
        case .json: "JSON"
        case .ini: "Config"
        case .text: "Text"
        case .compressed: "Compressed"
        case .binary: "Data"
        }
    }

    private static let headLength = 4096

    /// The first bytes of a file, read once for every check.
    private static func head(of url: URL) -> Data {
        guard let file = try? FileHandle(forReadingFrom: url) else { return Data() }
        defer { try? file.close() }
        return (try? file.read(upToCount: headLength)) ?? Data()
    }

    private static func looksLikePlist(_ head: Data) -> Bool {
        if head.starts(with: Array("bplist".utf8)) { return true }
        guard let start = text(head.prefix(64)) else { return false }
        return start.contains("<plist") || start.contains("<!DOCTYPE plist")
    }

    private static func looksLikeJSON(_ head: Data) -> Bool {
        guard let start = text(head.prefix(512))?.trimmingCharacters(in: .whitespacesAndNewlines) else { return false }
        return (start.hasPrefix("{") || start.hasPrefix("[")) && (start.contains(":") || start.contains("\""))
    }

    private static func looksLikeText(_ head: Data) -> Bool { text(head) != nil }

    /// UTF-8 text, or nil. The bytes may stop in the middle of a character (Japanese and emoji
    /// take three or four bytes), so up to three bytes at the end may be incomplete.
    private static func text(_ bytes: Data) -> String? {
        guard !bytes.contains(0) else { return nil }
        for cut in 0...3 where cut <= bytes.count {
            if let text = String(data: Data(bytes.dropLast(cut)), encoding: .utf8), cut == 0 || !text.isEmpty { return text }
        }
        return nil
    }
}

struct FileItem: Identifiable, Hashable, Sendable {
    let url: URL
    let isDirectory: Bool
    let size: Int64
    let modified: Date?
    let kind: FileKind
    var id: URL { url }
    var name: String { url.lastPathComponent }

    init(url: URL, isDirectory: Bool, size: Int64, modified: Date?) {
        self.url = url
        self.isDirectory = isDirectory
        self.size = size
        self.modified = modified
        kind = FileKind(url: url, isDirectory: isDirectory)
    }

    static let keys: Set<URLResourceKey> = [.isDirectoryKey, .fileSizeKey, .contentModificationDateKey]

    /// A file or folder as it is on disk now.
    init(url: URL) {
        let values = try? url.resourceValues(forKeys: Self.keys)
        self.init(url: url, isDirectory: values?.isDirectory ?? false, size: Int64(values?.fileSize ?? 0),
                  modified: values?.contentModificationDate)
    }
}

enum FolderSort: String, CaseIterable, Identifiable, Sendable {
    case name = "Name", newest = "Newest first", largest = "Largest first", kind = "Kind"
    var id: String { rawValue }
}

enum FolderListing {
    static func load(_ folder: URL) throws -> [FileItem] {
        try FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: Array(FileItem.keys))
            .map(FileItem.init(url:))
    }

    /// Folders first, then the chosen order; equal items by name.
    static func sorted(_ items: [FileItem], by sort: FolderSort) -> [FileItem] {
        items.sorted { a, b in
            if a.isDirectory != b.isDirectory { return a.isDirectory }
            switch sort {
            case .newest where a.modified != b.modified:
                return (a.modified ?? .distantPast) > (b.modified ?? .distantPast)
            case .largest where a.size != b.size:
                return a.size > b.size
            case .kind where a.kind.label != b.kind.label:
                return a.kind.label < b.kind.label
            default:
                return a.name.localizedStandardCompare(b.name) == .orderedAscending
            }
        }
    }

    /// Files and folders under `folders` whose name contains `text`, at most `limit`.
    static func search(_ text: String, in folders: [URL], limit: Int = 200) -> [FileItem] {
        var found: [FileItem] = []
        for folder in folders {
            guard let walk = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: Array(FileItem.keys)) else { continue }
            for case let url as URL in walk where url.lastPathComponent.localizedCaseInsensitiveContains(text) {
                found.append(FileItem(url: url))
                if found.count == limit { return found }
            }
        }
        return found
    }

    struct Total: Equatable, Sendable { var files = 0; var bytes: Int64 = 0 }

    static func total(of folder: URL) -> Total {
        var total = Total()
        guard let walk = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: Array(FileItem.keys)) else { return total }
        for case let url as URL in walk {
            guard let values = try? url.resourceValues(forKeys: FileItem.keys), values.isDirectory != true else { continue }
            total.files += 1
            total.bytes += Int64(values.fileSize ?? 0)
        }
        return total
    }
}

/// Changes to a folder's files. Nothing here replaces a file that is already there.
enum FileChanges {
    struct BadName: LocalizedError {
        var errorDescription: String? { "Use a name without slashes." }
    }

    static func checked(_ name: String) throws -> String {
        let name = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty, name != ".", name != "..", !name.contains("/"), !name.contains("\0") else { throw BadName() }
        return name
    }

    /// `name` in `folder`, numbered if it is taken: "save 2.dat".
    static func freeURL(for name: String, in folder: URL, suffix: String = "") -> URL {
        let base = (name as NSString).deletingPathExtension
        let ext = (name as NSString).pathExtension
        let ending = ext.isEmpty ? "" : "." + ext
        var candidate = folder.appendingPathComponent(base + suffix + ending)
        var number = 2
        while FileManager.default.fileExists(atPath: candidate.path) {
            candidate = folder.appendingPathComponent("\(base)\(suffix) \(number)\(ending)")
            number += 1
        }
        return candidate
    }

    static func rename(_ url: URL, to name: String) throws {
        let name = try checked(name)
        guard name != url.lastPathComponent else { return }
        try FileManager.default.moveItem(at: url, to: url.deletingLastPathComponent().appendingPathComponent(name))
    }

    static func duplicate(_ url: URL) throws {
        try FileManager.default.copyItem(at: url, to: freeURL(for: url.lastPathComponent, in: url.deletingLastPathComponent(), suffix: " copy"))
    }

    static func newFolder(_ name: String, in folder: URL) throws {
        try FileManager.default.createDirectory(at: freeURL(for: checked(name), in: folder), withIntermediateDirectories: false)
    }

    static func newFile(_ name: String, in folder: URL) throws {
        try Data().write(to: freeURL(for: checked(name), in: folder))
    }

    static func delete(_ urls: [URL]) throws {
        for url in urls { try FileManager.default.removeItem(at: url) }
    }

    static func copy(_ urls: [URL], into folder: URL) throws {
        for url in urls {
            #if canImport(Darwin)
            let scoped = url.startAccessingSecurityScopedResource()
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            #endif
            try FileManager.default.copyItem(at: url, to: freeURL(for: url.lastPathComponent, in: folder))
        }
    }
}
