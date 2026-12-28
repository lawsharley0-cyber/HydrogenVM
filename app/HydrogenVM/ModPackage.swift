import Foundation
import zlib

/// A mod: a .zip with the files that differ from the game's own, and optionally a `mod.json` that
/// names it. It is a file from a stranger, so everything here is checked before anything is written:
/// it can only replace pictures, sounds, levels and other data, only inside the game's folder.
struct ModInfo: Codable, Equatable, Sendable {
    /// `mod.json`. Every field may be missing: a plain .zip of pictures is a mod too.
    struct Manifest: Codable, Sendable {
        struct Game: Codable, Sendable { var id: String?; var versions: [String]? }
        struct Option: Codable, Sendable {}
        var format: String?
        var schema: Int?
        var name: String?
        var author: String?
        var version: String?
        var game: Game?
        var files: String?
        /// Choices for the player: planned (docs/PLAYER_FEATURES.md), so a mod that has them is refused.
        var options: [Option]?
    }

    var name: String
    var author: String?
    var version: String?

    var detail: String {
        [version.map { "Version \($0)" }, author.map { "by \($0)" }].compactMap { $0 }.joined(separator: " ")
    }
}

enum ModError: LocalizedError, Equatable {
    case notAZip, damaged, unsafePath(String), tooLarge, program(String), wrongGame(String), wrongVersion(String), nothingFits, tooNew, outdated(String), oldRemix(String), oldTweaks(String)
    case notAFile(String), playing, gone, gamesOwn(String)

    var errorDescription: String? {
        switch self {
        case .notAZip: "This is not a .zip file."
        case .damaged: "The .zip is damaged, or packed in a way HydrogenVM can't read."
        case .unsafePath(let path): "This file tries to write outside the game's folder (\(path)). It was not added."
        case .tooLarge: "This is too large: more than 2 GB, more than 20,000 files, or one file over 500 MB."
        case .program(let name): "This mod replaces program code (\(name)). Mods can only change pictures, sounds and other data."
        case .wrongGame(let id): "This mod is for another game (\(id))."
        case .wrongVersion(""): "This mod is for another version of the game."
        case .wrongVersion(let versions): "This mod is for version \(versions) of the game."
        case .nothingFits: "None of the files in this .zip belong to this game."
        case .tooNew: "This mod needs a newer version of HydrogenVM."
        case .outdated(let name): "\u{201C}\(name)\u{201D} was made for another version of this game. Switch it off to use the other mods."
        case .oldRemix(let name): "\u{201C}\(name)\u{201D} was made from an earlier version of this game. Make it again in the museum, or switch it off."
        case .oldTweaks(let name): "\u{201C}\(name)\u{201D} was made from an earlier version of this game. Make it again under Game tweaks, or switch it off."
        case .notAFile(let path): "This mod puts a file where the game has a folder or a link (\(path))."
        case .gone: "This mod isn't there any more."
        case .gamesOwn(let name): "\u{201C}\(name)\u{201D} also holds art or sounds of the game itself: a figure lies on one sheet with many others, and a sound you swapped is one of the game's. Those aren't yours to give away. A mod made only of whole pictures and sounds of your own can be shared."
        case .playing: "The game is running, so its save was left as it is. Close the game first."
        }
    }
}

/// Reads a .zip: stored and deflated files, no encryption, no 4 GB files.
struct ZipReader {
    struct Entry: Equatable { let path: String; let method: Int; let packed: Int; let size: Int; let crc: UInt32; let offset: Int; let isLink: Bool }

    static let maxFiles = 20_000
    static let maxBytes = 2 << 30
    /// One file is unpacked in memory.
    static let maxFileBytes = 500 << 20

    let data: Data
    let entries: [Entry]

