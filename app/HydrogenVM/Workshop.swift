import Foundation

/// How "Remix" changes a game's pictures and sounds. The maths of the looks is the engine's (runtime/graphics/ArtFile.hpp).
struct Remix: Codable, Equatable, Sendable {
    enum Look: String, Codable, CaseIterable, Identifiable, Sendable {
        case night, grey, comic, bigPixels = "big-pixels", otherColors = "other-colors"
        var id: String { rawValue }
        var title: String {
            switch self {
            case .night: "Night"
            case .grey: "Black and white"
            case .comic: "Comic"
            case .bigPixels: "Big pixels"
            case .otherColors: "Other colors"
            }
        }
        var detail: String {
            switch self {
            case .night: "Moonlight, and lamps that glow"
            case .grey: "Like a very old film"
            case .comic: "Bold colors, inked edges"
            case .bigPixels: "As if made for a much older console"
            case .otherColors: "Green tomatoes, blue pigs"
            }
        }
    }
    /// Where mixed-up pictures and sounds come from.
    enum Source: Codable, Hashable, Sendable {
        case thisGame
        /// By their bundle identifiers.
        case games([String])
        /// A few of the library's, others each time.
        case library
    }
    var look: Look?
    var focused = false
    enum Scope: String, Codable, CaseIterable, Sendable {
        case all = "Everything", character = "Characters", environment = "Environment", weapons = "Weapons and projectiles"
        case interface = "Interface", audio = "Audio", music = "Music", dialogue = "Dialogue", ambience = "Ambience"
        var audioOnly: Bool { [.audio, .music, .dialogue, .ambience].contains(self) }
        func includes(_ exhibit: Exhibit) -> Bool {
            let role = Remix.role(exhibit)
            switch self {
            case .all: return true
            case .audio: return exhibit.kind == .song || exhibit.kind == .sound
            case .music: return role == "music"
            case .dialogue: return role == "voice"
            case .ambience: return role == "ambient"
            case .character: return role == "character"
            case .environment: return ["terrain", "background", "tree", "structure"].contains(role ?? "")
            case .weapons: return role == "weapon" || role == "projectile"
            case .interface: return role == "interface"
            }
        }
    }
    var scope = Scope.all
    var strictness = 0.0
    var locked: Set<String> = []
    var rolls: [String: Int] = [:]
    var mixedSounds = false
    var mixedPictures = false
    var source = Source.thisGame
    /// The same one mixes the same things in the same way: see RemixCode.
    var seed: UInt32?

    var isMixed: Bool { mixedSounds || mixedPictures }
    var isNothing: Bool { look == nil && !isMixed }

    init(look: Look? = nil, mixedSounds: Bool = false, mixedPictures: Bool = false, source: Source = .thisGame, seed: UInt32? = nil, focused: Bool = false) {
        self.focused = focused
        (self.look, self.mixedSounds, self.mixedPictures, self.source, self.seed) = (look, mixedSounds, mixedPictures, source, seed)
    }
    /// Lists from before there were other games to take from say nothing about them.
    init(from decoder: any Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        scope = try values.decodeIfPresent(Scope.self, forKey: .scope) ?? .all
        strictness = min(1, max(0, try values.decodeIfPresent(Double.self, forKey: .strictness) ?? 0))
        locked = try values.decodeIfPresent(Set<String>.self, forKey: .locked) ?? []
        rolls = try values.decodeIfPresent([String: Int].self, forKey: .rolls) ?? [:]
        look = try values.decodeIfPresent(Look.self, forKey: .look)
        focused = try values.decodeIfPresent(Bool.self, forKey: .focused) ?? false
        mixedSounds = try values.decodeIfPresent(Bool.self, forKey: .mixedSounds) ?? false
        mixedPictures = try values.decodeIfPresent(Bool.self, forKey: .mixedPictures) ?? false
        source = try values.decodeIfPresent(Source.self, forKey: .source) ?? .thisGame
        seed = try values.decodeIfPresent(UInt32.self, forKey: .seed)
    }

    /// Where the page begins. Moonlight says best what a remix is, but not to a game that only has sounds.
    static func first(for museum: GameMuseum?) -> Remix { Remix(look: museum?.hasPictures == true ? .night : nil) }
    /// With what the library has now: a game that others gave something to can be the only one left.
    func from(_ others: [String]) -> Remix {
        var new = self
        if case .games(let ids) = source { new.source = .games(ids.filter(others.contains)) }
        if others.isEmpty { new.source = .thisGame }
        return new
    }
    /// Without what this game has nothing of.
    func fitting(_ museum: GameMuseum?) -> Remix {
        let isOwn = source == .thisGame
        var fitted = Remix(look: museum?.hasPictures == true ? look : nil,
                     mixedSounds: mixedSounds && (isOwn ? museum?.canMixSounds(focused: focused) : museum?.hasSounds) == true,
                     mixedPictures: mixedPictures && (isOwn ? museum?.canMixPictures(focused: focused) : museum?.hasPictures) == true, source: source, seed: seed, focused: focused)
        fitted.scope = scope
        fitted.strictness = strictness
        fitted.locked = locked
        fitted.rolls = rolls
        return fitted
    }
    /// What is left of it with nothing but the game's own things: some games have too few that are alike.
    func withItsOwn(_ museum: GameMuseum?) -> Remix {
        var new = self
        new.source = .thisGame
        return new.fitting(museum)
    }
    /// Switched on or off. What this game can't mix by itself comes from others then: a switch that is on does something.
    func mixing(pictures: Bool? = nil, sounds: Bool? = nil, in museum: GameMuseum?) -> Remix {
        var new = self
        new.mixedPictures = pictures ?? mixedPictures
        new.mixedSounds = sounds ?? mixedSounds
        let own = new.withItsOwn(museum)
        if source == .thisGame, (new.mixedPictures, new.mixedSounds) != (own.mixedPictures, own.mixedSounds) { new.source = .library }
        return new
    }
    var name: String {
        let mixed = mixedSounds && mixedPictures ? "Mixed-up pictures and sounds" : mixedPictures ? "Mixed-up pictures" : mixedSounds ? "Mixed-up sounds" : nil
        return [look?.title, mixed.map { (focused ? "Focused " : "") + $0 + (source == .thisGame ? "" : " from other games") }].compactMap { $0 }.joined(separator: ", ")
    }

    /// A picture or a sound of a game that is put into another place. Every game is only read.
    struct Loan: Hashable, Sendable { var bundle: URL; var place: Exhibit.Place }
    /// What is drawn over a picture, or over the figures on it.
    struct Repaint: Equatable, Sendable {
        /// `figure`: which one is drawn over. nil: all of the picture.
        struct Put: Equatable, Sendable {
            var figure: Figure?
            var from: Loan
            var alternatives: [Loan] = []
        }
        var sheet: Exhibit.Place
        var puts: [Put]
    }
    typealias Game = (bundle: URL, museum: GameMuseum)

