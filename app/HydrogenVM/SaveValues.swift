import Foundation

// What the save editor works with: the values of a save, and a number in a file that only the game can read.
// GameValues.swift says what a value is about. No UI here: tools/tests/swift/GameValueTests.swift tests it.

// MARK: - A save

/// What a save has in it, file by file.
struct SaveValues: Sendable {
    struct File: Identifiable, Sendable {
        let url: URL
        /// The folder it is in, from the game's home.
        let folder: String
        var values: [GameValue]
        var id: URL { url }
        var name: String { url.lastPathComponent }
    }
    var files: [File] = []
    /// They hold something too, but only the game can read them.
    var unread: [URL] = []

    struct Found: Identifiable, Sendable {
        let file: File, value: GameValue
        var id: String { Self.id(file.url, value.id) }
        static func id(_ file: URL, _ value: String) -> String { file.path + "\u{1F}" + value }
    }
    /// What a player most likely came for: the money first, and large numbers before small ones.
    var likely: [Found] {
        let all = all { $0.kind != nil && $0.value.number != nil }
        func turn(_ value: GameValue) -> (Int, Double) { (ValueKind.saved.firstIndex(of: value.kind!) ?? 9, -abs(value.value.number ?? 0)) }
        return all.enumerated().sorted { one, two in
            let (a, b) = (turn(one.element.value), turn(two.element.value))
            return a == b ? one.offset < two.offset : a < b
        }.map(\.element)
    }

    func all(_ isWanted: (GameValue) -> Bool) -> [Found] { files.flatMap { file in file.values.filter(isWanted).map { Found(file: file, value: $0) } } }

    static let largest = 8 << 20
    /// The save's files as they are now, without what Safari's part in the game, its last screen and advertising leave there.
    static func entries(home: URL) -> [SaveEntry] {
        SaveCatalog.scan(home: home).filter { entry in
            let places = entry.folder.split(separator: "/").map(String.init), name = entry.item.url.lastPathComponent
            if entry.group == .secure || name.hasPrefix("com.apple") || places.contains(where: ["Cookies", "WebKit", "Saved Application State", "SplashBoard", "HTTPStorages"].contains) { return false }
            return !(places + [name]).contains { name in ["localytics", "flurry", "crashlytics", "chartboost", "tapjoy", "mixpanel", "burstly"].contains { name.localizedCaseInsensitiveContains($0) } }
        }
    }
    /// The game can throw a file out of its save and leave it lying around: a link that led there is gone, for example.
    static func paths(home: URL) -> Set<String> { Set(entries(home: home).compactMap { FolderWalk.path(of: $0.item.url, below: home) }) }
    static func read(home: URL) -> SaveValues {
        var all = SaveValues()
        for entry in entries(home: home) {
            let url = entry.item.url, size = entry.item.size
            guard size > 1, size <= Self.largest, let data = try? Data(contentsOf: url) else { continue }
            guard let values = values(data, type: url.pathExtension) else {
                all.unread.append(url)
                continue
            }
            if !values.isEmpty { all.files.append(File(url: url, folder: entry.folder, values: values)) }
        }
        return all
    }

    /// nil: only the game can read it.
    static func values(_ data: Data, type: String) -> [GameValue]? { ValueFile(data, type: type).map { GameValue.all(in: $0, kinds: ValueKind.saved) } }

    enum Failure: LocalizedError {
        case gone, cannotChange, digits(Int)
        var errorDescription: String? {
            switch self {
            case .gone: "The game has written this file again since, and this isn't in it any more. Go back, and open the save editor again."
            case .cannotChange: "This file can't take that value. Nothing was changed."
            case .digits(let count): "This game has room for exactly \(count) digits here. Choose a number that has as many."
            }
        }
    }

    struct Change: Sendable {
        let data: Data
        /// What stood there, which can be something else than the page showed.
        let was: ValueFile.Value
        /// Who is called otherwise now: with "Ann" for "Bo", everything that is Ann's. By the id before.
        let renamed: [String: String]
    }
    /// The file's bytes with another value for `id`: what the file has now counts, not what was read when the page opened.
    static func changed(_ data: Data, type: String, id: String, to value: ValueFile.Value) throws -> Change {
        guard let file = ValueFile(data, type: type) else { throw Failure.gone }
        let all = GameValue.all(in: file, kinds: ValueKind.saved)
        guard let now = all.first(where: { $0.id == id }) else { throw Failure.gone }
        guard let new = try? file.changing([(now.entry, value)]) else { throw Failure.cannotChange }
        var renamed: [String: String] = [:]
        if let file = ValueFile(new, type: type) {
            let after = Dictionary(uniqueKeysWithValues: GameValue.all(in: file, kinds: ValueKind.saved).map { ($0.index, $0.id) })
            for one in all { if let id = after[one.index], id != one.id { renamed[one.id] = id } }
        }
        return Change(data: new, was: now.value, renamed: renamed)
    }

