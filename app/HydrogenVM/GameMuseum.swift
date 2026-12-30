import Foundation

/// Something to look at or listen to in a game's own files.
struct Exhibit: Identifiable, Hashable, Sendable {
    enum Kind: String, CaseIterable, Sendable { case picture, figure, sound, song }
    /// One file that holds it, and where in the file for a figure on a sheet.
    struct Place: Hashable, Sendable {
        var path: String
        /// Which part of the file it is, in the engine's words. nil: all of it.
        var part: String?
        var figure: Figure?
        var bytes: Int
        /// "png", "mp3", when the file's name doesn't say it. "texture": bare pixels.
        var type: String?
        /// It can be looked at, but not changed.
        var isFixed = false
        var fileKind: String { type ?? (path as NSString).pathExtension.lowercased() }
        /// All of what a figure lies on.
        var sheet: Place { var sheet = self; sheet.figure = nil; return sheet }
    }

    let kind: Kind
    let title: String
    /// Every file that holds it: a game can bring the same picture in two sizes, or once for each language. The best first.
    var places: [Place]
    /// In pixels, when the start of the file says so.
    var width: Int?, height: Int?
    var seconds: Double?
    /// Letters and digits: whoever mixes pictures up leaves them, or nothing can be read any more.
    var isWriting = false
    /// A small premultiplied RGBA thumbnail, only while making a focused remix.
    var preview: [UInt8]? = nil

    var best: Place { places[0] }
    var id: String { "\(kind.rawValue)/\(best.path)" + (best.part.map { "|" + $0 } ?? "") + (best.figure.map { "#\($0.name)/\($0.x)/\($0.y)" } ?? "") }
    /// Whether anything of it can be changed.
    var canChange: Bool { places.contains { !$0.isFixed } }
}

/// What the engine finds inside files whose names don't say what they are: a Unity game's, archives, sound banks and so on
/// (runtime/museum/Museum.hpp). The app's own is `Finder.engine`; the tests bring theirs.
struct Finder: Sendable {
    struct Find: Sendable {
        enum Kind: Sendable { case picture, sound, list }
        var kind: Kind
        var file: String
        /// Which part of the file. Empty: all of it.
        var part = ""
        /// Its makers' name for it, or empty.
        var name = "", type = ""
        var bytes = 0, width = 0, height = 0
        var seconds = 0.0
        var isFixed = false
        var figures: [Figure] = []
        /// A file in an archive, whose name says where it is in there.
        var isEntry: Bool { part.dropFirst().first == "z" }
    }
    /// Looks into files below a folder. `unread`: sounds that are there in a packing that nobody here can read.
    var look: @Sendable (_ folder: URL, _ files: [String]) -> (finds: [Find], unread: Int)
    /// A part as a file of its own. nil also for one that is longer than `most`.
    var file: @Sendable (_ file: URL, _ part: String, _ most: Int) -> Data?
    static let none = Finder(look: { _, _ in ([], 0) }, file: { _, _, _ in nil })
}

/// A game's pictures, figures, sounds and songs, found in its folder.
struct GameMuseum: Sendable {
    var exhibits: [Exhibit.Kind: [Exhibit]] = [:]
    /// Sounds that are there, but packed in a way that can't be read here.
    var unread = 0

    func all(_ kind: Exhibit.Kind) -> [Exhibit] { exhibits[kind] ?? [] }
    var isEmpty: Bool { exhibits.values.allSatisfy(\.isEmpty) }
    /// Any that can be changed.
    var hasPictures: Bool { [Exhibit.Kind.picture, .figure].contains { all($0).contains(where: \.canChange) } }

    var hasSounds: Bool { [Exhibit.Kind.sound, .song].contains { all($0).contains(where: \.canChange) } }

    /// Figures, and pictures that are no sheets of figures. Letters are left alone.
    var picturesToMix: [Exhibit] {
        let figures = all(.figure).filter { !$0.isWriting }, sheets = Set(all(.figure).flatMap { $0.places.map(\.sheet) })
        return figures + all(.picture).filter { one in !one.isWriting && !one.places.contains { sheets.contains($0) } }
    }