    private static func words(_ field: String) -> [String] {
        var separated = ""
        for c in field {
            if c.isUppercase && separated.last?.isLowercase == true { separated.append(" ") }
            separated.append(c)
        }
        return separated.lowercased().split { !$0.isLetter }.map(String.init)
    }

    // Prefer the sprite name to the atlas. Keep useful words for unfamiliar
    // names such as "falcon_blue_02", but never match on an extension alone.
    private static let generic: Set<String> = ["hd","sd","png","jpg","texture","textures","image","images","sprite","sprites","sheet","atlas","assets","resources","data","files","audio","sound","sounds","sfx","effect","effects","wav","caf","ogg","mp","aif","unknown","picture","figure","bundle","default","normal","large","small","left","right","red","blue","green","idle","run","walk","frame","anim"]
    private static func tags(_ item: Exhibit) -> Set<String> {
        let name = item.best.figure?.name ?? item.title
        let stem = ((item.best.path as NSString).lastPathComponent as NSString).deletingPathExtension
        return Set(words(name + " " + stem).filter { $0.count > 2 }).subtracting(generic)
    }

    static func role(_ item: Exhibit) -> String? {
        let audio = item.kind == .song || item.kind == .sound
        let groups = audio ? audioRoles : imageRoles
        let fields = [item.best.figure?.name, item.title, item.best.path].compactMap { $0 }
        for field in audio ? [fields.joined(separator: " ")] : fields {
            let keys = Set(words(field))
            for (role, names) in groups where !names.isDisjoint(with: keys) { return role }
        }
        if audio && item.kind == .song { return "music" }
        let name = item.best.figure?.name ?? item.title
        if let stem = words((name as NSString).deletingPathExtension).first(where: { $0.count > 2 && !generic.contains($0) }) {
            return "family/" + stem
        }
        let parent = ((item.best.path as NSString).deletingLastPathComponent as NSString).lastPathComponent.lowercased()
        if parent.count > 2 && !generic.contains(parent) { return "folder/" + parent }
        return audio ? nil : "visual"
    }

    // A filename stem is a hint, not a separate semantic class for every
    // unfamiliar asset. Known subjects stay separate even at maximum variety.
    private static func bucket(_ role: String?, strictness: Double, audio: Bool = false) -> String {
        let name = role ?? "unlabelled"
        if strictness < 0.8 && (name.contains("/") || role == nil || name == "visual") {
            return audio ? "other effects" : "visual"
        }
        return name
    }

    // Alpha describes the silhouette. Color breaks ties between similar shapes.
    static func distance(_ lhs: [UInt8], _ rhs: [UInt8]) -> Double {
        guard lhs.count == rhs.count, !lhs.isEmpty else { return 1 }
        var sum = 0
        for i in lhs.indices {
            sum += abs(Int(lhs[i]) - Int(rhs[i])) * (i % 4 == 3 ? 4 : 1)
        }
        return Double(sum) / (Double(lhs.count) * 255 * 1.75)
    }

    private static let imageRoles: [(String, Set<String>)] = [
        ("interface", ["hud","ui","button","buttons","icon","icons","menu","panel","cursor","btn"]),
        ("projectile", ["arrow","arrows","bullet","bullets","projectile","projectiles","rocket","missile"]),
        ("vehicle", ["plane","planes","airplane","car","cars","truck","vehicle","vehicles","ship","boat","racer"]),
        ("tree", ["tree","trees","leaf","leaves","bush","plant","plants","flower"]),
        ("structure", ["building","buildings","house","tower","castle","hut"]),
        ("character", ["villain","human","people","animal","animals","body","face","head","outfit","zombies","monsters","enemies","hero","heroes","character","characters","player","players","npc","npcs","enemy","enemies","avatar","skin","skins","mob","mobs","monster","zombie","boss","villager","steve","alex","creeper","skeleton","pig","cow","sheep"]),
        ("terrain", ["terrain","block","blocks","tile","tiles","grass","dirt","stone","sand","ground","floor","wall"]),
        ("background", ["bg","sky","background","backgrounds","cloud","clouds","backdrop"]),
        ("item", ["item","items","pickup","coin","coins","gem","powerup","food"]),
        ("weapon", ["weapon","weapons","sword","gun","axe","bow","pickaxe"]),
        ("particle", ["fx","particle","particles","spark","explosion","smoke"])
    ]
    private static let audioRoles: [(String, Set<String>)] = [
        ("voice", ["voice","voices","dialog","dialogue","speech","talk","vo"]),
        ("music", ["music","bgm","song","songs","theme","soundtrack","ost","track","melody"]),
        ("pickup", ["collect","pickup","coin","reward","gem","bonus"]),
        ("weapon", ["shot","gun","fire","shoot","gunshot","reload"]),
        ("jump", ["jump","hop","land","landing"]),
        ("explosion", ["explosion","explode","boom","blast"]),
        ("steps", ["step","steps","footstep","footsteps","walk"]),
        ("impact", ["hit","hurt","damage","impact","punch","attack"]),
        ("interface", ["click","menu","button","ui","tap"]),
        ("ambient", ["ambient","ambience","wind","rain"]),
    ]

    // Preserve the seeded first choice. Only decode runners-up if that choice fails.
    private struct Ranked {
        private var choices: [(Double, Loan)] = []
        var first: Loan? { choices.first?.1 }
        var alternatives: [Loan] { choices.dropFirst().map { $0.1 } }
        mutating func add(_ loan: Loan, score: Double) {
            if choices.count == 3 && score >= choices[2].0 { return }
            guard !choices.contains(where: { $0.1 == loan }) else { return }
            choices.insert((score, loan), at: choices.firstIndex { $0.0 > score } ?? choices.count)
            if choices.count > 3 { choices.removeLast() }
        }
    }

