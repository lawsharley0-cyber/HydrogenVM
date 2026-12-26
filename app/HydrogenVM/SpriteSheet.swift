import Foundation

/// One figure on a sheet. `width` and `height` are those of its place there: for a figure that lies on its side, the
/// upright figure's height and width.
struct Figure: Hashable, Sendable {
    /// Which way it was turned to lie there.
    enum Turn: Int, Sendable { case none = 0, clockwise = 1, counterclockwise = -1 }
    var name: String
    var x: Int, y: Int, width: Int, height: Int
    var turn = Turn.none

    /// From the size of the upright figure, as most lists have it.
    static func upright(_ name: String, _ x: Int, _ y: Int, _ width: Int, _ height: Int, _ turn: Turn) -> Figure {
        turn == .none ? Figure(name: name, x: x, y: y, width: width, height: height)
                      : Figure(name: name, x: x, y: y, width: height, height: width, turn: turn)
    }
}

/// Games put many small pictures on one large one, with a list beside it that says what lies where. This reads the lists
/// of the tools that games of that time were made with: Cocos2D and Zwoptex (.plist), TexturePacker (.json), Starling and
/// Sparrow (.xml), libGDX and Spine (.atlas) and Rovio's own (.dat).
struct SpriteSheet: Equatable, Sendable {
    /// The picture that the list names. nil: the one with the list's own name.
    var picture: String?
    var figures: [Figure]

    static let kinds: Set<String> = ["plist", "json", "xml", "atlas", "txt", "dat"]
    static let maxFigures = 20_000

    /// The sheets in a list, or none when the file is something else. `kind`: its extension, in lower case.
    static func read(_ data: Data, kind: String) -> [SpriteSheet] {
        let sheets: [SpriteSheet] = switch kind {
        case "plist": plist(data)
        case "json": json(data)
        case "xml": xml(data)
        case "atlas", "txt": atlas(data)
        case "dat": rovio(data)
        default: []
        }
        return sheets.compactMap { sheet in
            var sheet = sheet
            sheet.figures = Array(sheet.figures.lazy.filter { one in
                let sides = 1...PictureHead.longest, places = 0...PictureHead.longest
                return places.contains(one.x) && places.contains(one.y) && sides.contains(one.width) && sides.contains(one.height) && !one.name.isEmpty
            }.prefix(maxFigures))
            return sheet.figures.isEmpty ? nil : sheet
        }
    }

    private static func number(_ value: Any?) -> Int? {
        if let value = value as? NSNumber { return Int(exactly: value.doubleValue.rounded()) }
        if let value = value as? String { return Double(value.trimmingCharacters(in: .whitespaces)).flatMap { Int(exactly: $0.rounded()) } }
        return nil
    }
    private static func yes(_ value: Any?) -> Bool {
        (value as? NSNumber)?.boolValue ?? ["true", "yes", "1"].contains((value as? String)?.lowercased() ?? "")
    }
    /// "{{2, 3}, {40, 50}}"
    private static func numbers(_ text: Any?) -> [Int] {
        (text as? String)?.split(whereSeparator: { "{}, ".contains($0) }).compactMap { number(String($0)) } ?? []
    }

    // MARK: Cocos2D, versions 0 to 3

    private static func plist(_ data: Data) -> [SpriteSheet] {
        guard data.range(of: Data("frames".utf8)) != nil,
              let list = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
              let frames = list["frames"] as? [String: Any] else { return [] }
        let about = list["metadata"] as? [String: Any]
        let texture = list["texture"] as? [String: Any]
        let picture = [about?["realTextureFileName"], about?["textureFileName"], texture?["textureFileName"]].compactMap { $0 as? String }.first
        let figures = frames.compactMap { name, value -> Figure? in
            guard let one = value as? [String: Any] else { return nil }
            let turn: Figure.Turn = yes(one["rotated"]) || yes(one["textureRotated"]) ? .clockwise : .none
            let place = numbers(one["frame"] ?? one["textureRect"])
            if place.count == 4 { return .upright(name, place[0], place[1], place[2], place[3], turn) }
            guard let x = number(one["x"]), let y = number(one["y"]), let width = number(one["width"]), let height = number(one["height"]) else { return nil }
            return .upright(name, x, y, width, height, .none)
        }
        return [SpriteSheet(picture: picture, figures: figures.sorted { $0.name < $1.name })]
    }

    // MARK: TexturePacker's JSON: a list or a table, for one picture or several