    /// The same in the save itself. `record` is where the search for a number is kept: when a change of that was cut short,
    /// the backup from before it is the way back, and a newer one of half a change would only look like it.
    static func change(_ id: String, of url: URL, to value: ValueFile.Value, home: URL, record: URL, backUp: () throws -> Void, save: ([FileSwap.Change]) throws -> Void) throws -> Change {
        guard SaveHunt.kept(in: record, home: home)?.isCutShort != true else { throw SaveHunt.Trouble.cutShort }
        guard let path = FolderWalk.path(of: url, below: home), paths(home: home).contains(path), let old = FileSwap.read(path, below: home, most: largest) else { throw Failure.gone }
        let changed = try Self.changed(old, type: url.pathExtension, id: id, to: value)
        try backUp()
        try save([.init(home: home, path: path, old: old, new: changed.data)])
        return changed
    }
}

// MARK: - A number in a file that only the game can read

/// "Find it by its number": the player says what the game shows, plays on, says what it shows then, and what was right both
/// times is it. The places are kept on disk in between, as the player leaves the page to play.
struct SaveHunt: Codable, Equatable, Sendable {
    /// How a program writes a number down.
    enum Form: String, Codable, CaseIterable, Sendable {
        case int32, int32Swapped, float, double, int16, text

        func bytes(_ number: Int) -> [UInt8]? {
            func raw<T>(_ value: T) -> [UInt8] { withUnsafeBytes(of: value) { Array($0) } }
            switch self {
            case .int32: return Int32(exactly: number).map { raw($0.littleEndian) }
            case .int32Swapped: return Int32(exactly: number).map { raw($0.bigEndian) }
            // A Float has no room for every large number.
            case .float: return Int(exactly: Float(number)) == number ? raw(Float(number).bitPattern.littleEndian) : nil
            case .double: return Double(exactly: number).map { raw($0.bitPattern.littleEndian) }
            case .int16: return UInt16(exactly: number).map { raw($0.littleEndian) }
            case .text: return Array(String(number).utf8)
            }
        }
        /// Whether that is all of the number there: "350" in "13500" is another one.
        func isWhole(at place: Int, count: Int, in all: UnsafeBufferPointer<UInt8>) -> Bool {
            func isDigit(_ at: Int) -> Bool { all.indices.contains(at) && (48...57).contains(all[at]) }
            return self != .text || (!isDigit(place - 1) && !isDigit(place + count))
        }
        /// Whether `bytes` stand there, and are all of the number.
        func stands(_ bytes: [UInt8], at place: Int, in all: [UInt8]) -> Bool {
            place >= 0 && place + bytes.count <= all.count && all[place..<(place + bytes.count)].elementsEqual(bytes) && all.withUnsafeBufferPointer { isWhole(at: place, count: bytes.count, in: $0) }
        }
    }
    struct Spot: Codable, Hashable, Sendable {
        /// From the save's folder.
        var file: String
        var at: Int
        /// Counted from the end: what lies before it got longer meanwhile.
        var fromEnd: Bool
        var form: Form
    }
    private(set) var spots: [Spot] = []
    private(set) var numbers: [Int] = []
    /// The number that is just being written into the places. Later: that this was cut short, and only a part of them has it.
    private(set) var next: Int?
    var isCutShort: Bool { next != nil }
    /// The folder of the save it is about. A modded game that starts over gets another save, with another folder.
    private(set) var folder = ""