    static func focusedSounds<R: RandomNumberGenerator>(_ game: Game, from others: [Game], firstOnly: Bool = false, strictness: Double = 0, also: (Exhibit.Place, [Loan]) -> Void = { _, _ in }, using random: inout R) -> [Exhibit.Place: Loan] {
        var result: [Exhibit.Place: Loan] = [:]
        let sources = others.isEmpty ? [game] : others
        let pool = sources.flatMap { source in
            (source.museum.all(.song) + source.museum.all(.sound)).map { (source.bundle, $0) }
        }
        let groups = Dictionary(grouping: pool) { bucket(role($0.1), strictness: strictness, audio: true) }.mapValues { group in
            group.sorted { ($0.1.seconds ?? 0) < ($1.1.seconds ?? 0) }
        }
        for item in game.museum.all(.song) + game.museum.all(.sound) {
            let category = bucket(role(item), strictness: strictness, audio: true)
            guard let choices = groups[category], !choices.isEmpty else { continue }
            let seconds = item.seconds ?? 0
            let ratio = 1.4 + 3.6 * (1 - strictness)
            let low = category == "music" || seconds == 0 ? 0 : choices.partitioningIndex { ($0.1.seconds ?? 0) * ratio + 0.3 >= seconds }
            let high = category == "music" || seconds == 0 ? choices.count : choices.partitioningIndex { ($0.1.seconds ?? 0) > seconds * ratio + 0.3 }
            guard low < high else { continue }
            let center = choices.partitioningIndex { ($0.1.seconds ?? 0) >= seconds }
            let keys = tags(item)
            for target in item.places where !target.isFixed {
                var ranked = Ranked()
                var left = center - 1, right = center, considered = 0
                while (left >= low || right < high) && considered < 48 {
                    let index: Int
                    if right >= high || (left >= low && seconds - (choices[left].1.seconds ?? 0) < (choices[right].1.seconds ?? 0) - seconds) {
                        index = left
                        left -= 1
                    } else {
                        index = right
                        right += 1
                    }
                    let (bundle, donor) = choices[index]
                    guard bundle != game.bundle || donor.id != item.id else { continue }
                    guard let source = donor.places.first(where: { target.hasRoom(for: $0) && (target.takesAnySound || $0.fileKind == target.fileKind) }) else { continue }
                    considered += 1
                    let duration = seconds > 0 && (donor.seconds ?? 0) > 0 ? abs(log(((donor.seconds ?? 0) + 0.05) / (seconds + 0.05))) : 0.35
                    let overlap = Double(keys.intersection(tags(donor)).count)
                    if duration > (category == "music" ? 4 : 2.1) * (1 - strictness) + 0.32 { continue }
                    let cost = duration - 0.25 * overlap + Double.random(in: 0...(0.06 + 0.55 * (1 - strictness)), using: &random)
                    let loan = Loan(bundle: bundle, place: source)
                    if firstOnly { return [target: loan] }
                    ranked.add(loan, score: cost)
                }
                result[target] = ranked.first
                also(target, ranked.alternatives)
            }
        }
        return result
    }

    /// Which sound is heard in the place of which: every sound that has another like it gets one, and never its own.
    /// Songs only change places with songs, and a sound with one that is about as long: ten seconds of thunder for each step
    /// that somebody walks would be no fun, and more sounds at once than a game can play.
    static func mixed<R: RandomNumberGenerator>(_ museum: GameMuseum, also: (Exhibit.Place, [Exhibit.Place]) -> Void = { _, _ in }, using random: inout R) -> [Exhibit.Place: Exhibit.Place] {
        var result: [Exhibit.Place: Exhibit.Place] = [:]
        for alike in museum.soundsToMix {
            let order = alike.shuffled(using: &random)
            for (index, sound) in order.enumerated() {
                // In every language and size the same new one, but inside a file only one that there is room for.
                for place in sound.places where !place.isFixed {
                    let options = (1..<order.count).lazy.map { order[(index + $0) % order.count].best }
                        .filter { place.hasRoom(for: $0) && (place.takesAnySound || place.fileKind == $0.fileKind) }.prefix(3)
                    result[place] = options.first
                    also(place, Array(options.dropFirst()))
                }
            }
        }
        return result
    }

    /// The same with the sounds of other games: any that is about as long, and that can be made into one as the game has there.
    static func borrowed<R: RandomNumberGenerator>(_ museum: GameMuseum, from others: [Game], also: (Exhibit.Place, [Loan]) -> Void = { _, _ in }, using random: inout R) -> [Exhibit.Place: Loan] {
        var result: [Exhibit.Place: Loan] = [:]
        for kind in [Exhibit.Kind.sound, .song] {
            let all = others.flatMap { game in game.museum.all(kind).map { (seconds: $0.seconds ?? 0, loan: Loan(bundle: game.bundle, place: $0.best)) } }.sorted { $0.seconds < $1.seconds }
            guard !all.isEmpty else { continue }
            for sound in museum.all(kind) {
                let seconds = sound.seconds ?? 0
                for place in sound.places where !place.isFixed {
                    for (times, more) in [(2.0, 0.3), (4.0, 0.6)] {
                        let first = all.partitioningIndex { $0.seconds >= (seconds - more) / times }, end = all.partitioningIndex { $0.seconds > seconds * times + more }
                        let fitting = all[first..<max(first, end)].filter { place.hasRoom(for: $0.loan.place) && (place.takesAnySound || $0.loan.place.fileKind == place.fileKind) }
                        if let one = fitting.randomElement(using: &random) {
                            result[place] = one.loan
                            also(place, fitting.lazy.map(\.loan).filter { $0 != one.loan }.prefix(2).map { $0 })
                            break
                        }
                    }
                }
            }
        }
        return result
    }

    // Keep a numbered animation together. The engine reads each donor upright
    // and writes into the original atlas rectangles (including rotated ones).
    private struct StripKey: Hashable {
        let sheet: Loan
        let stem: String
    }
    private struct Strip {
        let key: StripKey
        let frames: [Loan]
        let category: String
        func frame(_ index: Int, of count: Int) -> Loan {
            let phase = Double(index) / Double(max(1, count - 1))
            return frames[Int((phase * Double(frames.count - 1)).rounded())]
        }
    }
    private static func strips(_ games: [Game], strictness: Double) -> [Strip] {
        var groups: [StripKey: [(Int, Loan, String)]] = [:], order: [StripKey] = []
        let actions: Set<String> = ["walk","run","jump","idle","attack","die","death","hit","shoot","swim","left","right","up","down","fall","fly","stand","hurt"]
        for game in games {
            for one in game.museum.picturesToMix {
                for place in one.places {
                    guard let figure = place.figure else { continue }
                    let name = (figure.name as NSString).deletingPathExtension.lowercased()
                    let digits = name.reversed().prefix(while: { $0.isNumber })
                    let stem = String(name.dropLast(digits.count))
                    let key = StripKey(sheet: Loan(bundle: game.bundle, place: place.sheet), stem: stem)
                    if groups[key] == nil { order.append(key) }
                    let action = words(figure.name).filter { actions.contains($0) }.joined(separator: "-")
                    let tag = bucket(role(one), strictness: strictness) + "|" + action
                    groups[key, default: []].append((Int(String(digits.reversed())) ?? 0, Loan(bundle: game.bundle, place: place), tag))
                }
            }
        }
        return order.compactMap { key in
            guard let rows = groups[key]?.sorted(by: { $0.0 < $1.0 }), let first = rows.first else { return nil }
            return Strip(key: key, frames: rows.map { $0.1 }, category: first.2 + (strictness >= 0.7 ? "|\(rows.count)" : rows.count == 1 ? "|single" : "|sequence"))
        }
    }

