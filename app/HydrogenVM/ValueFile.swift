import Foundation

/// The values in one of a game's files, by name, to change some of them: the coins in a save, the damage in a list of weapons.
/// It reads property lists (also what NSKeyedArchiver writes), JSON, XML, tables (.csv), and any text with "name = value" in
/// it; packed with gzip or zlib, and one inside the other. Whatever isn't changed stays as it is, to the byte in a text and to
/// the object in a binary property list. No UI here: tools/tests/swift/ValueTests.swift tests it.
struct ValueFile: Sendable {
    enum Value: Hashable, Codable, Sendable {
        case whole(Int64), broken(Double), flag(Bool), text(String)

        var number: Double? {
            switch self {
            case .whole(let number): Double(number)
            case .broken(let number): number
            default: nil
            }
        }
        /// As a game's file has it: "5", "2.5", "true".
        var text: String {
            switch self {
            case .whole(let number): String(number)
            case .broken(let number): Self.text(number)
            case .flag(let isOn): isOn ? "true" : "false"
            case .text(let text): text
            }
        }
        /// Never with an exponent, which not every game reads.
        private static func text(_ number: Double) -> String {
            let short = String(number)
            guard short.contains("e"), number.isFinite else { return short }
            return abs(number) >= 1 ? String(format: "%.1f", number) : String(format: "%.17f", number).replacing(/0+$/, with: "")
        }
        /// Whether this, read from a file, is what was to be written there: 5 and 5.0 are the same number.
        @inline(never)
        fileprivate func isRead(as wanted: Value) -> Bool {
            if self == wanted { return true }
            guard let number, let other = wanted.number else { return false }
            return number == other
        }
        /// The same kind as this one: a whole number stays whole.
        fileprivate func like(_ new: Value) -> Value? {
            switch (self, new) {
            case (.whole, .broken(let number)): Int64(exactly: number.rounded()).map(Value.whole)
            case (.broken, .whole(let number)): .broken(Double(number))
            case (.whole, .whole), (.flag, .flag), (.text, .text): new
            case (.broken, .broken(let number)): number.isFinite ? new : nil
            default: nil
            }
        }
    }

    struct Entry: Hashable, Sendable {
        /// What it is in, from the outside in: ["Weapons", "Sword"].
        var path: [String]
        /// "damage", or the place in a list: "3".
        var name: String
        var value: Value
        fileprivate var place: Place
    }
    enum Failure: Error { case cannotChange }

    let entries: [Entry]
    fileprivate let contents: Contents
    private let wrap: Wrap
    private let type: String

    /// nil: nothing that can be read here. `type`: the file's extension.
    init?(_ data: Data, type: String = "") { self.init(data, type: type.lowercased(), depth: 0) }

    fileprivate init?(_ data: Data, type: String, depth: Int) {
        guard depth < 4, data.count >= 2, data.count <= 24 << 20 else { return nil }
        self.type = type
        var bytes = [UInt8](data), wrap = Wrap.none
        if let (unpacked, format) = SaveCompressionFormat.decompress(data, most: 48 << 20) { (bytes, wrap) = ([UInt8](unpacked), .packed(format)) }
        for (mark, encoding) in [([0xFF, 0xFE], String.Encoding.utf16LittleEndian), ([0xFE, 0xFF], .utf16BigEndian)] as [([UInt8], String.Encoding)] where bytes.starts(with: mark) {
            guard case .none = wrap, let text = String(data: Data(bytes.dropFirst(2)), encoding: encoding) else { return nil }
            (bytes, wrap) = ([UInt8](text.utf8), .wide(Data(mark), encoding))
        }
        self.wrap = wrap
        let root: Node?
        if bytes.starts(with: Array("bplist00".utf8)) {
            guard let list = BinaryList(bytes) else { return nil }
            contents = .list(list)
            root = list.node(depth: depth)
        } else {
            contents = .text(bytes)
            root = Self.read(bytes, type: type, depth: depth)
        }
        guard let root else { return nil }
        var entries: [Entry] = []
        root.collect([], into: &entries)
        guard !entries.isEmpty else { return nil }
        self.entries = entries
    }

    private static func read(_ bytes: [UInt8], type: String, depth: Int) -> Node? {
        if let node = Coalesced.node(bytes, depth: depth) { return node }
        let start = bytes.starts(with: [0xEF, 0xBB, 0xBF]) ? 3 : 0
        guard let first = bytes[start...].first(where: { !$0.isSpace }) else { return nil }
        // Text only. A few saves end with a zero.
        guard !bytes.prefix(4096).dropLast(bytes.count <= 4096 ? 1 : 0).contains(where: { $0 < 9 || ($0 > 13 && $0 < 32) }) else { return nil }
        if first == UInt8(ascii: "<") {
            var xml = XMLText(bytes, start)
            return xml.root().flatMap { $0.name == "plist" ? $0.children.first?.listValue(in: bytes, depth: depth) : $0.value(in: bytes, depth: depth) }
        }
        if first == UInt8(ascii: "{") || first == UInt8(ascii: "[") {
            var json = JSONText(bytes, start, depth: depth)
            if let all = json.all() { return all }
        }
        if ["csv", "tsv"].contains(type) { return Table(bytes, start, type: type).node() }
        var pairs = Pairs(bytes, start, keepsText: ["ini", "cfg", "conf", "properties", "strings", "config"].contains(type))
        return pairs.all()
    }

    /// The file with other values. An error when it can't be done, or when anything else would change with them.
    func changing(_ changes: [(entry: Entry, value: Value)]) throws -> Data {
        var places: [Place: New] = [:]
        for (entry, value) in changes {
            guard let value = entry.value.like(value) else { throw Failure.cannotChange }
            places[entry.place] = .value(value)
        }
        let new = try changing(places)
        // Read again. It has to be the same but for what was asked for.
        guard let after = ValueFile(new, type: type), after.entries.count == entries.count else { throw Failure.cannotChange }
        for (old, now) in zip(entries, after.entries) {
            guard now.value.isRead(as: wanted(old, places)) else { throw Failure.cannotChange }
        }
        return new
    }

    // This and `isRead` are functions of their own, and stay so: with their lines in the loop above, the compiler of Xcode 26.6
    // (Swift 6.3.3) crashes in its "CopyPropagation" when it builds the app for an iPhone.
    @inline(never)
    private func wanted(_ old: Entry, _ places: [Place: New]) -> Value {
        if case .value(let value)? = places[old.place] { return value }
        return old.value
    }

