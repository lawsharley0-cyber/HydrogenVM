import Foundation

/// The mod workshop and "Remix": what the player changes in the museum becomes a mod, piece by piece, and the game itself
/// is only read. Pictures stand for themselves here as texts; the engine's own tests change real ones.
@main
struct WorkshopTests {
    nonisolated(unsafe) static var checks = 0

    static func check(_ condition: Bool, _ message: String) {
        checks += 1
        if !condition { print("FAILED: \(message)"); exit(1) }
    }

    static let fm = Files()
    struct Files: Sendable {
        var all: FileManager { .default }
        func text(_ url: URL) -> String? { (try? Data(contentsOf: url)).map { String(decoding: $0, as: UTF8.self) } }
    }

    static func main() throws {
        let top = fm.all.temporaryDirectory.appendingPathComponent("workshop-\(UUID().uuidString)", isDirectory: true)
        defer { try? fm.all.removeItem(at: top) }
        try changes(top.appendingPathComponent("a"))
        try remixes(top.appendingPathComponent("b"))
        try sharing(top.appendingPathComponent("c"))
        try updates(top.appendingPathComponent("d"))
        try leftovers(top.appendingPathComponent("e"))
        recordings()
        samples()
        print("workshop: \(checks) checks passed")
    }

    static func game(_ top: URL, _ files: [String: String]) throws -> ModStore {
        let bundle = top.appendingPathComponent("Game.app", isDirectory: true)
        for (path, text) in files {
            let url = bundle.appendingPathComponent(path)
            try fm.all.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data(text.utf8).write(to: url)
        }
        try fm.all.createDirectory(at: top.appendingPathComponent("Documents"), withIntermediateDirectories: true)
        return ModStore(home: top, bundle: bundle, gameID: "com.example.game", folder: top.appendingPathComponent("kept/Mods"))
    }