    private static func animations<R: RandomNumberGenerator>(_ game: Game, _ others: [Game], strictness: Double, using random: inout R) -> [Exhibit.Place: Repaint.Put] {
        let targets = strips([game], strictness: strictness)
        let sources = Dictionary(grouping: others.isEmpty ? targets : strips(others, strictness: strictness), by: \.category)
        var result: [Exhibit.Place: Repaint.Put] = [:]
        for strip in targets {
            guard let options = sources[strip.category], !strip.frames.contains(where: { $0.place.isFixed }) else { continue }
            let start = Int.random(in: options.indices, using: &random)
            var best: Strip?, cost = Double.infinity
            for i in 0..<min(64, options.count) {
                let other = options[(start + i) % options.count]
                guard other.key != strip.key else { continue }
                let ratio = Double(other.frames.count) / Double(strip.frames.count)
                guard abs(log2(ratio)) <= 1 - strictness else { continue }
                var score = abs(log2(ratio)) + Double.random(in: 0...0.2, using: &random)
                for (index, a) in strip.frames.enumerated() {
                    let b = other.frame(index, of: strip.frames.count)
                    guard let x = a.place.figure, let y = b.place.figure else { score = .infinity; break }
                    let turned = x.turn != .none && y.turn == .none || x.turn == .none && y.turn != .none
                    let dx = log2(Double(max(1,x.width)) / Double(max(1,turned ? y.height : y.width)))
                    let dy = log2(Double(max(1,x.height)) / Double(max(1,turned ? y.width : y.height)))
                    guard abs(dx-dy) <= 1.05 - strictness * 0.9, max(abs(dx),abs(dy)) <= 2.5 - strictness else { score = .infinity; break }
                    score += abs(dx-dy) + 0.2 * (abs(dx) + abs(dy))
                }
                if score < cost { best = other; cost = score }
            }
            guard let best else { continue }
            for (index, a) in strip.frames.enumerated() {
                let b = best.frame(index, of: strip.frames.count)
                result[a.place] = Repaint.Put(figure: a.place.figure, from: b)
            }
        }
        return result
    }

    /// Which picture is seen in the place of which. Figures get other figures, or pictures, of about the same shape and size; a
    /// sheet stays where it is, or a game would show slices of it. `others` empty: the game's own.
    static func shuffled<R: RandomNumberGenerator>(_ game: Game, from others: [Game] = [], focused: Bool = false, strictness: Double = 0, using random: inout R) -> [Repaint] {
        let mapped = focused ? animations(game, others, strictness: strictness, using: &random) : [:]
        var pool = Shapes(others.isEmpty ? [game] : others, focused: focused, strictness: strictness), result: [Repaint] = []
        for (sheet, targets) in Dictionary(grouping: game.museum.picturesToMix.flatMap { one in one.places.filter { !$0.isFixed }.map { ($0, one) } }, by: \.0.sheet).sorted(by: { ($0.key.path, $0.key.part ?? "") < ($1.key.path, $1.key.part ?? "") }) {
            // To open a sheet takes a moment. Figures that lie together come from a few of them.
            var near = !focused && targets.count > 8 ? pool.some(6, using: &random) : nil
            let puts = targets.compactMap { place, one -> Repaint.Put? in
                if focused && place.figure != nil { return mapped[place] }
                let own = Loan(bundle: game.bundle, place: one.best)
                if let first = near?.like(one, but: own, using: &random) {
                    return Repaint.Put(figure: place.figure, from: first, alternatives: near?.alternatives ?? [])
                }
                guard let first = pool.like(one, but: own, strictness: strictness, using: &random) else { return nil }
                return Repaint.Put(figure: place.figure, from: first, alternatives: pool.alternatives)
            }
            near = nil
            if !puts.isEmpty { result.append(Repaint(sheet: sheet, puts: puts)) }
        }
        return result
    }

    /// Whether any of the game's pictures finds another one like it. Nearly always one of the first does.
    static func canShuffle(_ museum: GameMuseum, focused: Bool = false) -> Bool {
        let all = museum.picturesToMix, bundle = URL(fileURLWithPath: "/")
        var random = SystemRandomNumberGenerator()
        return [40, all.count].contains { count in
            var some = GameMuseum()
            some.exhibits = [.picture: Array(all.prefix(count))]
            var pool = Shapes([(bundle, some)], focused: focused)
            return all.prefix(count).contains { $0.canChange && pool.like($0, but: Loan(bundle: bundle, place: $0.best), using: &random) != nil }
        }
    }

    /// Pictures by their shape and size, to find one like another.
    private struct Shapes {
        private struct Shape: Hashable { var side: Int, tall: Int; var role: String? }
        private(set) var alternatives: [Loan] = []
        private var focused = false
        private var details: [Loan: (width: Int, height: Int, tags: Set<String>, pixels: [UInt8]?)] = [:]
        private var byShape: [Shape: [Loan]] = [:]
        private var bySheet: [[(Shape, Loan)]] = []

        init(_ games: [Game], focused: Bool = false, strictness: Double = 0) {
            self.focused = focused
            var sheets: [Loan: [(Shape, Loan)]] = [:]
            for game in games {
                for one in game.museum.picturesToMix {
                    var shape = Self.shape(one)
                    if focused { guard let group = Remix.role(one) else { continue }; shape.role = Remix.bucket(group, strictness: strictness) }
                    let loan = Loan(bundle: game.bundle, place: one.best)
                    if focused {
                        details[loan] = (one.width ?? 0, one.height ?? 0, Remix.tags(one), one.preview)
                    }
                    byShape[shape, default: []].append(loan)
                    sheets[Loan(bundle: game.bundle, place: one.best.sheet), default: []].append((shape, loan))
                }
            }
            // In an order that is the same on every phone.
            bySheet = sheets.sorted { ($0.key.bundle.path, $0.key.place.path, $0.key.place.part ?? "") < ($1.key.bundle.path, $1.key.place.path, $1.key.place.part ?? "") }.map(\.value)
        }
        private init(_ sheets: [[(Shape, Loan)]]) { for (shape, loan) in sheets.joined() { byShape[shape, default: []].append(loan) } }
        func some<R: RandomNumberGenerator>(_ count: Int, using random: inout R) -> Shapes { Shapes((0..<count).compactMap { _ in bySheet.randomElement(using: &random) }) }