    /// More places than this, and the number is one that is everywhere.
    static let most = 20_000
    enum Trouble: LocalizedError, Equatable {
        case tooCommon, nowhere, same, overlap, cutShort, replaced
        var errorDescription: String? {
            switch self {
            case .tooCommon: "That number is in far too many places. Try it with a larger one: 100 or more works best."
            case .nowhere: "That number isn't in this save as it stands. The game may not have saved yet, or it hides its numbers."
            case .same: "That is the same number as last time. Play until it has changed, and close the game so that it saves."
            case .overlap: "Two of the places share a part, so one of them isn't your number. Play until it has changed, and look again."
            case .cutShort: "The last change was cut short, and only a part of the save has the new number. Go back to the backup \u{201C}Before editing\u{201D} under Files & Saves first."
            case .replaced: "Another save has taken the place of the one you looked in. Nothing was changed. Look for the number again."
            }
        }
    }

    /// A packed file is searched as what is in it. nil also for one that can't be unpacked: whatever looks like a number in
    /// there is chance, and a change to it would cost the save.
    private static func open(_ path: String, _ home: URL) -> (bytes: [UInt8], format: SaveCompressionFormat?, old: Data)? {
        guard let data = FileSwap.read(path, below: home, most: SaveValues.largest) else { return nil }
        guard SaveCompressionFormat.detect(data) != .none else { return ([UInt8](data), nil, data) }
        return SaveCompressionFormat.decompress(data, most: 32 << 20).map { ([UInt8]($0.0), $0.1, data) }
    }

    /// What the player types or pastes: "1,250" and "1 250" are 1250. "-350" and "1.5" are no number that is looked for here,
    /// and not another one either.
    static func number(_ typed: String) -> Int? {
        let typed = typed.trimmingCharacters(in: .whitespacesAndNewlines)
        // Some keyboards have digits of their own.
        func digits(_ part: Substring) -> String? {
            let all = part.unicodeScalars.map { $0.properties.numericType == .decimal ? $0.properties.numericValue : nil }
            return all.isEmpty || all.contains(nil) ? nil : all.map { String(Int($0!)) }.joined()
        }
        guard let mark = typed.first(where: { ",.'\u{2019}\u{66C} \u{A0}\u{202F}".contains($0) }) else { return digits(typed[...]).flatMap { Int($0) } }
        let parts = typed.split(separator: mark, omittingEmptySubsequences: false).map(digits)
        guard (1...3).contains(parts[0]?.count ?? 0), parts.dropFirst().allSatisfy({ $0?.count == 3 }) else { return nil }
        return Int(parts.compactMap { $0 }.joined())
    }

    /// The first number: every place that has it.
    static func start(_ number: Int, in files: [URL], home: URL) throws -> SaveHunt {
        var hunt = SaveHunt()
        (hunt.numbers, hunt.folder) = ([number], home.lastPathComponent)
        for url in files {
            guard let path = FolderWalk.path(of: url, below: home), let bytes = open(path, home)?.bytes else { continue }
            for form in Form.allCases {
                guard let wanted = form.bytes(number), bytes.count >= wanted.count else { continue }
                // One byte is no evidence.
                if form == .text, wanted.count < 2 { continue }
                var at = 0
                try bytes.withUnsafeBufferPointer { all in
                    let first = wanted[0], end = all.count - wanted.count
                    while at <= end {
                        guard all[at] == first, (1..<wanted.count).allSatisfy({ all[at + $0] == wanted[$0] }) else { at += 1; continue }
                        if form.isWhole(at: at, count: wanted.count, in: all) {
                            hunt.spots.append(Spot(file: path, at: at, fromEnd: false, form: form))
                            hunt.spots.append(Spot(file: path, at: all.count - at, fromEnd: true, form: form))
                            if hunt.spots.count > most * 2 { throw Trouble.tooCommon }
                        }
                        at += 1
                    }
                }
            }
        }
        guard !hunt.spots.isEmpty else { throw Trouble.nowhere }
        return hunt
    }

    /// A later number: only the places that have it now.
    func narrowed(_ number: Int, home: URL) throws -> SaveHunt {
        // The places with the old number would drop out, and the next change would leave them behind.
        guard !isCutShort else { throw Trouble.cutShort }
        return try narrowed(number, home: home, only: SaveValues.paths(home: home))
    }
    /// One file after the other: all of a save can be too much to have in memory at once.
    private func narrowed(_ number: Int, home: URL, only own: Set<String>? = nil) throws -> SaveHunt {
        guard number != numbers.last else { throw Trouble.same }
        var hunt = self, fits: Set<Spot> = []
        for (file, spots) in Dictionary(grouping: spots, by: \.file) where own?.contains(file) ?? true {
            guard let all = Self.open(file, home)?.bytes else { continue }
            for spot in spots {
                guard let wanted = spot.form.bytes(number), let at = spot.place(in: all.count), spot.form.stands(wanted, at: at, in: all) else { continue }
                fits.insert(spot)
            }
        }
        hunt.spots = spots.filter(fits.contains)
        guard !hunt.spots.isEmpty else { throw Trouble.nowhere }
        hunt.numbers.append(number)
        return hunt
    }