    static func changes(_ top: URL) throws {
        let store = try game(top, ["sheet.png": "red,blue", "art/sky.png": "sky", "art/sky@2x.png": "SKY", "packed.pvr": "no", "Info.plist": "x"])
        let workshop = Workshop(store: store)
        func figure(_ name: String, _ x: Int) -> Exhibit.Place { .init(path: "sheet.png", figure: Figure(name: name, x: x, y: 0, width: 9, height: 9), bytes: 8) }
        let red = figure("red", 0), blue = figure("blue", 9), sky = [Exhibit.Place(path: "art/sky.png", bytes: 3), .init(path: "art/sky@2x.png", bytes: 3)]
        /// Puts a word in the place of a figure on the made-up sheet.
        func put(_ word: String) -> (URL, [Exhibit.Place]) throws -> Data? {
            { file, places in
                var words = fm.text(file)!.components(separatedBy: ",")
                for place in places { words[place.figure == nil ? 0 : place.figure!.x / 9] = word }
                return Data(words.joined(separator: ",").utf8)
            }
        }
        func played(_ path: String) -> String? { store.launch.flatMap { fm.text($0.bundle.appendingPathComponent(path)) } }

        check(workshop.changes.isEmpty && workshop.changes.file("sheet.png") == store.bundle.appendingPathComponent("sheet.png"), "at first nothing is changed")
        try workshop.change([red], make: put("cat"))
        check(played("sheet.png") == "cat,blue" && store.mods.map(\.info.name) == ["My mod"] && store.mods[0].isOn, "a new figure is played at once")
        check(workshop.changes.has(red) && !workshop.changes.has(blue) && fm.text(workshop.changes.file("sheet.png")) == "cat,blue", "the museum shows it, and only that one as changed")
        try workshop.change([blue], make: put("dog"))
        check(played("sheet.png") == "cat,dog" && store.mods.count == 1 && workshop.changes.has(red) && workshop.changes.has(blue), "a second one on the same sheet keeps the first")
        try workshop.change([red], make: put("cow"))
        check(played("sheet.png") == "cow,dog" && store.mods[0].changes == ["sheet.png": ["blue/9/0", "red/0/0"]], "changing one again counts once")
        try workshop.change(sky, make: put("night"))
        check(played("art/sky.png") == "night" && played("art/sky@2x.png") == "night" && store.mods[0].files == 3, "a picture in two sizes changes in both")

        // Back again.
        let back: (URL, URL, [Exhibit.Place]) throws -> Data? = { own, original, places in
            var words = fm.text(own)!.components(separatedBy: ",")
            let old = fm.text(original)!.components(separatedBy: ",")
            for place in places { words[place.figure!.x / 9] = old[place.figure!.x / 9] }
            return Data(words.joined(separator: ",").utf8)
        }
        try workshop.undo([red], restore: back)
        check(played("sheet.png") == "red,dog" && !workshop.changes.has(red) && workshop.changes.has(blue), "one figure goes back, the other stays")
        try workshop.undo([blue], restore: { _, _, _ in check(false, "with nothing left on it the sheet is the game's own again"); return nil })
        check(played("sheet.png") == "red,blue" && store.mods[0].files == 2 && workshop.changes.file("sheet.png").path.contains("Game.app"), "then the whole sheet is the game's own")

        // The sheet as a whole, and a figure on it.
        let sheet = Exhibit.Place(path: "sheet.png", bytes: 8)
        try workshop.change([blue], make: put("bee"))
        try workshop.change([sheet, red], make: { _, _ in Data("new,sheet".utf8) })
        check(store.mods[0].changes?["sheet.png"] == [""] && workshop.changes.has(sheet) && workshop.changes.has(blue), "a new sheet is new for every figure on it")
        try workshop.change([red], make: put("ant"))
        try workshop.undo([red], restore: { own, _, _ in Data(fm.text(own)!.replacingOccurrences(of: "ant", with: "red").utf8) })
        check(played("sheet.png") == "red,sheet" && workshop.changes.has(sheet), "a figure on it goes back alone")
        try store.setOn(false, store.mods[0])
        let idle = store.mods
        try workshop.undo([red], restore: { _, _, _ in check(false, "it is the game's already"); return nil })
        check(store.mods == idle, "going back twice is going back once")
        try workshop.undo([red, blue], restore: { own, _, places in
            check(places == [blue], "only what isn't the game's yet")
            return Data(fm.text(own)!.replacingOccurrences(of: "sheet", with: "blue").utf8)
        })
        check(played("sheet.png") == "red,blue" && workshop.changes.has(sheet), "both are back")
        try workshop.change([red], make: put("ant"))
        try workshop.undo([sheet], restore: { _, _, _ in check(false, "the whole sheet is the game's own again"); return nil })
        check(played("sheet.png") == "red,blue" && !workshop.changes.has(red), "and the whole sheet with everything on it")
        let same = store.mods
        try workshop.undo([sheet, red], restore: { _, _, _ in check(false, "nothing to put back"); return nil })
        check(same.map(\.changes) == store.mods.map(\.changes) && played("art/sky.png") == "night", "what isn't changed can't go back, and nothing else does")

        // What can't be changed.
        let before = store.mods
        func failure(_ work: () throws -> Void) -> (any Error)? { do { try work(); return nil } catch { return error } }
        check(failure { try workshop.change([.init(path: "packed.pvr", bytes: 2)]) { _, _ in nil } } as? WorkshopError == .cannotChange && store.mods == before, "a file that can't be written again leaves everything as it was")
        struct Full: Error {}
        check(failure { try workshop.change([red]) { _, _ in throw Full() } } is Full && store.mods == before && played("art/sky.png") == "night", "so does a full disk")
        check(ModStore.files(in: store.folder.appendingPathComponent("packages")).count == 2 && !fm.all.fileExists(atPath: store.folder.appendingPathComponent(".making").path), "nothing is left lying around")
        try workshop.change([sky[0], .init(path: "packed.pvr", bytes: 2)]) { file, _ in file.lastPathComponent == "packed.pvr" ? nil : Data("day".utf8) }
        check(played("art/sky.png") == "day" && played("art/sky@2x.png") == "night", "of several files, those that can be changed are")
        check(failure { try workshop.change([.init(path: "Info.plist", bytes: 1)]) { _, _ in Data("evil".utf8) } } != nil && played("Info.plist") == "x", "the file that says what the game is stays out of reach")

        // Off, then another change: the player wants to see it.
        try store.setOn(false, store.mods[0])
        check(store.launch == nil && workshop.changes.has(sky[0]), "switched off, it is still there")
        try workshop.change([red], make: put("owl"))
        check(store.mods[0].isOn && played("sheet.png") == "owl,blue" && played("art/sky@2x.png") == "night", "a new change switches it on again")

        // Shared, and added to another copy of the game. Not while the game's own blue one lies beside the owl.
        check(failure { _ = try store.share(store.mods[0], as: "Owls", into: top) } as? ModError == .gamesOwn("My mod"), "the game's art isn't the player's to share")
        try workshop.change([sheet], make: { _, _ in Data("owl,moon".utf8) })
        let zip = try store.share(store.mods[0], as: "Owls: 2/3", into: top)
        check(zip.lastPathComponent == "Owls- 2-3.zip", "a name for a file: \(zip.lastPathComponent)")
        check(try store.share(store.mods[0], as: String(repeating: "\u{1F989}", count: 90), into: top).lastPathComponent.utf8.count <= 255, "also from a very long one")
        let friend = try game(top.appendingPathComponent("friend"), ["sheet.png": "red,blue", "art/sky.png": "sky", "art/sky@2x.png": "SKY"])
        let added = try friend.add(zip)
        try friend.setOn(true, added.mod)
        check(added.mod.info.name == "Owls: 2/3" && added.skipped == 0 && added.mod.changes == nil && friend.launch.flatMap { fm.text($0.bundle.appendingPathComponent("sheet.png")) } == "owl,moon", "a friend's game has it too")
        let other = ModStore(home: friend.home, bundle: friend.bundle, gameID: "com.example.other", folder: top.appendingPathComponent("other"))
        check(failure { try other.add(zip) } as? ModError == .wrongGame("com.example.game"), "but no other game takes it")

        try workshop.undo([sheet] + sky, restore: back)
        check(store.mods.isEmpty && store.launch == nil && workshop.changes.isEmpty, "with the last change undone the mod is gone")
        check(ModStore.files(in: store.folder.appendingPathComponent("packages")).isEmpty, "and its files")
        check(fm.text(store.bundle.appendingPathComponent("sheet.png")) == "red,blue" && fm.text(store.bundle.appendingPathComponent("art/sky.png")) == "sky", "the game was only read")
    }