        /// Each step is twice as large, or about 1.6 times as wide. Of some files only the engine knows the size: those are alike.
        private static func shape(_ one: Exhibit) -> Shape {
            guard let width = one.width, let height = one.height, width > 0, height > 0 else { return Shape(side: -1, tall: 0) }
            return Shape(side: Int((log2(Double(width * height)) / 2).rounded()), tall: Int((log2(Double(height) / Double(width)) * 1.5).rounded()))
        }
        mutating func like<R: RandomNumberGenerator>(_ one: Exhibit, but own: Loan, strictness: Double = 0, using random: inout R) -> Loan? {
            var shape = Self.shape(one)
            if focused { guard let group = Remix.role(one) else { return nil }; shape.role = Remix.bucket(group, strictness: strictness) }
            let keys = focused ? Remix.tags(one) : []
            alternatives = []
            var ranked = Ranked()
            var offsets = [(0, 0), (1, 0), (-1, 0), (0, 1), (0, -1), (2, 0), (-2, 0), (1, 1), (1, -1), (-1, 1), (-1, -1)]
            if focused && strictness < 0.65 {
                for side in -3...3 {
                    for tall in -2...2 where abs(side) == 3 || abs(tall) == 2 || (abs(side) == 2 && tall != 0) {
                        offsets.append((side, tall))
                    }
                }
            }
            for (side, tall) in offsets {
                guard let all = byShape[Shape(side: shape.side + side, tall: shape.tall + tall, role: shape.role)], shape.side >= 0 || (side, tall) == (0, 0) else { continue }
                if focused {
                    let start = Int.random(in: all.indices, using: &random)
                    for offset in 0..<min(48, all.count) {
                        let loan = all[(start + offset) % all.count]
                        guard loan != own, let other = details[loan] else { continue }
                        let dx = log2(Double(max(1, other.width)) / Double(max(1, one.width ?? 1)))
                        let dy = log2(Double(max(1, other.height)) / Double(max(1, one.height ?? 1)))
                        guard (loan.place.figure == nil) == (one.best.figure == nil), abs(dx - dy) <= 1.15 - strictness else { continue }
                        let overlap = Double(keys.intersection(other.tags).count)
                        var visual = 0.0
                        if let a = one.preview, let b = other.pixels {
                            visual = Remix.distance(a, b)
                            let limit = shape.role == "visual" ? 0.44 - 0.36 * strictness : 0.95 - 0.73 * strictness
                            guard visual < limit, visual > 0 || (strictness < 0.3 && loan.place.bytes != own.place.bytes) else { continue }
                        } else if shape.role == "visual" && overlap == 0 && strictness >= 0.25 { continue }
                        let score = visual * 3 + abs(dx - dy) * 2 + (abs(dx) + abs(dy)) * 0.3 - overlap * 0.55
                            + Double.random(in: 0...(0.08 + 0.75 * (1 - strictness)), using: &random)
                        ranked.add(loan, score: score)
                    }
                    continue
                }
                // Itself is one of them at the most.
                var first: Loan?
                for _ in 0..<4 where first == nil {
                    if let loan = all.randomElement(using: &random), loan != own { first = loan }
                }
                if let loan = first ?? all.first(where: { $0 != own }) {
                    alternatives = Array(all.lazy.filter { $0 != loan && $0 != own }.prefix(2))
                    return loan
                }
            }
            alternatives = ranked.alternatives
            return ranked.first
        }
    }

    /// Groups of sounds that are about as long. One that is like no other is alone, and stays where it is.
    static func alike(_ sounds: [Exhibit]) -> [[Exhibit]] {
        let length = { (sound: Exhibit) in sound.seconds ?? 0 }
        var groups: [[Exhibit]] = []
        for sound in sounds.sorted(by: { (length($0), $0.id) < (length($1), $1.id) }) {
            if let shortest = groups.last?.first, length(sound) <= length(shortest) * 2 + 0.3 { groups[groups.count - 1].append(sound) }
            else { groups.append([sound]) }
        }
        // One that is alone may go to the closer neighbor if that is not much shorter or longer than it.
        func fit(_ short: Int, _ long: Int) -> Bool { length(groups[long].last!) <= length(groups[short][0]) * 4 + 0.6 }
        var index = 0
        while index < groups.count {
            guard groups[index].count == 1 else { index += 1; continue }
            let alone = length(groups[index][0])
            let before = index > 0 && fit(index - 1, index) ? alone - length(groups[index - 1].last!) : nil
            let after = index + 1 < groups.count && fit(index, index + 1) ? length(groups[index + 1][0]) - alone : nil
            if let before, before <= after ?? .infinity { groups[index - 1] += groups.remove(at: index) }
            else if after != nil { groups[index] += groups.remove(at: index + 1) }
            else { index += 1 }
        }
        return groups
    }
}

extension Exhibit.Place {
    /// Any sound can be made into one of this kind. Nothing here writes the others, and inside a file only plain ones.
    var takesAnySound: Bool { part == nil ? !["mp3", "ogg"].contains(fileKind) : fileKind == "wav" }
    /// Inside a file, nothing may get longer. Plain sounds are cut to what there is room for.
    func hasRoom(for sound: Exhibit.Place) -> Bool { part == nil || fileKind == "wav" || sound.bytes <= bytes }
}

extension GameMuseum {
    /// The lists go by the player's alphabet. A remix has to come out the same in every language.
    var inOneOrder: GameMuseum {
        var new = self
        new.exhibits = exhibits.mapValues { $0.sorted { $0.id < $1.id } }
        return new
    }
    /// Sounds that can change places with each other: songs only do with songs, and all only with their own kind of file.
    var soundsToMix: [[Exhibit]] {
        [Exhibit.Kind.sound, .song].flatMap { kind in
            Dictionary(grouping: all(kind), by: \.best.fileKind).sorted { $0.key < $1.key }.flatMap { Remix.alike($0.value) }.filter { $0.count > 1 && $0.contains(where: \.canChange) }
        }
    }
    func canMixSounds(focused: Bool) -> Bool {
        if !focused { return canMixSounds }
        var random = SeededRandom(1)
        return !Remix.focusedSounds((URL(fileURLWithPath: "/"), self), from: [], firstOnly: true, using: &random).isEmpty
    }
    var canMixSounds: Bool { !soundsToMix.isEmpty }
    func canMixPictures(focused: Bool) -> Bool {
        if focused && picturesToMix.lazy.filter({ Remix.role($0) == "visual" }).prefix(2).count == 2 { return true }
        return Remix.canShuffle(self, focused: focused)
    }
    var canMixPictures: Bool { Remix.canShuffle(self) }
}

private extension Array {
    /// The first index for which it holds. It has to be so for all after that.
    func partitioningIndex(_ holds: (Element) -> Bool) -> Int {
        var low = 0, high = count
        while low < high { let middle = (low + high) / 2; if holds(self[middle]) { high = middle } else { low = middle + 1 } }
        return low
    }
}

/// Changes the player makes to a game in the museum. They are a mod like any other: "My mod" can be switched off, moved,
/// removed and shared, and the game itself is only ever read.
struct Workshop: Sendable {
    let store: ModStore

