import Foundation

// The numbers, switches and words in a game's files, in words a player knows: what the save editor and the game tweaks show.
// ValueFile.swift reads and changes the files. No UI here: tools/tests/swift/GameValueTests.swift tests it.

/// What a value is about, by its name.
enum ValueKind: String, CaseIterable, Identifiable, Codable, Sendable {
    case money, lives, progress, score, items
    case damage, blast, health, speed, time, price, reward, amount, chance, size
    var id: String { rawValue }

    /// The kinds that a save has, and those of a game's own rules.
    static let saved: [ValueKind] = [.money, .lives, .items, .progress, .score]
    static let rules: [ValueKind] = [.damage, .blast, .health, .speed, .time, .price, .reward, .amount, .chance, .size]

    /// Whole words of a name, and what may stand inside a longer one ("totalcoins").
    private var words: (whole: Set<String>, inside: [String]) {
        switch self {
        case .money: (["gem", "gems", "buck", "bucks", "bux", "money", "ruby", "rubies", "tokens", "credit", "credits", "dollar", "dollars", "silver", "pearls", "jewels", "balance"], ["coin", "cash", "gold", "diamond", "crystal", "currency"])
        case .lives: (["life", "lives", "heart", "hearts", "health", "hp", "energy", "stamina", "continues", "mana"], [])
        case .items: (["ammo", "arrows", "bombs", "bullets", "potion", "potions", "keys", "boosts", "boosters", "hints", "tickets", "quantity", "inventory", "eggs", "seeds", "skips"], ["powerup"])
        case .progress: (["level", "levels", "stage", "world", "chapter", "episode", "wave", "rank", "star", "stars", "mission", "day", "floor", "completed", "progress", "round"], ["unlock"])
        case .score: (["best", "xp", "exp", "experience", "points", "record", "trophies", "distance", "kills", "wins"], ["score"])
        case .damage: (["damage", "dmg", "attack", "atk", "strength", "power", "hurt", "hit", "firepower"], ["damage"])
        case .blast: (["blast", "splash", "radius", "range", "reach"], ["explo", "radius"])
        case .health: (["health", "hp", "hitpoints", "life", "lives", "armor", "armour", "shield", "defense", "defence", "energy", "stamina"], ["health"])
        case .speed: (["knockback", "recoil", "firerate", "usespeed", "speed", "velocity", "vel", "accel", "acceleration", "gravity", "jump", "thrust", "force", "rate", "friction"], ["speed", "velocity", "gravity"])
        case .time: (["time", "timer", "duration", "delay", "cooldown", "reload", "interval", "seconds", "secs", "sec", "minutes", "hours", "wait", "lifetime", "lifespan"], ["duration", "cooldown"])
        case .price: (["price", "cost", "costs"], ["price"])
        case .reward: (["reward", "rewards", "bonus", "prize", "pay", "payout", "income", "profit", "multiplier", "coins", "gold", "gems", "points", "score", "xp"], ["reward"])
        case .amount: (["ammo", "capacity", "count", "max", "limit", "amount", "quantity", "stack", "spawn", "clip", "magazine", "bullets"], [])
        case .chance: (["chance", "probability", "odds", "percent", "percentage", "drop", "luck"], ["probab"])
        case .size: (["size", "scale"], [])
        }
    }
    private func fits(_ name: [String]) -> Bool {
        let (whole, inside) = words
        return name.contains { word in whole.contains(word) || inside.contains { word.contains($0) } }
    }