    /// The number that the player types: the first one, or a later one for the search that is kept in `record`. That one
    /// counts, and not what a page still shows: it goes when another save takes this one's place.
    static func look(for number: Int, in files: [URL], home: URL, record: URL) throws -> SaveHunt {
        let new = try kept(in: record, home: home)?.narrowed(number, home: home) ?? start(number, in: files, home: home)
        try new.keep(in: record)
        try? unmark(home)   // that of a change the game has written over since
        return new
    }

    /// What was found, each place once: nil until a second number was given.
    func found(home: URL) -> [Spot]? {
        guard numbers.count > 1 else { return nil }
        var seen: Set<String> = [], sizes: [String: Int] = [:]
        return spots.filter { spot in
            let size = sizes[spot.file] ?? Self.open(spot.file, home)?.bytes.count ?? 0
            sizes[spot.file] = size
            guard let at = spot.place(in: size) else { return false }
            return seen.insert("\(spot.file)/\(at)").inserted
        }
    }

    /// Where it is in a file, and how it is written there. nil when one of the places is outside of it.
    private static func places(_ spots: [Spot], in size: Int) -> [Int: Form]? {
        spots.allSatisfy { $0.place(in: size) != nil } ? placesInside(spots, in: size) : nil
    }
    private static func placesInside(_ spots: [Spot], in size: Int) -> [Int: Form] {
        var all: [Int: Form] = [:]
        for spot in spots {
            guard let at = spot.place(in: size) else { continue }
            // Most are there twice, counted from the start and from the end. A place that fits in several ways has the first
            // of them, which is the one with the most room: 420 can be a short number there as well, and 90,001 can't.
            if all[at] == nil { all[at] = spot.form }
        }
        return all
    }

    /// The files with another number in every place that has the last one. A file or a place that is gone, or one that has no
    /// room for the number, and there is nothing to write at all.
    func changing(to number: Int, home: URL) throws -> [FileSwap.Change] {
        guard !isCutShort else { throw Trouble.cutShort }
        guard let last = numbers.last, numbers.count > 1 else { return [] }
        guard number != last else { throw Trouble.same }
        let own = SaveValues.paths(home: home)
        guard spots.allSatisfy({ own.contains($0.file) }) else { throw SaveValues.Failure.gone }
        return try Dictionary(grouping: spots, by: \.file).sorted { $0.key < $1.key }.map { file, spots in
            guard case (var bytes, let format, let old)? = Self.open(file, home) else { throw SaveValues.Failure.gone }
            guard let places = Self.places(spots, in: bytes.count) else { throw SaveValues.Failure.gone }
            let all = bytes
            for (at, form) in places {
                guard let was = form.bytes(last), let new = form.bytes(number) else { throw SaveValues.Failure.cannotChange }
                guard form.stands(was, at: at, in: all) else { throw SaveValues.Failure.gone }
                // As a text it has to stay as long as it was, or everything after it moves.
                guard new.count == was.count else { throw SaveValues.Failure.digits(was.count) }
                bytes.replaceSubrange(at..<(at + was.count), with: new)
            }
            guard Self.has(number, places, in: bytes) else { throw Trouble.overlap }
            return .init(home: home, path: file, old: old, new: try format.map { try SaveCompressionFormat.encode(Data(bytes), format: $0) } ?? Data(bytes))
        }
    }

    /// Another number in all of its places, and the search that goes on from it. The save itself says first what is about to
    /// be done to it: whenever the app ends, `kept` knows the number that is there, or that it is in a part of the places only.
    func change(to number: Int, home: URL, record: URL, backUp: () throws -> Void, save: ([FileSwap.Change]) throws -> Void) throws -> SaveHunt {
        guard Self.kept(in: record, home: home) == self else { throw Trouble.replaced }
        let files = try changing(to: number, home: home)
        try backUp()
        try keep(in: record)   // the new number has to go in there too
        var going = self
        going.next = number
        try going.mark(home)
        let saved = Result { try save(files) }, now = going.settled(home: home)
        if !now.isCutShort, (try? now.keep(in: record)) != nil { try? Self.unmark(home) }
        try saved.get()
        return now
    }