    private var mine: Mod? { store.mods.first { $0.changes != nil } }
    /// Which thing in a file: a figure on a sheet, or all of it. For a part of a file that comes first, with a mark after it that
    /// no name has.
    static func key(_ place: Exhibit.Place) -> String { sheet(place) + (place.figure.map { "\($0.name)/\($0.x)/\($0.y)" } ?? "") }
    private static func sheet(_ place: Exhibit.Place) -> String { place.part.map { $0 + mark } ?? "" }
    private static func sheet(of key: String) -> String { key.range(of: mark).map { String(key[..<$0.upperBound]) } ?? "" }
    private static let mark = "\u{1F}"
    /// Without the keys, and without the figures on those of them that are a whole sheet.
    private static func without(_ keys: [String], _ all: [String]) -> [String] {
        let gone = Set(keys)
        return all.filter { !gone.contains($0) && !gone.contains(sheet(of: $0)) }
    }

    /// What the museum shows: which files the player has changed, and where those are.
    struct Changes: Equatable, Sendable {
        fileprivate var changes: [String: [String]] = [:]
        fileprivate var package: URL?
        let bundle: URL
        /// The player's version of a file, or the game's own.
        func file(_ path: String) -> URL { (changes[path] == nil ? bundle : package ?? bundle).appendingPathComponent(path) }
        /// Changed itself: not the sheet it lies on because of another figure.
        func has(_ place: Exhibit.Place) -> Bool { changes[place.path]?.contains { $0 == Workshop.key(place) || $0 == Workshop.key(place.sheet) } ?? false }
        var isEmpty: Bool { changes.isEmpty }
    }
    var changes: Changes {
        let mod = mine.map(store.fitting)
        return Changes(changes: mod?.changes ?? [:], package: mod.map(store.package), bundle: store.bundle)
    }

    /// What goes in the place of something: a new file, or bytes to write over a copy of the old one, which may be large.
    enum Made: Equatable, Sendable {
        struct Patch: Equatable, Sendable { var at: UInt64; var bytes: Data }
        case file(Data), patches([Patch])

        var hasContent: Bool {
            switch self {
            case .file(let data): !data.isEmpty
            case .patches(let parts): parts.contains { !$0.bytes.isEmpty }
            }
        }

        /// `original`: what the patches are for, when `url` isn't there yet.
        fileprivate func put(at url: URL, over original: URL) throws {
            let fm = FileManager.default
            try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            switch self {
            case .file(let data): try data.write(to: url)
            case .patches(let patches):
                // A copy costs no storage on iOS: the two share all that is the same.
                if !fm.fileExists(atPath: url.path) {
                    try fm.copyItem(at: original, to: url)
                    try fm.setAttributes([.posixPermissions: 0o644], ofItemAtPath: url.path)
                }
                let handle = try FileHandle(forUpdating: url)
                defer { try? handle.close() }
                let size = try handle.seekToEnd()
                for patch in patches {
                    guard patch.at <= size, UInt64(patch.bytes.count) <= size - patch.at else { throw WorkshopError.cannotChange }
                    try handle.seek(toOffset: patch.at)
                    try handle.write(contentsOf: patch.bytes)
                }
            }
        }
    }

    /// Changes the game's files: `make` gets what is there now, the player's version or the game's own, and answers what to put
    /// there, or nil when this one can't be changed. `places` are what the change is about; `make` gets those of one sheet at a
    /// time. `isGames`: what is put there is the game's own too, from another place.
    func change(_ places: [Exhibit.Place], isGames: Bool = false, make: (URL, [Exhibit.Place]) throws -> Made?) throws {
        try edit { folder, changes, gamesOwn in
            var done = 0
            // A copy that can only be looked at, in an archive for example, is no reason to leave the others as they are.
            for places in Self.bySheet(places.filter { !$0.isFixed }) {
                let path = places[0].path, own = folder.appendingPathComponent(path), original = store.bundle.appendingPathComponent(path), has = changes[path] != nil
                guard let made = try make(has ? own : original, places) else { continue }
                try made.put(at: own, over: original)
                let keys = places.map(Self.key)
                // A new figure on the game's sheet leaves all the others there. A whole new file leaves nothing.
                let left = keys.contains("") ? [] : has ? gamesOwn[path] ?? [] : [""], games = Self.without(keys, left) + (isGames ? keys : [])
                gamesOwn[path] = games.isEmpty ? nil : games
                changes[path] = keys.contains("") ? [""] : Self.without(keys, changes[path] ?? []) + keys
                done += 1
            }
            guard done > 0 else { throw WorkshopError.cannotChange }
        }
    }

    /// Back to the game's own. A file with other changes on it stays; `restore` puts the old things back in it: it gets the
    /// player's file, the game's own, and the places. What is the game's already, because another page was faster, is left alone.
    func undo(_ places: [Exhibit.Place], restore: (URL, URL, [Exhibit.Place]) throws -> Made?) throws {
        struct NothingToDo: Error {}
        do { try edit { folder, changes, gamesOwn in
            var done = 0
            for places in Self.bySheet(places) {
                let path = places[0].path, sheet = Self.sheet(places[0])
                guard let before = changes[path], before.contains(where: { Self.sheet(of: $0) == sheet }) else { continue }
                // On a whole new sheet some figures can be the game's again.
                let places = places.filter { let key = Self.key($0); return key == sheet || before.contains(key) || (before.contains(sheet) && gamesOwn[path]?.contains(key) != true) }
                let keys = places.map(Self.key)
                guard !keys.isEmpty else { continue }
                done += 1
                let left = Self.without(keys, before), own = folder.appendingPathComponent(path)
                if left.isEmpty {
                    changes[path] = nil
                    gamesOwn[path] = nil
                    try FileManager.default.removeItem(at: own)
                } else {
                    // The last one on a sheet: then all of that is the game's own again.
                    let isLast = !left.contains { Self.sheet(of: $0) == sheet }
                    guard let made = try restore(own, store.bundle.appendingPathComponent(path), isLast ? [places[0].sheet] : places) else { throw WorkshopError.cannotChange }
                    try made.put(at: own, over: own)
                    changes[path] = left
                    gamesOwn[path] = Self.without(isLast ? [sheet] : keys, gamesOwn[path] ?? []) + (isLast ? [] : keys)
                }
            }
            guard done > 0 else { throw NothingToDo() }
        } } catch is NothingToDo {}
    }

    /// All that lie on one picture together, as it is written as a whole.
    private static func bySheet(_ places: [Exhibit.Place]) -> [[Exhibit.Place]] {
        Dictionary(grouping: places) { $0.path + mark + sheet($0) }.sorted { $0.key < $1.key }.map(\.value)
    }