    private func changing(_ places: [Place: New]) throws -> Data {
        // What lies in another file inside this one is put into that first.
        var here: [Place: New] = [:], inner: [Place: [Place: New]] = [:]
        for (place, new) in places { if case .inside(let outer, let one) = place { inner[outer, default: [:]][one] = new } else { here[place] = new } }
        for (outer, news) in inner {
            guard let data = contents.data(at: outer), let file = ValueFile(data.data, type: "", depth: 1) else { throw Failure.cannotChange }
            here[outer] = .data(try file.changing(news), data.how)
        }
        let bytes: [UInt8]
        switch contents {
        case .list(var list):
            for (place, new) in here { try list.put(new, at: place) }
            bytes = list.written()
        case .text(var text):
            for (place, new) in here.sorted(by: { $0.key.start > $1.key.start }) {
                guard case .text(let range, let style) = place else { throw Failure.cannotChange }
                text.replaceSubrange(range, with: try style.bytes(new, instead: Array(text[range])))
            }
            bytes = text
        }
        switch wrap {
        case .none: return Data(bytes)
        case .packed(let format): return try SaveCompressionFormat.encode(Data(bytes), format: format)
        case .wide(let mark, let encoding):
            guard let text = String(validating: bytes, as: UTF8.self)?.data(using: encoding) else { throw Failure.cannotChange }
            return mark + text
        }
    }
}

// MARK: - Where a value is

private enum Wrap: Sendable { case none, packed(SaveCompressionFormat), wide(Data, String.Encoding) }

/// How a file lies inside another one.
fileprivate enum Inner: Hashable, Sendable { case data, text, percent, base64 }
fileprivate enum New { case value(ValueFile.Value), data(Data, Inner) }

fileprivate indirect enum Place: Hashable, Sendable {
    case text(Range<Int>, Style)
    /// One of what a list or a dictionary in a binary property list holds. Holder -1: the whole of it.
    case object(holder: Int, slot: Int)
    case inside(Place, Place)
    var start: Int { if case .text(let range, _) = self { range.lowerBound } else { 0 } }
}

fileprivate enum Contents: Sendable {
    case text([UInt8]), list(BinaryList)

    func data(at place: Place) -> (data: Data, how: Inner)? {
        switch (self, place) {
        case (.text(let bytes), .text(let range, let style)): style.inner(Array(bytes[range]))
        case (.list(let list), .object(let holder, let slot)): list.inner(holder, slot)
        default: nil
        }
    }
}

/// A file inside a string. Unity's settings on Android are written as in a web address.
fileprivate func fileInside(_ text: String) -> (data: Data, how: Inner)? {
    guard let first = text.first(where: { !$0.isWhitespace }), text.utf8.count > 6 else { return nil }
    if "{[<".contains(first) || (first == "(" && text.contains("=")) { return (Data(text.utf8), .text) }
    if ["%7b", "%5b", "%3c"].contains(text.prefix(3).lowercased()), let plain = text.removingPercentEncoding { return (Data(plain.utf8), .percent) }
    return nil
}
fileprivate func words(of data: Data, _ how: Inner) throws -> String {
    if how == .base64 { return data.base64EncodedString() }
    guard let text = String(validating: data, as: UTF8.self) else { throw ValueFile.Failure.cannotChange }
    if how == .text { return text }
    var plain = CharacterSet.alphanumerics.intersection(CharacterSet(charactersIn: "\0"..."\u{7F}"))
    plain.insert(charactersIn: "-_.~")
    return text.addingPercentEncoding(withAllowedCharacters: plain) ?? text
}