    /// What a change is about to do, among the save's own files. It is there until the change is whole. A save that has only a
    /// part of it takes that along, into every copy and back from there, and it ends with the save, not before. A name with a
    /// dot is in no list of a save's files.
    private static let sign = ".number-change.json"
    /// In Library, or in the folder of the game's that this leads to.
    private static func signPlace(_ home: URL) -> String? {
        FolderWalk.path(of: home.appendingPathComponent("Library").resolvingSymlinksInPath(), below: home).map { $0 + "/" + sign }
    }
    private func mark(_ home: URL) throws {
        try FileManager.default.createDirectory(at: home.appendingPathComponent("Library"), withIntermediateDirectories: true)
        guard let place = Self.signPlace(home) else { throw SaveValues.Failure.cannotChange }
        try FileSwap.put(JSONEncoder().encode(self), at: place, below: home)
        guard Self.marked(home) == self else { throw SaveValues.Failure.cannotChange }
    }
    private static func marked(_ home: URL) -> SaveHunt? {
        signPlace(home).flatMap { FileSwap.read($0, below: home, most: 1 << 20) }.flatMap { try? JSONDecoder().decode(SaveHunt.self, from: $0) }
    }
    /// The change is whole, or the player goes on with the save as it is.
    static func unmark(_ home: URL) throws {
        guard let place = signPlace(home), FileSwap.read(place, below: home, most: 1 << 20) != nil else { return }
        try FileSwap.remove(place, below: home)
    }

    func keep(in record: URL) throws {
        try FileManager.default.createDirectory(at: record.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONEncoder().encode(self).write(to: record, options: .atomic)
    }
    static func kept(in record: URL, home: URL) -> SaveHunt? {
        let own = (try? Data(contentsOf: record)).flatMap { try? JSONDecoder().decode(SaveHunt.self, from: $0) }.flatMap { $0.folder == home.lastPathComponent ? $0 : nil }
        guard let mark = marked(home) else { return own }
        let now = mark.settled(home: home)
        var before = mark
        before.next = nil
        // The app ended after the last file, and the search doesn't know yet which number is there now.
        return now.isCutShort || own == before ? now : own
    }
    /// Which of the two it is when a change was under way. If it is one here and the other there, `next` stays, and nothing
    /// is built on such a save. That ends with the save, or when the game has written its own over all that was changed.
    private func settled(home: URL) -> SaveHunt {
        guard let next else { return self }
        var last = self
        last.next = nil
        // Each place has to have it, just as `changing` writes it there. Where the game has written 66,535 since, the first
        // half of that is a 999. And a place that can't be looked at, because its file is gone or can't be read, hasn't.
        var isDone = true, isLeft = false
        for (file, spots) in Dictionary(grouping: spots, by: \.file) {
            guard let bytes = Self.open(file, home)?.bytes else {
                // Nobody knows what is in a file that is there and can't be read.
                (isDone, isLeft) = (false, isLeft || !Self.isGone(home.appendingPathComponent(file)))
                continue
            }
            isDone = isDone && Self.places(spots, in: bytes.count).map { Self.has(next, $0, in: bytes) } ?? false
            // One place that still has it is enough.
            isLeft = isLeft || Self.placesInside(spots, in: bytes.count).contains { at, form in Self.has(next, [at: form], in: bytes) }
        }
        if isDone { return (try? last.narrowed(next, home: home)) ?? last }
        return isLeft ? self : last
    }
    /// Not there for sure. FileManager says that of a file in a folder that nobody is let into as well.
    private static func isGone(_ file: URL) -> Bool {
        var about = stat()
        return lstat(file.path, &about) != 0 && (errno == ENOENT || errno == ENOTDIR)
    }
    private static func has(_ number: Int, _ places: [Int: Form], in bytes: [UInt8]) -> Bool {
        places.allSatisfy { at, form in form.bytes(number).map { form.stands($0, at: at, in: bytes) } ?? false }
    }
}
private extension SaveHunt.Spot {
    func place(in size: Int) -> Int? {
        guard (0...size).contains(at) else { return nil }
        let place = fromEnd ? size - at : at
        return place < size ? place : nil
    }
}