    private func edit(_ work: (URL, inout [String: [String]], inout [String: [String]]) throws -> Void) throws {
        try store.make(replacing: { $0.changes != nil }, atTop: false) { folder, old in
            let old = old.map(store.fitting)
            var changes = old?.changes ?? [:], gamesOwn = old?.gamesOwn ?? [:]
            for path in ModStore.files(in: folder) where changes[path] == nil { try FileManager.default.removeItem(at: folder.appendingPathComponent(path)) }
            try work(folder, &changes, &gamesOwn)
            guard !changes.isEmpty else { return nil }
            var mod = old ?? Mod(id: "", info: ModInfo(name: "My mod"), versions: nil, isOn: true, files: 0)
            mod.changes = changes
            mod.gamesOwn = gamesOwn.isEmpty ? nil : gamesOwn
            mod.madeWith = GameFolder.version(of: store.bundle)
            mod.originals = Dictionary(uniqueKeysWithValues: changes.keys.compactMap { path in
                // Of the version that the game's part of the file is from. There was none on it before? Then it is this one.
                let kept = old?.gamesOwn?[path] == nil ? nil : old?.originals?[path]
                return (kept ?? ModStore.mark(store.bundle.appendingPathComponent(path))).map { (path, $0) }
            })
            return mod
        }
    }

    /// What the engine does while a remix is made. Both are called from several threads, get the game's own file, and answer
    /// what to put there, or nil when it stays as it is.
    struct Hands: Sendable {
        /// Draws others over a picture or the figures on it, and gives all of it a look.
        var paint: @Sendable (URL, Remix.Repaint, Remix.Look?, inout Int) -> Made?
        var sound: @Sendable (URL, Exhibit.Place, Remix.Loan) -> Made?
    }

    struct Outcome: Sendable {
        var pictures = 0, sounds = 0, skippedPictures = 0, skippedSounds = 0
        var filtered = 0, skippedFilters = 0
        var sheets = 0, missedSheets = 0
        var failures: [String] = []
        mutating func failed(_ place: Exhibit.Place) {
            if failures.count < 12 { failures.append(place.path + (place.part.map { " · " + $0 } ?? "")) }
        }
        var wantedPictures = false, wantedSounds = false
        var swaps: Int { pictures + sounds }
        var summary: String {
            var lines: [String] = []
            let attempts = swaps + skippedPictures + skippedSounds
            if attempts > 0 { lines.append("\(100 * swaps / attempts)% of matched replacements written") }
            if pictures + skippedPictures > 0 { lines.append("Textures replaced: \(pictures) of \(pictures + skippedPictures)") }
            if sheets + missedSheets > 0 { lines.append("Sprite sheets: \(sheets) of \(sheets + missedSheets)") }
            if sounds + skippedSounds > 0 { lines.append("Sounds replaced: \(sounds) of \(sounds + skippedSounds)") }
            if wantedPictures && pictures + skippedPictures == 0 { lines.append("No compatible texture matches found.") }
            if wantedSounds && sounds + skippedSounds == 0 { lines.append("No compatible sound matches found.") }
            if filtered + skippedFilters > 0 { lines.append("Filter-only images: \(filtered) of \(filtered + skippedFilters)") }
            if skippedPictures + skippedSounds + skippedFilters > 0 {
                lines.append("Some files could not be converted or fitted into the game’s format. Those originals were kept.")
            }
            if !failures.isEmpty { lines.append("Check these in Remix Studio"); lines += failures.sorted().prefix(4) }
            return lines.joined(separator: "\n")
        }
    }

