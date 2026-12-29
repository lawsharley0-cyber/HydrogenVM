import Foundation

// "Game tweaks": the numbers in a game's own files that say how it behaves (how hard a sword hits, how long a shield lasts),
// made larger, smaller or mixed up. What comes out is a mod: the game itself is never changed. No UI here:
// tools/tests/swift/GameValueTests.swift tests it.

/// What the player wants changed. Only how much, and none of the game's own content, so it still fits after an update.
struct Tweaks: Codable, Equatable, Sendable {
    enum Change: Codable, Hashable, Sendable {
        case times(Double)
        /// Each value by itself, between a quarter and four times as much.
        case random
    }
    /// All of a kind: "damage".
    var kinds: [String: Change] = [:]
    /// All of one name in a file: "weapons.csv/damage".
    var families: [String: Change] = [:]
    /// One value: its file and its id in it.
    var single: [String: [String: ValueFile.Value]] = [:]
    /// So that the same wish gives the same numbers again.
    var seed: UInt64 = 1

    var isNothing: Bool { kinds.isEmpty && families.isEmpty && single.values.allSatisfy(\.isEmpty) }

    /// "Damage ×3, speed mixed up"
    var name: String {
        let parts = ValueKind.rules.compactMap { kind in kinds[kind.rawValue].map { "\(kind.rawValue) \($0.text)" } }
        let others = families.count + single.values.reduce(0) { $0 + $1.count }
        let all = parts + (others > 0 ? ["\(others) \(parts.isEmpty ? "" : "more ")change\(others == 1 ? "" : "s")"] : [])
        let text = all.joined(separator: ", ")
        return text.prefix(1).uppercased() + text.dropFirst()
    }
}
extension Tweaks.Change {
    var text: String {
        switch self {
        case .times(let factor): "×" + factor.formatted(.number.precision(.fractionLength(0...2)).locale(Locale(identifier: "en_US")))
        case .random: "mixed up"
        }
    }
}

/// The numbers in a game's files that say how it behaves.
struct GameRules: Sendable {
    /// All values of one name in one file: the damage of every weapon.
    struct Family: Identifiable, Sendable {
        let file: String
        let title: String
        let kind: ValueKind
        let values: [GameValue]
        var labels: [[String]: String] = [:]
        /// What means "always" for a chance: 1 where all of them are fractions, 100 for percent, and nil for one in thousands.
        let certain: Double?
        var id: String { file + "/" + title }

        init(file: String, title: String, kind: ValueKind, values: [GameValue]) {
            (self.file, self.title, self.kind, self.values) = (file, title, kind, values)
            // A 1 among larger ones is one percent, and so is a whole one that says so: "critPercent": 1.
            var most = values.reduce(0) { max($0, abs($1.value.number ?? 0)) }
            if most == 1, !Set(ValueName.words(title)).isDisjoint(with: ["percent", "percentage", "pct"]), values.allSatisfy({ if case .whole = $0.value { true } else { false } }) { most = 100 }
            certain = most <= 1 ? 1 : most <= 100 ? 100 : nil
        }
    }
    /// The families that changes of a kind reach, by kind.
    var families: [Family] = []

    var kinds: [ValueKind] { ValueKind.rules.filter { kind in families.contains { $0.kind == kind } } }
    /// The largest tables first: a level's own numbers matter less than those of all weapons.
    func families(of kind: ValueKind) -> [Family] {
        families.enumerated().filter { $0.element.kind == kind }.sorted { ($1.element.values.count, $0.offset) < ($0.element.values.count, $1.offset) }.map(\.element)
    }

    static let types: Set = ["plist", "json", "xml", "csv", "tsv", "txt", "ini", "cfg", "conf", "config", "lua", "properties", "dat", "data", "def", "js", "script"]
    static let largest = 4 << 20