    /// What a name is about, among `kinds`.
    fileprivate static func about(_ name: [String], among kinds: [ValueKind]) -> ValueKind? {
        guard kinds.contains(.damage) else { return kinds.first { $0.fits(name) } }
        // In the names of rules the last word says what it is, and those before it of what: the range of an attack isn't damage.
        // "Cost 24 hours": which cost, and no time.
        let units: Set = ["sec", "secs", "seconds", "minutes", "hours"]
        let first = name.firstIndex(of: "per").map { Array(name[..<$0]) } ?? name
        let own = first.indices.filter { $0 == 0 || !units.contains(first[$0]) || !first[$0 - 1].allSatisfy(\.isNumber) }.map { first[$0] }, all = own.joined()
        if all.contains("hitpoint") { return .health }
        if ["knockback", "kickback", "pushback", "firerate", "rateoffire", "usespeed", "shootspeed"].contains(where: { all.contains($0) }) { return .speed }
        if ["usetime", "useanimation", "attackinterval", "firedelay"].contains(all) { return .time }
        if ["hitboxwidth", "hitboxheight", "projectilesize", "itemscale", "weaponscale"].contains(all) { return .size }
        if own.last == "rate", ValueKind.chance.fits(own) { return .chance }
        // Words that say little by themselves come last: "health max", "damage percent", "jump power".
        let weak: Set = ["max", "min", "percent", "percentage", "multiplier", "points", "power", "strength"]
        for words in [own.filter { !weak.contains($0) }, own] {
            for word in words.reversed() { if let kind = kinds.first(where: { $0.fits([word]) }) { return kind } }
        }
        return nil
    }
}

/// How names in files are written: "playerCoins", "PLAYER_COINS", "player coins".
enum ValueName {
    /// All that the name of a column or a key may say: that there is a value.
    static let sayNothing: Set = ["value", "val", "number", "int", "integer", "float", "double", "numeric", "data", "v"]
    static func words(_ name: String) -> [String] {
        var all: [String] = [], word = ""
        let letters = Array(name)
        for (index, letter) in letters.enumerated() {
            guard letter.isLetter || letter.isNumber else { if !word.isEmpty { all.append(word); word = "" }; continue }
            if let last = word.last {
                // "HPMax": the last large letter belongs to what follows.
                let next = index + 1 < letters.count && letters[index + 1].isLowercase
                if last.isNumber != letter.isNumber || (letter.isUppercase && (last.isLowercase || (last.isUppercase && next))) { all.append(word); word = "" }
            }
            word.append(letter)
        }
        if !word.isEmpty { all.append(word) }
        // "m_coins", "kCoins", "iCoins", "_coins": letters that programmers put in front.
        while all.count > 1, ["m", "k", "i", "f", "n", "b", "g", "s"].contains(all[0]) { all.removeFirst() }
        return all.map { $0.lowercased() }
    }
    /// "Player coins"
    static func title(_ name: String) -> String {
        var text = ""
        for word in words(name) { text += (text.isEmpty || (text.last!.isNumber && ["st", "nd", "rd", "th"].contains(word)) ? "" : " ") + word }
        return text.isEmpty ? name : text.prefix(1).uppercased() + text.dropFirst()
    }
}

/// One value of a game, ready to be shown.
struct GameValue: Identifiable, Hashable, Sendable {
    /// The names on the way to it. What a player renames has another one afterwards: `SaveValues.Change.renamed`.
    let id: String
    /// Among all of the file's entries.
    let index: Int
    let entry: ValueFile.Entry
    /// "Player coins"
    let title: String
    /// What it is in: "Weapons, Sword". Empty: nothing but the file.
    let place: String
    let kind: ValueKind?
    /// Written by Apple's part of the game, by advertising and the like. Nothing a player looks for.
    let isNoise: Bool

    var value: ValueFile.Value { entry.value }