    /// A few to show what a remix does: large ones, each from another file as long as there are enough, figures first.
    func samples(_ count: Int) -> [Exhibit] {
        func area(_ one: Exhibit) -> Int { (one.width ?? 0) * (one.height ?? 0) }
        // Larger than this it is a background or a whole sheet.
        let all = [Exhibit.Kind.figure, .picture].flatMap { self.all($0).filter { $0.canChange && (24...700).contains(min($0.width ?? 0, $0.height ?? 0)) }.sorted { (area($0), $1.id) > (area($1), $0.id) } }
        var files: Set<Exhibit.Place> = [], first: [Exhibit] = [], rest: [Exhibit] = []
        for one in all { if files.insert(one.best.sheet).inserted { first.append(one) } else { rest.append(one) } }
        return Array((first + rest).prefix(count))
    }

    static let pictureKinds: Set<String> = ["png", "jpg", "jpeg", "gif", "bmp", "webp", "pvr", "ccz", "gz", "pkm", "ktx", "dds", "tga"]
    static let soundKinds: Set<String> = ["wav", "caf", "aif", "aiff", "mp3", "m4a", "aac", "ogg"]
    /// From this many seconds a sound counts as a song.
    static let songSeconds = 20.0
    /// What is read of all lists in bytes, and figures that are taken from them. No such game has this many.
    static let mostListed = 256 << 20, mostFigures = 100_000

    /// Texts and programs, in which nobody has to look for pictures.
    private static let otherKinds: Set<String> = ["plist", "json", "xml", "atlas", "txt", "strings", "nib", "html", "css", "js", "fnt", "ttf", "otf", "mp4", "m4v", "mov", "dex", "so", "dylib", "arsc", "prof", "profm", "class", "kotlin_module"]

    /// A picture that figures may lie on. `path`: also that of a file in an archive, as if the archive were a folder.
    private typealias Sheet = (place: Exhibit.Place, path: String)

