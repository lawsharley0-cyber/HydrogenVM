import Foundation

/// Something to look at or listen to in a game's own files.
struct Exhibit: Identifiable, Hashable, Sendable {
    enum Kind: String, CaseIterable, Sendable { case picture, figure, sound, song }
    /// One file that holds it, and where in the file for a figure on a sheet.
    struct Place: Hashable, Sendable {
        var path: String
        var figure: Figure?
        var bytes: Int
        var fileKind: String { (path as NSString).pathExtension.lowercased() }
    }

    let kind: Kind
    let title: String
    /// Every file that holds it: a game can bring the same picture in two sizes, or once for each language. The best first.
    var places: [Place]
    /// In pixels, when the start of the file says so.
    var width: Int?, height: Int?
    var seconds: Double?

    var best: Place { places[0] }
    var id: String { "\(kind.rawValue)/\(best.path)" + (best.figure.map { "#\($0.name)/\($0.x)/\($0.y)" } ?? "") }
}

/// A game's pictures, figures, sounds and songs, found in its folder.
struct GameMuseum: Sendable {
    var exhibits: [Exhibit.Kind: [Exhibit]] = [:]
    /// Made with Unity, which packs pictures and sounds into files that can't be opened here.
    var isUnity = false

    func all(_ kind: Exhibit.Kind) -> [Exhibit] { exhibits[kind] ?? [] }
    var isEmpty: Bool { exhibits.values.allSatisfy(\.isEmpty) }
    var hasPictures: Bool { !all(.picture).isEmpty || !all(.figure).isEmpty }
    /// Whether two can change places: songs only do with songs, and all only with their own kind of file.
    var canMixSounds: Bool {
        [all(.sound), all(.song)].contains { sounds in
            var kinds = Set<String>()
            return sounds.contains { !kinds.insert($0.best.fileKind).inserted }
        }
    }

    /// A few to show what a remix does: large ones, each from another file as long as there are enough, figures first.
    func samples(_ count: Int) -> [Exhibit] {
        func area(_ one: Exhibit) -> Int { (one.width ?? 0) * (one.height ?? 0) }
        // Larger than this it is a background or a whole sheet.
        let all = [Exhibit.Kind.figure, .picture].flatMap { self.all($0).filter { (24...700).contains(min($0.width ?? 0, $0.height ?? 0)) }.sorted { (area($0), $1.id) > (area($1), $0.id) } }
        var files: Set<String> = [], first: [Exhibit] = [], rest: [Exhibit] = []
        for one in all { if files.insert(one.best.path).inserted { first.append(one) } else { rest.append(one) } }
        return Array((first + rest).prefix(count))
    }

    static let pictureKinds: Set<String> = ["png", "jpg", "jpeg", "gif", "bmp", "webp", "pvr", "ccz", "gz", "pkm"]
    static let soundKinds: Set<String> = ["wav", "caf", "aif", "aiff", "mp3", "m4a", "aac", "ogg"]
    /// From this many seconds a sound counts as a song.
    static let songSeconds = 20.0

