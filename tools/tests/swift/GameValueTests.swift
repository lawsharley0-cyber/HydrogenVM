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
        let nested = ValueFile(Data(#"{"7":{"displayName":"WoodenBow","stats":{"damage":5,"kickBack":2.5,"shootSpeed":4,"useAnimation":12,"hitboxWidth":6},"scale":1.2},"8":{"name":"Sword","damage":9}}"#.utf8), type: "json")!
        let gear = GameRules(families: GameRules.families(in: nested, path: "items.json")).items
        check(gear.count == 2 && gear.first(where: { $0.name == "WoodenBow" })?.fields.count == 6, "join nested weapon attributes to the named item")
        check(GameRules.Item.search("Unreal Wooden Bow 5 ranged damage", in: gear).first?.name == "WoodenBow", "tooltip with modifier")
        check(GameRules.Item.search("knockback", in: gear).map(\.name) == ["WoodenBow"], "kickback synonym")
        check(GameRules.Item.search("2.5", in: gear).map(\.name) == ["WoodenBow"], "decimal field")
        check(ItemProperty.help("useAnimation") != ItemProperty.help("shootSpeed") && ItemProperty.help("Kick back") != nil, "explain separate properties")
        let bow = ValueFile(Data(#"{"Bow":{"damage":5,"hitSpeed":3,"knockBack":1.5},"Sword":{"damage":9}}"#.utf8), type: "json")!
        let objects = GameRules(families: GameRules.families(in: bow, path: "weapons.json")).items
        let suggested = GameRules(families: GameRules.families(in: bow, path: "weapons.json")).candidates(delta: -5)
        check(suggested.map(\.name) == ["Bow"], "a five point drop suggests the matching bow")
        let sword = objects.first { $0.name == "Sword" }!
        check(suggested[0].counterpart(for: sword.fields[0])?.value == .whole(5), "copy only like-named numeric properties")
        check(sword.counterpart(for: suggested[0].fields.first { $0.kind == .speed }!) == nil, "never offer damage as speed")
        check(objects.count == 2 && objects.first { $0.name == "Bow" }?.fields.count == 3, "one item keeps all three properties separate from the sword")
        defer { try? fm.removeItem(at: place) }
        names()
        try save()
        try hunt()
        try together()
        try backedUp()
        try followed()
        typed()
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
        // Names with the signs in them that the ids are made with.
        let signs = Data(#"{"a/b":1,"a":{"b":2},"a/b#2":3,"a\\":{"b":4},"a\\/b":5,"c":6,"c":7,"c, 2":8,"c, 2#2":9}"#.utf8), all = ValueFile(signs).map { GameValue.all(in: $0, kinds: ValueKind.saved) } ?? []
        check(all.count == 9 && Set(all.map(\.id)).count == 9, "also those with a / or a # in them: \(all.map(\.id))")
        for one in all { check((try? SaveValues.changed(signs, type: "json", id: one.id, to: .whole(77)))?.was == one.value, "and it is that one which changes: \(one.id)") }
        check(ValueFile.Value.whole(1_234_567).shown == "1,234,567" && ValueFile.Value.broken(2.5).shown == "2.5" && ValueFile.Value.flag(true).shown == "On", "as a person writes it")
        check(ValueFile.Value.whole(1).typed("1,000 ") == .whole(1000) && ValueFile.Value.whole(1).typed("2.5") == nil && ValueFile.Value.broken(1).typed("2.5") == .broken(2.5) && ValueFile.Value.broken(1).typed("x") == nil && ValueFile.Value.text("a").typed("1, 2") == .text("1, 2"), "what is typed")
    }

    static func save() throws {
        let home = place.appendingPathComponent("home", isDirectory: true)
        try put(list(["coins": 350, "gems": 12, "Lives": 3, "sound": true, "AppleLocale": "en_US", "premium": false, "high": ["score": 9000]]), "Library/Preferences/com.example.game.plist", in: home)
        try put(#"{"level": 4, "name": "Ann", "coins": 77}"#, "Documents/slot1.json", in: home)
        try put(Data([1, 0, 0, 0, 0x5E, 1, 0, 0, 7]), "Documents/world.dat", in: home)
        try put("coins=1", "Library/Cookies/x.txt", in: home)
        try put("- c: 5", "Documents/localytics/u_1.yml", in: home)
        try put("a=1", "Library/Caches/sdcard/.FlurryAgent.1", in: home)
        try put("a=1", "Documents/FlurrySession.txt", in: home)
        try put(list(["coins": 1]), "Library/Preferences/com.apple.x.plist", in: home)
        let all = SaveValues.read(home: home)
        check(Set(all.files.map(\.name)) == ["com.example.game.plist", "slot1.json"] && all.unread.map(\.lastPathComponent) == ["world.dat"], "the files: \(all.files.map(\.name)) \(all.unread)")
        check(all.likely.map { $0.value.title + "=" + $0.value.value.shown } == ["Coins=350", "Coins=77", "Gems=12", "Lives=3", "Level=4", "Score=9,000"], "what a player came for: \(all.likely.map { $0.value.title + "=" + $0.value.value.shown })")
        let file = all.files.first { $0.name == "slot1.json" }!, coins = file.values.first { $0.title == "Coins" }!
        check(try SaveValues.changed(Data(contentsOf: file.url), type: "json", id: coins.id, to: .whole(9999)).data == Data(#"{"level": 4, "name": "Ann", "coins": 9999}"#.utf8), "changed")
        // The game wrote it again since.
        let since = try SaveValues.changed(Data(#"{"new":1,"coins": 80}"#.utf8), type: "json", id: coins.id, to: .whole(9999))
        check(since.data == Data(#"{"new":1,"coins": 9999}"#.utf8) && since.was == .whole(80) && coins.value == .whole(77), "what the file has now counts, also for the way back")
        // Everything that is Ann's is called otherwise with her name, and the second Ann is the first one then.
        let players = Data(#"{"players":[{"name":"Ann","coins":5},{"name":"Ann","coins":7}],"coins":1}"#.utf8)
        let renamed = try SaveValues.changed(players, type: "json", id: "players/Ann/name", to: .text("Bo")).renamed
        check(renamed == ["players/Ann/name": "players/Bo/name", "players/Ann/coins": "players/Bo/coins", "players/Ann, 2/name": "players/Ann/name", "players/Ann, 2/coins": "players/Ann/coins"], "who is called otherwise: \(renamed)")
        check(try SaveValues.changed(players, type: "json", id: "players/Ann/coins", to: .whole(9)).renamed.isEmpty, "a number renames nobody")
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
        // One that says it is packed, and can't be unpacked.
        check(problem { _ = try SaveHunt.start(420, in: write(Data([0x1F, 0x8B, 8, 0]) + bytes(420, 0, 1)), home: home) }.contains("isn't in this save"), "what looks like a number in packed bytes is none")
        // "420" in "4200" is another number, whenever it is looked for.
        func coins(_ text: String) throws -> [URL] { try write(Data("SAVE coins=\(text);".utf8)) }
        let words = try SaveHunt.start(350, in: coins("350"), home: home)
        _ = try coins("4200")
        check(problem { _ = try words.narrowed(420, home: home) }.contains("isn't in this save"), "a part of a longer number isn't it")
        _ = try coins("420")
        let sure = try words.narrowed(420, home: home)
        check(try sure.changing(to: 999, home: home).map(\.new) == [Data("SAVE coins=999;".utf8)], "a number in a text")
        _ = try coins("4200")
        check(problem { _ = try sure.changing(to: 999, home: home) }.contains("written this file again"), "nor when it is written")
        // 257 is two bytes that are the same: where there are four of them, it stands there three times, one over the other.
        func twice(_ byte: UInt8) throws -> [URL] { try write(Data([255, byte, byte, byte, byte, 255])) }
        let close = try SaveHunt.start(257, in: twice(1), home: home)
        _ = try twice(2)
        let closer = try close.narrowed(514, home: home)
        check(problem { _ = try closer.changing(to: 1000, home: home) }.contains("share a part") && closer.found(home: home)?.count == 3, "places that lie over each other can't all have it")
        check(try closer.changing(to: 771, home: home)[0].new == Data([255, 3, 3, 3, 3, 255]), "unless they can")
    }

    /// A number that is in several files changes in all of them, or in none.
    static func together() throws {
        let home = place.appendingPathComponent("together", isDirectory: true), staging = place.appendingPathComponent("Underway", isDirectory: true)
        let names = ["a.dat", "b.dat", "Library/c.dat"], files = names.map(home.appendingPathComponent), old = Data([1, 1]), new = Data([2])
        func start() throws -> [FileSwap.Change] {
            try names.map { name in
                try put(old, name, in: home)
                try FileManager.default.setAttributes([.posixPermissions: 0o640], ofItemAtPath: home.appendingPathComponent(name).path)
                return .init(home: home, path: name, old: old, new: new)
            }
        }
        func now() throws -> [Data] { try files.map { try Data(contentsOf: $0) } }
        /// With the phone's storage full from the first move on: nothing can be written, and the moves in `fails` don't work.
        /// `writes`: what a game that is still closing writes right after a move, and where.
        func swap(_ changes: [FileSwap.Change], fails: Set<Int> = [], writes: [Int: (URL, Data)] = [:]) -> String {
            var moves = 0
            return problem {
                try FileSwap.perform(changes, staging: staging) { from, to in
                    moves += 1
                    if fails.contains(moves) { throw CocoaError(.fileWriteOutOfSpace) }
                    try to.take(from)
                    if let (file, data) = writes[moves] { try data.write(to: file, options: .atomic) }
                }
            }
        }
        check(try swap(start()) == "none" && now() == [new, new, new], "all of them")
        check(try files.allSatisfy { try FileManager.default.attributesOfItem(atPath: $0.path)[.posixPermissions] as? Int == 0o640 }, "who may read them stays as it was")
        check(!FileManager.default.fileExists(atPath: staging.path), "nothing is left lying about")
        for last in 1...3 {
            let said = try swap(start(), fails: [last])
            check(try said != "none" && now() == [old, old, old], "or none: the move of file \(last) fails")
        }
        // Even the way back can fail. Then the player hears of which file.
        let said = try swap(start(), fails: [3, 5])
        check(try said.contains("a.dat couldn't be put back") && said.contains("Before editing") && now() == [new, old, old], "a file that couldn't be put back is named: \(said)")
        var changes = try start()
        try Data([9]).write(to: files[2])
        check(try swap(changes).contains("has written its save again") && now() == [old, old, Data([9])], "the game wrote one of them meanwhile")
        check(problem { try FileSwap.perform(changes, staging: staging) { _, _ in check(false, "no file is touched then") } } != "none", "that is known before the first one changes")
        changes = try start()
        try FileManager.default.removeItem(at: files[1])
        check(swap(changes) != "none" && (try? Data(contentsOf: files[0])) == old, "or one is gone")
        // A game that is still closing writes while the files change: what it wrote is newer than both, and nobody undoes it.
        let newest = Data([9, 9, 9])
        check(try swap(start(), fails: [3], writes: [2: (files[0], newest)]) != "none" && now() == [newest, old, old], "the way back leaves what the game has written since")
        check(try swap(start(), writes: [1: (files[1], newest)]).contains("has written its save again") && now() == [old, newest, old], "nor is it lost when it is that file's turn")
        let after = try swap(start(), writes: [3: (files[0], newest)])
        check(try after.contains("in the same moment") && now() == [newest, new, new], "a change that the game writes over right away isn't called done: \(after)")
        // A link leads somewhere else: another game's save is behind it.
        let other = place.appendingPathComponent("other game", isDirectory: true)
        for (name, link, target) in [("a.dat", "a.dat", "a.dat"), ("Library/c.dat", "Library", "")] {
            changes = try start()
            try put(old, (name as NSString).lastPathComponent, in: other)
            try FileManager.default.removeItem(at: home.appendingPathComponent(link))
            try FileManager.default.createSymbolicLink(at: home.appendingPathComponent(link), withDestinationURL: other.appendingPathComponent(target))
            check(try Data(contentsOf: home.appendingPathComponent(name)) == old && FileSwap.read(name, below: home, most: 9) == nil, "what a link leads to is no part of the save: \(link)")
            check(try swap(changes).contains("Nothing was changed") && Data(contentsOf: other.appendingPathComponent((name as NSString).lastPathComponent)) == old && Data(contentsOf: files[1]) == old, "and isn't changed: \(link)")
            try FileManager.default.removeItem(at: home.appendingPathComponent(link))
        }
        // The folder becomes one when the files have been looked at already.
        changes = try start()
        try put(old, "c.dat", in: other)
        let library = home.appendingPathComponent("Library"), away = home.appendingPathComponent("Library before")
        var moves = 0
        try FileSwap.perform(changes, staging: staging) { from, to in
            moves += 1
            if moves == 1 {
                try FileManager.default.moveItem(at: library, to: away)
                try FileManager.default.createSymbolicLink(at: library, withDestinationURL: other)
            }
            try to.take(from)
        }
        check(try Data(contentsOf: other.appendingPathComponent("c.dat")) == old && Data(contentsOf: away.appendingPathComponent("c.dat")) == new, "whatever the game moves around, it is the file that was looked at")
        try FileManager.default.removeItem(at: library)
        check(["", "../other game/a.dat", "Library before/../a.dat", "/a.dat", "Library before", "gone/a.dat"].allSatisfy { FileSwap.read($0, below: home, most: 9) == nil } && FileSwap.read("a.dat", below: home, most: 0) == nil && FileSwap.read("a.dat", below: home, most: 1) == new, "only a file of the save's own")
        // Linux says that this file has no bytes at all, and then it has: like one that gets longer while it is read.
        check(FileSwap.read("version", below: URL(fileURLWithPath: "/proc"), most: 4) == nil, "never more than asked for, whatever a file says about its size")
        // No room for the copies: before anything has changed.
        try Data().write(to: staging)
        check(try problem { try FileSwap.perform(start(), staging: staging.appendingPathComponent("no", isDirectory: true)) } != "none" && now() == [old, old, old], "no room, no change")
        try FileManager.default.removeItem(at: staging)

        // The number that is found, in two files.
        let own = place.appendingPathComponent("two", isDirectory: true), record = place.appendingPathComponent("searches/two.json")
        func write(_ number: Int) throws -> [URL] { try ["Documents/one.dat", "Documents/two.dat"].map { try put(Data("SAVE coins=\(number);".utf8), $0, in: own); return own.appendingPathComponent($0) } }
        func coins() -> [String] { ["Documents/one.dat", "Documents/two.dat"].map { (try? String(contentsOf: own.appendingPathComponent($0), encoding: .utf8)) ?? "gone" } }
        let first = try SaveHunt.start(350, in: write(350), home: own)
        _ = try write(420)
        let hunt = try first.narrowed(420, home: own)
        try hunt.keep(in: record)
        check(SaveHunt.kept(in: record, home: own) == hunt, "it is kept while the player plays")
        check(problem { _ = try hunt.change(to: 420, home: own, record: record, backUp: {}, save: { _ in check(false, "nothing to write") }) }.contains("same number"), "the same number is no change")
        // One of the files is gone, or can't be read: nothing is written, not even into the other one.
        for damage in [nil, Data([0x1F, 0x8B, 8, 0])] {
            if let damage { try damage.write(to: own.appendingPathComponent("Documents/two.dat")) } else { try FileManager.default.removeItem(at: own.appendingPathComponent("Documents/two.dat")) }
            check(problem { _ = try hunt.change(to: 999, home: own, record: record, backUp: { check(false, "no backup of it") }, save: { _ in check(false, "nor a change") }) }.contains("written this file again"), "a file that can't be opened any more is no reason to change the others")
            _ = try write(420)
        }
        // Or a link to another game's save that has the same number in it.
        let apart = place.appendingPathComponent("another/two.dat")
        try put(Data("SAVE coins=420;".utf8), "another/two.dat", in: place)
        try FileManager.default.removeItem(at: own.appendingPathComponent("Documents/two.dat"))
        try FileManager.default.createSymbolicLink(at: own.appendingPathComponent("Documents/two.dat"), withDestinationURL: apart)
        check(problem { _ = try hunt.change(to: 999, home: own, record: record, backUp: {}, save: { _ in check(false, "that is no file of this save") }) }.contains("written this file again") && text(apart) == "SAVE coins=420;", "nor one that has become a link")
        try FileManager.default.removeItem(at: own.appendingPathComponent("Documents/two.dat"))
        _ = try write(420)
        // The search can't be written down: nothing changes.
        let searches = record.deletingLastPathComponent()
        var isBlocked = false
        check(problem { _ = try hunt.change(to: 999, home: own, record: record, backUp: { try FileManager.default.removeItem(at: searches); try Data().write(to: searches); isBlocked = true }, save: { _ in check(false, "it wouldn't be known any more") }) } != "none" && isBlocked, "first the search is kept, then the number changes")
        try FileManager.default.removeItem(at: searches)
        try hunt.keep(in: record)
        // The change fails: the search goes on from the last number.
        check(problem { _ = try hunt.change(to: 999, home: own, record: record, backUp: {}, save: { _ in throw CocoaError(.fileWriteOutOfSpace) }) } != "none" && SaveHunt.kept(in: record, home: own) == hunt, "a change that failed")
        // And the app ends right after it: the next time, the search goes on from the new one.
        let changed = try hunt.change(to: 999, home: own, record: record, backUp: {}, save: { try FileSwap.perform($0, staging: staging) })
        check(coins() == ["SAVE coins=999;", "SAVE coins=999;"] && changed.numbers == [350, 420, 999] && changed.next == nil, "a change in both")
        check(SaveHunt.kept(in: record, home: own) == changed, "the new number is known although nobody wrote it down after the change")
        // Or right between the two: only one file has the new number. Whatever the player types then, nothing is built on it.
        // To look for the 999 would leave the file with the 420 out, and the next change would leave it behind.
        _ = try write(420)
        try hunt.keep(in: record)
        check(try problem { _ = try hunt.change(to: 999, home: own, record: record, backUp: {}, save: { try $0[0].new.write(to: $0[0].file); throw CocoaError(.fileWriteUnknown) }) } != "none" && coins() == ["SAVE coins=999;", "SAVE coins=420;"], "half a change")
        guard let cut = SaveHunt.kept(in: record, home: own) else { return check(false, "half a change is still a search") }
        check(cut.isCutShort && cut.next == 999 && cut.numbers == hunt.numbers && cut.spots == hunt.spots && !hunt.isCutShort && !changed.isCutShort, "is known as one")
        func isRefused(_ work: () throws -> Void) -> Bool { problem(work).contains("was cut short") }
        check([999, 420, 777].allSatisfy { number in isRefused { _ = try cut.narrowed(number, home: own) } && isRefused { _ = try SaveHunt.look(for: number, in: [], home: own, record: record) } && isRefused { _ = try cut.changing(to: number, home: own) } }, "and nothing is built on it: not with the new number, nor with the old one")
        check(isRefused { _ = try cut.change(to: 777, home: own, record: record, backUp: { check(false, "no backup of it") }, save: { _ in check(false, "nor a change") }) } && SaveHunt.kept(in: record, home: own) == cut, "however often it is tried")
        check(problem { _ = try hunt.change(to: 777, home: own, record: record, backUp: {}, save: { _ in check(false, "nor from there") }) }.contains("Another save"), "nor by a page that still shows it as it was")
        // Nor through a value that has a name: the backup from before is the way back, and a new one would be of half a change.
        let named = own.appendingPathComponent("Documents/named.json")
        try put(#"{"coins":5}"#, "Documents/named.json", in: own)
        guard let coinsThere = SaveValues.read(home: own).files.first(where: { $0.name == "named.json" })?.values.first?.id else { return check(false, "a value with a name") }
        var backups = 0
        func set(_ number: Int64) throws { _ = try SaveValues.change(coinsThere, of: named, to: .whole(number), home: own, record: record, backUp: { backups += 1 }, save: { try $0[0].new.write(to: $0[0].file) }) }
        check(isRefused { try set(9) } && text(named) == #"{"coins":5}"# && backups == 0, "nor is another value of such a save changed")
        // And the other file can't be looked at just then, or not at that place: nobody knows what is in it.
        for damage in [nil, Data([0x1F, 0x8B, 8, 0]), Data()] {
            if let damage { try damage.write(to: own.appendingPathComponent("Documents/two.dat")) } else { try FileManager.default.removeItem(at: own.appendingPathComponent("Documents/two.dat")) }
            check(SaveHunt.kept(in: record, home: own) == cut, "a file that can't be read isn't left out of the search")
        }
        // The one with the old number can be read, and the other one can't: the new number may be in there. Unless it is gone.
        _ = try write(420)
        try Data([0x1F, 0x8B, 8, 0]).write(to: own.appendingPathComponent("Documents/one.dat"))
        check(SaveHunt.kept(in: record, home: own) == cut, "nor is it taken for one with the old number")
        try FileManager.default.removeItem(at: own.appendingPathComponent("Documents/one.dat"))
        check(SaveHunt.kept(in: record, home: own) == hunt, "nothing of the change is left when its file is gone")
        // The game writes its own number over it. The search goes on, in both files.
        _ = try write(1005)
        check(SaveHunt.kept(in: record, home: own) == hunt, "it ends when the game has written over it")
        let healed = try SaveHunt.look(for: 1005, in: [], home: own, record: record)
        check(try healed.numbers == [350, 420, 1005] && healed.changing(to: 7777, home: own).map(\.path) == ["Documents/one.dat", "Documents/two.dat"] && SaveHunt.kept(in: record, home: own) == healed, "and from there the search goes on, in both files")
        try set(9)
        check(text(named) == #"{"coins":9}"# && backups == 1, "and other values can be changed again")
        try FileManager.default.removeItem(at: named)
        check(problem { try set(10) }.contains("written this file again") && backups == 1, "as long as they are there")
        // Two places in the first file, and the game writes over one of them, or makes the file shorter: the other one still
        // has what the change put there, and the second file never got it.
        func pair(_ coins: Int, _ bank: String, _ other: Int) throws -> [URL] {
            try put("SAVE coins=\(coins);\(bank)", "Documents/one.dat", in: own)
            try put("SAVE coins=\(other);", "Documents/two.dat", in: own)
            return ["Documents/one.dat", "Documents/two.dat"].map(own.appendingPathComponent)
        }
        let three = try SaveHunt.start(350, in: pair(350, "bank=350;", 350), home: own)
        _ = try pair(420, "bank=420;", 420)
        let both = try three.narrowed(420, home: own)
        try both.keep(in: record)
        check(try problem { _ = try both.change(to: 999, home: own, record: record, backUp: {}, save: { try $0[0].new.write(to: $0[0].file); throw CocoaError(.fileWriteUnknown) }) } != "none" && text(own.appendingPathComponent("Documents/one.dat")) == "SAVE coins=999;bank=999;", "half a change, with two places in one file")
        for (coins, bank) in [(888, "bank=999;"), (999, "bank=888;"), (999, "")] {
            _ = try pair(coins, bank, 420)
            check(SaveHunt.kept(in: record, home: own)?.isCutShort == true && isRefused { _ = try SaveHunt.look(for: 999, in: [], home: own, record: record) }, "one place that still has it is enough: \(coins) \(bank)")
        }
        _ = try pair(888, "bank=888;", 420)
        check(SaveHunt.kept(in: record, home: own) == both, "until the game has written over the last of them")

        // The file with the new number is in a folder that nobody can look into just now. That isn't the same as gone.
        let closed = place.appendingPathComponent("closed", isDirectory: true), folder = closed.appendingPathComponent("Documents/in"), aside = closed.appendingPathComponent("aside")
        func behind(_ one: Int, _ other: Int) throws -> [URL] {
            try put("SAVE coins=\(one);", "Documents/in/one.dat", in: closed)
            try put("SAVE coins=\(other);", "Documents/two.dat", in: closed)
            return ["Documents/in/one.dat", "Documents/two.dat"].map(closed.appendingPathComponent)
        }
        let inside = try SaveHunt.start(350, in: behind(350, 350), home: closed)
        _ = try behind(420, 420)
        let shut = try inside.narrowed(420, home: closed)
        try shut.keep(in: record)
        check(try problem { _ = try shut.change(to: 999, home: closed, record: record, backUp: {}, save: { try $0[0].new.write(to: $0[0].file); throw CocoaError(.fileWriteUnknown) }) } != "none", "half a change, in a folder")
        try put("SAVE coins=888;", "Documents/two.dat", in: closed)
        if geteuid() != 0 {   // nothing is closed to root
            try FileManager.default.setAttributes([.posixPermissions: 0], ofItemAtPath: folder.path)
            check(SaveHunt.kept(in: record, home: closed)?.isCutShort == true, "a folder without permission")
            try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: folder.path)
        }
        try FileManager.default.moveItem(at: folder, to: aside)
        try FileManager.default.createSymbolicLink(atPath: folder.path, withDestinationPath: "in")
        check(SaveHunt.kept(in: record, home: closed)?.isCutShort == true, "a folder that leads to itself")
        try FileManager.default.removeItem(at: folder)
        check(SaveHunt.kept(in: record, home: closed) == shut, "and when it is gone, so is what was changed in it")
        try Data().write(to: folder)
        check(SaveHunt.kept(in: record, home: closed) == shut, "or is a file by now")
        try hunt.keep(in: record)

        // A Double has no room for every number either.
        let wide = place.appendingPathComponent("wide", isDirectory: true)
        func double(_ number: Double) throws -> [URL] { try put(withUnsafeBytes(of: number.bitPattern.littleEndian) { Data($0) }, "Documents/a.dat", in: wide); return [wide.appendingPathComponent("Documents/a.dat")] }
        let roomy = try SaveHunt.start(350, in: double(350), home: wide)
        _ = try double(420)
        let twice = try roomy.narrowed(420, home: wide)
        check(try twice.changing(to: 1 << 53, home: wide).count == 1 && problem { _ = try twice.changing(to: 1 << 53 + 1, home: wide) }.contains("can't take"), "a number that would be rounded isn't written")
        check(try problem { _ = try SaveHunt.start(1 << 53 + 1, in: double(0x1p53), home: wide) }.contains("isn't in this save"), "nor found where its neighbour is")

        // What the player types counts for the search that is kept, and not for one that a page still shows.
        try FileManager.default.removeItem(at: record)
        check(try SaveHunt.look(for: 350, in: write(350), home: own, record: record) == first && SaveHunt.kept(in: record, home: own) == first, "the first number")
        check(try SaveHunt.look(for: 420, in: write(420), home: own, record: record) == hunt && SaveHunt.kept(in: record, home: own) == hunt, "the second")
        try FileManager.default.removeItem(at: record)   // another save has taken this one's place
        check(problem { _ = try hunt.change(to: 999, home: own, record: record, backUp: { check(false, "no backup") }, save: { _ in check(false, "nor a change") }) }.contains("Another save"), "a search that is over changes nothing")
        check(try SaveHunt.look(for: 420, in: write(420), home: own, record: record).numbers == [420], "and the next number is the first again")
        try FileManager.default.removeItem(at: searches)
        try Data().write(to: searches)
        check(try problem { _ = try SaveHunt.look(for: 350, in: write(350), home: own, record: record) } != "none", "a search that can't be kept says so")
        try FileManager.default.removeItem(at: searches)
        // 420 fits two ways to write a number, and 90,001 only the longer one.
        func plain(_ number: Int32) -> Data { withUnsafeBytes(of: number.littleEndian) { Data($0) } + Data("the end".utf8) }
        func alone(_ number: Int32) throws -> [URL] { try put(plain(number), "Documents/alone.dat", in: own); return [own.appendingPathComponent("Documents/alone.dat")] }
        let short = try SaveHunt.start(350, in: alone(350), home: own)
        _ = try alone(420)
        let shorter = try short.narrowed(420, home: own)
        try shorter.keep(in: record)
        let long = try shorter.change(to: 90_001, home: own, record: record, backUp: {}, save: { try FileSwap.perform($0, staging: staging) })
        check(try Data(contentsOf: own.appendingPathComponent("Documents/alone.dat")) == plain(90_001) && long.numbers == [350, 420, 90_001] && SaveHunt.kept(in: record, home: own) == long, "from a number that is short to one that is long: \(long.numbers)")
        check(try long.changing(to: 12, home: own).map(\.new) == [plain(12)], "and on from there")
        // The game writes 66,535 while a 999 is on its way there. The first half of that is a 999 too, but not the one.
        _ = try alone(420)
        let half = try short.narrowed(420, home: own)
        try half.keep(in: record)
        check(problem { _ = try half.change(to: 999, home: own, record: record, backUp: {}, save: { _ in _ = try alone(66_535); throw FileSwap.Trouble.overwritten }) }.contains("in the same moment") && SaveHunt.kept(in: record, home: own) == half, "a number is only there when all of it is")
        // The modded game starts over: a new save in another folder, with the same files.
        let renewed = place.appendingPathComponent("two, once more", isDirectory: true)
        try put(plain(420), "Documents/alone.dat", in: renewed)
        _ = try alone(420)
        try half.keep(in: record)
        check(SaveHunt.kept(in: record, home: own) == half && SaveHunt.kept(in: record, home: renewed) == nil, "a search ends with the save it was in")

        // A save that the game keeps elsewhere, with a link to it. The link goes and the file stays: it is no part of the save any more.
        let moving = place.appendingPathComponent("moving", isDirectory: true), link = moving.appendingPathComponent("Documents/worlds")
        func outside(_ number: Int32) throws -> [URL] { try put(plain(number), "Elsewhere/alone.dat", in: moving); return [moving.appendingPathComponent("Elsewhere/alone.dat")] }
        _ = try outside(350)
        try put("x", "Documents/other.txt", in: moving)
        try FileManager.default.createSymbolicLink(atPath: link.path, withDestinationPath: "../Elsewhere")
        let far = try SaveHunt.start(350, in: SaveValues.read(home: moving).unread, home: moving)
        _ = try outside(420)
        let there = try far.narrowed(420, home: moving)
        check(try there.changing(to: 999, home: moving).map(\.path) == ["Elsewhere/alone.dat"], "a save that the game keeps elsewhere")
        let elsewhere = moving.appendingPathComponent("Elsewhere/named.json")
        func name(_ number: Int64) throws { _ = try SaveValues.change(coinsThere, of: elsewhere, to: .whole(number), home: moving, record: record, backUp: {}, save: { try $0[0].new.write(to: $0[0].file) }) }
        try put(#"{"coins":5}"#, "Elsewhere/named.json", in: moving)
        try name(6)
        check(text(elsewhere) == #"{"coins":6}"#, "with a value that has a name")
        try FileManager.default.removeItem(at: link)
        check(problem { try name(7) }.contains("written this file again") && text(elsewhere) == #"{"coins":6}"#, "that isn't changed either when nothing leads there any more")
        check(problem { _ = try there.changing(to: 999, home: moving) }.contains("written this file again") && problem { _ = try far.narrowed(420, home: moving) }.contains("isn't in this save"), "and not any more when it doesn't belong to the game's save")
    }

    /// What the editor offers is in the backup that it makes first. An Android game's data isn't, wherever that is.
    static func backedUp() throws {
        let home = place.appendingPathComponent("card", isDirectory: true), backup = place.appendingPathComponent("card's backup", isDirectory: true), coins = #"{"coins":5}"#
        func offered() -> [String] { SaveValues.paths(home: home).sorted() }
        func isBackedUp() throws -> Bool {
            try? fm.removeItem(at: backup)
            try SaveSnapshotStore.create(home: home, destination: backup)
            return offered().allSatisfy { fm.fileExists(atPath: backup.appendingPathComponent($0).path) }
        }
        // The game keeps its whole card in its Documents. The data has a link of its own, to where nothing else leads.
        let card = home.appendingPathComponent("Library/Caches/sdcard")
        try put(coins, "Documents/card/Android/data/a.json", in: home)
        try put(coins, "Documents/card/Android/obb/com.x/b.json", in: home)
        try put(coins, "Elsewhere/c.json", in: home)
        try fm.createDirectory(at: card.deletingLastPathComponent(), withIntermediateDirectories: true)
        try fm.createSymbolicLink(atPath: card.path, withDestinationPath: "../../Documents/card")
        try fm.createSymbolicLink(atPath: home.appendingPathComponent("Documents/card/Android/obb/com.x/more").path, withDestinationPath: "../../../../../Elsewhere")
        check(try isBackedUp() && offered() == ["Documents/card/Android/data/a.json"] && SaveValues.read(home: home).files.count == 1, "a game's data on its card: \(offered())")
        // Without that link the folder only has the same name.
        try fm.removeItem(at: card)
        check(try isBackedUp() && offered() == ["Documents/card/Android/data/a.json", "Documents/card/Android/obb/com.x/b.json", "Elsewhere/c.json"], "a folder of the save that is called like it: \(offered())")
        // And when the last folder is the link, the game keeps its data with its save, and so does the backup.
        try fm.createDirectory(at: card.appendingPathComponent("Android"), withIntermediateDirectories: true)
        try fm.createSymbolicLink(atPath: card.appendingPathComponent("Android/obb").path, withDestinationPath: "../../../../Documents/card/Android/obb")
        check(try isBackedUp() && offered().count == 3, "data that is saved with the rest: \(offered())")
    }

    /// Only a part of a change is in a save: that is known wherever the save goes, until another one takes its place.
    static func followed() throws {
        let own = place.appendingPathComponent("half", isDirectory: true), home = own.appendingPathComponent("home", isDirectory: true)
        let save = GameSave(home: home, backups: own.appendingPathComponent("Backups"), automatic: own.appendingPathComponent("kept/Automatic")), record = save.numberSearch
        let paths = ["Documents/one.dat", "Library/two.dat"], sign = home.appendingPathComponent("Library/.number-change.json")
        @discardableResult func write(_ one: Int, _ two: Int) throws -> [URL] {
            for (path, coins) in zip(paths, [one, two]) { try put("SAVE coins=\(coins);", path, in: home) }
            return paths.map(home.appendingPathComponent)
        }
        func now() -> [String] { paths.map { text(home.appendingPathComponent($0)).filter(\.isNumber) } }
        func isThere(_ url: URL) -> Bool { fm.fileExists(atPath: url.path) }
        func found() throws -> SaveHunt {
            try? fm.removeItem(at: record)
            _ = try SaveHunt.look(for: 350, in: write(350, 350), home: home, record: record)
            return try SaveHunt.look(for: 420, in: write(420, 420), home: home, record: record)
        }
        /// The app ends after the first of the two files.
        func half() throws {
            check(try problem { _ = try found().change(to: 999, home: home, record: record, backUp: {}, save: { try $0[0].new.write(to: $0[0].file); throw CocoaError(.fileWriteUnknown) }) } != "none" && now() == ["999", "420"], "half a change")
        }
        func isHalf(_ home: URL = home, _ record: URL = record) -> Bool {
            SaveHunt.kept(in: record, home: home)?.isCutShort == true && problem { _ = try SaveHunt.look(for: 777, in: [], home: home, record: record) }.contains("was cut short")
        }
        let hunt = try found(), good = try SaveBackup.create(of: save, label: "Before editing")
        try half()
        check(isHalf() && isThere(sign) && SaveValues.paths(home: home) == Set(paths) && !SaveCatalog.scan(home: home).contains { $0.item.url.lastPathComponent == sign.lastPathComponent }, "what says so is in no list of the save's files")

        // A backup that can't be put back leaves the save as it is, so it is still half a change.
        let broken = try SaveBackup.create(of: save, label: "Broken")
        try fm.removeItem(at: broken.url.appendingPathComponent("Library"))
        check((try? broken.restore(to: save, keepingCurrent: false)) == nil && now() == ["999", "420"] && isHalf(), "after a backup that couldn't be put back")
        if geteuid() != 0 {   // nothing is closed to root
            let documents = home.appendingPathComponent("Documents").path
            try fm.setAttributes([.posixPermissions: 0], ofItemAtPath: documents)
            check((try? save.startOver()) == nil, "a folder that can't be cleared")
            try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: documents)
            check(now() == ["999", "420"] && isHalf(), "after a save that couldn't start over")
        }
        // Or only one folder can't be cleared, after others have been: here one that the game keeps elsewhere.
        let away = own.appendingPathComponent("away", isDirectory: true), stuck = away.appendingPathComponent("Elsewhere")
        let other = GameSave(home: away, backups: own.appendingPathComponent("Backups 2"), automatic: own.appendingPathComponent("kept 2/Automatic"))
        func elsewhere(_ coins: Int) throws -> [URL] {
            try ["one.dat", "two.dat"].map { try put("SAVE coins=\(coins);", $0, in: stuck); return away.appendingPathComponent("Elsewhere/" + $0) }
        }
        func halfElsewhere() throws {
            try fm.createDirectory(at: away.appendingPathComponent("Library"), withIntermediateDirectories: true)
            try fm.createSymbolicLink(atPath: away.appendingPathComponent("Library/more").path, withDestinationPath: "../Elsewhere")
            try put("x", "Library/x", in: away)
            _ = try SaveHunt.look(for: 350, in: elsewhere(350), home: away, record: other.numberSearch)
            let hunt = try SaveHunt.look(for: 420, in: elsewhere(420), home: away, record: other.numberSearch)
            check(problem { _ = try hunt.change(to: 999, home: away, record: other.numberSearch, backUp: {}, save: { try $0[0].new.write(to: $0[0].file); throw CocoaError(.fileWriteUnknown) }) } != "none" && isHalf(away, other.numberSearch), "half a change in a folder elsewhere")
        }
        try halfElsewhere()
        try put("x", "tmp/closed/x", in: away)
        if geteuid() != 0 {
            try fm.setAttributes([.posixPermissions: 0o500], ofItemAtPath: stuck.path)
            check((try? other.startOver()) == nil && isHalf(away, other.numberSearch), "a folder elsewhere can't be cleared, and what was changed in it is still known")
            try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: stuck.path)
            // What says so is the last to go, whatever it is that can't be cleared.
            let closed = away.appendingPathComponent("tmp/closed")
            try fm.setAttributes([.posixPermissions: 0o500], ofItemAtPath: closed.path)
            check((try? other.startOver()) == nil && !isThere(away.appendingPathComponent("Library/x")) && !isThere(stuck.appendingPathComponent("one.dat")) && isThere(away.appendingPathComponent("Library/.number-change.json")), "it went before something else")
            try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: closed.path)
        }
        func left() -> [String] { (fm.enumerator(atPath: away.path)?.allObjects as? [String] ?? []).sorted() }
        try other.startOver()
        let empty = left()
        check(empty == ["Elsewhere", "Library", "tmp"], "nothing is left of it when all of it can be: \(empty)")
        // The Library itself is elsewhere, and what says so with it.
        try fm.removeItem(at: away)
        try put("{}", "Documents/lib/.number-change.json", in: away)
        try put("x", "Documents/lib/x", in: away)
        try fm.createSymbolicLink(atPath: away.appendingPathComponent("Library").path, withDestinationPath: "Documents/lib")
        try other.startOver()
        check(left() == ["Documents"], "nor of a Library that is among the Documents: \(left())")
        // The good one ends it. And the backup of what was there before that is one of half a change.
        let automatic = try SaveBackup.automatic(of: save)!
        try good.restore(to: save)
        check(now() == ["420", "420"] && !isThere(sign) && SaveHunt.kept(in: record, home: home) == nil, "the backup from before ends it")
        try SaveBackup.all(of: save).first { $0.name == "Before a restore" }!.restore(to: save, keepingCurrent: false)
        check(now() == ["999", "420"] && isHalf(), "whoever goes back to it gets that along")
        try good.restore(to: save, keepingCurrent: false)
        try automatic.restore(to: save, keepingCurrent: false)
        check(now() == ["999", "420"] && isHalf(), "and so does the app's own backup")
        let modded = own.appendingPathComponent("modded", isDirectory: true)
        try SaveSnapshotStore.create(home: home, destination: modded, .everything)
        check(isHalf(modded, own.appendingPathComponent("kept/modded.json")), "or the save that a game with mods starts with")
        try save.startOver()
        check(!isThere(sign) && SaveHunt.kept(in: record, home: home) == nil, "a game that starts over has nothing of it")

        // The app can end anywhere while a backup comes back. What of it is there and what isn't yet, together, is half a
        // change too, and whatever is looked at says so: when half a change goes, and when it comes.
        for isLink in [false, true] {
            for first in ["a.dat", "b.dat", "c.dat"] {
                let far = own.appendingPathComponent("far", isDirectory: true)
                try? fm.removeItem(at: far)
                let library = isLink ? "Elsewhere/lib" : "Library", files = ["Documents/a.dat", "Apart/b.dat", library + "/c.dat"]
                let game = GameSave(home: far, backups: own.appendingPathComponent("Backups 3"), automatic: own.appendingPathComponent("kept 3/Automatic"))
                func coins(_ number: Int) throws -> [URL] { try files.map { try put("SAVE coins=\(number);", $0, in: far); return far.appendingPathComponent($0) } }
                func numbers() -> [String] { files.compactMap { (try? String(contentsOf: far.appendingPathComponent($0), encoding: .utf8)).map { String($0.dropFirst(11).dropLast()) } } }
                try put("x", library + "/x", in: far)
                if isLink { try fm.createSymbolicLink(atPath: far.appendingPathComponent("Library").path, withDestinationPath: library) }
                try fm.createSymbolicLink(atPath: far.appendingPathComponent(library + "/more").path, withDestinationPath: isLink ? "../../Apart" : "../Apart")
                _ = try SaveHunt.look(for: 350, in: coins(350), home: far, record: game.numberSearch)
                let hunt = try SaveHunt.look(for: 420, in: coins(420), home: far, record: game.numberSearch), whole = try SaveBackup.create(of: game, label: "Whole")
                _ = try? hunt.change(to: 999, home: far, record: game.numberSearch, backUp: {}, save: { let one = $0.first { $0.path.hasSuffix(first) }!; try one.new.write(to: one.file); throw CocoaError(.fileWriteUnknown) })
                let part = try SaveBackup.create(of: game, label: "Part"), name = "\(first) first, \(library)"
                check(Set(numbers()) == ["420", "999"] && isHalf(far, game.numberSearch) && fm.fileExists(atPath: far.appendingPathComponent(library + "/.number-change.json").path), "half a change in three places: \(name)")
                func isKnown() -> Bool { Set(numbers()).count < 2 || SaveHunt.kept(in: game.numberSearch, home: far)?.isCutShort == true }
                try game.forgetNumberSearch()
                var steps = 0, unknown: [Int] = []
                func each() { steps += 1; if !isKnown() { unknown.append(steps) } }
                try SaveSnapshotStore.restore(snapshot: whole.url, home: far, each: each)
                check(unknown == [] && numbers() == ["420", "420", "420"] && SaveHunt.kept(in: game.numberSearch, home: far) == nil, "it goes last: \(name), step \(unknown) of \(steps)")
                try SaveSnapshotStore.restore(snapshot: part.url, home: far, each: each)
                check(unknown == [] && steps >= 12 && Set(numbers()) == ["420", "999"] && isHalf(far, game.numberSearch), "and comes first: \(name), step \(unknown) of \(steps)")
            }
        }
        // A backup that can't come back changes nothing: the search goes on, too.
        let search = try found()
        check(problem { try broken.restore(to: save, keepingCurrent: false) } != "none" && now() == ["420", "420"] && SaveHunt.kept(in: record, home: home) == search, "a search goes on when its save stays")

        // The player goes on with the save as it is.
        try half()
        try SaveHunt.forget(of: save)
        try SaveHunt.forget(of: save)
        check(!isHalf() && !isThere(sign) && SaveHunt.kept(in: record, home: home) == nil, "or the player says that it may stay so")
        // Not when a part of that fails. What can't be read goes too.
        if geteuid() != 0 {
            try half()
            let holding = record.deletingLastPathComponent().path
            try fm.setAttributes([.posixPermissions: 0o500], ofItemAtPath: holding)
            check(problem { try SaveHunt.forget(of: save) } != "none" && isHalf(), "a search that can't be deleted")
            try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: holding)
            try fm.setAttributes([.posixPermissions: 0], ofItemAtPath: sign.path)
            try SaveHunt.forget(of: save)
            check(!isThere(sign), "one that can't be read")
        }

        // A change that didn't happen is over, and one that did too. Whatever the game writes later, it has nothing to do with it.
        check(try problem { _ = try found().change(to: 999, home: home, record: record, backUp: {}, save: { _ in throw CocoaError(.fileWriteOutOfSpace) }) } != "none" && !isThere(sign), "a change that failed leaves nothing behind")
        try write(999, 1005)
        check(SaveHunt.kept(in: record, home: home) == hunt, "and the game can write that number itself")
        try half()
        try write(1005, 1005)
        check(try SaveHunt.look(for: 1005, in: [], home: home, record: record).numbers == [350, 420, 1005] && !isThere(sign), "nor does one that the game has written over")

        // The app ends after the last file, before the search knows about it.
        let last = own.appendingPathComponent("last"), changed = try found().change(to: 999, home: home, record: record, backUp: {}, save: { files in
            for one in files { try one.new.write(to: one.file) }
            try fm.copyItem(at: sign, to: last)
        })
        check(changed.numbers == [350, 420, 999] && !isThere(sign) && SaveHunt.kept(in: record, home: home) == changed, "a whole change")
        try hunt.keep(in: record)
        try fm.moveItem(at: last, to: sign)
        check(SaveHunt.kept(in: record, home: home) == changed, "the search goes on from the new number")
        try fm.removeItem(at: record)
        check(SaveHunt.kept(in: record, home: home) == nil, "if there still is one")

        // Nobody could know of half a change: then there is none.
        try fm.removeItem(at: sign)
        try fm.createDirectory(at: sign.appendingPathComponent("in its way"), withIntermediateDirectories: true)
        check(try problem { _ = try found().change(to: 999, home: home, record: record, backUp: {}, save: { _ in check(false, "nothing would say so") }) } != "none" && now() == ["420", "420"], "it is written down first")
        try fm.removeItem(at: sign)
        // The game keeps its Library in its Documents, or leaves a link that leads out of the save.
        let library = home.appendingPathComponent("Library"), moved = home.appendingPathComponent("Documents/lib"), apart = own.appendingPathComponent("apart")
        try fm.moveItem(at: library, to: moved)
        try fm.createSymbolicLink(atPath: library.path, withDestinationPath: "Documents/lib")
        try put("SAVE coins=350;", "Documents/three.dat", in: home)
        let ones = [home.appendingPathComponent(paths[0]), home.appendingPathComponent("Documents/three.dat")]
        func again(_ coins: Int) throws { for one in ones { try Data("SAVE coins=\(coins);".utf8).write(to: one) } }
        func inDocuments(_ save: ([FileSwap.Change]) throws -> Void) throws {
            try? fm.removeItem(at: record)
            try again(350)
            _ = try SaveHunt.look(for: 350, in: ones, home: home, record: record)
            try again(420)
            _ = try SaveHunt.look(for: 420, in: ones, home: home, record: record).change(to: 999, home: home, record: record, backUp: {}, save: save)
        }
        check(problem { try inDocuments { try $0[0].new.write(to: $0[0].file); throw CocoaError(.fileWriteUnknown) } } != "none" && isThere(moved.appendingPathComponent(sign.lastPathComponent)) && isHalf(), "a Library that the game moved")
        try SaveHunt.forget(of: save)
        try fm.removeItem(at: library)
        try fm.createDirectory(at: apart, withIntermediateDirectories: true)
        try fm.createSymbolicLink(at: library, withDestinationURL: apart)
        check(try problem { try inDocuments { _ in check(false, "it can't be written down") } }.contains("can't take") && fm.contentsOfDirectory(atPath: apart.path).isEmpty, "and one that isn't the game's own")
        // It can come with a save from anyone.
        try fm.removeItem(at: library)
        for spot in [#""file":"Documents/one.dat","at":-9223372036854775808,"fromEnd":true"#, #""file":"Documents/one.dat","at":9223372036854775807,"fromEnd":false"#, #""file":"../../../../etc/passwd","at":1,"fromEnd":false"#] {
            try put(#"{"spots":[{\#(spot),"form":"int32"}],"numbers":[],"next":5,"folder":""}"#, "Library/.number-change.json", in: home)
            _ = SaveHunt.kept(in: record, home: home)
        }
        check(true, "whatever stands in there")
    }

    /// The number that the player types, or pastes.
    static func typed() {
        let right = ["350": 350, " 350\n": 350, "0": 0, "1,250": 1250, "1.250": 1250, "1 250 000": 1_250_000, "12\u{A0}345": 12345, "1\u{202F}250": 1250, "1'250": 1250, "1\u{2019}250": 1250, "٣٥٠": 350, "٣٬٥٠٠": 3500]
        for (text, number) in right { check(SaveHunt.number(text) == number, "\(text) is \(SaveHunt.number(text) ?? -1)") }
        for text in ["", " ", "-999", "\u{2212}999", "+5", "1.5", "1,25", "12,34,567", "1,250.5", "1,,250", ",250", "1250,000", "1,250,", "350 coins", "3e5", "5²", "½", "99999999999999999999"] { check(SaveHunt.number(text) == nil, "\(text) is no number: \(SaveHunt.number(text) ?? -1)") }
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
        func luck(_ name: String, _ values: String, _ factor: Double) -> [String] {
            let items = values.split(separator: ",").map { "{\"\(name)\":\($0)}" }.joined(separator: ",")
            let family = GameRules.families(in: ValueFile(Data("[\(items)]".utf8))!, path: "x.json")[0]
            return family.values.map { Tweaks(kinds: ["chance": .times(factor)]).new($0, in: family)?.text ?? "-" }
        }
        check(luck("critPercent", "1", 2) == ["2"] && luck("critPercent", "1", 500) == ["100"] && luck("dropChance", "0.5,1.0", 4) == ["1.0", "-"] && luck("dropChance", "1", 4) == ["-"], "one percent isn't certain, but a chance of 1 is: \(luck("critPercent", "1", 2))")
        check(luck("dropChance", "1,5,80", 4) == ["4", "20", "100"] && luck("dropChance", "50,1000", 4) == ["200", "4000"], "what the others are says what it is counted in: \(luck("dropChance", "1,5,80", 4)) \(luck("dropChance", "50,1000", 4))")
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
        check(maker.tweaks == nil && !maker.isOutdated, "none at first")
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
        check(maker.isOutdated && problem { try store.rebuild() }.contains("earlier version"), "after an update it has to be made again: \(problem { try store.rebuild() })")
        try put(weapons.replacing("Sword,5", with: "Sword,8"), "res/weapons.csv", in: bundle)
        try maker.make(Tweaks(kinds: ["damage": .times(2)]), rules: GameRules.read(bundle))
        check(!maker.isOutdated && text(store.package(store.mods[0]).appendingPathComponent("res/weapons.csv")).contains("Sword,16"), "from what the game has now")
        try maker.make(Tweaks(), rules: rules)
        check(store.mods.isEmpty, "and off again")
    }
}