    /// What a game can read, but what doesn't say how it behaves.
    private static func isOther(_ path: String) -> Bool {
        let parts = path.lowercased().split(separator: "/").map(String.init), name = parts.last ?? ""
        if ["info.plist", "resourcerules.plist", "entitlements.plist", "coderesources", "itunesmetadata.plist", "version.plist", "archived-expanded-entitlements.xcent", "androidmanifest.xml"].contains(name) { return true }
        // Its texts, its signature, its settings page, and other people's parts of it.
        if parts.dropLast().contains(where: { $0.hasSuffix(".lproj") || $0.hasSuffix(".framework") || $0.hasSuffix(".nib") || $0.hasSuffix(".storyboardc") || ["_codesignature", "sc_info", "meta-inf"].contains($0) }) { return true }
        return ["license", "licence", "readme", "credits", "changelog", "billing", "iap", "products"].contains { name.hasPrefix($0) } || ["particle", "emitter"].contains { name.contains($0) }
    }
    /// About the machine and not about the game: with half of its memory a game doesn't behave otherwise, it stops.
    private static func isTechnical(_ value: GameValue) -> Bool {
        // How things stand, and not how they work: "seconds since the last visit".
        if !Set(ValueName.words(value.entry.name)).isDisjoint(with: ["last", "since", "elapsed", "remaining"]) { return true }
        let all = ([value.entry.name] + value.entry.path).map { $0.lowercased().filter(\.isLetter) }
        let words = ["framerate", "fps", "bandwidth", "internet", "clientrate", "texture", "lod", "shadow", "memory", "pool", "cache", "buffer", "resolution", "font", "logging", "thread", "socket", "network", "netdriver", "ipdrv", "onlinesub",
                     "systemsettings", "windrv", "unrealed", "editor", "compil", "shader", "render", "streaming", "cooker", "lightmass", "bytes", "version", "screen", "viewport", "analytics", "keybind", "bindings", "input", "pitch", "volume", "alpha", "color", "colour"]
        return all.contains { name in words.contains { name.contains($0) } }
    }
    /// A sheet's figures, a letter's place, a skeleton: numbers about pictures. One that a tool wrote says so at the top.
    private static func isPicture(_ file: ValueFile) -> Bool {
        let tops = Set(file.entries.prefix(4000).compactMap { ($0.path.first ?? $0.name).lowercased() })
        if !tops.isDisjoint(with: ["frames", "textureatlas", "skeleton", "bones", "glyphs", "chars", "common", "kerning", "tileset"]) { return true }
        return file.entries.prefix(40).contains { ["texturefilename", "texturepacker", "tilewidth"].contains($0.name.lowercased()) }
    }

    /// Looks through the game. `goOn` is asked between files.
    static func read(_ bundle: URL, goOn: () -> Bool = { true }) -> GameRules {
        var paths: [String] = []
        let size = FileAttributeKey.size
        FolderWalk.files(below: bundle) { path, about in
            let type = (path as NSString).pathExtension.lowercased()
            if types.contains(type) || (path as NSString).lastPathComponent.lowercased().hasPrefix("coalesced"), !isOther(path), let bytes = (about[size] as? NSNumber)?.intValue, bytes > 2, bytes <= largest { paths.append(path) }
        }
        var rules = GameRules()
        for path in paths.sorted() {
            guard goOn() else { break }
            autoreleasepool {
                guard let data = try? Data(contentsOf: bundle.appendingPathComponent(path)), let file = ValueFile(data, type: (path as NSString).pathExtension), !isPicture(file) else { return }
                rules.families += families(in: file, path: path)
            }
        }
        return rules
    }

    static func families(in file: ValueFile, path: String) -> [Family] {
        var order: [String] = [], all: [String: [GameValue]] = [:]
        var labels: [[String]: String] = [:]
        for value in GameValue.all(in: file, kinds: ValueKind.rules) {
            if !value.isNoise, case .text(let text) = value.value, !text.isEmpty, text.count <= 120,
               ["name", "displayname", "itemname", "title"].contains(ValueName.words(value.entry.name).joined()) {
                labels[value.entry.path] = text
            }
            guard let kind = value.kind, value.value.number != nil, !isTechnical(value) else { continue }
            let title = kind.rawValue + "/" + value.title
            if all[title] == nil { order.append(title) }
            all[title, default: []].append(value)
        }
        return order.map { title in
            var family = Family(file: path, title: all[title]![0].title, kind: all[title]![0].kind!, values: all[title]!)
            family.labels = labels
            return family
        }
    }
}

