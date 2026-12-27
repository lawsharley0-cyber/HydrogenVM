import Foundation

// tools/tests/swift/run.sh rules

enum HVMLogLevel { case error, stderr, warning, debug, stdout, info }

@main struct GameValueTests {
    nonisolated(unsafe) static var checks = 0
    static func check(_ holds: Bool, _ what: @autoclosure () -> String, line: Int = #line) {
        checks += 1
        guard !holds else { return }
        print("FAILED (line \(line)): \(what())")
        exit(1)
    }
    static var fm: FileManager { .default }
    static let place = fm.temporaryDirectory.appendingPathComponent("rules-\(UUID().uuidString)", isDirectory: true)
    static func put(_ text: String, _ path: String, in folder: URL) throws { try put(Data(text.utf8), path, in: folder) }
    static func put(_ data: Data, _ path: String, in folder: URL) throws {
        let url = folder.appendingPathComponent(path)
        try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url)
    }
    static func text(_ url: URL) -> String { (try? String(contentsOf: url, encoding: .utf8)) ?? "nothing" }
    static func list(_ values: [String: Any]) throws -> Data { try PropertyListSerialization.data(fromPropertyList: values, format: .binary, options: 0) }
    static func problem(_ work: () throws -> Void) -> String { do { try work(); return "none" } catch { return error.localizedDescription } }

    static func main() throws {
        defer { try? fm.removeItem(at: place) }
        names()
        try save()
        try hunt()
        try rules()
        try mod()
        print("rules: \(checks) checks passed")
    }

    static func names() {
        for (name, title) in [("playerCoins", "Player coins"), ("PLAYER_COINS", "Player coins"), ("m_iCoins", "Coins"), ("HPMax", "Hp max"), ("level3", "Level 3"), ("best-time", "Best time"), ("coins", "Coins"), ("kCoins", "Coins"), ("???", "???"), ("Reload, s", "Reload s")] {
            check(ValueName.title(name) == title, "\(name) is \(ValueName.title(name))")
        }
        func kind(_ json: String, _ kinds: [ValueKind] = ValueKind.saved) -> [ValueKind?] { ValueFile(Data(json.utf8)).map { GameValue.all(in: $0, kinds: kinds).map(\.kind) } ?? [] }
        check(kind(#"{"totalcoins":5,"Lives":3,"highScore":9,"ammo":1,"levelUnlocked":true,"volume":0.5,"coinName":"Bit"}"#) == [.money, .lives, .score, .items, .progress, nil, nil], "what they are about")
        check(kind(#"{"best":[3,4],"x":[1,2]}"#) == [.score, .score, nil, nil], "in a list, what the list is about")
        check(kind(#"{"damage":5,"BlastRadius":2,"hp":9,"moveSpeed":1.5,"reloadTime":2,"price":10,"goldReward":5,"maxAmmo":6,"dropChance":0.5,"scale":2,"x":7}"#, ValueKind.rules)
              == [.damage, .blast, .health, .speed, .time, .price, .reward, .amount, .chance, .size, nil], "a game's rules")
        // As in the tables of a real game: the last word says what it is, and the first ones of what.
        let two: [(String, ValueKind?)] = [("AttackRange", .blast), ("AttackSpeed", .speed), ("AttackCost", .price), ("DamageRadius", .blast), ("AttackCount", .amount), ("TrainingTime", .time), ("UpgradeTimeH", .time), ("LifeTime", .time),
                                           ("BuildCost", .price), ("HitPoints", .health), ("healthMax", .health), ("HealthPoints", .health), ("DamagePercent", .damage), ("damage_multiplier", .damage), ("JumpPower", .speed), ("power", .damage),
                                           ("dropRate", .chance), ("fireRate", .speed), ("damagePerSecond", .damage), ("goldPerHour", .reward), ("MaxCount", .amount), ("max", .amount), ("Bonus", .reward), ("NumberValue", nil),
                                           ("SHIELD_HOURS", .time), ("ATTACK_LENGTH_SEC", .time), ("SPEED_UP_COST_24_HOURS", .price), ("damage2", .damage), ("gun2_damage", .damage), ("Gun1Range", .blast)]
        for (name, wanted) in two { let got = kind("{\"\(name)\":5}", ValueKind.rules); check(got == [wanted], "\(name) is about \(wanted?.rawValue ?? "nothing"): \(got)") }
        check(kind(#"{"DamagePerLevel":[3,4]}"#, ValueKind.rules) == [.damage, .damage], "in a list too")
        let named = GameValue.all(in: ValueFile(Data(#"{"coins":{"value":5,"max":9},"list":[{"value":1}],"value":3}"#.utf8))!, kinds: ValueKind.saved)
        check(named.map(\.title) == ["Coins", "Max", "Value", "Value"] && named.map(\.place) == ["", "Coins", "List, 1", ""] && named.map(\.kind) == [.money, nil, nil, nil], "\"value\" is the value of what is around it: \(named.map(\.title)) \(named.map(\.place))")
        let table = GameValue.all(in: ValueFile(Data("Name,NumberValue,TextValue\nSTARTING_GOLD,750,x\nWORKER_COST_2ND,250,y\n".utf8), type: "csv")!, kinds: ValueKind.rules).filter { !$0.value.isWords }
        check(table.map(\.title) == ["Starting gold", "Worker cost 2nd"] && table.map(\.kind) == [.reward, .price], "a table of names and numbers: \(table.map(\.title)) \(table.map(\.kind))")
        let sold = GameValue.all(in: ValueFile(Data(#"{"isPremium":true,"RemoveAds":false,"purchases":{"coins":5},"com.x.fullVersion":true,"isPro":true,"IAP_1":1,"receiptData":"x y","coins":5,"provision":1,"problems":2}"#.utf8))!, kinds: ValueKind.saved)
        check(sold.map(\.entry.name) == ["coins", "provision", "problems"], "the app helps nobody around a payment: \(sold.map(\.id))")
        let noise = GameValue.all(in: ValueFile(Data(#"{"AppleLanguages":["en"],"NSInterfaceStyle":"x","FlurrySession":1,"unity.player_session_count":"3","token":"0123456789abcdef0123456789","launchCount":3,"Fbar":1,"coins":3,"Night":2,"UIScale":1}"#.utf8))!, kinds: ValueKind.saved)
        check(noise.filter { !$0.isNoise }.map(\.entry.name) == ["unity.player_session_count", "Fbar", "coins", "Night"], "what no player looks for: \(noise.filter { !$0.isNoise }.map(\.id))")
        let twice = GameValue.all(in: ValueFile(Data(#"{"a":{"coins":1},"a":{"coins":2}}"#.utf8))!, kinds: ValueKind.saved)
        check(Set(twice.map(\.id)).count == 2, "each has a name of its own: \(twice.map(\.id))")
        check(ValueFile.Value.whole(1_234_567).shown == "1,234,567" && ValueFile.Value.broken(2.5).shown == "2.5" && ValueFile.Value.flag(true).shown == "On", "as a person writes it")
        check(ValueFile.Value.whole(1).typed("1,000 ") == .whole(1000) && ValueFile.Value.whole(1).typed("2.5") == nil && ValueFile.Value.broken(1).typed("2.5") == .broken(2.5) && ValueFile.Value.broken(1).typed("x") == nil && ValueFile.Value.text("a").typed("1, 2") == .text("1, 2"), "what is typed")
    }

    static func save() throws {
        let home = place.appendingPathComponent("home", isDirectory: true)
        try put(list(["coins": 350, "gems": 12, "Lives": 3, "sound": true, "AppleLocale": "en_US", "premium": false, "high": ["score": 9000]]), "Library/Preferences/com.example.game.plist", in: home)
        try put(#"{"level": 4, "name": "Ann", "coins": 77}"#, "Documents/slot1.json", in: home)
        try put(Data([1, 0, 0, 0, 0x5E, 1, 0, 0, 7]), "Documents/world.dat", in: home)
        try put("coins=1", "Library/Cookies/x.txt", in: home)
        try put(list(["coins": 1]), "Library/Preferences/com.apple.x.plist", in: home)
        let all = SaveValues.read(home: home)
        check(Set(all.files.map(\.name)) == ["com.example.game.plist", "slot1.json"] && all.unread.map(\.lastPathComponent) == ["world.dat"], "the files: \(all.files.map(\.name)) \(all.unread)")
        check(all.likely.map { $0.value.title + "=" + $0.value.value.shown } == ["Coins=350", "Coins=77", "Gems=12", "Lives=3", "Level=4", "Score=9,000"], "what a player came for: \(all.likely.map { $0.value.title + "=" + $0.value.value.shown })")
        let file = all.files.first { $0.name == "slot1.json" }!, coins = file.values.first { $0.title == "Coins" }!
        check(try SaveValues.changed(Data(contentsOf: file.url), type: "json", id: coins.id, to: .whole(9999)) == Data(#"{"level": 4, "name": "Ann", "coins": 9999}"#.utf8), "changed")
        // The game wrote it again since.
        check(try SaveValues.changed(Data(#"{"new":1,"coins": 80}"#.utf8), type: "json", id: coins.id, to: .whole(9999)) == Data(#"{"new":1,"coins": 9999}"#.utf8), "what the file has now counts")
        check(problem { _ = try SaveValues.changed(Data(#"{"new":1}"#.utf8), type: "json", id: coins.id, to: .whole(1)) }.contains("written this file again"), "and if it is gone, the player hears it")
        check(problem { _ = try SaveValues.changed(Data(contentsOf: file.url), type: "json", id: coins.id, to: .text("x")) }.contains("can't take"), "not anything goes")
        check(SaveValues.read(home: place.appendingPathComponent("none")).files.isEmpty, "no save yet")
    }

    static func hunt() throws {
        let home = place.appendingPathComponent("hunted", isDirectory: true)
        func bytes(_ coins: Int32, _ more: Int, _ big: Int32) -> Data {
            var data = Data("SAVE".utf8) + Data(repeating: 9, count: more)
            for value in [coins, 350, big.bigEndian] { withUnsafeBytes(of: value) { data.append(contentsOf: $0) } }
            withUnsafeBytes(of: Float(coins)) { data.append(contentsOf: $0) }
            return data + Data("\(coins);".utf8)
        }
        func write(_ data: Data) throws -> [URL] { try put(data, "Documents/world.dat", in: home); return [home.appendingPathComponent("Documents/world.dat")] }
        let first = try SaveHunt.start(350, in: write(bytes(350, 3, 350)), home: home)
        check(first.found(home: home) == nil && first.numbers == [350], "one number says nothing yet")
        check(problem { _ = try first.narrowed(350, home: home) }.contains("same number"), "the same again says nothing either")
        // What lies before it got longer meanwhile: it is found from the end.
        _ = try write(bytes(420, 11, 350))
        let second = try first.narrowed(420, home: home), found = second.found(home: home)!
        check(Set(found.map(\.form)) == [.int32, .int16, .float, .text] || Set(found.map(\.form)) == [.int32, .float, .text], "the coins, in each way they are written: \(found)")
        // It is kept on disk while the player plays.
        let kept = try JSONDecoder().decode(SaveHunt.self, from: JSONEncoder().encode(second))
        let changed = try kept.changing(to: 999, home: home)
        check(changed.count == 1 && changed[0].new == bytes(999, 11, 350) && changed[0].old == bytes(420, 11, 350), "all of them, and nothing else")
        check(problem { _ = try kept.changing(to: 1000, home: home) }.contains("exactly 3 digits"), "a text has only so much room")
        check(problem { _ = try first.narrowed(77, home: home) }.contains("isn't in this save"), "nowhere")
        check(problem { _ = try SaveHunt.start(123_456, in: write(bytes(1, 0, 1)), home: home) }.contains("isn't in this save"), "nowhere at first")
        check(problem { _ = try SaveHunt.start(0, in: write(Data(count: 1 << 20)), home: home) }.contains("too many places"), "everywhere")
        // A packed one.
        func packed(_ coins: Int32) -> Data { SaveCompressionFormat.compress(bytes(coins, 0, 1), format: .gzip)! }
        let there = try SaveHunt.start(70_000, in: write(packed(70_000)), home: home)
        _ = try write(packed(80_000))
        let new = try there.narrowed(80_000, home: home).changing(to: 90_001, home: home)
        check(SaveCompressionFormat.decompress(new[0].new)?.0 == bytes(90_001, 0, 1), "in a packed file")
    }

    static let weapons = "name,damage,price,reload\nstring,int,int,float\nSword,5,100,0.5\nAxe,1,20,1.5\nStick,0,0,0\n"
    static func game() throws -> (bundle: URL, store: ModStore) {
        let own = place.appendingPathComponent(UUID().uuidString, isDirectory: true), bundle = own.appendingPathComponent("Game.app", isDirectory: true), home = own.appendingPathComponent("home", isDirectory: true)
        try put(list(["CFBundleShortVersionString": "1.0", "CFBundleExecutable": "Game", "maxSpeed": 5]), "Info.plist", in: bundle)
        try put(weapons, "res/weapons.csv", in: bundle)
        try put(#"{"enemies":[{"name":"Orc","hp":50,"speed":1.5},{"name":"Elf","hp":-1,"speed":2}],"dropChance":0.5,"critPercent":80,"maxTextures":64}"#, "enemies.json", in: bundle)
        try put(list(["frames": ["a.png": ["speed": 5]]]), "sheet.plist", in: bundle)
        try put("speed = 5;", "en.lproj/x.txt", in: bundle)
        try put("speed=5", "billing_packages.csv", in: bundle)
        try put("name,speed,size\nSmoke,5,3", "res/particle_emitters.csv", in: bundle)
        try put(#"{"SecondsFromLastRespawn":7200,"maxPitch":100}"#, "res/level1.json", in: bundle)
        try put("name,speed\nA,1\nB,2\nC,3", "zoo.csv", in: bundle)
        try put("Documents", "Documents/x", in: home)
        return (bundle, ModStore(home: home, bundle: bundle, gameID: "com.example.game", folder: own.appendingPathComponent("Mods", isDirectory: true)))
    }

    static func rules() throws {
        let rules = GameRules.read(try game().bundle)
        check(rules.families.map(\.id) == ["enemies.json/Hp", "enemies.json/Speed", "enemies.json/Drop chance", "enemies.json/Crit percent", "res/weapons.csv/Damage", "res/weapons.csv/Price", "res/weapons.csv/Reload", "zoo.csv/Speed"], "how it behaves: \(rules.families.map(\.id))")
        check(rules.kinds == [.damage, .health, .speed, .time, .price, .chance] && rules.families(of: .damage)[0].values.map(\.place) == ["Sword", "Axe", "Stick"], "by kind, with what each belongs to: \(rules.families(of: .damage)[0].values.map(\.place))")
        check(rules.families(of: .speed).map(\.file) == ["zoo.csv", "enemies.json"], "the largest table first")
        check(GameRules.read(try game().bundle, goOn: { false }).families.isEmpty, "it can be stopped")

        func new(_ tweaks: Tweaks, _ family: String) -> [String] {
            let one = rules.families.first { $0.id == family }!
            return one.values.map { tweaks.new($0, in: one)?.text ?? "-" }
        }
        let double = Tweaks(kinds: ["damage": .times(3), "health": .times(2), "time": .times(0.5), "chance": .times(4), "price": .times(0.001)])
        check(new(double, "res/weapons.csv/Damage") == ["15", "3", "-"], "three times, and nothing stays nothing: \(new(double, "res/weapons.csv/Damage"))")
        check(new(double, "res/weapons.csv/Reload") == ["0.25", "0.75", "-"] && new(double, "res/weapons.csv/Price") == ["1", "1", "-"], "a little is still something: \(new(double, "res/weapons.csv/Price"))")
        check(new(double, "enemies.json/Drop chance") == ["1.0"] && new(double, "enemies.json/Crit percent") == ["100"] && new(double, "enemies.json/Hp") == ["100", "-2"], "never more than certain")
        check(new(Tweaks(kinds: ["damage": .times(1e12)]), "res/weapons.csv/Damage") == ["2147483647", "2147483647", "-"], "what a game can count")
        let mixed = Tweaks(kinds: ["health": .random, "price": .random], seed: 7)
        check(new(mixed, "res/weapons.csv/Price") == new(mixed, "res/weapons.csv/Price") && new(mixed, "res/weapons.csv/Price") != new(Tweaks(kinds: mixed.kinds, seed: 8), "res/weapons.csv/Price"), "mixed up: the same again, or anew")
        for seed in 1...200 {
            let price = Int(new(Tweaks(kinds: ["price": .random], seed: UInt64(seed)), "res/weapons.csv/Price")[0]) ?? 100
            check(price >= 25 && price <= 400, "between a quarter and four times: \(price)")
        }
        let sword = rules.families(of: .damage)[0].values[0].id
        let own = Tweaks(kinds: ["damage": .times(3)], families: ["res/weapons.csv/Damage": .times(10)], single: ["res/weapons.csv": [sword: .whole(77)]])
        check(new(own, "res/weapons.csv/Damage") == ["77", "10", "-"], "one value before one list before one kind")
        check(double.name == "Damage ×3, health ×2, time ×0.5, price ×0, chance ×4" && own.name == "Damage ×3, 2 more changes" && Tweaks(families: ["a": .random]).name == "1 change" && Tweaks().isNothing && Tweaks(single: ["a": [:]]).isNothing, "its name: \(double.name) | \(own.name)")
        check(try JSONDecoder().decode(Tweaks.self, from: JSONEncoder().encode(own)) == own, "kept in the list of mods")
    }

    static func mod() throws {
        let (bundle, store) = try game(), rules = GameRules.read(bundle), maker = TweakMaker(store: store)
        check(maker.tweaks == nil, "none at first")
        let wanted = Tweaks(kinds: ["damage": .times(3)], single: ["enemies.json": [rules.families.first { $0.title == "Hp" }!.values[0].id: .whole(1)]])
        try maker.make(wanted, rules: rules)
        check(maker.tweaks == wanted && store.mods.count == 1 && store.mods[0].isOn && store.mods[0].files == 2 && store.mods[0].info.name == "Tweaks: Damage ×3, 1 more change", "a mod, and on: \(store.mods)")
        let copy = store.start()?.bundle ?? bundle
        check(copy != bundle && text(copy.appendingPathComponent("res/weapons.csv")) == weapons.replacing("Sword,5", with: "Sword,15").replacing("Axe,1", with: "Axe,3"), "what the game gets: \(text(copy.appendingPathComponent("res/weapons.csv")))")
        check(text(copy.appendingPathComponent("enemies.json")).contains(#""hp":1,"speed":1.5"#) && text(bundle.appendingPathComponent("res/weapons.csv")) == weapons, "the game itself stays as it is")
        // Another wish starts from the game's own again.
        try maker.make(Tweaks(kinds: ["damage": .times(2)]), rules: rules)
        check(store.mods.count == 1 && text(store.package(store.mods[0]).appendingPathComponent("res/weapons.csv")).contains("Sword,10") && store.mods[0].files == 1, "instead of the first one")
        check(problem { try maker.make(Tweaks(kinds: ["blast": .times(2)]), rules: rules) }.contains("None of this fits") && maker.tweaks?.kinds == ["damage": .times(2)], "nothing to change: the old one stays")
        check(problem { try maker.make(wanted, rules: rules, goOn: { false }) } != "none" && maker.tweaks?.kinds == ["damage": .times(2)], "stopped: the old one stays")
        // An update of the game
        try put(list(["CFBundleShortVersionString": "2.0", "CFBundleExecutable": "Game"]), "Info.plist", in: bundle)
        check(problem { try store.rebuild() }.contains("earlier version"), "after an update it has to be made again: \(problem { try store.rebuild() })")
        try put(weapons.replacing("Sword,5", with: "Sword,8"), "res/weapons.csv", in: bundle)
        try maker.make(Tweaks(kinds: ["damage": .times(2)]), rules: GameRules.read(bundle))
        check(text(store.package(store.mods[0]).appendingPathComponent("res/weapons.csv")).contains("Sword,16"), "from what the game has now")
        try maker.make(Tweaks(), rules: rules)
        check(store.mods.isEmpty, "and off again")
    }
}