    /// Everything in a file that a player may change, among `kinds`. What says whether something was bought is left out.
    static func all(in file: ValueFile, kinds: [ValueKind]) -> [GameValue] {
        var seen: [String: Int] = [:]
        return file.entries.enumerated().compactMap { index, entry in
            let path = entry.path + [entry.name], names = path.map(ValueName.words)
            // The same way twice: the second one counts as that. A "/" or a "#" in a name isn't one of those between them.
            let way = path.map { $0.replacing("\\", with: "\\\\").replacing("/", with: "\\/").replacing("#", with: "\\#") }.joined(separator: "/"), times = seen[way, default: 0] + 1
            seen[way] = times
            guard !isPurchase(names) else { return nil }
            let own = names.last ?? [], around = names.dropLast().last, isPlace = own.allSatisfy { $0.allSatisfy(\.isNumber) }, isNoise = isNoise(path, names, entry.value)
            // "Best 3" in a list, or what is around it, says more than the number alone. And the "value" of the coins is the coins.
            let isValue = !isPlace && own.allSatisfy(ValueName.sayNothing.contains) && around?.contains { !$0.allSatisfy(\.isNumber) } == true
            let kind = isNoise || entry.value.isWords ? nil : ValueKind.about(own, among: kinds) ?? (isPlace || isValue ? around.flatMap { ValueKind.about($0, among: kinds) } : nil)
            let title = isValue ? ValueName.title(entry.path.last!) : isPlace ? [entry.path.last.map(ValueName.title), entry.name].compactMap { $0 }.joined(separator: " ") : ValueName.title(entry.name)
            let place = (isPlace || isValue ? entry.path.dropLast() : entry.path[...]).map(ValueName.title)
            return GameValue(id: times > 1 ? "\(way)#\(times)" : way, index: index, entry: entry, title: title, place: place.joined(separator: ", "), kind: kind, isNoise: isNoise)
        }
    }

    /// The app helps nobody around a payment.
    private static func isPurchase(_ names: [[String]]) -> Bool {
        let inside = ["purchas", "receipt", "transaction", "premium", "fullversion", "fullgame", "removead", "noads", "adfree", "adsremoved", "proversion", "subscri", "entitle", "licen", "storekit", "productid", "inapp", "billing"]
        return names.contains { words in
            let all = words.joined()
            return inside.contains { all.contains($0) } || words.contains { ["iap", "paid", "sku", "bought", "vip"].contains($0) } || words == ["is", "pro"] || words == ["pro"]
        }
    }

    private static func isNoise(_ path: [String], _ names: [[String]], _ value: ValueFile.Value) -> Bool {
        let top = path[0], fronts = ["Apple", "NS", "WebKit", "WebDatabase", "com.", "AK", "UI", "GK", "PK", "INNext", "METAL", "CFBundle", "Flurry", "kFlurry", "FB", "TJ", "OF", "Unity"]
        if fronts.contains(where: { top.hasPrefix($0) && top.dropFirst($0.count).first.map { $0.isUppercase || $0.isLetter } == true && (top.hasPrefix("com.") || top.dropFirst($0.count).first!.isUppercase) }) { return true }
        let all = names.map { $0.joined() }.joined(separator: " ")
        let others = ["flurry", "chartboost", "tapjoy", "admob", "mopub", "crashlytic", "facebook", "fbsdk", "twitter", "uuid", "udid", "idfa", "deviceid", "playhaven", "applovin", "adcolony", "vungle", "appsflyer",
                      "burstly", "mixpanel", "localytics", "openfeint", "scoreloop", "analytics", "timestamp", "sessionid", "installdate", "launch", "accesstoken", "interfaceorientation", "checksum", "unitygraphics", "screenmanager"]
        if others.contains(where: all.contains) { return true }
        // What a program made up for itself: long words of letters and numbers without a space.
        if case .text(let text) = value, text.count > 24, !text.contains(" ") { return true }
        return false
    }
}

extension ValueFile.Value {
    var isWords: Bool { if case .text = self { true } else { false } }
    /// For a person: "1,250", "On", "Ann".
    var shown: String {
        switch self {
        case .whole(let number): number.formatted(.number.locale(Locale(identifier: "en_US")))
        case .broken(let number): number.formatted(.number.precision(.fractionLength(0...4)).locale(Locale(identifier: "en_US")))
        case .flag(let isOn): isOn ? "On" : "Off"
        case .text(let text): text
        }
    }
    /// What a player typed for a value like this one. nil: it doesn't fit.
    func typed(_ text: String) -> ValueFile.Value? {
        if case .text = self { return .text(text) }
        let plain = text.filter { !$0.isWhitespace && $0 != "," }
        switch self {
        case .whole: return Int64(plain).map(ValueFile.Value.whole)
        case .broken: return Double(plain).flatMap { $0.isFinite ? .broken($0) : nil }
        default: return nil
        }
    }
}