extension Tweaks {
    /// What a value becomes. nil: it stays.
    func new(_ value: GameValue, in family: GameRules.Family) -> ValueFile.Value? {
        if let own = single[family.file]?[value.id] { return own == value.value ? nil : own }
        guard let change = families[family.id] ?? kinds[family.kind.rawValue], let old = value.value.number, old != 0 else { return nil }
        let factor: Double
        switch change {
        case .times(let much): factor = much
        case .random:
            // The same for the same value, whatever else is in the file.
            var hash = seed ^ 0xcbf2_9ce4_8422_2325
            for byte in (family.file + "/" + value.id).utf8 { hash = (hash ^ UInt64(byte)) &* 0x100_0000_01b3 }
            hash = (hash ^ hash >> 33) &* 0xff51_afd7_ed55_8ccd
            factor = pow(4, Double(hash >> 11) / Double(1 << 53) * 2 - 1)
        }
        var new = old * factor
        // More than certain is nothing a game is ready for.
        if family.kind == .chance, let certain = family.certain { new = min(max(new, -certain), certain) }
        guard new.isFinite else { return nil }
        if case .whole = value.value {
            // Half of 1 is still something. And many games count with 32 bits.
            let whole = min(max(new.rounded(), -Double(Int32.max)), Double(Int32.max)), number = Int64(whole == 0 ? (old < 0 ? -1 : 1) : whole)
            return .whole(number) == value.value ? nil : .whole(number)
        }
        // As a person would write it.
        let short = (new * 10_000).rounded() / 10_000
        return .broken(short == 0 ? new : short) == value.value ? nil : .broken(short == 0 ? new : short)
    }
}

#if !canImport(ObjectiveC)
private func autoreleasepool(_ work: () -> Void) { work() }   // the tests also run on Linux
#endif

/// Makes the mod.
struct TweakMaker: Sendable {
    let store: ModStore

    private var mod: Mod? { store.mods.first { $0.tweaks != nil } }
    var tweaks: Tweaks? { mod?.tweaks }
    /// The game was updated since: the same wish has to be made again.
    var isOutdated: Bool { mod.map { $0.madeWith != GameFolder.version(of: store.bundle) } ?? false }

    enum Failure: LocalizedError {
        case nothing
        var errorDescription: String? { "None of this fits the game any more. Nothing was changed." }
    }

    /// The mod with these tweaks, in the place of an earlier one: each file anew from the game's own. No tweaks: it goes.
    func make(_ tweaks: Tweaks, rules: GameRules, goOn: @escaping @Sendable () -> Bool = { true }) throws {
        try store.make(replacing: { $0.tweaks != nil }, atTop: false, goOn: goOn) { folder, _ in
            let fm = FileManager.default
            try fm.removeItem(at: folder)
            try fm.createDirectory(at: folder, withIntermediateDirectories: true)
            guard !tweaks.isNothing else { return nil }
            var changed = 0
            for (path, families) in Dictionary(grouping: rules.families, by: \.file) {
                guard goOn() else { throw CancellationError() }
                let news = families.flatMap { family in family.values.compactMap { value in tweaks.new(value, in: family).map { (value.id, $0) } } }
                guard !news.isEmpty else { continue }
                // Read now: the list can be older than an update of the game.
                let data = try Data(contentsOf: store.bundle.appendingPathComponent(path))
                guard let file = ValueFile(data, type: (path as NSString).pathExtension) else { continue }
                let now = Dictionary(uniqueKeysWithValues: GameValue.all(in: file, kinds: ValueKind.rules).map { ($0.id, $0.entry) })
                let changes = news.compactMap { id, value in now[id].map { (entry: $0, value: value) } }
                // One value that a file can't take must not cost all the others.
                var new = data
                if let all = try? file.changing(changes) { new = all; changed += changes.count } else {
                    for (id, value) in news {
                        guard let file = ValueFile(new, type: (path as NSString).pathExtension), let entry = GameValue.all(in: file, kinds: ValueKind.rules).first(where: { $0.id == id })?.entry,
                              let one = try? file.changing([(entry, value)]) else { continue }
                        new = one
                        changed += 1
                    }
                }
                guard new != data else { continue }
                let target = folder.appendingPathComponent(path)
                try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
                try new.write(to: target)
            }
            guard changed > 0 else { throw Failure.nothing }
            return Mod(id: "", info: ModInfo(name: "Tweaks: " + tweaks.name), versions: nil, isOn: true, files: 0, madeWith: GameFolder.version(of: store.bundle), tweaks: tweaks)
        }
    }
}

extension GameRules {
    struct Item: Identifiable, Sendable {
        struct Key: Hashable, Sendable {
            let file: String
            let path: [String]
        }
        let id: Key
        let name: String
        var fields: [GameValue] = []
    }