    init(url: URL) throws {
        let data = try Data(contentsOf: url, options: .mappedIfSafe)
        func u16(_ at: Int) -> Int { Int(data[data.startIndex + at]) | Int(data[data.startIndex + at + 1]) << 8 }
        func u32(_ at: Int) -> Int { u16(at) | u16(at + 2) << 16 }
        // The directory's end record is in the last 22 bytes plus a comment of up to 64 KB.
        guard data.count >= 22 else { throw ModError.notAZip }
        guard let end = stride(from: data.count - 22, through: max(0, data.count - 22 - 0xFFFF), by: -1).first(where: { u32($0) == 0x0605_4B50 })
        else { throw ModError.notAZip }
        let count = u16(end + 10)
        var at = u32(end + 16)
        guard count <= Self.maxFiles else { throw ModError.tooLarge }
        var entries: [Entry] = [], total = 0
        for _ in 0..<count {
            guard at + 46 <= data.count, u32(at) == 0x0201_4B50 else { throw ModError.damaged }
            let nameLength = u16(at + 28)
            guard at + 46 + nameLength <= data.count, u16(at + 8) & 1 == 0 else { throw ModError.damaged }
            let name = String(decoding: data.subdata(in: data.startIndex + at + 46..<data.startIndex + at + 46 + nameLength), as: UTF8.self)
            let local = u32(at + 42), packed = u32(at + 20), size = u32(at + 24)
            guard local + 30 <= data.count, u32(local) == 0x0403_4B50 else { throw ModError.damaged }
            let start = local + 30 + u16(local + 26) + u16(local + 28)
            guard start + packed <= data.count else { throw ModError.damaged }
            total += size
            guard total <= Self.maxBytes, size <= Self.maxFileBytes else { throw ModError.tooLarge }
            // The upper half of the external attributes is the Unix mode, when made on Unix.
            let isLink = u16(at + 40) & 0xF000 == 0xA000
            if !name.hasSuffix("/") {
                entries.append(Entry(path: name, method: u16(at + 10), packed: packed, size: size, crc: UInt32(u32(at + 16)), offset: start, isLink: isLink))
            }
            at += 46 + nameLength + u16(at + 30) + u16(at + 32)
        }
        self.data = data
        self.entries = entries
    }

    /// One file's contents. Never more than the size the directory promised, whatever the data does.
    func contents(_ entry: Entry) throws -> Data {
        // A view into the file, not a copy: a .zip can claim a large packed size for a tiny file.
        let packed = data[(data.startIndex + entry.offset)..<(data.startIndex + entry.offset + entry.packed)]
        let result: Data
        switch entry.method {
        case 0 where entry.packed == entry.size: result = packed
        case 8: result = try Self.inflated(packed, size: entry.size)
        default: throw ModError.damaged
        }
        let sum = result.withUnsafeBytes { crc32(0, $0.bindMemory(to: Bytef.self).baseAddress, uInt(result.count)) }
        guard result.count == entry.size, UInt32(truncatingIfNeeded: sum) == entry.crc || entry.size == 0 else { throw ModError.damaged }
        return result
    }

    private static func inflated(_ packed: Data, size: Int) throws -> Data {
        guard size > 0 else { return Data() }
        var stream = z_stream()
        guard inflateInit2_(&stream, -MAX_WBITS, ZLIB_VERSION, Int32(MemoryLayout<z_stream>.size)) == Z_OK else { throw ModError.damaged }
        defer { inflateEnd(&stream) }
        var out = Data(count: size)
        let status = packed.withUnsafeBytes { source in
            out.withUnsafeMutableBytes { target -> Int32 in
                stream.next_in = UnsafeMutablePointer(mutating: source.bindMemory(to: Bytef.self).baseAddress)
                stream.avail_in = uInt(packed.count)
                stream.next_out = target.bindMemory(to: Bytef.self).baseAddress
                stream.avail_out = uInt(size)
                return inflate(&stream, Z_FINISH)
            }
        }
        guard status == Z_STREAM_END, stream.avail_out == 0 else { throw ModError.damaged }
        return out
    }
}