    /// `finder` looks into the files that are something else, or nothing that its name would tell.
    static func look(in bundle: URL, with finder: Finder = .none, deep: Bool = false) -> GameMuseum {
        var museum = GameMuseum()
        var files: [(path: String, bytes: Int)] = [], lists: [(path: String, bytes: Int)] = [], others: [String] = [], letters: Set<String> = []
        FolderWalk.files(below: bundle, skipping: { ["_CodeSignature", "SC_Info", "META-INF"].contains($0) || ($0 as NSString).lastPathComponent.hasPrefix("._") }) { path, attributes in
            let kind = (path as NSString).pathExtension.lowercased(), bytes = (attributes[.size] as? NSNumber)?.intValue ?? 0
            if pictureKinds.contains(kind) || soundKinds.contains(kind) { files.append((path, bytes)) }
            else if SpriteSheet.kinds.contains(kind), bytes < 4 << 20 { lists.append((path, bytes)) }
            else if kind == "fnt" { letters.insert(stem(path)) }
            else if bytes >= 64, !otherKinds.contains(kind) || (deep && ["mp4","m4v","mov","nib","strings","html","js","css","xml","json","plist","txt"].contains(kind)) { others.append(path) }
        }
        var pictures = Groups(), figures = Groups(), sounds = Groups(), songs = Groups()
        var sheets: [String: Sheet] = [:]   // each picture by its path in lower case
        func isWriting(_ path: String) -> Bool {
            let name = (path as NSString).lastPathComponent.lowercased()
            return letters.contains(stem(path)) || ["font", "glyph", "letters", "digits", "alphabet"].contains { name.contains($0) }
        }
        func add(_ sound: Exhibit.Place, name: Name, seconds: Double) {
            if seconds >= songSeconds { songs.add(sound, name, seconds: seconds) } else { sounds.add(sound, name, seconds: seconds) }
        }
        for file in files {
            let kind = (file.path as NSString).pathExtension.lowercased()
            let start = Self.start(of: bundle.appendingPathComponent(file.path)), place = Exhibit.Place(path: file.path, bytes: file.bytes)
            if pictureKinds.contains(kind) {
                guard let size = PictureHead.read(start, kind: kind) else { others.append(file.path); continue }
                sheets[file.path.lowercased()] = (place, file.path)
                // Lines and dots that a game stretches are nothing to look at.
                if let width = size.width, let height = size.height, min(width, height) < 8 { continue }
                pictures.add(place, .file(file.path), width: size.width, height: size.height, isWriting: isWriting(file.path))
            } else {
                guard let seconds = SoundHead.seconds(start, bytes: file.bytes, kind: kind) else { others.append(file.path); continue }
                add(place, name: .file(file.path), seconds: seconds)
            }
        }
        // Lists: some lie in the game's folder, others in its archives. A list says which figures lie on a picture beside it.
        // They are read one after the other at the end, when all the pictures are known.
        var texts: [(path: String, kind: String, file: String, part: String, bytes: Int)] = []
        func text(_ file: String) -> Data? { try? Data(contentsOf: bundle.appendingPathComponent(file), options: .mappedIfSafe) }
        for list in lists {
            let kind = (list.path as NSString).pathExtension.lowercased()
            let isOther = kind == "dat" && autoreleasepool { text(list.path).map { SpriteSheet.read($0, kind: kind).isEmpty } ?? true }
            if isOther { others.append(list.path) } else { texts.append((list.path, kind, list.path, "", list.bytes)) }
        }
        if deep {
            // Lists can themselves be binary containers with misleading extensions.
            others += lists.map(\.path)
        }
        let inside = finder.look(bundle, Set(others).sorted())
        // Some engines rename loose textures and audio. Only inspect headers the archive
        // reader did not identify, and never mistake a whole gzip container for an image.
        let handled = Set(inside.finds.map(\.file))
        for path in Set(others).sorted() where !handled.contains(path) {
            let file = bundle.appendingPathComponent(path)
            let header = start(of: file)
            guard let bytes = try? file.resourceValues(forKeys: [.fileSizeKey]).fileSize else { continue }
            if let size = PictureHead.read(header), let w = size.width, let h = size.height, min(w,h) >= 8 {
                let place = Exhibit.Place(path: path, bytes: bytes)
                pictures.add(place, .file(path), width: w, height: h, isWriting: isWriting(path))
                sheets[path.lowercased()] = (place, path)
            } else if let kind = SoundHead.kind(header), let seconds = SoundHead.seconds(header, bytes: bytes, kind: kind) {
                add(Exhibit.Place(path: path, bytes: bytes, type: kind), name: .file(path), seconds: seconds)
            }
        }
        museum.unread = inside.unread
        // Without a name of their own they are counted: "Level data 1", "Level data 2".
        var nameless: [String: Int] = [:], counted: [String: Int] = [:]
        func group(_ find: Finder.Find) -> String { (find.kind == .picture ? "p" : find.seconds >= songSeconds ? "m" : "s") + find.file }
        for find in inside.finds where find.name.isEmpty && find.kind != .list { nameless[group(find), default: 0] += 1 }
        for find in inside.finds {
            let logical = find.isEntry ? find.file + "/" + find.name : nil
            if find.kind == .list {
                if let logical { texts.append((logical, find.type, find.file, find.part, find.bytes)) }
                continue
            }
            let place = Exhibit.Place(path: find.file, part: find.part.isEmpty ? nil : find.part, bytes: find.bytes, type: find.type.isEmpty ? nil : find.type, isFixed: find.isFixed)
            var name = Name.part(find.name)
            if let logical { name = .file(logical) } else if find.name.isEmpty {
                let number = counted[group(find), default: 0] + 1
                counted[group(find)] = number
                let file = (find.file as NSString).deletingPathExtension
                name = nameless[group(find)] == 1 ? .part(file) : .numbered(file, number)
            }
            if find.kind == .sound { add(place, name: name, seconds: find.seconds); continue }
            if let logical { sheets[logical.lowercased()] = (place, logical) }
            if min(find.width, find.height) >= 8 {
                pictures.add(place, name, width: find.width, height: find.height, isWriting: isWriting(logical ?? find.name))
            }
            let isLetters = isWriting(logical ?? find.name)
            for figure in find.figures { figures.add(place, figure, name, isWriting: isLetters || isWriting(figure.name)) }
        }
        // A damaged archive can say that a few bytes are thousands of lists. Each counts with the size that it says it has,
        // whether it can be read or not, and isn't unpacked beyond that.
        var bytes = 0, count = 0
        for list in texts where count < mostFigures && list.bytes <= mostListed - bytes {
            bytes += list.bytes
            autoreleasepool {
                guard let data = list.part.isEmpty ? text(list.file) : finder.file(bundle.appendingPathComponent(list.file), list.part, list.bytes) else { return }
                for sheet in SpriteSheet.read(data, kind: list.kind) {
                    guard let picture = Self.picture(of: sheet, list: list.path, among: sheets) else { continue }
                    let isLetters = isWriting(picture.path)
                    let some = sheet.figures.prefix(mostFigures - count)
                    count += some.count
                    for figure in some { figures.add(picture.place, figure, .file(picture.path), isWriting: isLetters || isWriting(figure.name)) }
                }
            }
        }
        museum.exhibits = [.picture: pictures.exhibits(.picture), .figure: figures.exhibits(.figure), .sound: sounds.exhibits(.sound), .song: songs.exhibits(.song)]
        return museum
    }

