import Foundation

// tools/tests/swift/run.sh values

@main struct ValueTests {
    nonisolated(unsafe) static var checks = 0
    static func check(_ holds: Bool, _ what: @autoclosure () -> String, line: Int = #line) {
        checks += 1
        guard !holds else { return }
        print("FAILED (line \(line)): \(what())")
        exit(1)
    }
    typealias Value = ValueFile.Value

    /// All of it: "Weapons/Sword/damage=5".
    static func said(_ file: ValueFile?) -> [String] { file?.entries.map { ($0.path + [$0.name]).joined(separator: "/") + "=" + $0.value.text } ?? ["nothing"] }
    static func open(_ text: String, _ type: String = "") -> ValueFile? { ValueFile(Data(text.utf8), type: type) }
    /// The file after a change to what is called `name`.
    static func changed(_ file: ValueFile?, _ name: String, _ value: Value) -> Data? {
        guard let file, let entry = file.entries.first(where: { ($0.path + [$0.name]).joined(separator: "/") == name }) else { return nil }
        return try? file.changing([(entry, value)])
    }
    static func text(_ data: Data?) -> String { data.map { String(decoding: $0, as: UTF8.self) } ?? "nothing" }

    static func main() throws {
        texts()
        json()
        xml()
        tables()
        coalesced()
        try lists()
        try archives()
        try inside()
        odd()
        empty()
        damaged()
        print("values: \(checks) checks passed")
    }