enum ModPackage {
    /// Checks a .zip against the game and unpacks what fits into `folder`, laid out as in the game's
    /// folder. Nothing is left behind when it throws.
    static func unpack(_ zip: URL, for bundle: URL, gameID: String, into folder: URL) throws -> (info: ModInfo, versions: [String]?, files: Int, skipped: Int) {
        let reader = try ZipReader(url: zip)
        // Extra folders that macOS adds.
        let entries = reader.entries.filter { !$0.path.hasPrefix("__MACOSX/") && !$0.path.hasSuffix(".DS_Store") }
        for entry in entries { try checkPath(entry) }
        guard !entries.isEmpty else { throw ModError.nothingFits }

        let game = GameFolder(bundle: bundle)
        // Everything may lie in one outer folder, as it does when a folder was zipped.
        let manifestEntry = entries.filter { ($0.path as NSString).lastPathComponent == "mod.json" }.min { $0.path.count < $1.path.count }
        var root = manifestEntry.map { ($0.path as NSString).deletingLastPathComponent } ?? ""
        var manifest = ModInfo.Manifest()
        if let manifestEntry {
            guard manifestEntry.size < 1 << 20, let read = try? JSONDecoder().decode(ModInfo.Manifest.self, from: reader.contents(manifestEntry))
            else { throw ModError.damaged }
            manifest = read
            guard (manifest.schema ?? 1) <= 1, (manifest.options ?? []).isEmpty else { throw ModError.tooNew }
            if let id = manifest.game?.id, id != gameID { throw ModError.wrongGame(id) }
            if let versions = manifest.game?.versions, !versions.isEmpty, !versions.contains(game.version) {
                throw ModError.wrongVersion(versions.joined(separator: ", "))
            }
            let files = (manifest.files ?? "").trimmingCharacters(in: CharacterSet(charactersIn: "/"))
            if !files.isEmpty { root = root.isEmpty ? files : root + "/" + files }
        }

        var plan: [(ZipReader.Entry, String)] = [], skipped = 0
        for entry in entries where entry != manifestEntry {
            let path = root.isEmpty ? entry.path : entry.path.hasPrefix(root + "/") ? String(entry.path.dropFirst(root.count + 1)) : nil
            guard let path, let target = game.place(for: path, named: manifestEntry != nil) else { skipped += 1; continue }
            if game.isProtected(target) { throw ModError.program(target) }
            guard GameFolder.takesFile(bundle.appendingPathComponent(target)) else { throw ModError.notAFile(target) }
            plan.append((entry, target))
        }
        guard !plan.isEmpty else { throw ModError.nothingFits }

        let fm = FileManager.default
        do {
            for (entry, target) in plan {
                let contents = try reader.contents(entry)
                if isProgram(contents) { throw ModError.program(target) }
                let url = folder.appendingPathComponent(target)
                try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
                try contents.write(to: url)
            }
        } catch {
            try? fm.removeItem(at: folder)
            throw error
        }
        let name = manifest.name?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        let info = ModInfo(name: String((name.isEmpty ? zip.deletingPathExtension().lastPathComponent : name).prefix(80)),
                           author: manifest.author.map { String($0.prefix(80)) }, version: manifest.version.map { String($0.prefix(40)) })
        return (info, manifest.game?.versions, plan.count, skipped)
    }

    static func checkPath(_ entry: ZipReader.Entry) throws {
        let parts = entry.path.split(separator: "/", omittingEmptySubsequences: false)
        if entry.isLink || entry.path.hasPrefix("/") || entry.path.contains("\\") || entry.path.contains("\0") || parts.contains("..") || parts.contains(".") || parts.contains("") {
            throw ModError.unsafePath(entry.path)
        }
    }

    /// Program code by its first bytes: Mach-O, fat Mach-O (and Java classes), ELF, Android DEX.
    static func isProgram(_ data: Data) -> Bool {
        guard data.count >= 4 else { return false }
        let magic = data.prefix(4).reduce(UInt32(0)) { $0 << 8 | UInt32($1) }
        return [0xFEED_FACE, 0xCEFA_EDFE, 0xFEED_FACF, 0xCFFA_EDFE, 0xCAFE_BABE, 0xBEBA_FECA, 0x7F45_4C46, 0x6465_780A].contains(magic)
    }
}