    /// Without what says which kind of file it is, in lower case.
    private static func stem(_ path: String) -> String {
        var path = path.lowercased()
        repeat { path = (path as NSString).deletingPathExtension } while pictureKinds.contains((path as NSString).pathExtension)
        return path
    }

    private static func start(of file: URL) -> Data {
        guard let handle = try? FileHandle(forReadingFrom: file) else { return Data() }
        defer { try? handle.close() }
        return (try? handle.read(upToCount: 4096)) ?? Data()
    }

    /// The file that a list belongs to: the one it names, else the one with the list's own name. A list may name the .png
    /// that the game's makers turned into a .pvr later, or write its name in other letters than the file has.
    private static func picture(of sheet: SpriteSheet, list: String, among pictures: [String: Sheet]) -> Sheet? {
        let folder = (list as NSString).deletingLastPathComponent
        func found(_ name: String) -> Sheet? {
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
            for kind in ["png", "pvr", "pvr.ccz", "pvr.gz", "jpg", "webp", "pkm", "ktx", "dds", "tga", "gif"] { if let file = found(stem + "." + kind) { return file } }
        }
        return nil
    }

    // MARK: The same thing in several files

    /// What something is called: by its file, which may be one of several for the same thing; by its makers, somewhere in a
    /// file; or by its number there.
    private enum Name { case file(String), part(String), numbered(String, Int) }

    private struct Groups {
        private var byKey: [String: Exhibit] = [:]