    static func remixes(_ top: URL) throws {
        var files = ["a.png": "a", "b.png": "b", "b@2x.png": "B", "figures.png": "f", "zoo.png": "z", "packed.pvr": "p", "LOUD.WAV": "loud", "click.mp3": "click"]
        for i in 0..<9 { files["s\(i).wav"] = "sound \(i)" }
        files["de.lproj/s0.wav"] = "Ton 0"; files["only.caf"] = "only"; files["song1.mp3"] = "song 1"; files["song2.mp3"] = "song 2"
        let store = try game(top, files), workshop = Workshop(store: store)
        var museum = GameMuseum()
        func one(_ kind: Exhibit.Kind, _ paths: String...) -> Exhibit { Exhibit(kind: kind, title: paths[0], places: paths.map { .init(path: $0, bytes: 1) }) }
        museum.exhibits = [.picture: [one(.picture, "a.png"), one(.picture, "b@2x.png", "b.png"), one(.picture, "packed.pvr"), one(.picture, "zoo.png")], .figure: [one(.figure, "figures.png")], .song: [one(.song, "song1.mp3"), one(.song, "song2.mp3")],
                           .sound: [one(.sound, "s0.wav", "de.lproj/s0.wav"), one(.sound, "only.caf"), one(.sound, "LOUD.WAV"), one(.sound, "click.mp3")] + (1..<9).map { one(.sound, "s\($0).wav") }]
        func played(_ path: String) -> String? { store.launch.flatMap { fm.text($0.bundle.appendingPathComponent(path)) } }
        let convert: @Sendable (URL, Remix.Look) -> Data? = { url, look in url.pathExtension == "pvr" ? nil : Data("\(look.rawValue) \(fm.text(url)!)".utf8) }

        for _ in 0..<20 {
            var random = SystemRandomNumberGenerator()
            let mixed = Remix.mixed(museum, using: &random)
            check(mixed.count == 13 && mixed["only.caf"] == nil && mixed["click.mp3"] == nil && mixed["LOUD.WAV"] != nil && mixed["song1.mp3"] == "song2.mp3" && mixed["song2.mp3"] == "song1.mp3", "songs change with songs, and one of its kind stays")
            check(mixed.allSatisfy { $0.key != $0.value } && Set((0..<9).compactMap { mixed["s\($0).wav"] } + [mixed["LOUD.WAV"]!]).count == 10 && mixed["s0.wav"] == mixed["de.lproj/s0.wav"], "every sound is heard once, never in its own place")
        }

        // A step stays short, and thunder long.
        do {
            func lasting(_ seconds: [Double?]) -> [Exhibit] { seconds.enumerated().map { Exhibit(kind: .sound, title: "\($0)", places: [.init(path: "\($0).wav", bytes: 1)], seconds: $1) } }
            func lengths(_ seconds: [Double?]) -> [[Double]] { Remix.alike(lasting(seconds)).map { $0.map { $0.seconds ?? 0 }.sorted() } }
            check(lengths([5, 0.2, 9, 0.1, 0.5, 6]) == [[0.1, 0.2, 0.5], [5, 6, 9]], "sounds that are about as long: \(lengths([5, 0.2, 9, 0.1, 0.5, 6]))")
            check(lengths([0.1, 0.2, 9]) == [[0.1, 0.2], [9]] && lengths([0.1, 10]) == [[0.1], [10]] && lengths([0.1, 3, 20]) == [[0.1], [3], [20]], "one that is like no other stays alone")
            check(lengths([1, 1, 3, 9, 9]) == [[1, 1, 3], [9, 9]] && lengths([1, 3, 3]) == [[1, 3, 3]] && lengths([1, 4]) == [[1, 4]], "and goes along where it isn't much shorter or longer")
            check(lengths([1, .infinity]) == [[1], [.infinity]] && lengths([.infinity, .infinity, 2]) == [[2], [.infinity, .infinity]], "a file that says it never ends is no trouble")
            check(lengths([nil, nil, nil]) == [[0, 0, 0]] && lengths([2]) == [[2]] && lengths([]) == [], "also when nothing says how long they are")
            var random = SystemRandomNumberGenerator()
            for _ in 0..<50 {
                let some = lasting((0..<Int.random(in: 2...30, using: &random)).map { _ in Double.random(in: 0.01...20, using: &random) }), groups = Remix.alike(some)
                check(groups.flatMap { $0 }.count == some.count && groups.allSatisfy { $0.last!.seconds! <= $0[0].seconds! * 9 + 2 }, "each is in one group, with none that is far longer")
                var museum = GameMuseum()
                museum.exhibits = [.sound: some]
                let mixed = Remix.mixed(museum, using: &random)
                check(mixed.count == groups.reduce(0) { $0 + ($1.count > 1 ? $1.count : 0) } && mixed.isEmpty != museum.canMixSounds && mixed.allSatisfy { $0 != $1 }, "and who is alone stays")
            }
        }

        // A change of the player's own first.
        try workshop.change([.init(path: "a.png", bytes: 1)]) { _, _ in Data("mine".utf8) }
        try workshop.remix(Remix(look: .night), of: museum, convert: convert) { _ in true }
        check(played("b.png") == "night b" && played("b@2x.png") == "night B" && played("figures.png") == "night f" && played("zoo.png") == "night z" && played("packed.pvr") == "p" && played("s1.wav") == "sound 1", "night falls on every picture that can be written")
        check(played("a.png") == "mine" && store.mods.map(\.info.name) == ["Remix: Night", "My mod"], "the player's own pictures stay on top")
        try workshop.remix(Remix(look: nil, mixedSounds: true), of: museum, convert: convert) { _ in true }
        check(played("b.png") == "b" && played("s1.wav") != "sound 1" && played("only.caf") == "only" && store.mods.map(\.info.name) == ["Remix: Mixed-up sounds", "My mod"], "another remix takes the place of the first")
        try workshop.remix(Remix(look: .comic, mixedSounds: true), of: museum, convert: convert) { _ in true }
        check(played("b.png") == "comic b" && played("song1.mp3") == "song 2" && store.mods[0].remix == Remix(look: .comic, mixedSounds: true), "both at once")

        try workshop.undo([.init(path: "a.png", bytes: 1)]) { _, _, _ in nil }
        check(played("a.png") == "comic a" && store.mods.count == 1, "the player's own picture goes, the remix stays")
        try workshop.change([.init(path: "a.png", bytes: 1)]) { _, _ in Data("mine".utf8) }
        check(played("a.png") == "mine" && store.mods.map(\.info.name) == ["Remix: Comic, Mixed-up sounds", "My mod"], "one that comes later is on top, too")

        let before = store.mods
        // The last word comes when everything is made, just before the list names it.
        final class Asked: @unchecked Sendable { var done = 0, isMade = false }
        let asked = Asked(), games = store.folder.appendingPathComponent("games")
        try workshop.remix(Remix(look: .night), of: museum, convert: convert) {
            guard $0 == 1 else { return true }
            asked.done += 1
            asked.isMade = ((try? fm.all.contentsOfDirectory(at: games, includingPropertiesForKeys: nil)) ?? []).contains {
                fm.text($0.appendingPathComponent("Game.app/zoo.png")) == "night z" && fm.text($0.appendingPathComponent("Game.app/a.png")) == "mine"
            }
            return true
        }
        check(asked.done > 2 && asked.isMade && played("b.png") == "night b", "it asks to the end whether to go on")
        try workshop.remix(before[0].remix!, of: museum, convert: convert) { _ in true }
        let same = store.mods, copy = store.launch?.bundle
        for stop in 1...asked.done {
            let now = Asked()
            do {
                try workshop.remix(Remix(look: .night), of: museum, convert: convert) { if $0 == 1 { now.done += 1 }; return now.done < stop }
                check(false, "stopped at \(stop)")
            } catch { check(error is CancellationError && store.mods == same && store.launch?.bundle == copy && played("b.png") == "comic b", "stopped at \(stop) of \(asked.done), the earlier remix stays") }
        }
        check(ModStore.files(in: store.folder.appendingPathComponent("packages")) == ModStore.files(in: store.folder.appendingPathComponent("packages")).filter { path in store.mods.contains { path.hasPrefix($0.id) } }
            && (try? fm.all.contentsOfDirectory(atPath: games.path).count) == 1, "and nothing of the others")
        do { try workshop.remix(Remix(look: .grey), of: museum, convert: convert) { $0 < 0.5 }; check(false, "stopped") } catch { check(error is CancellationError && store.mods == same && played("b.png") == "comic b", "stopped halfway, the earlier remix stays") }
        do { try workshop.remix(Remix(look: .grey), of: museum, convert: convert) { $0 < 1 }; check(false, "stopped late") } catch { check(error is CancellationError && store.mods == same, "stopped at its last picture, too") }
        do { try workshop.remix(Remix(look: nil, mixedSounds: true), of: museum, convert: convert) { _ in false }; check(false, "stopped sounds") } catch { check(error is CancellationError && store.mods == same, "and while sounds are mixed") }
        do { try workshop.remix(Remix(look: .grey), of: GameMuseum(), convert: convert) { _ in true }; check(false, "nothing") } catch { check(error as? WorkshopError == .nothingToRemix && store.mods == same, "a game without pictures") }
        var lonely = GameMuseum()
        lonely.exhibits = [.sound: [one(.sound, "only.caf")]]
        do { try workshop.remix(Remix(look: nil, mixedSounds: true), of: lonely, convert: convert) { _ in true }; check(false, "one sound") } catch { check(error as? WorkshopError == .nothingToRemix && store.mods == same, "a game with one sound") }
        // The page only offers what this game has.
        check(Remix.first(for: museum) == Remix(look: .night) && Remix(look: .comic, mixedSounds: true).fitting(museum) == Remix(look: .comic, mixedSounds: true), "a game with everything")
        for (what, exhibits, mixes) in [("nothing", [:], false), ("one sound", [.sound: [one(.sound, "a.wav")]], false),
                                        ("two sounds", [.sound: [one(.sound, "a.wav"), one(.sound, "b.WAV")]], true),
                                        ("two sounds of two kinds", [.sound: [one(.sound, "a.wav"), one(.sound, "b.caf")]], false),
                                        ("a sound and a song", [.sound: [one(.sound, "a.wav")], .song: [one(.song, "b.wav")]], false)] as [(String, [Exhibit.Kind: [Exhibit]], Bool)] {
            var quiet = GameMuseum(), random = SystemRandomNumberGenerator()
            quiet.exhibits = exhibits
            check(Remix.first(for: quiet).isNothing && Remix(look: .night).fitting(quiet).isNothing, "\(what), no pictures: nothing is chosen in advance")
            check(Remix(look: .night, mixedSounds: true).fitting(quiet) == Remix(mixedSounds: mixes) && Remix.mixed(quiet, using: &random).isEmpty != mixes, "\(what): sounds to mix up, or not")
        }
        check(Remix.first(for: nil).isNothing && Remix(look: .night, mixedSounds: true).fitting(nil).isNothing, "before the museum is open")

        try workshop.remix(Remix(), of: museum, convert: convert) { _ in true }
        check(store.mods.map(\.info.name) == ["My mod"] && played("b.png") == "b", "and off again")

        // Lists from before there was a workshop are read as they are.
        let old = Data(#"{"mods":[{"id":"1","info":{"name":"Old"},"isOn":false,"files":2}]}"#.utf8)
        try old.write(to: store.folder.appendingPathComponent("list.json"))
        check(store.mods == [Mod(id: "1", info: ModInfo(name: "Old"), versions: nil, isOn: false, files: 2)], "an older list")
    }

    /// Only what is the player's own is given away, and it says which version of the game it was made with.
    static func sharing(_ top: URL) throws {
        func about(_ version: String) -> String { "<plist version=\"1.0\"><dict><key>CFBundleShortVersionString</key><string>\(version)</string></dict></plist>" }
        let files = ["Info.plist": about("1.0"), "sheet.png": "red,blue", "sky.png": "sky", "a.wav": "a", "b.wav": "b"]
        let store = try game(top, files), workshop = Workshop(store: store)
        func failure(_ work: () throws -> Void) -> (any Error)? { do { try work(); return nil } catch { return error } }
        func refuses() -> Bool { failure { _ = try store.share(store.mods[0], as: "x", into: top) } as? ModError == .gamesOwn("My mod") && !store.mods[0].isOwnWork }
        func shares() -> Bool { store.mods[0].isOwnWork && failure { _ = try store.share(store.mods[0], as: "x", into: top) } == nil }
        func put(_ text: String) -> (URL, [Exhibit.Place]) throws -> Data? { { _, _ in Data(text.utf8) } }
        let sheet = Exhibit.Place(path: "sheet.png", bytes: 8), red = Exhibit.Place(path: "sheet.png", figure: Figure(name: "red", x: 0, y: 0, width: 9, height: 9), bytes: 8)
        let blue = Exhibit.Place(path: "sheet.png", figure: Figure(name: "blue", x: 9, y: 0, width: 9, height: 9), bytes: 8)
        let sky = Exhibit.Place(path: "sky.png", bytes: 3), a = Exhibit.Place(path: "a.wav", bytes: 1)

        try workshop.change([sky], make: put("photo"))
        check(shares(), "a picture of the player's own")
        try workshop.change([red], make: put("me,blue"))
        check(refuses() && store.mods[0].gamesOwn == ["sheet.png": [""]], "a figure on the game's sheet")
        try workshop.change([red], make: put("us,blue"))
        check(refuses(), "changed once more, the others are still the game's")
        try workshop.change([sheet], make: put("me,you"))
        check(shares(), "a whole sheet of the player's own")
        try workshop.change([red], make: put("us,you"))
        check(shares(), "and a figure on that one")
        try workshop.undo([red]) { _, _, _ in Data("red,you".utf8) }
        check(refuses(), "the game's figure is back on it")
        try workshop.change([blue], make: put("red,I"))
        check(refuses(), "and stays there when another one is changed")
        try workshop.undo([blue]) { _, _, _ in Data("red,blue".utf8) }
        try workshop.change([red], make: put("me,blue"))
        check(refuses(), "of two that are back, one is new again")
        try workshop.change([blue], make: put("me,you"))
        check(shares(), "with both of them nothing on it is the game's")
        try workshop.undo([red]) { _, _, _ in Data("red,you".utf8) }
        try workshop.undo([sheet]) { _, _, _ in nil }
        check(shares() && store.mods[0].gamesOwn == nil, "the sheet isn't in it any more")
        try workshop.change([a], isGames: true, make: put("b"))
        check(refuses(), "another sound of the game")
        try workshop.change([a], make: put("moo"))
        check(shares(), "then one of the player's own")

        // Each has a place of its own, and only the .zip in it.
        let mod = store.mods[0], one = try store.share(mod, as: "Same", into: top), two = try store.share(mod, as: "Same", into: top)
        check(one != two && one.lastPathComponent == "Same.zip" && two.lastPathComponent == "Same.zip" && fm.text(one) != nil, "two with one name are two files")
        check((try? fm.all.contentsOfDirectory(atPath: one.deletingLastPathComponent().path)) == ["Same.zip"], "nothing else is left there")

        // The game is updated: what was made with the old one is still for the old one.
        try Data(about("2.0").utf8).write(to: store.bundle.appendingPathComponent("Info.plist"))
        try store.rebuild()
        // A page that was open all the while asks for something that is the game's already.
        try store.setOn(false, store.mods[0])
        let idle = store.mods[0]
        try workshop.undo([red, sheet]) { _, _, _ in nil }
        check(store.mods[0] == idle, "nothing to undo, nothing changed")
        let zip = try store.share(store.mods[0], as: "Old", into: top)
        let new = try game(top.appendingPathComponent("new"), files.merging(["Info.plist": about("2.0")]) { $1 }), old = try game(top.appendingPathComponent("old"), files)
        check(failure { _ = try new.add(zip) } as? ModError == .wrongVersion("1.0") && failure { _ = try old.add(zip) } == nil, "it says the version that it was made with")
        try workshop.change([sky], make: put("photo 2"))
        let later = try store.share(store.mods[0], as: "New", into: top)
        check(failure { _ = try new.add(later) } == nil && failure { _ = try old.add(later) } as? ModError == .wrongVersion("2.0"), "and changed with the new one, it is for that")

        try workshop.change([red], make: put("me,blue"))
        check(failure { try workshop.undo([blue]) { _, _, _ in nil } } == nil && workshop.changes.has(red), "a figure that is the game's already, on a sheet with another change")

        // A game that doesn't say its version.
        try Data(about("").utf8).write(to: store.bundle.appendingPathComponent("Info.plist"))
        try store.rebuild()
        try workshop.undo([sheet]) { _, _, _ in nil }
        let unnamed = try store.share(store.mods[0], as: "Unnamed", into: top), same = try game(top.appendingPathComponent("same"), files.merging(["Info.plist": about("")]) { $1 })
        check(failure { _ = try same.add(unnamed) } == nil && failure { _ = try old.add(unnamed) } as? ModError == .wrongVersion(""), "a mod for it isn't for one that does")

        // The page may still show a mod that is gone.
        let gone = store.mods[0], left = (try? fm.all.contentsOfDirectory(atPath: top.path).count) ?? 0
        try store.remove(gone)
        check(failure { _ = try store.share(gone, as: "x", into: top) } as? ModError == .gone && (try? fm.all.contentsOfDirectory(atPath: top.path).count) == left, "one that was removed isn't sent as an empty one")
    }

    static func about(_ version: String) -> String { "<plist version=\"1.0\"><dict><key>CFBundleShortVersionString</key><string>\(version)</string></dict></plist>" }

    /// What the player made stays with an updated game, but for files that are different in it.
    static func updates(_ top: URL) throws {
        let store = try game(top, ["Info.plist": about("1.0"), "sheet.png": "red,blue", "sky.png": "sky", "sea.png": "sea", "a.wav": "a"]), workshop = Workshop(store: store)
        func played(_ path: String) -> String? { store.launch.flatMap { fm.text($0.bundle.appendingPathComponent(path)) } }
        func put(_ text: String) -> (URL, [Exhibit.Place]) throws -> Data? { { _, _ in Data(text.utf8) } }
        func install(_ files: [String: String]) throws { for (path, text) in files { try Data(text.utf8).write(to: store.bundle.appendingPathComponent(path)) } }
        let red = Exhibit.Place(path: "sheet.png", figure: Figure(name: "red", x: 0, y: 0, width: 9, height: 9), bytes: 8), sky = Exhibit.Place(path: "sky.png", bytes: 3), sea = Exhibit.Place(path: "sea.png", bytes: 3)
        try workshop.change([red], make: put("cat,blue"))
        try workshop.change([sky], make: put("my sky"))

        // Edited by hand, it is the same version still, and the mod goes over it as any mod does.
        try install(["sky.png": "a new sky"])
        check(store.needsRebuild, "the game's files are others now")
        try store.rebuild()
        check(played("sky.png") == "my sky" && workshop.changes.has(sky), "a mod wins against a file that was edited")
        try install(["sky.png": "sky"])

        try install(["Info.plist": about("1.1"), "sheet.png": "green,red,blue", "sky.png": "another sky"])
        check(!workshop.changes.has(red) && workshop.changes.has(sky) && workshop.changes.file("sheet.png") == store.bundle.appendingPathComponent("sheet.png"), "the museum shows the new sheet, and the player's sky")
        try store.rebuild()
        check(played("sheet.png") == "green,red,blue" && played("sky.png") == "my sky", "so does the game")
        check(store.mods[0].files == 2 && store.mods[0].changes?.count == 2, "nothing is thrown away by that: the old version may come back")
        try install(["Info.plist": about("1.0"), "sheet.png": "red,blue", "sky.png": "sky"])
        try store.rebuild()
        check(played("sheet.png") == "cat,blue" && workshop.changes.has(red), "and then it all fits again")

        try install(["Info.plist": about("1.1"), "sheet.png": "green,red,blue", "sky.png": "another sky"])
        try workshop.change([sea], make: put("my sea"))
        check(played("sea.png") == "my sea" && played("sky.png") == "my sky" && played("sheet.png") == "green,red,blue", "with the next change, the mod is one for the new version")
        check(store.mods[0].madeWith == "1.1" && store.mods[0].files == 2 && store.mods[0].changes?.keys.sorted() == ["sea.png", "sky.png"] && store.mods[0].isOwnWork, "without the old sheet, which has the game's art on it")
        try workshop.change([red], make: { file, _ in Data(fm.text(file)!.replacingOccurrences(of: "red", with: "dog").utf8) })
        check(played("sheet.png") == "green,dog,blue", "a new figure goes on the new sheet")
        try install(["Info.plist": about("1.2")])
        try fm.all.removeItem(at: store.bundle.appendingPathComponent("sea.png"))
        try store.rebuild()
        check(played("sea.png") == nil && played("sheet.png") == "green,dog,blue", "a picture that the game doesn't have any more doesn't come back")

        // A sheet that was all the player's own gets a figure of the game back: from now on it is one for this version.
        try install(["Info.plist": about("2.0"), "sheet.png": "red,blue"])
        try workshop.change([Exhibit.Place(path: "sheet.png", bytes: 8)], make: put("cat,dog"))
        try install(["Info.plist": about("2.1"), "sheet.png": "pink,blue"])
        try workshop.undo([red]) { mine, games, _ in Data((fm.text(games)!.prefix(4) + fm.text(mine)!.dropFirst(3)).utf8) }
        check(played("sheet.png") == "pink,dog", "a figure of the new version is back on the player's sheet")
        // While it has such a figure, it stays known as that version's, also when the game's files were edited meanwhile.
        try install(["sheet.png": "edited by hand"])
        try workshop.change([Exhibit.Place(path: "sheet.png", figure: Figure(name: "blue", x: 9, y: 0, width: 9, height: 9), bytes: 8)], make: put("pink,fox"))
        try install(["Info.plist": about("2.2"), "sheet.png": "pink,blue"])
        try store.rebuild()
        check(played("sheet.png") == "pink,fox" && workshop.changes.has(Exhibit.Place(path: "sheet.png", bytes: 8)), "and stays there with the next version, which has the same sheet")

        // A remix is all of the game's art, and made again in a moment.
        var museum = GameMuseum()
        museum.exhibits = [.picture: [Exhibit(kind: .picture, title: "sky", places: [sky])]]
        let convert: @Sendable (URL, Remix.Look) -> Data? = { url, look in Data("\(look.rawValue) \(fm.text(url)!)".utf8) }
        try store.remove(store.mods[0])
        try workshop.remix(Remix(look: .night), of: museum, convert: convert) { _ in true }
        try install(["Info.plist": about("1.3"), "sky.png": "blue sky"])
        do { try store.rebuild(); check(false, "an old remix") } catch { check(error as? ModError == .oldRemix("Remix: Night") && store.launch == nil, "a remix of an old version says so, and the game starts without it") }
        try workshop.remix(Remix(look: .night), of: museum, convert: convert) { _ in true }
        check(played("sky.png") == "night blue sky" && store.mods.count == 1, "made again, it fits")
    }

    /// What an app that was closed in the middle of a change left behind.
    static func leftovers(_ top: URL) throws {
        let store = try game(top, ["Info.plist": about("1.0"), "sky.png": "sky"]), workshop = Workshop(store: store), sky = Exhibit.Place(path: "sky.png", bytes: 3)
        let packages = store.folder.appendingPathComponent("packages"), list = store.folder.appendingPathComponent("list.json")
        func there() -> [String] { ((try? fm.all.contentsOfDirectory(atPath: packages.path)) ?? []).sorted() }
        try workshop.change([sky]) { _, _ in Data("me".utf8) }
        let stray = packages.appendingPathComponent("stray")
        try fm.all.createDirectory(at: stray, withIntermediateDirectories: true)
        try Data("a photo".utf8).write(to: stray.appendingPathComponent("sky.png"))
        let half = store.folder.appendingPathComponent(".making")
        try fm.all.createDirectory(at: half.appendingPathComponent("x"), withIntermediateDirectories: true)
        store.removeOldCopies()
        check(there() == [store.mods[0].id], "a photo that no list names is deleted when a game starts")
        check(!fm.all.fileExists(atPath: half.path), "and what was still being put together")
        try workshop.change([sky]) { _, _ in store.removeOldCopies(); return Data("me".utf8) }
        check(fm.text(store.package(store.mods[0]).appendingPathComponent("sky.png")) == "me", "but not while it is")

        let kept = try Data(contentsOf: list)
        try Data("{".utf8).write(to: list)
        store.removeOldCopies()
        check(there().count == 1, "but nothing is while the list can't be read")
        do { try workshop.change([sky]) { _, _ in Data("you".utf8) }; check(false, "a list that can't be read") } catch { check(there().count == 1 && fm.text(list) == "{", "and nothing is changed") }
        try kept.write(to: list)

        // Mods arrive while games start.
        let zip = try store.share(store.mods[0], as: "One", into: top)
        final class Done: @unchecked Sendable { let lock = NSLock(); var isDone = false; var all: Bool { get { lock.withLock { isDone } } set { lock.withLock { isDone = newValue } } } }
        let done = Done(), group = DispatchGroup()
        DispatchQueue.global().async(group: group) { while !done.all { store.removeOldCopies() } }
        for n in 1...30 {
            if n.isMultiple(of: 2) { _ = try store.add(zip) } else { try workshop.change([sky]) { _, _ in Data("me \(n)".utf8) } }
        }
        done.all = true
        group.wait()
        check(store.mods.count == 16 && there() == store.mods.map(\.id).sorted() && store.mods.allSatisfy { ModStore.files(in: store.package($0)) == ["sky.png"] }, "one that is on its way isn't taken for a stray one")
    }

    /// A word in a quiet room: `lead` and `tail` in frames, at 8000 a second.
    static func room(_ lead: Int, _ word: Int, _ tail: Int, loud: Double, hiss: Double, channels: Int = 1) -> [Int16] {
        (0..<lead + word + tail).flatMap { frame -> [Int16] in
            let level = frame >= lead && frame < lead + word ? loud : hiss
            return (0..<channels).map { channel in channel == 1 && channels == 2 ? 0 : Int16(level * (frame % 2 == 0 ? 1 : -1)) }
        }
    }

    static func recordings() {
        let wave = Recording.write(room(4_000, 800, 8_000, loud: 5_000, hiss: 60), rate: 8_000, channels: 1)
        let back = Recording.read(wave)!
        check(back.rate == 8_000 && back.channels == 1 && back.samples.count == 12_800 && back.samples[4_001] == -5_000, "a recording is read as it was written")
        check(wave.count == 44 + 2 * 12_800 && wave[4] == UInt8((wave.count - 8) & 0xFF) && wave[5] == UInt8((wave.count - 8) >> 8) && Array(wave[28..<32]) == [0x80, 0x3E, 0, 0], "its length and how much there is in a second")
        let stereo = Recording.write([1, 2, 3, 4], rate: 8_000, channels: 2)
        check(Array(stereo[28..<34]) == [0, 0x7D, 0, 0, 4, 0], "twice that for two sides")
        var extensible = wave; (extensible[20], extensible[21]) = (0xFE, 0xFF)
        check(Recording.read(extensible)?.samples == back.samples, "the newer way to say the same")
        let tidy = Recording.read(Recording.tidied(wave)!)!
        check(tidy.samples.count == 800 + 80 + 666, "the quiet before and after it goes, but for a breath: \(tidy.samples.count)")
        check(tidy.samples.map { abs(Int($0)) }.max() == 29_000, "as loud as a game's own")
        check(tidy.samples.first == 0 && tidy.samples.last == 0 && abs(Int(tidy.samples[60])) < 400, "no click where it is cut, and the room stays quiet")

        let shy = Recording.read(Recording.tidied(Recording.write(room(10, 400, 10, loud: 400, hiss: 0), rate: 8_000, channels: 1))!)!
        check(shy.samples.map { abs(Int($0)) }.max() == 4_800, "a whisper gets louder, though not as loud as a shout")
        check(shy.samples.count == 420, "never longer than it was")
        let shout = Recording.read(Recording.tidied(Recording.write(room(0, 400, 0, loud: 32_767, hiss: 0), rate: 8_000, channels: 1))!)!
        check(shout.samples.map { abs(Int($0)) }.max() == 29_000, "a shout is brought down")
        check(Recording.tidied(Recording.write(room(0, 0, 4_000, loud: 0, hiss: 300), rate: 8_000, channels: 1)) == nil, "nothing was said")
        check(Recording.tidied(Recording.write([], rate: 8_000, channels: 1)) == nil, "nothing at all")

        let two = Recording.read(Recording.tidied(Recording.write(room(1_000, 800, 1_000, loud: 5_000, hiss: 0, channels: 2), rate: 8_000, channels: 2))!)!
        check(two.channels == 2 && two.samples.count == 2 * (800 + 80 + 666) && two.samples[2 * 100] != 0 && two.samples[2 * 100 + 1] == 0, "each side stays on its side")
        let right = Recording.read(Recording.tidied(Recording.write([0] + room(1_000, 800, 1_000, loud: 5_000, hiss: 0, channels: 2).dropLast(), rate: 8_000, channels: 2))!)
        check(right?.samples.count == 2 * (800 + 80 + 666), "also when only the right one has something")

        // As iOS writes it: a piece of nothing first, here with an odd length.
        var padded = Data(wave[0..<12]); padded.append(contentsOf: Array("FLLR".utf8) + [3, 0, 0, 0, 9, 9, 9, 0]); padded.append(wave[12...])
        check(Recording.read(padded)?.samples == back.samples, "a piece before the sound")
        for size in [0, 11, 20, 40, 43] { check(Recording.read(wave.prefix(size)) == nil, "cut off after \(size) bytes") }
        check(Recording.read(wave.prefix(44 + 101))?.samples.count == 50, "cut off within the sound")
        var bits = wave; bits[34] = 8
        check(Recording.read(bits) == nil, "8 bits a sample are not read")
        var many = wave; many[22] = 6
        check(Recording.read(many) == nil, "nor six channels")
        var rate = wave; for index in 24..<28 { rate[index] = 0 }
        check(Recording.read(rate) == nil, "nor a rate of nothing")
        check(Recording.read(wave[0...]) != nil && Recording.read(Data([1, 2]) + wave) == nil, "only a .wav")
    }

    static func samples() {
        func one(_ kind: Exhibit.Kind, _ path: String, _ name: String?, _ width: Int?, _ height: Int?) -> Exhibit {
            Exhibit(kind: kind, title: name ?? path, places: [.init(path: path, figure: name.map { Figure(name: $0, x: 0, y: 0, width: width ?? 0, height: height ?? 0) }, bytes: 1)], width: width, height: height)
        }
        var museum = GameMuseum()
        check(museum.samples(3).isEmpty, "nothing to show")
        museum.exhibits = [.figure: [one(.figure, "a.png", "small", 30, 30), one(.figure, "a.png", "large", 200, 90), one(.figure, "a.png", "dot", 10, 400), one(.figure, "b.png", "other", 40, 40)],
                           .picture: [one(.picture, "sky.png", nil, 1024, 768), one(.picture, "tree.png", nil, 100, 100), one(.picture, "photo.jpg", nil, nil, nil)]]
        check(museum.samples(3).map(\.title) == ["large", "other", "tree.png"], "large ones, each from another file: \(museum.samples(3).map(\.title))")
        check(museum.samples(9).map(\.title) == ["large", "other", "tree.png", "small"], "then what is left, but no dots, no sheets and nothing unknown")
    }
}