    // The HUD delta can suggest an item, but never establishes its identity.
    func candidates(delta: Double) -> [Item] {
        guard delta.isFinite, delta != 0 else { return [] }
        return items.filter { item in
            item.fields.contains { field in
                guard let number = field.value.number else { return false }
                return abs(abs(number) - abs(delta)) < 0.0001
            }
        }
    }

    // Never combine two objects because their display names happen to agree.
    var items: [Item] {
        var grouped: [Item.Key: Item] = [:]
        for family in families {
            for value in family.values {
                var path = value.entry.path
                if ValueName.words(value.entry.name).allSatisfy(ValueName.sayNothing.contains), !path.isEmpty {
                    path.removeLast()
                }
                while let last = path.last, ["stats", "properties", "combat", "attributes"].contains(last.lowercased()) {
                    path.removeLast()
                }
                let key = Item.Key(file: family.file, path: path)
                let place = path.map(ValueName.title).joined(separator: ", ")
                let name = family.labels[path] ?? (place.isEmpty ? (family.file as NSString).lastPathComponent : place)
                grouped[key, default: Item(id: key, name: name)].fields.append(value)
            }
        }
        return grouped.values.sorted { ($0.name, $0.id.file, $0.fields[0].index) < ($1.name, $1.id.file, $1.fields[0].index) }
    }
}

extension GameRules.Item {
    /// Only offer a copy between unambiguous fields of the same semantic kind,
    /// name and numeric storage. Never carry over the source field identifier.
    func counterpart(for target: GameValue) -> GameValue? {
        let matching = fields.filter { other in
            guard target.kind == other.kind,
                  ValueName.words(target.title) == ValueName.words(other.title) else { return false }
            switch (target.value, other.value) {
            case (.whole, .whole), (.broken, .broken): return true
            default: return false
            }
        }
        return matching.count == 1 ? matching[0] : nil
    }
}

extension GameRules.Item {
    static func search(_ query: String, in list: [Self]) -> [Self] {
        let terms = ValueName.words(query)
        guard !terms.isEmpty else { return Array(list.prefix(31)) }
        let compact = terms.joined()
        let number = Double(query.trimmingCharacters(in: .whitespacesAndNewlines))
        func rank(_ item: Self) -> Int? {
            if let number {
                return item.fields.contains { $0.value.number == number } ? 100 : nil
            }
            let name = ValueName.words(item.name).joined()
            if name == compact { return 1000 }
            if name.contains(compact) { return 800 }
            if name.count >= 3 && compact.contains(name) { return 600 + min(100, name.count) }
            let keys = item.fields.map { ValueName.words($0.title).joined() }
            if keys.contains(compact) || (["knockback", "kickback", "pushback"].contains(compact) &&
                keys.contains(where: { ["knockback", "kickback", "pushback"].contains($0) })) { return 500 }
            let haystack = name + " " + item.id.file.lowercased() + " " + keys.joined(separator: " ")
            if terms.allSatisfy({ haystack.contains($0) }) { return 400 }
            let hits = terms.filter { $0.count >= 3 && name.contains($0) }.count
            return hits == 0 ? nil : hits
        }
        return list.enumerated().compactMap { index, item in rank(item).map { (-$0, index) } }
            .sorted { $0 < $1 }.prefix(31).map { list[$0.1] }
    }
}

enum ItemProperty {
    static func help(_ label: String) -> String? {
        let key = label.lowercased().filter(\.isLetter)
        func has(_ parts: String...) -> Bool { parts.contains { key.contains($0) } }
        if has("knockback", "kickback", "pushback") { return "How hard a hit pushes the target away. Resistant targets may move less." }
        if has("recoil") { return "How far firing pushes the user or weapon back." }
        if has("usetime", "cooldown", "interval", "useanimation", "delay") { return "Time per use or animation. Smaller values usually allow faster attacks." }
        if has("shootspeed", "projectilespeed", "velocity") { return "How fast the projectile travels, independent of how often you fire." }
        if has("crit") { return "Critical hit chance affects how often a hit deals bonus damage." }
        if has("damage", "dmg") { return "Hit strength. Armor, ammunition and bonuses can change the damage you see." }
        if has("hitbox") { return "Collision bounds. Larger values can let hits connect from farther away." }
        if has("size", "scale", "width", "height") { return "Object dimensions. Scaling a picture may leave the collision area unchanged." }
        if has("speed", "firerate", "rateoffire") { return "Higher attack speed usually means more attacks per second. Movement speed affects travel instead." }
        if has("range", "reach") { return "How far the attack can reach." }
        return nil
    }
}