    static func look(in bundle: URL) -> GameMuseum {
        var museum = GameMuseum()
        var files: [(path: String, bytes: Int)] = [], lists: [String] = []
        FolderWalk.files(below: bundle, skipping: { ["_CodeSignature", "SC_Info", "META-INF"].contains($0) || ($0 as NSString).lastPathComponent.hasPrefix("._") }) { path, attributes in
            let kind = (path as NSString).pathExtension.lowercased(), bytes = (attributes[.size] as? NSNumber)?.intValue ?? 0
            let name = (path as NSString).lastPathComponent
            if name == "mainData" || name == "globalgamemanagers" || name == "data.unity3d" { museum.isUnity = true }
            if pictureKinds.contains(kind) || soundKinds.contains(kind) { files.append((path, bytes)) }
            else if SpriteSheet.kinds.contains(kind), bytes < 4 << 20 { lists.append(path) }
        }
        var pictures = Groups(), figures = Groups(), sounds = Groups(), songs = Groups()
        var sheets: [String: (path: String, bytes: Int)] = [:]   // each picture by its path in lower case
        for file in files {
            let kind = (file.path as NSString).pathExtension.lowercased()
            let start = Self.start(of: bundle.appendingPathComponent(file.path))
            if pictureKinds.contains(kind) {
                guard let size = PictureHead.read(start) else { continue }
                sheets[file.path.lowercased()] = file
                // Lines and dots that a game stretches are nothing to look at.
                if let width = size.width, let height = size.height, min(width, height) < 8 { continue }
                pictures.add(.init(path: file.path, bytes: file.bytes), width: size.width, height: size.height)
            } else {
                guard let seconds = SoundHead.seconds(start, bytes: file.bytes, kind: kind) else { continue }
                if seconds >= songSeconds { songs.add(.init(path: file.path, bytes: file.bytes), seconds: seconds) }
                else { sounds.add(.init(path: file.path, bytes: file.bytes), seconds: seconds) }
            }
        }
        for list in lists {
            guard let data = try? Data(contentsOf: bundle.appendingPathComponent(list), options: .mappedIfSafe) else { continue }
            for sheet in SpriteSheet.read(data, kind: (list as NSString).pathExtension.lowercased()) {
                guard let picture = Self.picture(of: sheet, list: list, among: sheets) else { continue }
                for figure in sheet.figures where min(figure.width, figure.height) >= 4 {
                    let turned = figure.turn != .none
                    figures.add(.init(path: picture.path, figure: figure, bytes: picture.bytes),
                                width: turned ? figure.height : figure.width, height: turned ? figure.width : figure.height)
                }
            }
        }
        museum.exhibits = [.picture: pictures.exhibits(.picture), .figure: figures.exhibits(.figure), .sound: sounds.exhibits(.sound), .song: songs.exhibits(.song)]
        return museum
    }

    private static func start(of file: URL) -> Data {
        guard let handle = try? FileHandle(forReadingFrom: file) else { return Data() }
        defer { try? handle.close() }
        return (try? handle.read(upToCount: 4096)) ?? Data()
    }

    /// The file that a list belongs to: the one it names, else the one with the list's own name. A list may name the .png
    /// that the game's makers turned into a .pvr later, or write its name in other letters than the file has.
    private static func picture(of sheet: SpriteSheet, list: String, among pictures: [String: (path: String, bytes: Int)]) -> (path: String, bytes: Int)? {
        let folder = (list as NSString).deletingLastPathComponent
        func found(_ name: String) -> (path: String, bytes: Int)? {
            pictures[(folder.isEmpty ? name : folder + "/" + name).lowercased()]
        }
        func stem(_ name: String) -> String {
            var name = name
            while pictureKinds.contains((name as NSString).pathExtension.lowercased()) { name = (name as NSString).deletingPathExtension }
            return name
        }
        let own = ((list as NSString).lastPathComponent as NSString).deletingPathExtension
        for name in [sheet.picture, sheet.picture.map { ($0 as NSString).lastPathComponent }].compactMap({ $0 }) { if let file = found(name) { return file } }
        for stem in [own, sheet.picture.map { stem(($0 as NSString).lastPathComponent) }].compactMap({ $0 }) {
            for kind in ["png", "pvr", "pvr.ccz", "pvr.gz", "jpg", "webp", "pkm", "gif"] { if let file = found(stem + "." + kind) { return file } }
        }
        return nil
    }

    // MARK: The same thing in several files

    private struct Groups {
        private var byKey: [String: Exhibit] = [:]