/// How a value is written in a text.
fileprivate enum Style: Hashable, Sendable {
    case bare, json, xml, base64
    /// `<true/>`
    case element
    /// As Unreal does it: how long it is (below zero: with two bytes a letter), the letters, and a zero.
    case counted(isBig: Bool)

    func bytes(_ new: New, instead old: [UInt8]) throws -> [UInt8] {
        let text: String
        switch new {
        case .data(let data, let how): text = try words(of: data, how)
        case .value(.flag(let isOn)):
            if self == .element { return Array((isOn ? "<true/>" : "<false/>").utf8) }
            let was = old.text, words = ["yes", "no"].contains(was.lowercased()) ? ("yes", "no") : ("true", "false"), word = isOn ? words.0 : words.1
            text = was == was.uppercased() ? word.uppercased() : was.first?.isUppercase == true ? word.capitalized : word
        case .value(let value): text = value.text
        }
        switch self {
        case .counted(let isBig):
            let isWide = !text.utf8.allSatisfy { $0 < 128 } || Coalesced.number(old, 0, isBig) < 0, units = Array(text.utf16) + [0]
            func bytes<T: FixedWidthInteger>(_ number: T) -> [UInt8] { withUnsafeBytes(of: isBig ? number.bigEndian : number.littleEndian) { Array($0) } }
            return bytes(Int32(isWide ? -units.count : units.count)) + (isWide ? units.flatMap(bytes) : Array(text.utf8) + [0])
        case .bare:
            guard !text.contains(where: \.isNewline) else { throw ValueFile.Failure.cannotChange }
            return Array(text.utf8)
        case .json:
            var out: [UInt8] = []
            for byte in text.utf8 {
                switch byte {
                case UInt8(ascii: "\""), UInt8(ascii: "\\"): out += [UInt8(ascii: "\\"), byte]
                case 10: out += Array("\\n".utf8)
                case 13: out += Array("\\r".utf8)
                case 9: out += Array("\\t".utf8)
                case 0..<32: out += Array(String(format: "\\u%04x", byte).utf8)
                default: out.append(byte)
                }
            }
            return out
        case .xml, .base64, .element:
            return Array(text.replacing("&", with: "&amp;").replacing("<", with: "&lt;").replacing(">", with: "&gt;").replacing("\"", with: "&quot;").utf8)
        }
    }
    /// What is meant by what is written.
    func text(_ bytes: [UInt8]) -> String {
        switch self {
        case .bare, .element, .base64: return bytes.text
        case .counted(let isBig):
            let isWide = Coalesced.number(bytes, 0, isBig) < 0, letters = bytes.dropFirst(4)
            guard isWide else { return letters.dropLast().text }
            return String(decoding: stride(from: letters.startIndex, to: letters.endIndex - 2, by: 2).map { UInt16(letters[$0 + (isBig ? 0 : 1)]) << 8 | UInt16(letters[$0 + (isBig ? 1 : 0)]) }, as: UTF16.self)
        case .json:
            guard bytes.contains(UInt8(ascii: "\\")) else { return bytes.text }
            var units: [UInt8] = [], at = 0
            func hex(_ at: Int) -> UInt32? { at + 6 <= bytes.count ? UInt32(bytes[(at + 2)..<(at + 6)].text, radix: 16) : nil }
            while at < bytes.count {
                guard bytes[at] == UInt8(ascii: "\\"), at + 1 < bytes.count else { units.append(bytes[at]); at += 1; continue }
                let next = bytes[at + 1]
                if next == UInt8(ascii: "u"), var code = hex(at) {
                    at += 6
                    if code >> 10 == 0x36, at + 1 < bytes.count, bytes[at] == UInt8(ascii: "\\"), bytes[at + 1] == UInt8(ascii: "u"), let low = hex(at), low >> 10 == 0x37 {
                        code = 0x10000 + (code & 0x3FF) << 10 + low & 0x3FF
                        at += 6
                    }
                    units += Array(String(Character(Unicode.Scalar(code) ?? "\u{FFFD}")).utf8)
                    continue
                }
                units.append(["n": 10, "r": 13, "t": 9, "b": 8, "f": 12][Character(Unicode.Scalar(next))] ?? next)
                at += 2
            }
            return units.text
        case .xml:
            let text = bytes.text
            guard text.contains("&") else { return text }
            return text.replacing(/&(#x[0-9a-fA-F]+|#[0-9]+|[a-z]+);/) { match in
                let name = match.1
                if name.hasPrefix("#") {
                    let code = name.hasPrefix("#x") ? UInt32(name.dropFirst(2), radix: 16) : UInt32(name.dropFirst())
                    return code.flatMap(Unicode.Scalar.init).map { String(Character($0)) } ?? String(match.0)
                }
                return ["amp": "&", "lt": "<", "gt": ">", "quot": "\"", "apos": "'"][String(name)] ?? String(match.0)
            }
        }
    }
    func inner(_ bytes: [UInt8]) -> (data: Data, how: Inner)? {
        if self == .base64 { return Data(base64Encoded: Data(bytes), options: .ignoreUnknownCharacters).map { ($0, .base64) } }
        return fileInside(text(bytes))
    }
}

// MARK: - What the readers find

/// A value, or what has values in it.
fileprivate struct Node {
    var name: String?
    var value: (value: ValueFile.Value, place: Place)?
    var kids: [Node] = []

    static let most = 60_000
    /// These say what the thing around them is.
    fileprivate static let labels = ["name", "title", "displayname", "id", "key", "identifier", "label", "type"]
    private var label: String? {
        let names = kids.filter { $0.value != nil && $0.kids.isEmpty }
        for wanted in Self.labels {
            guard let kid = names.first(where: { $0.name?.lowercased() == wanted }), let text = kid.value?.value.text, !text.isEmpty, text.count <= 40 else { continue }
            return text
        }
        return nil
    }

    func collect(_ path: [String], into entries: inout [ValueFile.Entry]) {
        if let value, entries.count < Self.most { entries.append(.init(path: path, name: name ?? "", value: value.value, place: value.place)) }
        var seen: [String: Int] = [:]
        for (index, kid) in kids.enumerated() {
            // In a list, by what it says of itself, or its number. The second axe is "Axe, 2".
            let own = kid.name ?? kid.label ?? String(index + 1), times = seen[own, default: 0] + 1
            seen[own] = times
            var kid = kid
            kid.name = times > 1 ? "\(own), \(times)" : own
            kid.collect(kid.value != nil ? path : path + [kid.name!], into: &entries)
        }
    }

    /// A value at `place`, or, if there is a file in it, what is in that.
    static func of(_ value: ValueFile.Value?, _ place: Place, in contents: Contents, depth: Int) -> Node? {
        if let (data, _) = contents.data(at: place), let file = ValueFile(data, type: "", depth: depth + 1) {
            var root = Node()
            file.entries.forEach { root.add($0, at: place) }
            return root
        }
        return value.map { Node(value: ($0, place)) }
    }
    private mutating func add(_ entry: ValueFile.Entry, at outer: Place) {
        func put(_ path: ArraySlice<String>, into node: inout Node) {
            guard let first = path.first else { return node.kids.append(Node(name: entry.name, value: (entry.value, .inside(outer, entry.place)))) }
            if node.kids.last?.name != first || node.kids.last?.value != nil { node.kids.append(Node(name: first)) }
            put(path.dropFirst(), into: &node.kids[node.kids.count - 1])
        }
        put(entry.path[...], into: &self)
    }

    /// Without quotes around it, or with them: "500" may well be a number that somebody wrote down as a text.
    static func meaning(_ text: String, isQuoted: Bool) -> ValueFile.Value? {
        if ["true", "false", "yes", "no"].contains(text.lowercased()) { return .flag(["true", "yes"].contains(text.lowercased())) }
        if let number = Int64(text), String(number) == text || !isQuoted { return .whole(number) }
        if text.wholeMatch(of: /-?[0-9]+\.[0-9]+/) != nil || (!isQuoted && text.wholeMatch(of: /[-+]?([0-9]+\.?[0-9]*|\.[0-9]+)([eE][-+]?[0-9]+)?/) != nil),
           let number = Double(text), number.isFinite { return .broken(number) }
        return isQuoted ? .text(text) : nil
    }
}

fileprivate extension UInt8 {
    var isSpace: Bool { self == 32 || (self >= 9 && self <= 13) }
    var isDigit: Bool { self >= 48 && self <= 57 }
    var isLetter: Bool { (self | 32 >= 97 && self | 32 <= 122) || self >= 128 || self == 95 }
}
fileprivate extension Collection<UInt8> {
    var text: String { String(validating: self, as: UTF8.self) ?? String(self.map { Character(Unicode.Scalar($0)) }) }
}

// MARK: - Unreal's settings

/// Coalesced_INT.bin: all of a game's settings files in one. How many, then for each its name, how many parts it has, and for
/// each part its name, how many settings, and those: a name and a value. An older kind has each file as a text.
private enum Coalesced {
    static func number(_ b: [UInt8], _ at: Int, _ isBig: Bool) -> Int {
        guard at >= 0, at + 4 <= b.count else { return 0 }
        let value = (0..<4).reduce(UInt32(0)) { $0 << 8 | UInt32(b[at + (isBig ? $1 : 3 - $1)]) }
        return Int(Int32(bitPattern: value))
    }
    static func node(_ b: [UInt8], depth: Int) -> Node? {
        guard b.count >= 12, b[0] == 0 || b[3] == 0 else { return nil }
        for isBig in [false, true] {
            for isWhole in [false, true] { if let node = read(b, isBig, isWhole, depth) { return node } }
        }
        return nil
    }
    /// nil as soon as anything is not as it has to be, and if anything is left at the end.
    private static func read(_ b: [UInt8], _ isBig: Bool, _ isWhole: Bool, _ depth: Int) -> Node? {
        var at = 0, isWrong = false
        func count(_ least: Int = 0) -> Int {
            let value = number(b, at, isBig)
            guard at + 4 <= b.count, value >= least, value <= 100_000 else { isWrong = true; return 0 }
            at += 4
            return value
        }
        func string() -> Range<Int> {
            let start = at, size = number(b, at, isBig), bytes = size < 0 ? -size * 2 : size, zeros = size < 0 ? 2 : 1
            guard at + 4 <= b.count, bytes <= b.count - at - 4, bytes == 0 || b[(at + 4 + bytes - zeros)..<(at + 4 + bytes)].allSatisfy({ $0 == 0 }) else { isWrong = true; return at..<at }
            at += 4 + bytes
            return start..<at
        }
        let style = Style.counted(isBig: isBig)
        func text(_ range: Range<Int>) -> String { range.count > 4 ? style.text(Array(b[range])) : "" }
        func value(_ range: Range<Int>) -> Node? { range.count > 4 ? Node.of(Node.meaning(text(range), isQuoted: true), .text(range, style), in: .text(b), depth: depth) : nil }
        var root = Node()
        for _ in 0..<count(1) {
            var file = Node(name: text(string()).split(whereSeparator: { "\\/".contains($0) }).last.map(String.init) ?? "")
            guard !isWrong else { return nil }
            if isWhole {
                if let all = value(string()) { file.kids = all.kids }
            } else {
                for _ in 0..<count() {
                    var part = Node(name: text(string()))
                    guard !isWrong else { return nil }
                    for _ in 0..<count() {
                        let name = string(), what = string()
                        guard !isWrong else { return nil }
                        if var one = value(what) { one.name = text(name); part.kids.append(one) }
                    }
                    file.kids.append(part)
                }
            }
            guard !isWrong else { return nil }
            root.kids.append(file)
        }
        return !isWrong && at == b.count ? root : nil
    }
}

// MARK: - JSON

/// Also with comments, and a comma too many: games write those by hand.
private struct JSONText {
    let b: [UInt8], depth: Int
    var at: Int
    var count = 0
    init(_ bytes: [UInt8], _ start: Int, depth: Int) { (b, at, self.depth) = (bytes, start, depth) }

    mutating func all() -> Node? {
        guard let node = value(0) else { return nil }
        skip()
        return b[at...].allSatisfy { $0 == 0 || $0.isSpace } ? node : nil
    }
    private var now: UInt8 { at < b.count ? b[at] : 0 }
    private mutating func skip() {
        while at < b.count {
            if b[at].isSpace { at += 1 } else if b[at] == UInt8(ascii: "/"), at + 1 < b.count, b[at + 1] == UInt8(ascii: "/") {
                while at < b.count, b[at] != 10 { at += 1 }
            } else if b[at] == UInt8(ascii: "/"), at + 1 < b.count, b[at + 1] == UInt8(ascii: "*") {
                at += 2
                while at + 1 < b.count, !(b[at] == UInt8(ascii: "*") && b[at + 1] == UInt8(ascii: "/")) { at += 1 }
                at = min(at + 2, b.count)
            } else { return }
        }
    }
    /// Without its quotes.
    private mutating func string() -> Range<Int>? {
        guard now == UInt8(ascii: "\"") else { return nil }
        let start = at + 1
        at = start
        while at < b.count, b[at] != UInt8(ascii: "\"") { at += b[at] == UInt8(ascii: "\\") ? 2 : 1 }
        guard at < b.count else { return nil }
        at += 1
        return start..<(at - 1)
    }
    private mutating func value(_ level: Int) -> Node? {
        skip()
        count += 1
        guard level < 100, count < 400_000 else { return nil }
        switch now {
        case UInt8(ascii: "{"), UInt8(ascii: "["):
            let isObject = now == UInt8(ascii: "{"), end = UInt8(ascii: isObject ? "}" : "]")
            at += 1
            var node = Node()
            while true {
                skip()
                if now == end { at += 1; return node }
                var name: String?
                if isObject {
                    guard let key = string() else { return nil }
                    name = Style.json.text(Array(b[key]))
                    skip()
                    guard now == UInt8(ascii: ":") else { return nil }
                    at += 1
                }
                guard var kid = value(level + 1) else { return nil }
                kid.name = name
                node.kids.append(kid)
                skip()
                if now == UInt8(ascii: ",") { at += 1 } else if now != end { return nil }
            }
        case UInt8(ascii: "\""):
            guard let range = string() else { return nil }
            return Node.of(Node.meaning(Style.json.text(Array(b[range])), isQuoted: true), .text(range, .json), in: .text(b), depth: depth)
        default:
            let start = at
            while at < b.count, !b[at].isSpace, !",]}/".utf8.contains(b[at]) { at += 1 }
            guard at > start else { return nil }
            let text = b[start..<at].text
            if text == "null" { return Node() }
            return Node.meaning(text, isQuoted: false).map { Node(value: ($0, .text(start..<at, .bare))) }
        }
    }
}

// MARK: - XML

fileprivate struct Element {
    var name: String
    var attributes: [(name: String, range: Range<Int>)] = []
    var children: [Element] = []
    /// From "<" to ">" of the end.
    var whole: Range<Int>
    var inside: Range<Int>?

    /// What stands in it, if that is no other element.
    private func words(in b: [UInt8], isExact: Bool = false) -> Range<Int>? {
        guard children.isEmpty, var range = inside, !range.isEmpty, !b[range].contains(UInt8(ascii: "<")) else { return nil }
        if isExact { return range }
        while let first = range.first, b[first].isSpace { range = (first + 1)..<range.upperBound }
        while let last = range.last, b[last].isSpace { range = range.lowerBound..<last }
        return range.isEmpty ? nil : range
    }
    private static func node(_ range: Range<Int>, _ b: [UInt8], depth: Int) -> Node? {
        Node.of(Node.meaning(Style.xml.text(Array(b[range])), isQuoted: true), .text(range, .xml), in: .text(b), depth: depth)
    }

    /// Any XML: `<weapon id="sword" damage="5"/>`, `<coins>500</coins>`, and Android's `<int name="coins" value="500"/>`.
    func value(in b: [UInt8], depth: Int) -> Node? {
        let label = attributes.first { ["name", "id", "key"].contains($0.name.lowercased()) }
        let named = label.map { Style.xml.text(Array(b[$0.range])) } ?? name
        let others = attributes.filter { $0.range != label?.range && !$0.name.hasPrefix("xmlns") && !$0.name.contains(":") }
        if others.isEmpty || (others.count == 1 && label != nil), children.isEmpty {
            guard let range = words(in: b) ?? others.first?.range, var node = Self.node(range, b, depth: depth) else { return Node(name: named) }
            node.name = named
            return node
        }
        var node = Node(name: named)
        for one in others where !one.range.isEmpty {
            guard var kid = Self.node(one.range, b, depth: depth) else { continue }
            kid.name = one.name
            node.kids.append(kid)
        }
        node.kids += children.compactMap { $0.value(in: b, depth: depth) }
        if let range = words(in: b), var kid = Self.node(range, b, depth: depth) { kid.name = name; node.kids.append(kid) }
        return node
    }

    /// A property list in XML.
    func listValue(in b: [UInt8], depth: Int) -> Node? {
        switch name {
        case "dict":
            var node = Node(), key: String?
            for child in children {
                if child.name == "key" { key = child.words(in: b).map { Style.xml.text(Array(b[$0])) } ?? ""; continue }
                defer { key = nil }
                // An archive as XML shares its values between names, and can only be written by those who know that.
                if key == "$archiver" { return nil }
                guard let key, var kid = child.listValue(in: b, depth: depth) else { continue }
                kid.name = key
                node.kids.append(kid)
            }
            return node
        case "array":
            return Node(kids: children.map { $0.listValue(in: b, depth: depth) ?? Node() })
        case "true", "false":
            return Node(value: (.flag(name == "true"), .text(whole, .element)))
        case "integer", "real", "string":
            guard let range = words(in: b, isExact: name == "string") else { return nil }
            if name == "string" { return Self.node(range, b, depth: depth) }
            let text = b[range].text
            let value: ValueFile.Value? = name == "real" ? Double(text).flatMap { $0.isFinite ? .broken($0) : nil } : Int64(text).map(ValueFile.Value.whole)
            return value.map { Node(value: ($0, .text(range, .xml))) }
        case "data":
            return words(in: b).flatMap { Node.of(nil, .text($0, .base64), in: .text(b), depth: depth) }
        default: return nil
        }
    }
}

private struct XMLText {
    let b: [UInt8]
    var at: Int
    var count = 0
    init(_ bytes: [UInt8], _ start: Int) { (b, at) = (bytes, start) }

    private func has(_ text: String) -> Bool { b[at...].starts(with: text.utf8) }
    private mutating func skip(past text: String) -> Bool {
        let wanted = Array(text.utf8)
        while at + wanted.count <= b.count {
            if b[at] == wanted[0], b[at..<(at + wanted.count)].elementsEqual(wanted) { at += wanted.count; return true }
            at += 1
        }
        return false
    }
    private func isName(_ byte: UInt8) -> Bool { byte.isLetter || byte.isDigit || "-.:".utf8.contains(byte) }
    private mutating func word() -> String {
        let start = at
        while at < b.count, isName(b[at]) { at += 1 }
        return b[start..<at].text
    }
    private mutating func space() { while at < b.count, b[at].isSpace { at += 1 } }

    /// The first element. What comes before it says nothing about values.
    mutating func root() -> Element? {
        while true {
            space()
            if has("<?") { guard skip(past: "?>") else { return nil } }
            else if has("<!--") { guard skip(past: "-->") else { return nil } }
            else if has("<!") { guard skip(past: ">") else { return nil } }   // no game's list has a document type with more in it
            else { return has("<") ? element(0) : nil }
        }
    }
    private mutating func element(_ level: Int) -> Element? {
        let start = at
        count += 1
        guard level < 100, count < 400_000 else { return nil }
        at += 1
        var one = Element(name: word(), whole: start..<start)
        guard !one.name.isEmpty else { return nil }
        while true {
            space()
            if has("/>") { at += 2; one.whole = start..<at; return one }
            if has(">") { at += 1; break }
            let name = word()
            space()
            guard !name.isEmpty, has("=") else { return nil }
            at += 1
            space()
            guard at < b.count, b[at] == UInt8(ascii: "\"") || b[at] == UInt8(ascii: "'"), let end = b[(at + 1)...].firstIndex(of: b[at]) else { return nil }
            one.attributes.append((name, (at + 1)..<end))
            at = end + 1
        }
        let inside = at
        while at < b.count {
            guard b[at] == UInt8(ascii: "<") else { at += 1; continue }
            if has("<!--") { guard skip(past: "-->") else { return nil } }
            else if has("<![CDATA[") { guard skip(past: "]]>") else { return nil } }
            else if has("</") {
                one.inside = inside..<at
                guard skip(past: ">") else { return nil }
                one.whole = start..<at
                return one
            } else {
                guard let child = element(level + 1) else { return nil }
                one.children.append(child)
            }
        }
        return nil
    }
}

// MARK: - Tables

/// A .csv: a line of names, then one thing in each line, with its own name in front.
private struct Table {
    let b: [UInt8], start: Int, comma: UInt8
    init(_ bytes: [UInt8], _ start: Int, type: String) {
        (b, self.start) = (bytes, start)
        let line = bytes[start...].prefix { $0 != 10 && $0 != 13 }
        comma = ([UInt8(ascii: ","), UInt8(ascii: ";"), 9]).max { one, two in line.count { $0 == one } < line.count { $0 == two } }!
    }

    func node() -> Node? {
        var rows = self.rows()
        guard rows.count > 1, rows[0].count > 1 else { return nil }
        func text(_ cell: Cell) -> String { (cell.isQuoted ? b[cell.range].text.replacing("\"\"", with: "\"") : b[cell.range].text).trimmingCharacters(in: .whitespaces) }
        let names = rows.removeFirst().map(text)
        guard names.contains(where: { Double($0) == nil && !$0.isEmpty }) else { return nil }
        // Some say in the second line what kind each column is.
        let kinds: Set = ["", "string", "int", "integer", "float", "double", "bool", "boolean", "number"]
        if rows[0].allSatisfy({ kinds.contains(text($0).lowercased()) }) { rows.removeFirst() }
        // What a line is called: mostly the first of it, but a name says more than a number.
        let called = Node.labels.prefix(3).lazy.compactMap { label in names.firstIndex { $0.lowercased() == label } }.first ?? 0
        var root = Node(), last = ""
        for row in rows where row.count > 1 {
            // Without a name it is the next step of the one above.
            let own = called < row.count ? text(row[called]) : ""
            if !own.isEmpty { last = own }
            var node = Node(name: last.isEmpty ? nil : last)
            for (index, cell) in row.enumerated() where index < names.count && !cell.range.isEmpty && (index != 0 || called != 0) {
                guard let value = Node.meaning(text(cell), isQuoted: true), !cell.isQuoted || !b[cell.range].contains(UInt8(ascii: "\"")) else { continue }
                node.kids.append(Node(name: names[index].isEmpty ? String(index + 1) : names[index], value: (value, .text(cell.range, .bare))))
            }
            root.kids.append(node)
        }
        return root
    }

    private struct Cell { var range: Range<Int>, isQuoted = false }
    private func rows() -> [[Cell]] {
        var rows: [[Cell]] = [], row: [Cell] = [], at = start
        while at < b.count, rows.count < 20_000 {
            var cell: Cell
            if b[at] == UInt8(ascii: "\"") {
                let from = at + 1
                at = from
                while at < b.count, b[at] != UInt8(ascii: "\"") || (at + 1 < b.count && b[at + 1] == UInt8(ascii: "\"")) { at += b[at] == UInt8(ascii: "\"") ? 2 : 1 }
                cell = Cell(range: from..<min(at, b.count), isQuoted: true)
                at = min(at + 1, b.count)
                while at < b.count, b[at] != comma, b[at] != 10, b[at] != 13 { at += 1 }
            } else {
                var from = at
                while at < b.count, b[at] != comma, b[at] != 10, b[at] != 13 { at += 1 }
                var end = at
                while from < end, b[from] == 32 { from += 1 }
                while end > from, b[end - 1] == 32 { end -= 1 }
                cell = Cell(range: from..<end)
            }
            row.append(cell)
            guard at < b.count else { break }
            let isEnd = b[at] != comma
            at += 1
            if isEnd {
                if at < b.count, b[at] == 10, b[at - 1] == 13 { at += 1 }
                rows.append(row)
                row = []
            }
        }
        if !row.isEmpty { rows.append(row) }
        return rows
    }
}

// MARK: - Any other text

/// "name = value" and "name: value", several in a line too, with [sections] and Lua's tables around them.
private struct Pairs {
    let b: [UInt8], keepsText: Bool
    var at: Int
    init(_ bytes: [UInt8], _ start: Int, keepsText: Bool) { (b, at, self.keepsText) = (bytes, start, keepsText) }

    private func isKey(_ byte: UInt8) -> Bool { byte.isLetter || byte.isDigit || "-.$".utf8.contains(byte) }

    mutating func all() -> Node? {
        // What is open: the outermost, the [section], and the tables in it.
        var open = [Node()], ends: [UInt8] = [], found = 0
        func close(to depth: Int, _ open: inout [Node]) {
            while open.count > max(depth, 1) { _ = ends.popLast(); let last = open.removeLast(); if !last.kids.isEmpty { open[open.count - 1].kids.append(last) } }
        }
        var isLineStart = true, sections = 0
        let first = b[at...].firstIndex { !$0.isSpace }
        while at < b.count, found < Node.most {
            let c = b[at]
            if c == 10 || c == 13 { isLineStart = true; at += 1; continue }
            if c.isSpace { at += 1; continue }
            // Comments
            if c == UInt8(ascii: "#") || (isLineStart && c == UInt8(ascii: ";")) || (at + 1 < b.count && c == b[at + 1] && (c == UInt8(ascii: "/") || (c == UInt8(ascii: "-") && isLineStart))) { line(); continue }
            if isLineStart, c == UInt8(ascii: "["), let end = b[at...].prefix(200).firstIndex(where: { $0 == UInt8(ascii: "]") || $0 == 10 }), b[end] != 10, open.count <= 1 + sections {
                close(to: 1, &open)
                open.append(Node(name: b[(at + 1)..<end].text))
                ends.append(0)
                sections = 1
                at = end + 1
                continue
            }
            isLineStart = false
            // Round ones only behind a name, or in others: "Gravity=(X=0,Z=-520)". Anywhere else they are a call, or an aside.
            let isRound = c == UInt8(ascii: "("), isFirst = at == first
            if c == UInt8(ascii: "{") || (isRound && (isFirst || ends.last == UInt8(ascii: ")"))) { open.append(Node()); ends.append(isRound ? UInt8(ascii: ")") : UInt8(ascii: "}")); at += 1; guard open.count < 60 else { return nil }; continue }
            if c == UInt8(ascii: "}") || (c == UInt8(ascii: ")") && ends.last == c) { if open.count > 1 + sections { close(to: open.count - 1, &open) }; at += 1; continue }
            guard let key = key() else { continue }
            if at < b.count, b[at] == UInt8(ascii: "{") || b[at] == UInt8(ascii: "(") { open.append(Node(name: key)); ends.append(b[at] == UInt8(ascii: "(") ? UInt8(ascii: ")") : UInt8(ascii: "}")); at += 1; guard open.count < 60 else { return nil }; continue }
            guard let (range, isQuoted) = value() else { continue }
            let style: Style = isQuoted ? .json : .bare
            guard let value = Node.meaning(style.text(Array(b[range])), isQuoted: isQuoted || keepsText) else { continue }
            if case .text = value, !keepsText { continue }
            open[open.count - 1].kids.append(Node(name: key, value: (value, .text(range, style))))
            found += 1
        }
        close(to: 1, &open)
        var root = open[0]
        while root.kids.count == 1, root.kids[0].name == nil { root = root.kids[0] }   // brackets around all of it
        return found > 0 ? root : nil
    }
    private mutating func line() { while at < b.count, b[at] != 10, b[at] != 13 { at += 1 } }

    /// The next name with "=" or ":" behind it, or nil and further on.
    private mutating func key() -> String? {
        let quote = b[at] == UInt8(ascii: "\"") || b[at] == UInt8(ascii: "'") ? b[at] : nil
        if quote == nil, !isKey(b[at]) { at += 1; return nil }
        let start = quote == nil ? at : at + 1
        at = start
        if let quote {
            while at < b.count, b[at] != quote, b[at] != 10 { at += 1 }
        } else {
            // A space belongs to it if more of the name follows: "sound volume = 5".
            while at < b.count, isKey(b[at]) || (b[at] == 32 && at + 1 < b.count && isKey(b[at + 1])) { at += 1 }
        }
        let name = b[start..<min(at, b.count)].text
        if quote != nil, at < b.count { at += 1 }
        while at < b.count, b[at] == 32 || b[at] == 9 { at += 1 }
        // ["name"] = 5
        if quote != nil, at < b.count, b[at] == UInt8(ascii: "]") { at += 1; while at < b.count, b[at] == 32 { at += 1 } }
        guard at < b.count, b[at] == UInt8(ascii: "=") || b[at] == UInt8(ascii: ":"), !name.isEmpty else { return nil }
        at += 1
        if b[at - 1] == UInt8(ascii: ":"), at < b.count, b[at].isDigit, b[at - 2].isDigit { return nil }   // a time of day
        if at < b.count, b[at] == UInt8(ascii: "=") { at += 1; return nil }   // a question, not a value
        while at < b.count, b[at] == 32 || b[at] == 9 { at += 1 }
        return name
    }
    private mutating func value() -> (Range<Int>, isQuoted: Bool)? {
        guard at < b.count, b[at] != 10, b[at] != 13 else { return nil }
        if b[at] == UInt8(ascii: "\"") || b[at] == UInt8(ascii: "'") {
            let quote = b[at], start = at + 1
            at = start
            while at < b.count, b[at] != quote, b[at] != 10 { at += b[at] == UInt8(ascii: "\\") ? 2 : 1 }
            guard at < b.count, b[at] == quote else { at = min(at, b.count); return nil }
            at += 1
            return (start..<(at - 1), quote == UInt8(ascii: "\""))
        }
        let start = at
        while at < b.count, !",;&{}()#\n\r\0".utf8.contains(b[at]) { at += 1 }
        var end = at
        while end > start, b[end - 1].isSpace { end -= 1 }
        // "5.0f", "5 -- comment", "5 // comment"
        let head = b[start..<end]
        if let first = head.first, first.isDigit || first == UInt8(ascii: "-") || first == UInt8(ascii: ".") {
            let digits = head.prefix { $0.isDigit || "-+.eE".utf8.contains($0) }, rest = head.dropFirst(digits.count)
            if !rest.isEmpty, rest.first!.isSpace || rest.elementsEqual("f".utf8) || rest.starts(with: "//".utf8) { return (start..<digits.endIndex, false) }
        } else if let space = head.firstIndex(where: \.isSpace), ["true", "false"].contains(head[..<space].text.lowercased()) { return (start..<space, false) }
        return start < end ? (start..<end, false) : nil
    }
}

// MARK: - Binary property lists

/// All objects of one, as they are in the file. Apple's own reader would do, but its writer can't be told to leave things
/// alone, and the references of an archive (UID) are private to it.
fileprivate struct BinaryList: Sendable {
    enum Object: Sendable { case leaf([UInt8]), holder(kind: UInt8, refs: [Int]) }
    var objects: [Object] = []
    var top = 0
    /// Of an archive, the list that everything else counts in.
    private var archived: Int?
    /// What two names lead to, as some tools write equal lists only once: a change under one name would change the other too.
    /// Not in an archive: there it is one thing for the game as well, the sword in the chest and in the hand.
    private var shared: Set<Int> = []

    init?(_ b: [UInt8]) {
        func number(_ at: Int, _ size: Int) -> Int? {
            guard size > 0, size <= 8, at >= 0, at + size <= b.count else { return nil }
            return Int(exactly: b[at..<(at + size)].reduce(UInt64(0)) { $0 << 8 | UInt64($1) })
        }
        guard b.count >= 40, let count = number(b.count - 24, 8), let top = number(b.count - 16, 8), let table = number(b.count - 8, 8) else { return nil }
        let offsetSize = Int(b[b.count - 26]), refSize = Int(b[b.count - 25])
        guard count > 0, count <= b.count, top < count, offsetSize > 0, refSize > 0, table <= b.count - 32, count <= (b.count - 32 - table) / offsetSize else { return nil }
        // Each object has its own bytes in the file, so that all of them together are never more than it has. Damaged ones can
        // name the same place over and over.
        var room = table
        objects.reserveCapacity(count)
        for index in 0..<count {
            guard let at = number(table + index * offsetSize, offsetSize), at < table else { return nil }
            let kind = b[at] >> 4
            var size = Int(b[at] & 15), body = at + 1
            if [4, 5, 6, 10, 11, 12, 13].contains(kind), size == 15 {
                guard body < table, b[body] >> 4 == 1, let long = number(body + 1, 1 << Int(b[body] & 15)) else { return nil }
                (size, body) = (long, body + 1 + 1 << Int(b[body] & 15))
            }
            guard size <= b.count else { return nil }
            let bytes: Int
            switch kind {
            case 0: bytes = 0
            case 1, 2: guard size <= 4 else { return nil }; bytes = 1 << size
            case 3: bytes = 8
            case 4, 5: bytes = size
            case 6: bytes = size * 2
            case 8: bytes = size + 1
            case 10, 11, 12, 13:
                let slots = kind == 13 ? size * 2 : size
                room -= slots * refSize + 1
                guard room >= 0 else { return nil }
                let refs = (0..<slots).map { number(body + $0 * refSize, refSize) ?? count }
                guard refs.allSatisfy({ $0 < count }) else { return nil }
                objects.append(.holder(kind: kind, refs: refs))
                continue
            default: return nil
            }
            room -= body - at + bytes
            guard body + bytes <= table, room >= 0 else { return nil }
            objects.append(.leaf(Array(b[at..<(body + bytes)])))
        }
        self.top = top
        if case .holder(13, _) = objects[top], self["$archiver", in: top] != nil, let list = self["$objects", in: top], case .holder(10, _) = objects[list] { archived = list }
        if archived == nil { shared = sharedHolders() }
    }
    private func sharedHolders() -> Set<Int> {
        func holders(in index: Int) -> [Int] {
            guard case .holder(let kind, let refs) = objects[index] else { return [] }
            return refs.dropFirst(kind == 13 ? refs.count / 2 : 0).filter { if case .holder = objects[$0] { true } else { false } }
        }
        var seen: Set = [top], open = [top], shared: Set<Int> = []
        while let next = open.popLast() { for one in holders(in: next) { if seen.insert(one).inserted { open.append(one) } else { shared.insert(one) } } }
        open = Array(shared)
        while let next = open.popLast() { for one in holders(in: next) where shared.insert(one).inserted { open.append(one) } }
        return shared
    }

    func written() -> [UInt8] {
        func bytes(_ number: Int, _ size: Int) -> [UInt8] { (0..<size).reversed().map { UInt8(truncatingIfNeeded: number >> ($0 * 8)) } }
        func size(_ most: Int) -> Int { most < 1 << 8 ? 1 : most < 1 << 16 ? 2 : most < 1 << 32 ? 4 : 8 }
        var out = Array("bplist00".utf8), offsets: [Int] = []
        let refSize = size(objects.count)
        for object in objects {
            offsets.append(out.count)
            switch object {
            case .leaf(let bytes): out += bytes
            case .holder(let kind, let refs):
                out += Self.head(kind, kind == 13 ? refs.count / 2 : refs.count)
                for ref in refs { out += bytes(ref, refSize) }
            }
        }
        let table = out.count, offsetSize = size(table)
        for offset in offsets { out += bytes(offset, offsetSize) }
        return out + [0, 0, 0, 0, 0, 0, UInt8(offsetSize), UInt8(refSize)] + bytes(objects.count, 8) + bytes(top, 8) + bytes(table, 8)
    }
    private static func head(_ kind: UInt8, _ count: Int) -> [UInt8] { count < 15 ? [kind << 4 | UInt8(count)] : [kind << 4 | 15] + whole(Int64(count)) }
    private static func whole(_ number: Int64) -> [UInt8] {
        let size = number < 0 ? 3 : number < 1 << 8 ? 0 : number < 1 << 16 ? 1 : number < 1 << 32 ? 2 : 3
        return [0x10 | UInt8(size)] + (0..<(1 << size)).reversed().map { UInt8(truncatingIfNeeded: number >> (Int64($0) * 8)) }
    }

    // MARK: Read

    private func text(_ index: Int) -> String? {
        guard case .leaf(let b) = objects[index], [5, 6].contains(b[0] >> 4) else { return nil }
        let body = body(b)
        if b[0] >> 4 == 5 { return body.text }
        return String(decoding: stride(from: body.startIndex, to: body.endIndex - 1, by: 2).map { UInt16(body[$0]) << 8 | UInt16(body[$0 + 1]) }, as: UTF16.self)
    }
    private func body(_ b: [UInt8]) -> ArraySlice<UInt8> { b[(b[0] & 15 == 15 && b[0] >> 4 >= 4 ? 2 + 1 << Int(b[1] & 15) : 1)...] }
    private func uid(_ index: Int) -> Int? {
        guard case .leaf(let b) = objects[index], b[0] >> 4 == 8, b.count <= 8 else { return nil }
        return b.dropFirst().reduce(0) { $0 << 8 | Int($1) }
    }
    private func value(_ index: Int) -> ValueFile.Value? {
        guard case .leaf(let b) = objects[index] else { return nil }
        func bits() -> UInt64 { b.dropFirst().suffix(8).reduce(0) { $0 << 8 | UInt64($1) } }
        switch b[0] >> 4 {
        case 0: return b[0] == 8 ? .flag(false) : b[0] == 9 ? .flag(true) : nil
        case 1: return b.count == 17 && b[1..<9].contains(where: { $0 != 0 }) ? nil : b.count == 17 && b[9] > 127 ? nil : .whole(Int64(bitPattern: bits()))
        case 2:
            let number = b.count == 5 ? Double(Float(bitPattern: UInt32(bits()))) : b.count == 9 ? Double(bitPattern: bits()) : .nan
            // What was a Float reads as people wrote it: 0.1, not 0.10000000149.
            return number.isFinite ? .broken(b.count == 5 ? Double(String(Float(number))) ?? number : number) : nil
        case 5, 6: return text(index).flatMap { Node.meaning($0, isQuoted: true) }
        default: return nil
        }
    }
    private func object(_ holder: Int, _ slot: Int) -> Int? {
        if holder < 0 { return top }
        guard holder < objects.count, case .holder(_, let refs) = objects[holder], slot < refs.count else { return nil }
        return refs[slot]
    }
    /// What an archive's reference leads to.
    private func led(_ index: Int) -> Int {
        guard let archived, let uid = uid(index), case .holder(_, let all) = objects[archived], uid < all.count else { return index }
        return all[uid]
    }
    private subscript(name: String, in index: Int) -> Int? {
        guard case .holder(13, let refs) = objects[index] else { return nil }
        return (0..<(refs.count / 2)).first { text(refs[$0]) == name }.map { refs[refs.count / 2 + $0] }
    }
    func inner(_ holder: Int, _ slot: Int) -> (data: Data, how: Inner)? {
        guard let index = object(holder, slot).map(led), case .leaf(let b) = objects[index] else { return nil }
        if b[0] >> 4 == 4 { return (Data(body(b)), .data) }
        return text(index).flatMap(fileInside)
    }

    func node(depth: Int) -> Node? {
        var busy: Set<Int> = [], count = 0
        if archived != nil, let top = self["$top", in: top], case .holder(_, let refs) = objects[top] {
            let all = (0..<(refs.count / 2)).compactMap { index -> Node? in
                var node = node(top, refs.count / 2 + index, depth, &busy, &count)
                node?.name = text(refs[index])
                return node
            }
            // There is mostly one, called "root", which says nothing.
            return all.count == 1 && all[0].value == nil ? Node(kids: all[0].kids) : Node(kids: all)
        }
        return node(-1, 0, depth, &busy, &count)
    }
    private func node(_ holder: Int, _ slot: Int, _ depth: Int, _ busy: inout Set<Int>, _ count: inout Int) -> Node? {
        guard let index = object(holder, slot).map(led), busy.count < 100, count < Node.most * 4 else { return nil }
        count += 1
        guard case .holder(let kind, let refs) = objects[index] else { return Node.of(value(index), .object(holder: holder, slot: slot), in: .list(self), depth: depth) }
        guard busy.insert(index).inserted else { return nil }   // it leads back to itself
        defer { busy.remove(index) }
        guard kind == 13 else { return Node(kids: refs.indices.map { node(index, $0, depth, &busy, &count) ?? Node() }) }
        let half = refs.count / 2
        if archived != nil {
            // Apple's own classes, by what they hold.
            if let list = self["NS.objects", in: index], case .holder(_, let values) = objects[list] {
                var names: [String?] = []
                if let keys = self["NS.keys", in: index], case .holder(_, let all) = objects[keys] { names = all.map { let key = led($0); return text(key) ?? value(key)?.text } }
                return Node(kids: values.indices.map { place in
                    var kid = node(list, place, depth, &busy, &count) ?? Node()
                    if place < names.count { kid.name = names[place] }
                    return kid
                })
            }
            for name in ["NS.string", "NS.data"] {
                if let place = (0..<half).first(where: { text(refs[$0]) == name }) { return node(index, half + place, depth, &busy, &count) }
            }
        }
        return Node(kids: (0..<half).compactMap { place in
            guard let name = text(refs[place]), archived == nil || !name.hasPrefix("$"), var kid = node(index, half + place, depth, &busy, &count) else { return nil }
            kid.name = name
            return kid
        })
    }

    // MARK: Change

    mutating func put(_ new: New, at place: Place) throws {
        guard case .object(let holder, let slot) = place, !shared.contains(holder), let old = object(holder, slot), case .leaf(let was) = objects[led(old)] else { throw ValueFile.Failure.cannotChange }
        let leaf: [UInt8]
        switch new {
        case .data(let data, .data): leaf = Self.head(4, data.count) + data
        case .data(let data, let how): leaf = Self.string(try words(of: data, how))
        case .value(let value):
            if [5, 6].contains(was[0] >> 4) {
                let words = text(led(old)) ?? ""
                leaf = Self.string(try Style.bare.bytes(new, instead: Array(words.utf8)).text)
            } else {
                switch value {
                case .flag(let isOn): leaf = [isOn ? 9 : 8]
                case .whole(let number): leaf = Self.whole(number)
                case .broken(let number):
                    let bits = was.count == 5 ? UInt64(Float(number).bitPattern) : number.bitPattern, size = was.count == 5 ? 4 : 8
                    leaf = [size == 4 ? 0x22 : 0x23] + (0..<size).reversed().map { UInt8(truncatingIfNeeded: bits >> (UInt64($0) * 8)) }
                case .text(let text): leaf = Self.string(text)
                }
            }
        }
        // Two names can lead to one object, as equal values are only written once. So this name gets a new one.
        objects.append(.leaf(leaf))
        var made = objects.count - 1
        if let archived, uid(old) != nil, case .holder(let kind, var all) = objects[archived] {
            all.append(made)
            objects[archived] = .holder(kind: kind, refs: all)
            let number = Self.whole(Int64(all.count - 1)).dropFirst()
            objects.append(.leaf([0x80 | UInt8(number.count - 1)] + number))
            made = objects.count - 1
        }
        if holder < 0 { top = made; return }
        guard case .holder(let kind, var refs) = objects[holder] else { throw ValueFile.Failure.cannotChange }
        refs[slot] = made
        objects[holder] = .holder(kind: kind, refs: refs)
    }
    private static func string(_ text: String) -> [UInt8] {
        if text.utf8.allSatisfy({ $0 < 128 }) { return head(5, text.utf8.count) + Array(text.utf8) }
        let units = Array(text.utf16)
        return head(6, units.count) + units.flatMap { [UInt8($0 >> 8), UInt8($0 & 255)] }
    }
}
