import Foundation

// "Rule hunter", "When this, then that" and "Worlds that connect": what the player asked a game to do besides what it does by
// itself. Nothing of the game is in it, and no program: numbers, names and choices. No UI here:
// tools/tests/swift/PlayRuleTests.swift tests it.

/// A line of the game that changes a number, found by the rule hunter, and what the player wants it to do.
struct GameRule: Codable, Equatable, Identifiable, Sendable {
    /// Where it is, for the engine (runtime/NumberRule.hpp). It fits one version of the game only.
    struct Line: Codable, Hashable, Sendable {
        var program: String
        var line: Int
        /// What stands around it, as 16 digits: another version has something else there.
        var code: String
        var skip: Int, size: Int
        var fraction: Bool
        var scale: Double, most: Double
    }
    enum Way: Int, Codable, CaseIterable, Sendable { case down = -1, both = 0, up = 1 }
    enum Does: Codable, Hashable, Sendable {
        /// As the game wants. The app is only told.
        case nothing
        case times(Double)
        case exactly(Double)
    }
    var id: Int
    var name: String
    var isOn = true
    var line: Line
    var way = Way.down
    var does = Does.nothing

    static let factors = [0, 0.5, 2, 5, 10.0]

    var dictionary: [String: Any] {
        let (kind, amount): (Int, Double) = switch isOn ? does : .nothing { case .nothing: (0, 1); case .times(let much): (1, much); case .exactly(let much): (2, much) }
        return ["id": id, "program": line.program, "line": line.line, "code": line.code, "skip": line.skip, "size": line.size, "fraction": line.fraction,
                "scale": line.scale, "most": line.most, "way": way.rawValue, "does": kind, "amount": amount]
    }
    /// "Health goes down half as fast"
    var text: String {
        let verb = switch way { case .down: "goes down"; case .up: "goes up"; case .both: "changes" }
        return switch does {
        case .nothing: "\(name) \(verb) as the game wants"
        case .times(0): "\(name) never \(verb)"
        case .times(0.5): "\(name) \(verb) half as much"
        case .times(let much): "\(name) \(verb) \(Self.short(much))\u{00D7} as much"
        case .exactly(let much): "\(name) \(verb) by \(Self.short(much)) each time"
        }
    }
    static func short(_ number: Double) -> String { number.formatted(.number.grouping(.never).precision(.fractionLength(0...2)).locale(Locale(identifier: "en_US"))) }
}
extension GameRule.Line {
    init?(_ all: [String: Any]) {
        func number(_ key: String) -> Double? { (all[key] as? NSNumber)?.doubleValue }
        guard let program = all["program"] as? String, let code = all["code"] as? String, let line = number("line"), let skip = number("skip"), let size = number("size"),
              let scale = number("scale"), let most = number("most") else { return nil }
        self.init(program: program, line: Int(line), code: code, skip: Int(skip), size: Int(size), fraction: number("fraction") == 1, scale: scale, most: most)
    }
}

/// "When this": what a game does that the app notices.
enum PlayMoment: Codable, Hashable, Sendable {
    case below(rule: Int, Double)
    case reaches(rule: Int, Double)
    case less(rule: Int)
    case more(rule: Int)
    /// The game gave a trophy.
    case trophy
    /// Played for so many minutes since the start, again and again.
    case minutes(Int)

    var rule: Int? { switch self { case .below(let rule, _), .reaches(let rule, _), .less(let rule), .more(let rule): rule; case .trophy, .minutes: nil } }

    func text(_ rules: [GameRule]) -> String {
        let name = rules.first { $0.id == rule }?.name ?? "a number"
        return switch self {
        case .below(_, let value): "\(name) drops below \(GameRule.short(value))"
        case .reaches(_, let value): "\(name) reaches \(GameRule.short(value))"
        case .less: "\(name) goes down"
        case .more: "\(name) goes up"
        case .trophy: "I earn a trophy"
        case .minutes(let count): count == 1 ? "a minute has passed" : "\(count) minutes have passed"
        }
    }
    /// It just happened: the number was `before`, and is `after` now.
    func isMet(_ id: Int, before: Double, after: Double) -> Bool {
        guard rule == id else { return false }
        return switch self {
        case .below(_, let value): before >= value && after < value
        case .reaches(_, let value): before < value && after >= value
        case .less: after < before
        case .more: after > before
        case .trophy, .minutes: false
        }
    }
}