/// Where a mod's file belongs in the game, and which files no mod may replace.
struct GameFolder {
    /// The version of the game that is installed now, as the app shows it.
    let version: String
    private let executable: String?
    private let files: Set<String>
    private let byName: [String: [String]]
    /// The files by their path in lower case: some file systems don't tell "Info.plist" from "info.plist".
    private let byLowerCase: [String: [String]]
    private let bundle: URL

    init(bundle: URL) {
        self.bundle = bundle
        let info = Self.info(bundle)
        executable = info?["CFBundleExecutable"] as? String
        version = Self.version(info)
        var files: Set<String> = [], byName: [String: [String]] = [:], byLowerCase: [String: [String]] = [:]
        FolderWalk.files(below: bundle) { path, _ in
            files.insert(path)
            byName[(path as NSString).lastPathComponent, default: []].append(path)
            byLowerCase[path.lowercased(), default: []].append(path)
        }
        self.files = files
        self.byLowerCase = byLowerCase
        self.byName = byName
    }

    private static func info(_ bundle: URL) -> [String: Any]? {
        (try? Data(contentsOf: bundle.appendingPathComponent("Info.plist"))).flatMap { try? PropertyListSerialization.propertyList(from: $0, format: nil) } as? [String: Any]
    }
    private static func version(_ info: [String: Any]?) -> String { info?["CFBundleShortVersionString"] as? String ?? info?["CFBundleVersion"] as? String ?? "" }
    /// Without looking at all the game's files.
    static func version(of bundle: URL) -> String { version(info(bundle)) }
    /// Which game, and which one of its versions.
    static func edition(of bundle: URL) -> String {
        let info = info(bundle)
        return ["CFBundleIdentifier", "CFBundleShortVersionString", "CFBundleVersion"].map { info?[$0] as? String ?? "" }.joined(separator: "/")
    }

    /// The same path in the game; else, for a .zip that is only loose files, the one file with that
    /// name. `named`: the mod says with a mod.json which game it is for, so it may also add files.
    func place(for path: String, named: Bool) -> String? {
        // "Payload/Game.app/x.png", as in an .ipa.
        var path = path
        if let app = path.range(of: ".app/") { path = String(path[app.upperBound...]) }
        guard !path.isEmpty else { return nil }
        if files.contains(path) || named { return path }
        // A folder around the files: "My mod/x.png".
        var rest = path[...]
        while let slash = rest.firstIndex(of: "/") {
            rest = rest[rest.index(after: slash)...]
            if files.contains(String(rest)) { return String(rest) }
        }
        let same = byName[(path as NSString).lastPathComponent] ?? []
        return same.count == 1 ? same[0] : nil
    }

    /// Whether a file can go here: nothing is here yet, or a file is. Replacing a folder would take away all that is in it.
    static func takesFile(_ url: URL) -> Bool {
        let type = (try? FileManager.default.attributesOfItem(atPath: url.path))?[.type] as? FileAttributeType
        return type == nil || type == .typeRegular
    }

    /// The program, its libraries and signature, and the file that says what the game is.
    func isProtected(_ path: String) -> Bool {
        let low = path.lowercased(), ext = (low as NSString).pathExtension
        if low == executable?.lowercased() || ["info.plist", "androidmanifest.xml", "embedded.mobileprovision"].contains(low) { return true }
        if ["dylib", "so", "dex", "jar", "apk"].contains(ext) || low.hasPrefix("_codesignature/") || low.hasPrefix("frameworks/") { return true }
        return (byLowerCase[low] ?? []).contains { file in
            guard let handle = try? FileHandle(forReadingFrom: bundle.appendingPathComponent(file)) else { return false }
            defer { try? handle.close() }
            return ModPackage.isProgram((try? handle.read(upToCount: 4)) ?? Data())
        }
    }
}