        /// A figure on a sheet.
        mutating func add(_ sheet: Exhibit.Place, _ figure: Figure, _ name: Name, isWriting: Bool = false) {
            guard min(figure.width, figure.height) >= 4 else { return }
            var place = sheet
            place.figure = figure
            let turned = figure.turn != .none
            let key = if case .file(let path) = name { GameMuseum.key(path) + "#" + GameMuseum.key(figure.name) }
                      // In a part of a file two figures can have one name.
                      else { "\(sheet.path)|\(sheet.part ?? "")#\(figure.name)/\(figure.x)/\(figure.y)" }
            add(place, key: key, title: GameMuseum.title(figure.name), width: turned ? figure.height : figure.width, height: turned ? figure.width : figure.height, isWriting: isWriting)
        }
        mutating func add(_ place: Exhibit.Place, _ name: Name, width: Int? = nil, height: Int? = nil, seconds: Double? = nil, isWriting: Bool = false) {
            // Two parts of a file are two things, whatever they are called.
            let part = "\(place.path)|\(place.part ?? "")"
            let (key, title) = switch name {
            case .file(let path): (GameMuseum.key(path), GameMuseum.title(path))
            case .part(let name): (part, GameMuseum.title(name))
            case .numbered(let file, let number): (part, GameMuseum.title(file) + " \(number)")
            }
            add(place, key: key, title: title, width: width, height: height, seconds: seconds, isWriting: isWriting)
        }
        private mutating func add(_ place: Exhibit.Place, key: String, title: String, width: Int?, height: Int?, seconds: Double? = nil, isWriting: Bool) {
            guard var old = byKey[key] else {
                byKey[key] = Exhibit(kind: .picture, title: title, places: [place], width: width, height: height, seconds: seconds, isWriting: isWriting)
                return
            }
            // The larger one is the one to look at. Which comes first in the folder is chance.
            let area = (width ?? 0) * (height ?? 0), oldArea = (old.width ?? 0) * (old.height ?? 0)
            let isBetter = (area, place.bytes, old.best.path) > (oldArea, old.best.bytes, place.path)
            old.places.insert(place, at: isBetter ? 0 : old.places.count)
            if isBetter { (old.width, old.height, old.seconds) = (width, height, seconds) }
            // Whoever changes it changes all of its places, and letters are left alone even when they are in one language's only.
            old.isWriting = old.isWriting || isWriting
            byKey[key] = old
        }
        func exhibits(_ kind: Exhibit.Kind) -> [Exhibit] {
            byKey.values.map { Exhibit(kind: kind, title: $0.title, places: $0.places, width: $0.width, height: $0.height, seconds: $0.seconds, isWriting: $0.isWriting) }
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

#if !canImport(ObjectiveC)
private func autoreleasepool<Made>(_ work: () -> Made) -> Made { work() }   // the tests also run on Linux
#endif

/// What the first bytes of a picture say. nil: it is none, or the game has made it unreadable for others.
enum PictureHead {
    /// No picture has more pixels a side. A file can say anything, and two such numbers are multiplied later.
    static let longest = 16_384

    /// `kind`: the file's extension. A .tga has no mark of its own.
    static func read(_ data: Data, kind: String = "") -> (width: Int?, height: Int?)? {
        guard let size = said(data) ?? (kind == "tga" ? targa(data) : nil) else { return nil }
        for side in [size.width, size.height].compactMap({ $0 }) where !(1...longest).contains(side) { return nil }
        return size
    }

    private static func targa(_ data: Data) -> (width: Int?, height: Int?)? {
        let bytes = [UInt8](data.prefix(18))
        guard bytes.count == 18, bytes[1] == 0, [2, 3, 10, 11].contains(bytes[2]), [8, 16, 24, 32].contains(bytes[16]) else { return nil }
        return (Int(bytes[12]) | Int(bytes[13]) << 8, Int(bytes[14]) | Int(bytes[15]) << 8)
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
        if bytes.count >= 48, bytes[0] == 0xAB, starts("KTX 11", at: 1) { return (le(36), le(40)) }
        if starts("DDS ") { return (le(16), le(12)) }
        if starts("PKM ") { return (be(12, 2), be(14, 2)) }
        if starts("GIF8") { return (Int(bytes[6]) | Int(bytes[7]) << 8, Int(bytes[8]) | Int(bytes[9]) << 8) }
        if (bytes[0] == 0xFF && bytes[1] == 0xD8) || starts("BM") || (starts("RIFF") && starts("WEBP", at: 8)) || starts("CCZ!") || (bytes[0] == 0x1F && bytes[1] == 0x8B) { return (nil, nil) }
        return nil
    }
}

/// How long a sound is, from its first bytes; for packed ones a guess from the size. nil: it is none.
enum SoundHead {
    /// By what it begins with, not by its name.
    static func kind(_ data: Data) -> String? {
        let bytes = [UInt8](data.prefix(12))
        func starts(_ text: String, at: Int = 0) -> Bool { bytes.dropFirst(at).starts(with: Array(text.utf8)) }
        for (mark, kind) in ["RIFF": "wav", "caff": "caf", "FORM": "aif", "OggS": "ogg", "ID3": "mp3"] where starts(mark) { return kind }
        if starts("ftyp", at: 4) { return "m4a" }
        return bytes.count > 1 && bytes[0] == 0xFF && bytes[1] & 0xE6 == 0xE2 ? "mp3" : nil
    }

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
            if packet > 0, frames > 0, rate.isFinite, rate >= 1 { return Double(total) / Double(packet) * Double(frames) / rate }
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

extension GameMuseum {
    /// Limit a preview to one numbered sequence in one physical atlas.
    func animation(containing selected: Exhibit) -> [Exhibit] {
        func sequence(_ frame: Exhibit) -> (String, Int)? {
            guard let name = frame.best.figure?.name else { return nil }
            let stem = (name as NSString).deletingPathExtension
            let digits = stem.reversed().prefix { $0.isNumber }
            guard let index = Int(String(digits.reversed())) else { return nil }
            return (String(stem.dropLast(digits.count)), index)
        }
        guard let (key, _) = sequence(selected) else { return [] }
        let sheet = selected.best.sheet
        let matches: [(Int, Exhibit)] = all(.figure).compactMap { item in
            guard item.best.sheet == sheet, let (group, number) = sequence(item), group == key else { return nil }
            return (number, item)
        }
        guard matches.count > 1, matches.count <= 240, Set(matches.map { $0.0 }).count == matches.count else { return [] }
        return matches.sorted { $0.0 < $1.0 }.map { $0.1 }
    }
}