        mutating func add(_ place: Exhibit.Place, width: Int? = nil, height: Int? = nil, seconds: Double? = nil) {
            let name = place.figure?.name ?? (place.path as NSString).lastPathComponent
            let key = GameMuseum.key(place.path) + "#" + (place.figure.map { GameMuseum.key($0.name) } ?? "")
            guard var old = byKey[key] else {
                byKey[key] = Exhibit(kind: .picture, title: GameMuseum.title(name), places: [place], width: width, height: height, seconds: seconds)
                return
            }
            // The larger one is the one to look at. Which comes first in the folder is chance.
            let area = (width ?? 0) * (height ?? 0), oldArea = (old.width ?? 0) * (old.height ?? 0)
            let isBetter = (area, place.bytes, old.best.path) > (oldArea, old.best.bytes, place.path)
            old.places.insert(place, at: isBetter ? 0 : old.places.count)
            if isBetter { (old.width, old.height, old.seconds) = (width, height, seconds) }
            byKey[key] = old
        }
        func exhibits(_ kind: Exhibit.Kind) -> [Exhibit] {
            byKey.values.map { Exhibit(kind: kind, title: $0.title, places: $0.places, width: $0.width, height: $0.height, seconds: $0.seconds) }
                .sorted { ($0.title.lowercased(), $0.id).0 == ($1.title.lowercased(), $1.id).0 ? $0.id < $1.id : $0.title.localizedStandardCompare($1.title) == .orderedAscending }
        }
    }

    private static let sizes = ["@2x", "@3x", "~iphone", "~ipad", "-568h", "-ipadhd", "-ipad", "-hd", "_hd", "_2x"]

    /// The same for each size and language of one thing: "de.lproj/Button-hd.png", "Button@2x~iphone.png" and "Button.png".
    static func key(_ path: String) -> String {
        let parts = path.lowercased().split(separator: "/").compactMap { part -> String? in
            if part.hasSuffix(".lproj") { return nil }
            // Android: "drawable-xhdpi", "raw-de".
            for folder in ["drawable", "mipmap", "raw"] where part.hasPrefix(folder + "-") { return folder }
            return String(part)
        }
        guard let last = parts.last else { return "" }
        let (stem, kind) = split(last)
        return (parts.dropLast() + [withoutSize(stem) + kind]).joined(separator: "/")
    }

    /// "x.pvr.ccz" is "x" and ".pvr.ccz".
    private static func split(_ name: String) -> (stem: String, kind: String) {
        var stem = name
        while true {
            let kind = (stem as NSString).pathExtension.lowercased()
            guard pictureKinds.contains(kind) || soundKinds.contains(kind) else { break }
            stem = (stem as NSString).deletingPathExtension
        }
        return stem.isEmpty ? (name, "") : (stem, String(name.dropFirst(stem.count)))
    }

    private static func withoutSize(_ stem: String) -> String {
        var stem = stem
        while let size = sizes.first(where: { stem.lowercased().hasSuffix($0) && stem.count > $0.count }) { stem = String(stem.dropLast(size.count)) }
        return stem
    }

    /// "BIRD_BLUE1.png" is "Bird blue 1", "btnPlay@2x.png" is "Btn play".
    static func title(_ name: String) -> String {
        let last = (name as NSString).lastPathComponent
        var words: [String] = [], word = "", before: Character?
        func finish() { if !word.isEmpty { words.append(word); word = "" } }
        for letter in withoutSize(split(last).stem) {
            guard letter.isLetter || letter.isNumber else { finish(); before = nil; continue }
            if let before, (before.isLowercase && letter.isUppercase) || (before.isLetter && letter.isNumber && word.count > 1) { finish() }
            word.append(letter)
            before = letter
        }
        finish()
        let text = words.joined(separator: " ").lowercased()
        return text.isEmpty ? last : text.prefix(1).uppercased() + text.dropFirst()
    }
}

/// What the first bytes of a picture say. nil: it is none, or the game has made it unreadable for others.
enum PictureHead {
    /// No picture has more pixels a side. A file can say anything, and two such numbers are multiplied later.
    static let longest = 16_384

    static func read(_ data: Data) -> (width: Int?, height: Int?)? {
        guard let size = said(data) else { return nil }
        for side in [size.width, size.height].compactMap({ $0 }) where !(1...longest).contains(side) { return nil }
        return size
    }