/// "Then that".
enum PlayDeed: Codable, Hashable, Sendable {
    case effect(PlayEffect, seconds: Int)
    case buzz
    /// Words across the screen.
    case say(String)
    /// A sound of the player's: the name of its file in the game's folder (PlayRuleStore.sounds).
    case sound(String)
    /// The next time the game changes the number, it gets this much more.
    case give(rule: Int, Double)

    static let seconds = [3, 5, 10, 20, 30]

    func text(_ rules: [GameRule]) -> String {
        switch self {
        case .effect(let effect, let seconds): "\(effect.title.lowercased()) for \(seconds) seconds"
        case .buzz: "shake the phone"
        case .say(let words): "say \u{201C}\(words)\u{201D}"
        case .sound: "play my sound"
        case .give(let rule, let much): "\(much < 0 ? "\u{2212}" : "+")\(GameRule.short(abs(much))) \(rules.first { $0.id == rule }?.name ?? "of a number")"
        }
    }
}

struct Happening: Codable, Equatable, Identifiable, Sendable {
    var id = UUID()
    var isOn = true
    var when: PlayMoment
    var then: [PlayDeed]

    func text(_ rules: [GameRule]) -> String { "When \(when.text(rules)): " + then.map { $0.text(rules) }.joined(separator: ", ") }
}

/// All that the player set up for one game.
struct PlayBook: Codable, Equatable, Sendable {
    var rules: [GameRule] = []
    var happenings: [Happening] = []
    private(set) var made = 0

    var isEmpty: Bool { rules.isEmpty && happenings.isEmpty }

    /// Answers with its number.
    mutating func add(_ line: GameRule.Line, name: String, way: GameRule.Way, does: GameRule.Does) -> Int {
        made += 1
        rules.append(GameRule(id: made, name: name, line: line, way: way, does: does))
        return made
    }
    /// With whatever needs it.
    mutating func remove(rule id: Int) {
        rules.removeAll { $0.id == id }
        happenings = happenings.compactMap { one in
            var one = one
            guard one.when.rule != id else { return nil }
            one.then.removeAll { if case .give(id, _) = $0 { true } else { false } }
            return one.then.isEmpty ? nil : one
        }
    }
}

/// Watches for what the player waits for. A number that a game changes sixty times a second doesn't set the same thing off again
/// and again.
struct MomentWatch<Name: Hashable & Sendable>: Sendable {
    static var pause: Double { 1 }
    var all: [(name: Name, when: PlayMoment)] = []
    private var time = 0.0
    private var last: [Name: Double] = [:]

    init(_ all: [(name: Name, when: PlayMoment)] = []) { self.all = all }

    private mutating func met(_ isMet: (PlayMoment) -> Bool) -> [Name] {
        all.filter { one in isMet(one.when) && time - (last[one.name] ?? -.infinity) >= Self.pause }.map { last[$0.name] = time; return $0.name }
    }
    mutating func changed(rule: Int, before: Double, after: Double) -> [Name] { met { $0.isMet(rule, before: before, after: after) } }
    mutating func trophy() -> [Name] { met { $0 == .trophy } }
    /// Only while the game runs.
    mutating func pass(_ seconds: Double) -> [Name] {
        let before = time
        time += seconds
        let now = time
        return met { when in if case .minutes(let count) = when, count > 0 { Int(before / 60 / Double(count) + 1e-9) < Int(now / 60 / Double(count) + 1e-9) } else { false } }
    }
}

// MARK: Worlds that connect

/// Something done in one game rewards the player in another.
struct WorldLink: Codable, Equatable, Identifiable, Sendable {
    enum Reward: Codable, Hashable, Sendable {
        case give(rule: Int, Double)
        case effect(PlayEffect, seconds: Int)
        var rule: Int? { if case .give(let rule, _) = self { rule } else { nil } }
    }
    var id = UUID()
    var isOn = true
    /// Bundle identifiers.
    var from: String
    var when: PlayMoment
    var to: String
    var reward: Reward
}