    static func json() {
        let save = """
        {"coins": 350, "name":"J\\u00fcrgen \\"J\\" \\ud83d\\ude00","sound":true, "speed" : 1.50, "none":null,
          "weapons":[ {"id":"sword","damage":5}, {"damage":7,"name":"Axe"}, {"damage":-1e2} ], "best":[3,4.5], "gems":"120", "version":"1.10", "code":"007",} // the end
        """
        let file = open(save)
        check(said(file) == ["coins=350", "name=Jürgen \"J\" 😀", "sound=true", "speed=1.5", "weapons/sword/id=sword", "weapons/sword/damage=5", "weapons/Axe/damage=7", "weapons/Axe/name=Axe",
                             "weapons/3/damage=-100.0", "best/1=3", "best/2=4.5", "gems=120", "version=1.1", "code=007"], "everything by name: \(said(file))")
        check(text(changed(file, "coins", .whole(99_999))) == save.replacing("350", with: "99999"), "only that number")
        check(text(changed(file, "sound", .flag(false))) == save.replacing("true", with: "false") && text(changed(file, "speed", .whole(3))) == save.replacing("1.50", with: "3.0"), "a number with a point keeps it")
        check(text(changed(file, "weapons/Axe/damage", .broken(10.6))) == save.replacing("7", with: "11").replacing("0011", with: "007"), "a whole number stays whole: \(text(changed(file, "weapons/Axe/damage", .broken(10.6))))")
        check(text(changed(file, "gems", .whole(7))) == save.replacing("\"120\"", with: "\"7\""), "a number in quotes stays in them")
        check(text(changed(file, "name", .text("a\"b\\c\nd"))).contains(#""name":"a\"b\\c\nd","#), "a text is written as JSON has it")
        check(changed(file, "coins", .text("many")) == nil && changed(file, "sound", .whole(1)) == nil && changed(file, "speed", .broken(.infinity)) == nil && changed(file, "coins", .broken(1e40)) == nil, "never another kind")
        let several = try? file?.changing(file!.entries.filter { $0.name == "damage" }.map { ($0, .whole(50)) })
        check(several.map { said(ValueFile($0)).filter { $0.contains("damage") } } == ["weapons/sword/damage=50", "weapons/Axe/damage=50", "weapons/3/damage=50.0"], "several at once")
        check(open("[[1,2],[3]]").map(said) == ["1/1=1", "1/2=2", "2/1=3"] && said(open("{\"a\":{\"b\":{}}}")) == ["nothing"] && said(open("{\"a\":5")) == ["a=5"], "lists in lists, nothing, and one that is cut off")
        check(open(String(repeating: "[", count: 100_000)) == nil && open(String(repeating: "{\"a\":", count: 5000) + "1") == nil, "too deep")
        check(said(open("{\"a\":1e400,\"b\":2}")) != ["a=inf", "b=2"], "no number without an end")
        // Of another time: with a mark in front, and with two bytes for each letter.
        check(text(changed(open("\u{FEFF}{\"a\":1}"), "a", .whole(2))) == "\u{FEFF}{\"a\":2}", "a mark in front stays")
        for (mark, encoding) in [([0xFF, 0xFE], String.Encoding.utf16LittleEndian), ([0xFE, 0xFF], .utf16BigEndian)] as [([UInt8], String.Encoding)] {
            let wide = Data(mark) + "{\"ä\":1}".data(using: encoding)!
            check(changed(ValueFile(wide), "ä", .whole(23)) == Data(mark) + "{\"ä\":23}".data(using: encoding)!, "two bytes for each letter")
        }
        for format in [SaveCompressionFormat.gzip, .zlib] {
            let packed = SaveCompressionFormat.compress(Data(save.utf8), format: format)!
            let new = changed(ValueFile(packed), "coins", .whole(1))
            check(new.flatMap { SaveCompressionFormat.decompress($0) }.map { text($0.0) == save.replacing("350", with: "1") && $0.1 == format } == true, "packed, and packed again")
        }
        check(SaveCompressionFormat.decompress(SaveCompressionFormat.compress(Data(count: 1 << 20), format: .gzip)!, most: 1000) == nil, "nothing that never ends")
        let thousand = SaveCompressionFormat.compress(Data(count: 1000), format: .zlib)!
        check(SaveCompressionFormat.decompress(thousand, most: 999) == nil && SaveCompressionFormat.decompress(thousand, most: 1000)?.0.count == 1000, "not one byte more than asked for")
    }

    static func xml() {
        // Cocos2d-x
        let user = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<userDefaultRoot>\n  <coins>500</coins><!-- <coins>1</coins> -->\n  <music> true </music><name>a &amp; b&#33;</name><empty/><e></e>\n</userDefaultRoot>\n"
        check(said(open(user)) == ["coins=500", "music=true", "name=a & b!"], "a name around each value: \(said(open(user)))")
        check(text(changed(open(user), "coins", .whole(7))) == user.replacing("500", with: "7") && text(changed(open(user), "music", .flag(false))) == user.replacing("true", with: "false"), "only that")
        check(text(changed(open(user), "name", .text("<b>\"&"))).contains("<name>&lt;b&gt;&quot;&amp;</name>"), "a text is written as XML has it")
        // Android
        let prefs = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n    <int name=\"coins\" value=\"350\" />\n    <string name=\"player\">Ann</string>\n    <boolean name=\"sound\" value=\"true\" />\n    <float name=\"volume\" value=\"0.5\" />\n    <long name=\"last\" value=\"1356998400000\" />\n</map>\n"
        check(said(open(prefs)) == ["coins=350", "player=Ann", "sound=true", "volume=0.5", "last=1356998400000"], "Android's settings: \(said(open(prefs)))")
        check(text(changed(open(prefs), "coins", .whole(9999))) == prefs.replacing("350", with: "9999") && text(changed(open(prefs), "player", .text("Bo"))) == prefs.replacing("Ann", with: "Bo"), "Android's, changed")
        // A game's own list
        let list = "<weapons version='2'>\n<weapon id=\"sword\" damage=\"5\" speed=\"1.5\"/><weapon id='axe' damage='9'><cost gold=\"100\"/></weapon><weapon damage=\"1\"/><weapon damage=\"2\"/></weapons>"
        check(said(open(list)) == ["version=2", "sword/damage=5", "sword/speed=1.5", "axe/damage=9", "axe/cost/gold=100", "weapon/damage=1", "weapon, 2/damage=2"], "in the marks themselves: \(said(open(list)))")
        check(text(changed(open(list), "axe/damage", .whole(90))) == list.replacing("'9'", with: "'90'"), "in the marks, changed")
        check(open("<") == nil && open("<a b=") == nil && open(String(repeating: "<a>", count: 5000)) == nil, "not XML after all")
    }

    static func tables() {
        let table = "name,damage,\"Reload, s\",sound\r\nstring,int,float,string\r\nSword,5,1.5,hit.mp3\r\n,9,1.2,\r\n\"Big \"\"axe\"\"\",20,,\"chop\"\r\n"
        let file = open(table, "csv")
        check(said(file) == ["Sword/damage=5", "Sword/Reload, s=1.5", "Sword/sound=hit.mp3", "Sword, 2/damage=9", "Sword, 2/Reload, s=1.2", "Big \"axe\"/damage=20", "Big \"axe\"/sound=chop"], "a line each, and its next steps: \(said(file))")
        check(text(changed(file, "Sword, 2/damage", .whole(100))) == table.replacing(",9,", with: ",100,"), "one cell")
        check(changed(file, "Sword/sound", .text("a,b")) == nil && changed(file, "Sword/sound", .text("a\nb")) == nil && text(changed(file, "Sword/sound", .text("b.mp3"))).contains("b.mp3"), "nothing that makes two cells of one")
        check(said(open("id,name,hp\n1,Orc,50\n2,Elf,40\n3,,30", "csv")) == ["Orc/id=1", "Orc/name=Orc", "Orc/hp=50", "Elf/id=2", "Elf/name=Elf", "Elf/hp=40", "Elf, 2/id=3", "Elf, 2/hp=30"], "a name says more than a number")
        check(said(open("id;hp\n1;50\n2;60", "csv")) == ["1/hp=50", "2/hp=60"] && said(open("id\thp\norc\t50", "tsv")) == ["orc/hp=50"] && open("one", "csv") == nil && open("1,2\n3,4", "csv") == nil, "other commas; numbers alone are no table")
    }

    static func texts() {
        let ini = "; my game\n[Player]\ncoins = 350   ; many\nName=Ann B.\nspeed: 1.5\n\n[Sound]\nmusic=TRUE\nvolume=\"0.8\"\n#x=1\n"
        check(said(open(ini, "ini")) == ["Player/coins=350", "Player/Name=Ann B.", "Player/speed=1.5", "Sound/music=true", "Sound/volume=0.8"], "sections: \(said(open(ini, "ini")))")
        check(text(changed(open(ini, "ini"), "Player/coins", .whole(1))) == ini.replacing("350", with: "1") && text(changed(open(ini, "ini"), "Sound/music", .flag(false))) == ini.replacing("TRUE", with: "FALSE"), "what is said about it stays, and so do its capitals")
        // Tiny Tower's kind
        check(said(open("coins=1200,bux=35,name=x,floors=[1:2]", "txt")).prefix(2) == ["coins=1200", "bux=35"], "several in a line: \(said(open("coins=1200,bux=35,name=x", "txt")))")
        check(text(changed(open("a=1&b=2&c=3"), "b", .whole(20))) == "a=1&b=20&c=3", "as in a web address")
        let lua = "-- weapons\nlocal weapons = {\n  sword = { damage = 5, speed = 2.0, name = \"Sword\" },\n  [\"axe\"] = { damage = 9 } -- strong = 1\n}\nmax_speed = 5.0f; if x == 3 then y = 4 end\n"
        check(said(open(lua, "lua")) == ["local weapons/sword/damage=5", "local weapons/sword/speed=2.0", "local weapons/axe/damage=9", "max_speed=5.0", "y=4"] || said(open(lua, "lua")).contains("local weapons/axe/damage=9"), "tables: \(said(open(lua, "lua")))")
        check(text(changed(open(lua, "lua"), "max_speed", .broken(7.25))) == lua.replacing("5.0f", with: "7.25f"), "a letter behind it stays: \(text(changed(open(lua, "lua"), "max_speed", .broken(7.25))))")
        let unreal = "[Engine.WorldInfo]\nDefaultGravityZ=-520.000000\nMain=(Low=1.0,Big=(X=2,Y=3),All=((N=1),(N=2)))\nAfter=7 (say, x=5)\n"
        check(said(open(unreal, "ini")) == ["Engine.WorldInfo/DefaultGravityZ=-520.0", "Engine.WorldInfo/Main/Low=1.0", "Engine.WorldInfo/Main/Big/X=2", "Engine.WorldInfo/Main/Big/Y=3", "Engine.WorldInfo/Main/All/1/N=1", "Engine.WorldInfo/Main/All/2/N=2",
                                                "Engine.WorldInfo/After=7", "Engine.WorldInfo/x=5"], "Unreal's round brackets: \(said(open(unreal, "ini")))")
        check(text(changed(open(unreal, "ini"), "Engine.WorldInfo/Main/Big/Y", .whole(30))) == unreal.replacing("Y=3", with: "Y=30"), "in round brackets, changed")
        check(open("best lap 1:02", "txt") == nil && said(open("Sushi:2")) == ["Sushi=2"], "a time is no value")
        check(open("Once upon a time there was a game.\nThe end.", "txt") == nil && open("\u{1}\u{2}coins=5") == nil && open("") == nil && open("x") == nil, "a story, and what is no text")
        check(said(open("a=5\0")) == ["a=5"], "some end with a zero: \(said(open("a=5\0")))")
        check(Value.broken(1e-7).text == "0.0000001" && Value.broken(1e20).text == "100000000000000000000.0" && Value.broken(0.1).text == "0.1", "no exponents: \(Value.broken(1e-7).text)")
    }

    /// NSDictionary's own comparison doesn't hold for numbers on Linux.
    static func same(_ one: Any, _ other: Any) -> Bool {
        if let one = one as? [String: Any], let other = other as? [String: Any] { return one.count == other.count && one.allSatisfy { key, value in other[key].map { same(value, $0) } ?? false } }
        if let one = one as? [Any], let other = other as? [Any] { return one.count == other.count && zip(one, other).allSatisfy(same) }
        return (one as? NSObject)?.isEqual(other) ?? false
    }
    /// Coalesced_INT.bin
    static func coalesced() {
        typealias Files = [(String, [(String, [(String, String)])])]
        func made(_ files: Files, isBig: Bool, isWide: Bool, isWhole: Bool = false) -> Data {
            var out = Data()
            func number(_ value: Int) { withUnsafeBytes(of: isBig ? Int32(value).bigEndian : Int32(value).littleEndian) { out.append(contentsOf: $0) } }
            func string(_ text: String) {
                if text.isEmpty { return number(0) }
                number(isWide ? -(text.utf16.count + 1) : text.utf8.count + 1)
                if isWide { for unit in Array(text.utf16) + [0] { withUnsafeBytes(of: isBig ? unit.bigEndian : unit.littleEndian) { out.append(contentsOf: $0) } } } else { out.append(contentsOf: Array(text.utf8) + [0]) }
            }
            number(files.count)
            for (name, parts) in files {
                string(name)
                if isWhole { string(parts.map { "[\($0.0)]\n" + $0.1.map { "\($0.0)=\($0.1)\n" }.joined() }.joined()); continue }
                number(parts.count)
                for (name, settings) in parts { string(name); number(settings.count); for (name, value) in settings { string(name); string(value) } }
            }
            return out
        }
        func files(_ jump: String, _ z: String) -> Files {
            [("..\\..\\GoatGame\\Config\\Game.ini", [("GoatGame.GGGoat", [("JumpZ", jump), ("Empty", ""), ("bCanLick", "True"), ("Push", "(X=0,Z=\(z))"), ("Name", "Goat")]), ("Nothing", [])]), ("Engine.ini", [("Engine.WorldInfo", [("DefaultGravityZ", "-520.0")])])]
        }
        for (isBig, isWide, isWhole) in [(false, false, false), (true, false, false), (false, true, false), (true, true, false), (false, false, true), (true, true, true)] {
            let data = made(files("650.0", "-5"), isBig: isBig, isWide: isWide, isWhole: isWhole), file = ValueFile(data, type: "bin")
            check(said(file).filter { !$0.contains("Name") } == ["Game.ini/GoatGame.GGGoat/JumpZ=650.0", "Game.ini/GoatGame.GGGoat/bCanLick=true", "Game.ini/GoatGame.GGGoat/Push/X=0", "Game.ini/GoatGame.GGGoat/Push/Z=-5", "Engine.ini/Engine.WorldInfo/DefaultGravityZ=-520.0"], "Unreal's settings: \(said(file))")
            check(changed(file, "Game.ini/GoatGame.GGGoat/JumpZ", .broken(12_345.5)) == made(files("12345.5", "-5"), isBig: isBig, isWide: isWide, isWhole: isWhole), "a longer one, and all after it moves on")
            check(changed(file, "Game.ini/GoatGame.GGGoat/Push/Z", .whole(5)) == made(files("650.0", "5"), isBig: isBig, isWide: isWide, isWhole: isWhole), "in its brackets")
            check(ValueFile(data.dropLast(1)) == nil && ValueFile(data + [0]) == nil, "only when all of it is as it has to be")
        }
    }
    static func lists() throws {
        let day = Date(timeIntervalSinceReferenceDate: 378_691_200)
        let settings: [String: Any] = ["coins": 350, "lives": 350, "volume": 0.5, "sound": true, "music": false, "name": "Jürgen", "short": "Ann", "day": day, "raw": Data([1, 2, 3, 0, 5]), "big": Int64.max, "less": -5,
                                       "levels": [["name": "Beach", "stars": 3], ["name": "Cave", "stars": 1]], "empty": [String: Any](), "gems": "12",
                                       "many": Dictionary(uniqueKeysWithValues: (0..<400).map { ("key \($0)", $0) })]
        for format in [PropertyListSerialization.PropertyListFormat.binary, .xml] {
            let data = try PropertyListSerialization.data(fromPropertyList: settings, format: format, options: 0)
            let file = ValueFile(data)
            check(Set(said(file)).isSuperset(of: ["coins=350", "lives=350", "volume=0.5", "sound=true", "music=false", "name=Jürgen", "big=9223372036854775807", "less=-5", "levels/Beach/stars=3", "levels/Cave/name=Cave", "gems=12", "many/key 399=399"]) && file!.entries.count == 414, "a property list: \(file?.entries.count ?? 0) \(said(file).prefix(16))")
            var wanted = settings
            func compare(_ name: String, _ value: Value, _ new: Any, line: Int = #line) throws {
                wanted = settings
                wanted[name] = new
                guard let made = changed(file, name, value) else { return check(false, "\(name) can be changed", line: line) }
                let back = try PropertyListSerialization.propertyList(from: made, format: nil) as! [String: Any]
                check(same(back, wanted), "\(name): that alone, and Apple's reader agrees", line: line)
            }
            try compare("coins", .whole(99_999), 99_999)
            try compare("lives", .whole(-1), -1)
            try compare("volume", .broken(0.75), 0.75)
            try compare("sound", .flag(false), false)
            try compare("name", .text("Åse <&>"), "Åse <&>")
            try compare("short", .text(String(repeating: "long ", count: 60)), String(repeating: "long ", count: 60))
            try compare("gems", .whole(999), "999")
            let deep = try changed(file, "levels/Beach/stars", .whole(2)).map { try PropertyListSerialization.propertyList(from: $0, format: nil) as! [String: Any] }
            check((deep?["levels"] as? [[String: Any]])?.map { $0["stars"] as? Int } == [2, 1], "one in a list")
        }
    }

    /// What NSKeyedArchiver writes: every object once, and numbers for where they are used.
    static func archives() throws {
        let save: NSDictionary = ["coins": 7, "lives": 7, "gems": 7, "name": "Ann", "sound": true, "speed": 1.25, "levels": [["name": "Beach", "stars": 7] as NSDictionary, ["name": "Cave", "stars": 2] as NSDictionary] as NSArray,
                                  "raw": Data("coins=12,bux=5".utf8)]
        let data = try NSKeyedArchiver.archivedData(withRootObject: save, requiringSecureCoding: false)
        let file = ValueFile(data)
        check(Set(said(file)).subtracting(["sound=true", "sound=1"]) == ["coins=7", "lives=7", "gems=7", "name=Ann", "speed=1.25", "levels/Beach/name=Beach", "levels/Beach/stars=7", "levels/Cave/name=Cave", "levels/Cave/stars=2", "raw/coins=12", "raw/bux=5"], "an archive, by its names: \(said(file))")
        func read(_ data: Data?) throws -> NSDictionary? {
            let reader = try NSKeyedUnarchiver(forReadingFrom: data ?? Data())
            reader.requiresSecureCoding = false
            return reader.decodeObject(forKey: NSKeyedArchiveRootObjectKey) as? NSDictionary
        }
        let rich = try read(changed(file, "coins", .whole(1_000_000)))
        check(rich?["coins"] as? Int == 1_000_000 && rich?["lives"] as? Int == 7 && rich?["gems"] as? Int == 7 && (rich?["levels"] as? NSArray)?.count == 2, "equal numbers are one object there, and only one of them changes")
        let all = try read(file!.changing(file!.entries.filter { $0.value == .whole(7) }.map { ($0, .whole(8)) }))
        check(all?["coins"] as? Int == 8 && all?["lives"] as? Int == 8 && ((all?["levels"] as? NSArray)?[0] as? NSDictionary)?["stars"] as? Int == 8, "or all")
        let raw = try read(changed(file, "raw/bux", .whole(500)))
        check(raw?["raw"] as? Data == Data("coins=12,bux=500".utf8) && raw?["name"] as? String == "Ann", "what lies in it as bytes")
        let other = try read(changed(file, "name", .text("Bö")))
        check(other?["name"] as? String == "Bö", "a name")
        // Changed again and again, it stays readable.
        var again = data
        for coins in 1...300 { again = changed(ValueFile(again), "coins", .whole(Int64(coins * 1000))) ?? Data() }
        check(try read(again)?["coins"] as? Int == 300_000 && read(again)?["lives"] as? Int == 7, "three hundred times")
        // The sword in the chest is the one in the hand, for the game too.
        let sword: NSDictionary = ["damage": 5], both = ValueFile(try NSKeyedArchiver.archivedData(withRootObject: ["chest": sword, "hand": sword] as NSDictionary, requiringSecureCoding: false))
        let sharper = try read(changed(both, "hand/damage", .whole(9)))
        check((sharper?["chest"] as? NSDictionary)?["damage"] as? Int == 9 && (sharper?["hand"] as? NSDictionary)?["damage"] as? Int == 9, "one thing under two names stays one: \(said(both))")
    }

    /// Binary property lists that Apple's writer doesn't make. `more`: so many objects that lie where the last one does.
    static func odd() {
        func list(_ objects: [[UInt8]], more: Int = 0) -> Data {
            var out = Array("bplist00".utf8), places: [Int] = []
            for one in objects { places.append(out.count); out += one }
            let table = out.count
            for place in places + Array(repeating: places.last!, count: more) { out += [UInt8(place >> 8), UInt8(place & 255)] }
            func eight(_ number: Int) -> [UInt8] { (0..<8).reversed().map { UInt8(number >> ($0 * 8) & 255) } }
            return Data(out + [0, 0, 0, 0, 0, 0, 2, 1] + eight(places.count + more) + eight(0) + eight(table))
        }
        func text(_ text: String) -> [UInt8] { [0x50 | UInt8(text.utf8.count)] + Array(text.utf8) }
        // Two players who both begin with the same five coins: some tools write equal dictionaries once.
        let two = ValueFile(list([[0xD3, 1, 2, 6, 3, 3, 5], text("ann"), text("bo"), [0xD1, 4, 5], text("coins"), [0x10, 5], text("x")]))
        check(said(two) == ["ann/coins=5", "bo/coins=5", "x=5"], "one dictionary under two names: \(said(two))")
        check(changed(two, "ann/coins", .whole(7)) == nil, "what would change the other one as well is left alone")
        check(said(changed(two, "x", .whole(7)).flatMap { ValueFile($0) }) == ["ann/coins=5", "bo/coins=5", "x=7"], "everything else can change")
        // Damaged: two hundred lists that all lie in the same place, so that reading takes far more room than the file has.
        let long: [UInt8] = [0xAF, 0x11, 0x10, 0] + [UInt8](repeating: 2, count: 4096)
        check(said(ValueFile(list([[0xD1, 1, 2], text("a"), [0x10, 5], long]))) == ["a=5"], "a long list")
        check(ValueFile(list([[0xD1, 1, 2], text("a"), [0x10, 5], long], more: 200)) == nil, "the same place over and over")
        check(ValueFile(list([[0xD1, 1, 2], text("a"), [0x10, 5], [0x4F, 0x11, 0x10, 0] + [UInt8](repeating: 2, count: 4096)], more: 200)) == nil, "bytes, too")
    }

    /// Words that are no values, behind a lot of nothing.
    static func empty() {
        check(said(open("\u{FEFF}  (X=1,Y=2)")) == ["X=1", "Y=2"], "round brackets around all of it, behind a mark: \(said(open("\u{FEFF}  (X=1,Y=2)")))")
        let start = Date()
        check(said(open(String(repeating: " ", count: 400_000) + String(repeating: "a\n", count: 4000) + "x=5")) == ["x=5"], "a long way to the first value")
        check(Date().timeIntervalSince(start) < 5, "and it is no walk back to the start for every word: \(Date().timeIntervalSince(start)) s")
    }

    /// One file in another.
    static func inside() throws {
        let game = "{\"coins\":5,\"bag\":[\"rope\"]}"
        let settings: [String: Any] = ["save": game, "data": Data(game.utf8), "volume": 1, "packed": SaveCompressionFormat.compress(Data(game.utf8), format: .zlib)!,
                                       "unity": "%7B%22coins%22%3A5%7D", "list": try PropertyListSerialization.data(fromPropertyList: ["coins": 5, "deep": Data(game.utf8)] as [String: Any], format: .binary, options: 0)]
        for format in [PropertyListSerialization.PropertyListFormat.binary, .xml] {
            let file = ValueFile(try PropertyListSerialization.data(fromPropertyList: settings, format: format, options: 0))
            check(Set(said(file)) == ["save/coins=5", "save/bag/1=rope", "data/coins=5", "data/bag/1=rope", "packed/coins=5", "packed/bag/1=rope", "unity/coins=5", "list/coins=5", "list/deep/coins=5", "list/deep/bag/1=rope", "volume=1"], "inside a text, bytes, packed ones: \(said(file))")
            func read(_ name: String) throws -> [String: Any]? { try changed(file, name, .whole(77)).map { try PropertyListSerialization.propertyList(from: $0, format: nil) as! [String: Any] } }
            check(try read("save/coins")?["save"] as? String == game.replacing("5", with: "77") && read("data/coins")?["data"] as? Data == Data(game.replacing("5", with: "77").utf8), "in a text and in bytes")
            check(try read("unity/coins")?["unity"] as? String == "%7B%22coins%22%3A77%7D", "as Unity writes it")
            check(try (read("packed/coins")?["packed"] as? Data).flatMap { SaveCompressionFormat.decompress($0)?.0 } == Data(game.replacing("5", with: "77").utf8), "packed")
            let deep = try (read("list/deep/coins")?["list"] as? Data).map { try PropertyListSerialization.propertyList(from: $0, format: nil) as! [String: Any] }
            check(deep?["deep"] as? Data == Data(game.replacing("5", with: "77").utf8) && deep?["coins"] as? Int == 5, "three deep")
            let both = try file!.changing(file!.entries.filter { $0.path == ["save"] || $0.path == ["data"] }.filter { $0.name == "coins" }.map { ($0, .whole(1)) } + [(file!.entries.first { $0.name == "volume" }!, .whole(0))])
            check(Set(said(ValueFile(both))).isSuperset(of: ["save/coins=1", "data/coins=1", "volume=0", "unity/coins=5"]), "in several at once")
        }
        let text = "{\"player\":\"{\\\"coins\\\":5}\",\"x\":1}"
        check(said(open(text)) == ["player/coins=5", "x=1"] && self.text(changed(open(text), "player/coins", .whole(6))) == text.replacing("5", with: "6"), "JSON in a text of JSON")
        let prefs = "<map><string name=\"save\">{&quot;coins&quot;:5}</string></map>"
        check(said(open(prefs)) == ["save/coins=5"] && self.text(changed(open(prefs), "save/coins", .whole(6))) == prefs.replacing("5", with: "6"), "JSON in Android's settings")
    }

    /// Damaged files may not be read, but the app goes on. The order in the two lists is another one in each run, so a failure names its file.
    static func damaged() {
        var random = Seeded(state: 7)
        let list = try! PropertyListSerialization.data(fromPropertyList: ["coins": 350, "levels": [1, 2, ["a": "text", "b": 2.5]], "data": Data("{\"a\":1}".utf8)] as [String: Any], format: .binary, options: 0)
        let archive = try! NSKeyedArchiver.archivedData(withRootObject: ["coins": 7, "list": [1, 2, "three"]] as NSDictionary, requiringSecureCoding: false)
        let texts = ["{\"coins\": 350, \"w\":[{\"id\":\"a\\u00e9\",\"d\":5.5}, null]}", "<a x=\"5\"><b name='c'>1</b><!-- d --></a>", "name,a\nsword,\"5\"\naxe,6", "[p]\ncoins=5\nx={y=1}"].map { Data($0.utf8) }
        for (type, good) in [("", list), ("", archive), ("json", texts[0]), ("xml", texts[1]), ("csv", texts[2]), ("ini", texts[3])] {
            for _ in 0..<3000 {
                var bad = good
                for _ in 0..<Int.random(in: 1...4, using: &random) where bad.count > 2 {
                    let at = Int.random(in: 0..<bad.count, using: &random)
                    switch Int.random(in: 0..<4, using: &random) {
                    case 0: bad[at] = UInt8.random(in: 0...255, using: &random)
                    case 1: bad.remove(at: at)
                    case 2: bad.insert(UInt8.random(in: 0...255, using: &random), at: at)
                    default: bad = bad.prefix(max(at, 1))
                    }
                    bad = Data(bad)
                }
                guard let file = ValueFile(bad, type: type), let index = file.entries.indices.randomElement(using: &random) else { continue }
                let entry = file.entries[index]
                let value: Value = switch entry.value { case .whole: .whole(9); case .broken: .broken(9.5); case .flag(let isOn): .flag(!isOn); case .text: .text("new") }
                if let made = try? file.changing([(entry, value)]) {
                    let now = ValueFile(made, type: type)?.entries[index].value
                    check(now == value || (now?.number != nil && now?.number == value.number), "what is written can be read: \(type) \(now?.text ?? "nothing") \(bad.base64EncodedString())")
                }
            }
        }
    }
    struct Seeded: RandomNumberGenerator {
        var state: UInt64
        mutating func next() -> UInt64 { state = state &* 6_364_136_223_846_793_005 &+ 1_442_695_040_888_963_407; return state ^ (state >> 29) }
    }
}