    private static func said(_ data: Data) -> (width: Int?, height: Int?)? {
        let bytes = [UInt8](data.prefix(64))
        func le(_ at: Int) -> Int { (0..<4).reduce(0) { $0 | Int(bytes[at + $1]) << (8 * $1) } }
        func be(_ at: Int, _ count: Int) -> Int { (0..<count).reduce(0) { $0 << 8 | Int(bytes[at + $1]) } }
        func starts(_ text: String, at: Int = 0) -> Bool { bytes.dropFirst(at).starts(with: Array(text.utf8)) }
        guard bytes.count >= 20 else { return nil }
        if starts("PNG", at: 1), bytes[0] == 0x89, bytes.count >= 40 {
            // Xcode puts a piece of its own first.
            let head = starts("CgBI", at: 12) ? 32 : 16
            return (be(head, 4), be(head + 4, 4))
        }
        if bytes.count >= 52, starts("PVR!", at: 44) { return (le(8), le(4)) }
        if bytes.count >= 52, starts("PVR"), bytes[3] == 3 { return (le(28), le(24)) }
        if starts("PKM ") { return (be(12, 2), be(14, 2)) }
        if starts("GIF8") { return (Int(bytes[6]) | Int(bytes[7]) << 8, Int(bytes[8]) | Int(bytes[9]) << 8) }
        if (bytes[0] == 0xFF && bytes[1] == 0xD8) || starts("BM") || (starts("RIFF") && starts("WEBP", at: 8)) || starts("CCZ!") || (bytes[0] == 0x1F && bytes[1] == 0x8B) { return (nil, nil) }
        return nil
    }
}

/// How long a sound is, from its first bytes; for packed ones a guess from the size. nil: it is none.
enum SoundHead {
    static func seconds(_ data: Data, bytes total: Int, kind: String) -> Double? {
        let bytes = [UInt8](data)
        func le(_ at: Int, _ count: Int) -> Int { (0..<count).reduce(0) { $0 | Int(bytes[at + $1]) << (8 * $1) } }
        func be(_ at: Int, _ count: Int) -> Int { (0..<count).reduce(0) { $0 << 8 | Int(bytes[at + $1]) } }
        func starts(_ text: String, at: Int = 0) -> Bool { bytes.dropFirst(at).starts(with: Array(text.utf8)) }
        guard bytes.count >= 16 else { return nil }
        if starts("RIFF"), starts("WAVE", at: 8) {
            var at = 12
            while at + 24 <= bytes.count {
                if starts("fmt ", at: at) { let rate = le(at + 16, 4); return rate > 0 ? Double(total) / Double(rate) : 0 }
                at += 8 + le(at + 4, 4)
            }
            return Double(total) / 176_400
        }
        if starts("caff"), bytes.count >= 52, starts("desc", at: 8) {
            let rate = Double(bitPattern: UInt64(be(20, 4)) << 32 | UInt64(be(24, 4))), packet = be(36, 4), frames = be(40, 4)
            if packet > 0, frames > 0, rate.isFinite, rate > 0 { return Double(total) / Double(packet) * Double(frames) / rate }
        }
        if starts("FORM") { return Double(total) / 176_400 }   // AIFF: as on a CD
        guard starts("caff") || starts("OggS") || starts("ID3") || (bytes[0] == 0xFF && bytes[1] & 0xE0 == 0xE0) || starts("ftyp", at: 4) else { return nil }
        return Double(total) / Double(mp3Rate(bytes) ?? 14_000)   // else as if 112 kbit a second
    }

    /// Bytes a second, from the first piece of an .mp3 that says so.
    private static func mp3Rate(_ bytes: [UInt8]) -> Int? {
        // Pictures and names that the player's software put in front.
        var at = bytes.starts(with: Array("ID3".utf8)) ? 10 + (6..<10).reduce(0) { $0 << 7 | Int(bytes[$1] & 0x7F) } : 0
        while at + 4 <= bytes.count {
            // Layer III; version 1, or 2 and 2.5 with half the rate.
            if bytes[at] == 0xFF, bytes[at + 1] & 0xE6 == 0xE2 {
                let kbits = bytes[at + 1] & 0x18 == 0x18 ? [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0]
                                                         : [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0]
                let rate = kbits[Int(bytes[at + 2] >> 4)]
                return rate > 0 ? rate * 125 : nil
            }
            at += 1
        }
        return nil
    }
}