/// What waits for a game until it is played.
struct WorldParcel: Codable, Equatable, Identifiable, Sendable {
    var id = UUID()
    var link: UUID
    var from: String
    var to: String
    var reward: WorldLink.Reward
    var count = 1
}

struct WorldMap: Codable, Equatable, Sendable {
    /// Nobody opens so many. More of the same are one parcel.
    static let mostParcels = 200, mostOfOne = 999
    var links: [WorldLink] = []
    private(set) var parcels: [WorldParcel] = []

    mutating func send(_ link: WorldLink) {
        if let at = parcels.firstIndex(where: { $0.link == link.id && $0.reward == link.reward && $0.to == link.to }) { parcels[at].count = min(parcels[at].count + 1, Self.mostOfOne) }
        else if parcels.count < Self.mostParcels { parcels.append(WorldParcel(link: link.id, from: link.from, to: link.to, reward: link.reward)) }
    }
    func waiting(for game: String) -> [WorldParcel] { parcels.filter { $0.to == game } }
    mutating func opened(_ ids: Set<UUID>) { parcels.removeAll { ids.contains($0.id) } }
    /// The game or its rule is gone.
    mutating func forget(game: String, rule: Int? = nil) {
        func isGone(_ whose: String, _ id: Int?) -> Bool { whose == game && (rule == nil || id == rule) }
        links.removeAll { isGone($0.from, $0.when.rule) || isGone($0.to, $0.reward.rule) }
        parcels.removeAll { isGone($0.to, $0.reward.rule) }
    }
}

// MARK: Where it is kept

struct PlayRuleStore: Sendable {
    let folder: URL
    init(folder: URL? = nil) {
        self.folder = folder ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appending(path: "HydrogenVM/PlayRules", directoryHint: .isDirectory)
    }

    /// A bundle identifier is a file's name nearly always. A slash in one must not lead anywhere else, and no two games share one.
    private func safe(_ game: String) -> String {
        let usual = Set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._".utf8), dot = UInt8(ascii: ".")
        return game.utf8.enumerated().map { index, byte in
            usual.contains(byte) && !(index == 0 && byte == dot) ? String(UnicodeScalar(byte)) : (byte < 16 ? "%0" : "%") + String(byte, radix: 16)
        }.joined()
    }
    private func file(_ game: String) -> URL { folder.appending(path: safe(game) + ".json") }
    private var map: URL { folder.appending(path: "worlds.map") }
    /// The player's own sounds and pictures for this game.
    func things(_ game: String) -> URL { folder.appending(path: safe(game) + ".things", directoryHint: .isDirectory) }
    func sounds(_ game: String) -> URL { things(game).appending(path: "sounds", directoryHint: .isDirectory) }
    func pictures(_ game: String) -> URL { things(game).appending(path: "pictures", directoryHint: .isDirectory) }

    private func read<T: Decodable>(_ url: URL, _ usual: T) -> T { (try? Data(contentsOf: url)).flatMap { try? JSONDecoder().decode(T.self, from: $0) } ?? usual }
    private func write(_ value: some Encodable, to url: URL) throws {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try JSONEncoder().encode(value).write(to: url, options: .atomic)
    }
    func book(_ game: String) -> PlayBook { read(file(game), PlayBook()) }
    func save(_ book: PlayBook, _ game: String) throws {
        if book.isEmpty, !FileManager.default.fileExists(atPath: file(game).path) { return }
        try write(book, to: file(game))
    }
    func worlds() -> WorldMap { read(map, WorldMap()) }
    func save(_ worlds: WorldMap) throws { try write(worlds, to: map) }

    /// The game was deleted.
    func forget(_ game: String) {
        try? FileManager.default.removeItem(at: file(game))
        try? FileManager.default.removeItem(at: things(game))
        var worlds = worlds()
        let before = worlds
        worlds.forget(game: game)
        if worlds != before { try? save(worlds) }
    }
}