    /// Makes the remix, in the place of an earlier one. It is the first mod in the list, so whatever else is changed shows.
    /// `others`: the games to take from, which are only read; none: the game itself. `progress` gets 0...1 and answers whether
    /// to go on.
    @discardableResult
    func remix(_ remix: Remix, of museum: GameMuseum, from others: [Remix.Game] = [], with hands: Hands, progress: @escaping @Sendable (Double) -> Bool) throws -> Outcome {
        var random = SeededRandom(UInt64(remix.seed ?? Remix.newSeed))
        let bundle = store.bundle, museum = museum.inOneOrder
        let scope = remix.focused ? remix.scope : .all
        // Filter destinations only after matching. Removing figures earlier
        // could make their entire atlas appear eligible as a loose texture.
        var eligible = Set<Exhibit.Place>()
        if scope != .all {
            for kind in Exhibit.Kind.allCases {
                for exhibit in museum.all(kind) where scope.includes(exhibit) { eligible.formUnion(exhibit.places) }
            }
        }
        var jobs: [Job] = []
        if remix.mixedSounds {
            var backups: [Exhibit.Place: [Remix.Loan]] = [:]
            func remember(_ place: Exhibit.Place, _ loans: [Remix.Loan]) {
                if !loans.isEmpty { backups[place] = loans }
            }
            let sounds: [Exhibit.Place: Remix.Loan]
            if remix.focused {
                sounds = Remix.focusedSounds((bundle, museum), from: others, strictness: remix.strictness, also: remember, using: &random)
            } else if others.isEmpty {
                sounds = Remix.mixed(museum, also: { target, places in
                    remember(target, places.map { Remix.Loan(bundle: bundle, place: $0) })
                }, using: &random).mapValues { Remix.Loan(bundle: bundle, place: $0) }
            } else {
                sounds = Remix.borrowed(museum, from: others, also: remember, using: &random)
            }
            for (place, first) in sounds where !remix.locked.contains(place.path) && (scope == .all || eligible.contains(place)) {
                var loans = [first] + (backups[place] ?? [])
                let choice = loans.remove(at: max(0, remix.rolls[place.path] ?? 0) % loans.count)
                jobs.append(.sound(place, choice, loans))
            }
        }
        var pictures: [Exhibit.Place: Remix.Repaint] = [:]
        if remix.mixedPictures { for one in Remix.shuffled((bundle, museum), from: others, focused: remix.focused, strictness: remix.strictness, using: &random) where !remix.locked.contains(one.sheet.path) {
                var adjusted = one
                if scope != .all {
                    adjusted.puts.removeAll { put in
                        var place = one.sheet
                        place.figure = put.figure
                        return !eligible.contains(place)
                    }
                    if adjusted.puts.isEmpty { continue }
                }
                for i in adjusted.puts.indices {
                    var loans = [adjusted.puts[i].from] + adjusted.puts[i].alternatives
                    adjusted.puts[i].from = loans.remove(at: max(0, remix.rolls[one.sheet.path] ?? 0) % loans.count)
                    adjusted.puts[i].alternatives = loans
                }
                pictures[one.sheet] = adjusted
            }
        }
        if remix.isMixed && jobs.isEmpty && pictures.isEmpty { throw WorkshopError.nothingToRemix }
        if remix.look != nil && scope == .all {
            for place in (museum.all(.picture) + museum.all(.figure)).flatMap(\.places) where !place.isFixed && !remix.locked.contains(place.path) && pictures[place.sheet] == nil { pictures[place.sheet] = Remix.Repaint(sheet: place.sheet, puts: []) }
        }
        jobs += pictures.values.map(Job.picture)
        jobs.sort { ($0.packed, $0.name) < ($1.packed, $1.name) }
        let work = Work(jobs)
        try store.make(replacing: { $0.remix != nil }, atTop: true, goOn: { progress(1) }) { folder, old in
            let fm = FileManager.default
            // Nothing of the earlier one is used.
            try fm.removeItem(at: folder)
            try fm.createDirectory(at: folder, withIntermediateDirectories: true)
            guard !remix.isNothing else { return nil }
            // No more at once than there are fast processors on a phone: a large sheet needs 64 MB while it is changed.
            DispatchQueue.concurrentPerform(iterations: 2) { _ in
                while let job = work.next(progress) {
                    autoreleasepool {
                        let place = job.place, original = bundle.appendingPathComponent(place.path), new = folder.appendingPathComponent(place.path)
                        switch job {
                        case .sound(_, let first, let alternatives):
                            for loan in [first] + alternatives {
                                let source = loan.bundle.appendingPathComponent(loan.place.path)
                                if loan.place.part == nil, place.part == nil, loan.place.fileKind == place.fileKind,
                                   loan.bundle == bundle || !place.takesAnySound {
                                    guard fm.isReadableFile(atPath: source.path),
                                          let size = try? source.resourceValues(forKeys: [.fileSizeKey]).fileSize, size > 0 else { continue }
                                    work.write {
                                        try fm.createDirectory(at: new.deletingLastPathComponent(), withIntermediateDirectories: true)
                                        try fm.copyItem(at: source, to: new)
                                        $0.sounds += 1
                                    }
                                    return
                                }
                                if let made = hands.sound(original, place, loan), made.hasContent {
                                    work.write {
                                        try made.put(at: new, over: original)
                                        $0.sounds += 1
                                    }
                                    return
                                }
                            }
                            work.write { $0.skippedSounds += 1; $0.failed(place) }
                        case .picture(let repaint):
                            var drawing = repaint
                            for _ in 0...2 {
                                var drawn = drawing.puts.count
                                if let made = hands.paint(original, drawing, remix.look, &drawn), made.hasContent,
                                   drawing.puts.isEmpty || drawn > 0 && (!remix.focused || drawn == drawing.puts.count) {
                                    work.write {
                                        try made.put(at: new, over: original)
                                        if drawing.puts.isEmpty { $0.filtered += 1 }
                                        if drawing.puts.first?.figure != nil { $0.sheets += 1 }
                                        $0.pictures += drawn
                                        $0.skippedPictures += drawing.puts.count - drawn
                                    }
                                    return
                                }
                                // Compressed pieces can overflow their slot with one donor but fit with another.
                                var retry = false
                                for i in drawing.puts.indices where !drawing.puts[i].alternatives.isEmpty {
                                    let next = drawing.puts[i].alternatives.removeFirst()
                                    drawing.puts[i].from = next
                                    retry = true
                                }
                                if !retry { break }
                            }
                            work.write {
                                $0.failed(place)
                                if repaint.puts.first?.figure != nil { $0.missedSheets += 1 }
                                if repaint.puts.isEmpty { $0.skippedFilters += 1 }
                                $0.skippedPictures += repaint.puts.count
                            }
                        }
                    }
                }
            }
            if let error = work.error { throw error }
            if remix.isMixed && work.outcome.swaps == 0 && work.outcome.skippedPictures + work.outcome.skippedSounds > 0 {
                throw WorkshopError.conversionFailed
            }
            if work.outcome.swaps + work.outcome.filtered == 0 { throw WorkshopError.nothingToRemix }
            guard progress(1) else { throw CancellationError() }
            return Mod(id: "", info: ModInfo(name: "Remix: " + remix.name), versions: nil, isOn: true, files: 0, madeWith: GameFolder.version(of: bundle), remix: remix)
        }
        var result = work.outcome
        result.wantedPictures = remix.mixedPictures
        result.wantedSounds = remix.mixedSounds
        return result
    }

    private enum Job: Sendable {
        case picture(Remix.Repaint), sound(Exhibit.Place, Remix.Loan, [Remix.Loan])
        var place: Exhibit.Place { switch self { case .picture(let one): one.sheet; case .sound(let place, _, _): place } }
        var name: String { place.path + mark + (place.part ?? "") }
        /// The packed file that what goes there comes out of. To unpack it takes a moment, and only the last one stays open: all
        /// that is in the same one is done together.
        var packed: String {
            let from = switch self { case .picture(let one): one.puts.first?.from; case .sound(_, let loan, _): loan }
            guard let from, let wrap = from.place.part?.first, "bs".contains(wrap) else { return "" }
            return from.bundle.path + "/" + from.place.path
        }
    }

    /// What is still to do, for the threads that do it.
    private final class Work: @unchecked Sendable {
        private let lock = NSLock()
        private let jobs: [Job]
        private var index = 0
        private(set) var outcome = Outcome()
        private(set) var error: (any Error)?
        init(_ jobs: [Job]) { self.jobs = jobs }

        func next(_ progress: (Double) -> Bool) -> Job? {
            lock.withLock {
                guard error == nil, index < jobs.count else { return nil }
                guard progress(Double(index) / Double(jobs.count)) else { error = CancellationError(); return nil }
                index += 1
                return jobs[index - 1]
            }
        }
        /// One at a time: two can change parts of one file.
        func write(_ write: (inout Outcome) throws -> Void) {
            lock.withLock {
                guard error == nil else { return }
                do { try write(&outcome) } catch { self.error = error }
            }
        }
    }
}

enum WorkshopError: LocalizedError, Equatable {
    case cannotChange, nothingToRemix, noSound, conversionFailed
    /// The game's sound is packed, and the new one isn't of the same kind.
    case needs(kind: String)
    /// It lies inside a file, where there is no room for more.
    case tooLong
    var errorDescription: String? {
        switch self {
        case .conversionFailed: "None of the matched textures or sounds could be written in the game’s format. Your previous setup is unchanged."
        case .cannotChange: "This one is packed in a way that can't be written again, so it can only be looked at."
        case .nothingToRemix: "Nothing was found in this game that can be remixed."
        case .needs(let kind): "The game's own sound is a .\(kind) file, and it may read it with code of its own. So only another .\(kind) file can take its place."
        case .tooLong: "The game keeps this sound inside a larger file, with no room for a longer one. Try a shorter file, or one with fewer kilobits a second."
        case .noSound: "There is no sound in this file that can be read."
        }
    }
}

#if !canImport(ObjectiveC)
private func autoreleasepool(_ work: () -> Void) { work() }   // the tests also run on Linux
#endif