    private static func json(_ data: Data) -> [SpriteSheet] {
        guard data.range(of: Data("\"frame\"".utf8)) != nil, let all = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return [] }
        func figure(_ name: String?, _ value: Any) -> Figure? {
            guard let one = value as? [String: Any], let place = one["frame"] as? [String: Any], let name = name ?? one["filename"] as? String,
                  let x = number(place["x"]), let y = number(place["y"]), let width = number(place["w"]), let height = number(place["h"]) else { return nil }
            return .upright(name, x, y, width, height, yes(one["rotated"]) ? .clockwise : .none)
        }
        func sheet(_ one: [String: Any], _ picture: Any?) -> SpriteSheet {
            let figures = (one["frames"] as? [Any])?.compactMap { figure(nil, $0) }
                ?? (one["frames"] as? [String: Any])?.compactMap { figure($0, $1) }.sorted { $0.name < $1.name } ?? []
            return SpriteSheet(picture: picture as? String, figures: figures)
        }
        if let several = all["textures"] as? [[String: Any]] { return several.map { sheet($0, $0["image"]) } }
        return [sheet(all, (all["meta"] as? [String: Any])?["image"])]
    }

    // MARK: Starling's and Sparrow's XML. The size is that of the place.

    private static func xml(_ data: Data) -> [SpriteSheet] {
        guard data.range(of: Data("<TextureAtlas".utf8)) != nil else { return [] }
        let text = String(decoding: data, as: UTF8.self)
        /// The attributes of every <tag …>.
        func tags(_ tag: String) -> [[String: String]] {
            text.components(separatedBy: "<" + tag).dropFirst().compactMap { rest in
                guard rest.first?.isWhitespace == true else { return nil }
                var found: [String: String] = [:], rest = rest[...]
                while let equals = rest.firstIndex(where: { $0 == "=" || $0 == ">" }), rest[equals] == "=" {
                    let key = rest[..<equals].trimmingCharacters(in: .whitespacesAndNewlines)
                    guard let open = rest[equals...].firstIndex(where: { $0 == "\"" || $0 == "'" }),
                          let close = rest[rest.index(after: open)...].firstIndex(of: rest[open]) else { break }
                    found[key] = String(rest[rest.index(after: open)..<close]).replacingOccurrences(of: "&quot;", with: "\"")
                        .replacingOccurrences(of: "&apos;", with: "'").replacingOccurrences(of: "&lt;", with: "<")
                        .replacingOccurrences(of: "&gt;", with: ">").replacingOccurrences(of: "&amp;", with: "&")
                    rest = rest[rest.index(after: close)...]
                }
                return found
            }
        }
        let figures = tags("SubTexture").compactMap { one -> Figure? in
            guard let name = one["name"], let x = number(one["x"]), let y = number(one["y"]),
                  let width = number(one["width"]), let height = number(one["height"]) else { return nil }
            return Figure(name: name, x: x, y: y, width: width, height: height, turn: yes(one["rotated"]) ? .clockwise : .none)
        }
        return [SpriteSheet(picture: tags("TextureAtlas").first?["imagePath"], figures: figures)]
    }

    // MARK: libGDX and Spine: lines of text, with several pictures one after the other. They turn figures the other way.

    private static func atlas(_ data: Data) -> [SpriteSheet] {
        guard data.range(of: Data("xy:".utf8)) != nil || data.range(of: Data("bounds:".utf8)) != nil else { return [] }
        var sheets: [SpriteSheet] = [], name: String?, values: [String: [String]] = [:], startsSheet = true
        func finish() {
            defer { name = nil; values = [:] }
            guard let name, !sheets.isEmpty else { return }
            let bounds = (values["bounds"] ?? []).compactMap(number)
            let at = (values["xy"] ?? []).compactMap(number), size = (values["size"] ?? []).compactMap(number)
            let place = bounds.count == 4 ? bounds : at + size
            guard place.count == 4 else { return }
            let turn: Figure.Turn = switch values["rotate"]?.first { case "true", "90": .counterclockwise; case "270": .clockwise; default: .none }
            let index = number(values["index"]?.first).flatMap { $0 >= 0 ? "_\($0)" : nil } ?? ""
            sheets[sheets.count - 1].figures.append(.upright(name + index, place[0], place[1], place[2], place[3], turn))
        }
        for line in String(decoding: data, as: UTF8.self).split(omittingEmptySubsequences: false, whereSeparator: \.isNewline) {
            let text = line.trimmingCharacters(in: .whitespaces)
            if text.isEmpty { finish(); startsSheet = true; continue }
            if startsSheet { sheets.append(SpriteSheet(picture: text, figures: [])); startsSheet = false; continue }
            if let colon = text.firstIndex(of: ":") {
                values[String(text[..<colon])] = text[text.index(after: colon)...].split(separator: ",").map { $0.trimmingCharacters(in: .whitespaces) }
            } else {
                finish()
                name = text
                values = [:]
            }
        }
        finish()
        return sheets
    }

    // MARK: Rovio's: the picture's name, how many figures, and for each its name, place, size and middle. Big-endian.

    private static func rovio(_ data: Data) -> [SpriteSheet] {
        let bytes = [UInt8](data)
        var at = 0
        func number() -> Int? {
            guard at + 2 <= bytes.count else { return nil }
            defer { at += 2 }
            return Int(bytes[at]) << 8 | Int(bytes[at + 1])
        }
        func text() -> String? {
            guard let length = number(), (1...200).contains(length), at + length <= bytes.count else { return nil }
            defer { at += length }
            let letters = bytes[at..<at + length]
            return letters.allSatisfy { $0 >= 0x20 && $0 < 0x7F } ? String(decoding: letters, as: UTF8.self) : nil
        }
        guard let picture = text(), GameMuseum.pictureKinds.contains((picture as NSString).pathExtension.lowercased()), let count = number() else { return [] }
        var figures: [Figure] = []
        for _ in 0..<count {
            guard let name = text(), let x = number(), let y = number(), let width = number(), let height = number(), number() != nil, number() != nil
            else { return [] }   // the letters of a font, which have no names, are laid out another way
            figures.append(Figure(name: name, x: x, y: y, width: width, height: height))
        }
        return [SpriteSheet(picture: picture, figures: figures)]
    }
}
