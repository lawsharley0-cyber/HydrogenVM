import Foundation

/// Most of these change whole files, which stand for pictures here as texts.
private extension Workshop {
    func changing(_ places: [Exhibit.Place], isGames: Bool = false, make: (URL, [Exhibit.Place]) throws -> Data?) throws {
        try change(places, isGames: isGames) { try make($0, $1).map(Made.file) }
    }
    func undoing(_ places: [Exhibit.Place], restore: (URL, URL, [Exhibit.Place]) throws -> Data?) throws {
        try undo(places) { try restore($0, $1, $2).map(Made.file) }
    }
    func remixing(_ remix: Remix, of museum: GameMuseum, convert: @escaping @Sendable (URL, Remix.Look) -> Data?, progress: @escaping @Sendable (Double) -> Bool) throws {
        try self.remix(remix, of: museum, with: Hands(paint: { file, _, look, _ in look.flatMap { convert(file, $0) }.map(Made.file) }, sound: { _, _, _ in nil }), progress: progress)
    }
}

/// The mod workshop and "Remix": what the player changes in the museum becomes a mod, piece by piece, and the game itself
/// is only read. Pictures stand for themselves here as texts; the engine's own tests change real ones.
@main
struct WorkshopTests {
    nonisolated(unsafe) static var checks = 0

    /// The ten letters that give a friend the same remix.
    static func codes() throws {
        let folder = FileManager.default.temporaryDirectory.appending(path: "hvm-codes-\(UUID().uuidString)", directoryHint: .isDirectory)
        defer { try? FileManager.default.removeItem(at: folder) }
        func game(_ name: String, _ id: String, _ version: String) throws -> URL {
            let bundle = folder.appending(path: name, directoryHint: .isDirectory)
            try FileManager.default.createDirectory(at: bundle, withIntermediateDirectories: true)
            try PropertyListSerialization.data(fromPropertyList: ["CFBundleIdentifier": id, "CFBundleShortVersionString": version], format: .xml, options: 0).write(to: bundle.appending(path: "Info.plist"))
            return bundle
        }
        let mine = try game("a", "com.a", "1.0"), friends = try game("b", "com.a", "1.0"), newer = try game("c", "com.a", "1.1"), other = try game("d", "com.d", "1.0")
        var fixtures = GameMuseum()
        fixtures.exhibits[.picture] = ["HeroIdle.png", "characters/A.png", "hud/icon.png", "unknown.png"].map {
            Exhibit(kind: .picture, title: $0, places: [.init(path: $0, bytes: 512)], width: 64, height: 64)
        }
        fixtures.exhibits[.sound] = ["music/menu.wav", "theme.caf", "step.wav"].map {
            Exhibit(kind: .sound, title: $0, places: [.init(path: $0, bytes: 128)], seconds: 3)
        }
        var rng = SeededRandom(7)
        var atlas = GameMuseum()
        func frames(_ actor: String, _ action: String, shared: Bool = false) -> [Exhibit] {
            [10, 2, 1].map { i in
                let name = actor + "_" + action + String(i)
                let frame = Figure(name: name, x: i*16, y: shared && actor == "enemy" ? 16 : 0, width: 16, height: 16)
                return Exhibit(kind: .figure, title: name, places: [.init(path: shared ? "actors.png" : actor + ".png", figure: frame, bytes: 512)], width: 16, height: 16)
            }
        }
        atlas.exhibits[.figure] = frames("hero","run") + frames("villain","run") + frames("enemy","jump")
        let sequence = atlas.animation(containing: atlas.all(.figure)[0])
        check(sequence.map { $0.best.figure!.x } == [16,32,160], "inspector orders one sequence by numeric suffix")
        check(Remix.Scope.character.includes(sequence[0]) && !Remix.Scope.environment.includes(sequence[0]), "subject scopes exclude unrelated assets")
        let sheets = Remix.shuffled((mine, atlas), focused: true, using: &rng)
        check(sheets.count == 2 && sheets.allSatisfy { sheet in sheet.puts.count == 3 && sheet.puts.allSatisfy { $0.from.place.path != sheet.sheet.path && $0.figure?.x == $0.from.place.figure?.x } }, "one matching sheet per animation in numeric frame order")
        let swaps = Remix.shuffled((mine, fixtures), focused: true, using: &rng)
        check(swaps.count == 2 && swaps.allSatisfy { ["HeroIdle.png","characters/A.png"].contains($0.sheet.path) }, "only character pairs")
        let loans = Remix.focusedSounds((mine, fixtures), from: [], using: &rng)
        check(loans.count == 2 && loans.allSatisfy { $0.key.fileKind != $0.value.place.fileKind }, "music uses convertible formats, skips footsteps")
        var families = GameMuseum()
        families.exhibits[.picture] = ["Falcon_blue01.png", "Falcon_red02.png", "Rock.png"].map {
            Exhibit(kind: .picture, title: $0, places: [.init(path: $0, bytes: 512)], width: 64, height: 64)
        }
        var anonymous = GameMuseum()
        anonymous.exhibits[.picture] = [35, 38, 235].enumerated().map { index, level in
            Exhibit(kind: .picture, title: "Texture \(index)", places: [.init(path: "\(index).png", bytes: 512)], width: 64, height: 64,
                    preview: Array(repeating: UInt8(level), count: 144))
        }
        let similar = Remix.shuffled((mine, anonymous), focused: true, using: &rng)
        check(similar.count == 2 && similar.allSatisfy { $0.sheet.path != "2.png" }, "unnamed sprites need similar silhouettes and color")
        let loose = Remix.shuffled((mine, families), focused: true, strictness: 0, using: &rng)
        check(loose.count == 3, "more swaps permits a compatible unknown family")
        let paired = Remix.shuffled((mine, families), focused: true, strictness: 1, using: &rng)
        check(paired.count == 2 && paired.allSatisfy { $0.sheet.path.hasPrefix("Falcon") }, "unknown related textures")
        families.exhibits[.sound] = [("Hit1",0.4), ("Hit2",0.42), ("Hit3",0.9), ("Jump",0.41)].map { name, duration in
            Exhibit(kind: .sound, title: name, places: [.init(path: name + ".wav", bytes: 60)], seconds: duration)
        }
        let effects = Remix.focusedSounds((mine, families), from: [], using: &rng)
        check(effects[families.all(.sound)[0].best]?.place.path == "Hit2.wav", "nearest matching sound")
        check(effects[families.all(.sound)[3].best] == nil, "no unrelated sound")
        var looseSounds = GameMuseum()
        looseSounds.exhibits[.sound] = ["blip", "whizz"].map {
            Exhibit(kind: .sound, title: $0, places: [.init(path: $0 + ".wav", bytes: 64)], seconds: 0.5)
        }
        check(Remix.focusedSounds((mine, looseSounds), from: [], using: &rng).count == 2, "unknown effect names can swap")
        check(Remix.focusedSounds((mine, looseSounds), from: [], strictness: 1, using: &rng).isEmpty, "strict effects require shared family")
        var shared = GameMuseum()
        shared.exhibits[.figure] = frames("hero","run", shared: true) + frames("enemy","run", shared: true)
        let within = Remix.shuffled((mine, shared), focused: true, using: &rng)
        check(within.count == 1 && within[0].puts.count == 6 && within[0].puts.allSatisfy { $0.figure?.y != $0.from.place.figure?.y && $0.figure?.x == $0.from.place.figure?.x }, "different animation strips on the same sheet swap in order")
        var unequal = GameMuseum()
        unequal.exhibits[.figure] = frames("hero","run") + frames("enemy","run").suffix(2)
        let flexible = Remix.shuffled((mine, unequal), focused: true, using: &rng)
        check(flexible.count == 2 && flexible.map { $0.puts.count }.sorted() == [2,3], "adapt animation length while preserving target frame slots")
        check(Remix.shuffled((mine, unequal), focused: true, strictness: 1, using: &rng).isEmpty, "strict animation requires matching frame count")
        let focused = Remix(mixedSounds: true, mixedPictures: true, seed: 12, focused: true)
        var studio = focused
        studio.strictness = 0.7
        studio.locked = ["hero.png"]
        studio.rolls = ["music.wav": 1]
        let saved = try JSONDecoder().decode(Remix.self, from: JSONEncoder().encode(studio))
        check(saved == studio && RemixCode(studio, for: mine) == nil, "studio recipe preserves controls without lossy short code")
        check(RemixCode(text: RemixCode(focused, for: mine)!.text)?.remix == focused, "focused code round trip")
        var good = true, texts: Set<String> = []
        for look in [nil] + Remix.Look.allCases.map(Optional.some) {
            for (pictures, sounds) in [(false, false), (true, false), (false, true), (true, true)] {
                for seed: UInt32 in [1, 0xABCDEF, 0xFFFFFF] {
                    let remix = Remix(look: look, mixedSounds: sounds, mixedPictures: pictures, seed: seed)
                    guard let code = RemixCode(remix, for: mine) else { good = good && remix.isNothing; continue }
                    texts.insert(code.text)
                    let read = RemixCode(text: " " + code.text.lowercased().replacingOccurrences(of: "0", with: "o").replacingOccurrences(of: "1", with: "l") + "\n")
                    good = good && read?.remix == remix && read?.fits(friends) == true && read?.fits(newer) == false && read?.fits(other) == false && code.text.count == 11
                }
            }
        }
        check(good && texts.count == 23 * 3, "a code says all of a remix, and whom it fits: \(texts.count)")
        let code = RemixCode(Remix(look: .comic, mixedPictures: true, seed: 5), for: mine)!.text
        let letters = Array("0123456789ABCDEFGHJKMNPQRSTVWXYZ")
        var wrong = 0, taken = 0
        for (index, letter) in code.enumerated() where letter != "-" {
            for new in letters where new != letter {
                var all = Array(code); all[index] = new
                wrong += 1; if RemixCode(text: String(all)) != nil { taken += 1 }
            }
        }
        check(taken * 20 < wrong, "a wrong letter is noticed: \(taken) of \(wrong) are not")
        check(RemixCode(text: "") == nil && RemixCode(text: code + "7") == nil && RemixCode(text: String(code.dropLast())) == nil && RemixCode(text: "hello, world") == nil, "and whatever is no code")
        check(RemixCode(Remix(mixedSounds: true, source: .library, seed: 5), for: mine) == nil && RemixCode(Remix(mixedSounds: true), for: mine) == nil, "none for a remix with things of other games, or an old one")

        // The same code mixes the same way, however the lists are sorted and whatever language the phone has.
        let pictures = (0..<300).map { Exhibit(kind: .picture, title: "Picture \($0)", places: [Exhibit.Place(path: "art/\($0 % 7)/\($0).png", bytes: 100 + $0)], width: 20 + $0 % 90, height: 20 + $0 % 60) }
        let sounds = (0..<60).map { Exhibit(kind: .sound, title: "Sound \($0)", places: [Exhibit.Place(path: "\($0).wav", bytes: 100 + $0)], seconds: Double($0 % 9) / 3) }
        func made(_ seed: UInt64, _ mixed: Bool) -> ([Remix.Repaint], [Exhibit.Place: Exhibit.Place]) {
            var museum = GameMuseum()
            museum.exhibits = [.picture: mixed ? pictures.shuffled() : pictures, .sound: mixed ? sounds.shuffled() : sounds]
            var random = SeededRandom(seed)
            return (Remix.shuffled((mine, museum.inOneOrder), using: &random), Remix.mixed(museum.inOneOrder, using: &random))
        }
        let first = made(5, false)
        check((0..<5).allSatisfy { _ in let again = made(5, true); return again.0 == first.0 && again.1 == first.1 }, "the same seed gives the same remix")
        check(made(6, false).0 != first.0 && first.0.count > 200 && first.1.count > 40, "another seed another one")
    }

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
        try parts(top.appendingPathComponent("f"))
        try others(top.appendingPathComponent("g"))
        try codes()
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
        try workshop.changing([red], make: put("cat"))
        check(played("sheet.png") == "cat,blue" && store.mods.map(\.info.name) == ["My mod"] && store.mods[0].isOn, "a new figure is played at once")
        check(workshop.changes.has(red) && !workshop.changes.has(blue) && fm.text(workshop.changes.file("sheet.png")) == "cat,blue", "the museum shows it, and only that one as changed")
        try workshop.changing([blue], make: put("dog"))
        check(played("sheet.png") == "cat,dog" && store.mods.count == 1 && workshop.changes.has(red) && workshop.changes.has(blue), "a second one on the same sheet keeps the first")
        try workshop.changing([red], make: put("cow"))
        check(played("sheet.png") == "cow,dog" && store.mods[0].changes == ["sheet.png": ["blue/9/0", "red/0/0"]], "changing one again counts once")
        try workshop.changing(sky, make: put("night"))
        check(played("art/sky.png") == "night" && played("art/sky@2x.png") == "night" && store.mods[0].files == 3, "a picture in two sizes changes in both")

        // Back again.
        let back: (URL, URL, [Exhibit.Place]) throws -> Data? = { own, original, places in
            var words = fm.text(own)!.components(separatedBy: ",")
            let old = fm.text(original)!.components(separatedBy: ",")
            for place in places { words[place.figure!.x / 9] = old[place.figure!.x / 9] }
            return Data(words.joined(separator: ",").utf8)
        }
        try workshop.undoing([red], restore: back)
        check(played("sheet.png") == "red,dog" && !workshop.changes.has(red) && workshop.changes.has(blue), "one figure goes back, the other stays")
        try workshop.undoing([blue], restore: { _, _, _ in check(false, "with nothing left on it the sheet is the game's own again"); return nil })
        check(played("sheet.png") == "red,blue" && store.mods[0].files == 2 && workshop.changes.file("sheet.png").path.contains("Game.app"), "then the whole sheet is the game's own")

        // The sheet as a whole, and a figure on it.
        let sheet = Exhibit.Place(path: "sheet.png", bytes: 8)
        try workshop.changing([blue], make: put("bee"))
        try workshop.changing([sheet, red], make: { _, _ in Data("new,sheet".utf8) })
        check(store.mods[0].changes?["sheet.png"] == [""] && workshop.changes.has(sheet) && workshop.changes.has(blue), "a new sheet is new for every figure on it")
        try workshop.changing([red], make: put("ant"))
        try workshop.undoing([red], restore: { own, _, _ in Data(fm.text(own)!.replacingOccurrences(of: "ant", with: "red").utf8) })
        check(played("sheet.png") == "red,sheet" && workshop.changes.has(sheet), "a figure on it goes back alone")
        try store.setOn(false, store.mods[0])
        let idle = store.mods
        try workshop.undoing([red], restore: { _, _, _ in check(false, "it is the game's already"); return nil })
        check(store.mods == idle, "going back twice is going back once")
        try workshop.undoing([red, blue], restore: { own, _, places in
            check(places == [blue], "only what isn't the game's yet")
            return Data(fm.text(own)!.replacingOccurrences(of: "sheet", with: "blue").utf8)
        })
        check(played("sheet.png") == "red,blue" && workshop.changes.has(sheet), "both are back")
        try workshop.changing([red], make: put("ant"))
        try workshop.undoing([sheet], restore: { _, _, _ in check(false, "the whole sheet is the game's own again"); return nil })
        check(played("sheet.png") == "red,blue" && !workshop.changes.has(red), "and the whole sheet with everything on it")
        let same = store.mods
        try workshop.undoing([sheet, red], restore: { _, _, _ in check(false, "nothing to put back"); return nil })
        check(same.map(\.changes) == store.mods.map(\.changes) && played("art/sky.png") == "night", "what isn't changed can't go back, and nothing else does")

        // What can't be changed.
        let before = store.mods
        func failure(_ work: () throws -> Void) -> (any Error)? { do { try work(); return nil } catch { return error } }
        check(failure { try workshop.changing([.init(path: "packed.pvr", bytes: 2)]) { _, _ in nil } } as? WorkshopError == .cannotChange && store.mods == before, "a file that can't be written again leaves everything as it was")
        struct Full: Error {}
        check(failure { try workshop.changing([red]) { _, _ in throw Full() } } is Full && store.mods == before && played("art/sky.png") == "night", "so does a full disk")
        check(ModStore.files(in: store.folder.appendingPathComponent("packages")).count == 2 && !fm.all.fileExists(atPath: store.folder.appendingPathComponent(".making").path), "nothing is left lying around")
        try workshop.changing([sky[0], .init(path: "packed.pvr", bytes: 2)]) { file, _ in file.lastPathComponent == "packed.pvr" ? nil : Data("day".utf8) }
        check(played("art/sky.png") == "day" && played("art/sky@2x.png") == "night", "of several files, those that can be changed are")
        check(failure { try workshop.changing([.init(path: "Info.plist", bytes: 1)]) { _, _ in Data("evil".utf8) } } != nil && played("Info.plist") == "x", "the file that says what the game is stays out of reach")

        // Off, then another change: the player wants to see it.
        try store.setOn(false, store.mods[0])
        check(store.launch == nil && workshop.changes.has(sky[0]), "switched off, it is still there")
        try workshop.changing([red], make: put("owl"))
        check(store.mods[0].isOn && played("sheet.png") == "owl,blue" && played("art/sky@2x.png") == "night", "a new change switches it on again")

        // Shared, and added to another copy of the game. Not while the game's own blue one lies beside the owl.
        check(failure { _ = try store.share(store.mods[0], as: "Owls", into: top) } as? ModError == .gamesOwn("My mod"), "the game's art isn't the player's to share")
        try workshop.changing([sheet], make: { _, _ in Data("owl,moon".utf8) })
        let zip = try store.share(store.mods[0], as: "Owls: 2/3", into: top)
        check(zip.lastPathComponent == "Owls- 2-3.zip", "a name for a file: \(zip.lastPathComponent)")
        check(try store.share(store.mods[0], as: String(repeating: "\u{1F989}", count: 90), into: top).lastPathComponent.utf8.count <= 255, "also from a very long one")
        let friend = try game(top.appendingPathComponent("friend"), ["sheet.png": "red,blue", "art/sky.png": "sky", "art/sky@2x.png": "SKY"])
        let added = try friend.add(zip)
        try friend.setOn(true, added.mod)
        check(added.mod.info.name == "Owls: 2/3" && added.skipped == 0 && added.mod.changes == nil && friend.launch.flatMap { fm.text($0.bundle.appendingPathComponent("sheet.png")) } == "owl,moon", "a friend's game has it too")
        let other = ModStore(home: friend.home, bundle: friend.bundle, gameID: "com.example.other", folder: top.appendingPathComponent("other"))
        check(failure { try other.add(zip) } as? ModError == .wrongGame("com.example.game"), "but no other game takes it")

        try workshop.undoing([sheet] + sky, restore: back)
        check(store.mods.isEmpty && store.launch == nil && workshop.changes.isEmpty, "with the last change undone the mod is gone")
        check(ModStore.files(in: store.folder.appendingPathComponent("packages")).isEmpty, "and its files")
        check(fm.text(store.bundle.appendingPathComponent("sheet.png")) == "red,blue" && fm.text(store.bundle.appendingPathComponent("art/sky.png")) == "sky", "the game was only read")
    }

    /// Things that lie inside a larger file. Here "part 3+4" is four letters, from the third on.
    static func parts(_ top: URL) throws {
        let start = "....AAAABBBBcccc....", store = try game(top, ["Info.plist": about("1.0"), "level0": start, "sky.png": "sky"]), workshop = Workshop(store: store)
        func played() -> String? { store.launch.flatMap { fm.text($0.bundle.appendingPathComponent("level0")) } }
        func part(_ at: Int, _ figure: String? = nil, x: Int = 0) -> Exhibit.Place {
            .init(path: "level0", part: "\(at)+4", figure: figure.map { Figure(name: $0, x: x, y: 0, width: 1, height: 1) }, bytes: 4)
        }
        func at(_ place: Exhibit.Place) -> UInt64 { UInt64(place.part!.split(separator: "+")[0])! + UInt64(place.figure?.x ?? 0) }
        func put(_ text: String) -> (URL, [Exhibit.Place]) throws -> Workshop.Made? {
            { _, places in .patches(places.map { .init(at: at($0), bytes: Data(text.utf8)) }) }
        }
        /// A piece is taken from the game's file as a whole, a figure on it alone.
        let back: (URL, URL, [Exhibit.Place]) throws -> Workshop.Made? = { _, original, places in
            let all = try Data(contentsOf: original)
            return .patches(places.map { place in .init(at: at(place), bytes: all.subdata(in: Int(at(place))..<Int(at(place)) + (place.figure == nil ? 4 : 1))) })
        }
        func failure(_ work: () throws -> Void) -> (any Error)? { do { try work(); return nil } catch { return error } }
        let a = part(4), b = part(8), red = part(8, "red", x: 1), blue = part(8, "blue", x: 2)

        try workshop.change([a], make: put("1234"))
        check(played() == "....1234BBBBcccc...." && workshop.changes.has(a) && !workshop.changes.has(b) && !workshop.changes.has(red), "one part of a file is new, the rest is as it was")
        check(failure { _ = try store.share(store.mods[0], as: "x", into: top) } as? ModError == .gamesOwn("My mod"), "most of that file is the game's, so it isn't shared")
        try workshop.change([red, part(12)], make: put("R"))
        check(played() == "....1234BRBBRccc...." && workshop.changes.has(red) && !workshop.changes.has(blue) && !workshop.changes.has(b) && store.mods.count == 1, "parts that are changed later are added")
        try workshop.change([blue], make: { file, places in
            check(places == [blue] && fm.text(file) == "....1234BRBBRccc....", "the player's own file is what the next change begins with")
            return .patches([.init(at: 10, bytes: Data("b".utf8))])
        })
        try workshop.undo([a], restore: back)
        check(played() == "....AAAABRbBRccc...." && !workshop.changes.has(a) && workshop.changes.has(red), "one part goes back, the others stay")
        try workshop.undo([red], restore: back)
        check(played() == "....AAAABBbBRccc...." && workshop.changes.has(blue), "one figure on a part goes back alone")
        try workshop.undo([blue], restore: { own, original, places in
            check(places == [b], "with the last one all of the part is the game's again")
            return try back(own, original, places)
        })
        check(played() == "....AAAABBBBRccc...." && !workshop.changes.has(b) && store.mods[0].changes?["level0"]?.count == 1, "and nothing is left of it")
        // All of a part, after its figures.
        try workshop.change([red], make: put("R"))
        try workshop.change([b], make: put("wxyz"))
        check(played() == "....AAAAwxyzRccc...." && workshop.changes.has(red) && workshop.changes.has(blue) && store.mods[0].changes?["level0"]?.count == 2, "a new sheet is new for every figure on it")
        try workshop.undo([red], restore: back)
        check(played() == "....AAAAwByzRccc...." && workshop.changes.has(b), "a figure on it goes back")
        try workshop.change([b], make: put("WXYZ"))
        try workshop.undo([red], restore: back)
        check(played() == "....AAAAWBYZRccc....", "and once more, after another new sheet")
        try workshop.undo([b], restore: back)
        check(played() == "....AAAABBBBRccc...." && !workshop.changes.has(red), "all of it goes back at once")
        try workshop.undo([part(12)], restore: { _, _, _ in check(false, "nothing is left on the file, so it goes"); return nil })
        check(store.mods.isEmpty && workshop.changes.isEmpty, "then the mod is gone")

        // What can't be written.
        let before = store.mods
        for (what, made) in [("behind the end", Workshop.Made.patches([.init(at: 18, bytes: Data("long".utf8))])), ("far behind it", .patches([.init(at: 1 << 40, bytes: Data("x".utf8))]))] {
            check(failure { try workshop.change([a]) { _, _ in made } } as? WorkshopError == .cannotChange && store.mods == before && fm.text(store.bundle.appendingPathComponent("level0")) == start, "nothing is written \(what) of a file")
        }
        // The same picture in an archive, where it can only be looked at: the others change all the same.
        let fixed = Exhibit.Place(path: "sky.png", part: "-z@0+1", bytes: 1, isFixed: true)
        try workshop.change([fixed, a], make: { _, places in
            guard !places.contains(fixed) else { throw WorkshopError.tooLong }
            return .patches([.init(at: 4, bytes: Data("both".utf8))])
        })
        check(played() == "....bothBBBBcccc...." && !workshop.changes.has(fixed), "one that is fixed is left out")
        check(failure { try workshop.change([fixed]) { _, _ in .file(Data()) } } as? WorkshopError == .cannotChange, "and alone it can't be changed")
        try workshop.undo([a], restore: back)
        check(store.mods == before, "as before")
        try fm.all.setAttributes([.posixPermissions: 0o444], ofItemAtPath: store.bundle.appendingPathComponent("level0").path)
        try workshop.change([a], make: put("1234"))
        check(played() == "....1234BBBBcccc....", "a game's file that may only be read")
        check(fm.text(store.bundle.appendingPathComponent("level0")) == start, "the game itself never changes")

        // An update moves everything in such a file.
        try fm.all.setAttributes([.posixPermissions: 0o644], ofItemAtPath: store.bundle.appendingPathComponent("level0").path)
        try workshop.changing([.init(path: "sky.png", bytes: 3)]) { _, _ in Data("mine".utf8) }
        try Data("AAAA....".utf8).write(to: store.bundle.appendingPathComponent("level0"))
        try Data(about("2.0").utf8).write(to: store.bundle.appendingPathComponent("Info.plist"))
        try store.rebuild()
        check(played() == "AAAA...." && !workshop.changes.has(a) && workshop.changes.file("sky.png").path.contains("packages"), "so a change in it goes, and a whole picture stays")
    }

    /// Pictures and sounds from other places in the game, and from other games.
    static func others(_ top: URL) throws {
        let own = try game(top.appendingPathComponent("own"), ["pack": "0123456789", "hero.png": "hero", "a.wav": "a", "b.mp3": "b", "song.mp3": "song", "sheet.png": "s"])
        let away = try game(top.appendingPathComponent("away"), ["x.png": "X", "x.wav": "x", "x.mp3": "mp3", "x.ogg": "ogg", "long.mp3": "long", "pack": "9876543210"])
        func one(_ kind: Exhibit.Kind, _ place: Exhibit.Place, _ side: Int = 64, tall: Int? = nil, seconds: Double? = nil, isWriting: Bool = false) -> Exhibit {
            Exhibit(kind: kind, title: place.path, places: [place], width: side, height: tall ?? side, seconds: seconds, isWriting: isWriting)
        }
        func whole(_ path: String) -> Exhibit.Place { .init(path: path, bytes: 5) }
        func part(_ at: Int, _ type: String, bytes: Int = 5, isFixed: Bool = false) -> Exhibit.Place { .init(path: "pack", part: "-f@\(at)+1", bytes: bytes, type: type, isFixed: isFixed) }
        func figure(_ name: String, _ x: Int) -> Exhibit.Place { .init(path: "sheet.png", figure: Figure(name: name, x: x, y: 0, width: 9, height: 9), bytes: 5) }
        var museum = GameMuseum(), friend = GameMuseum(), random = SystemRandomNumberGenerator()
        museum.exhibits = [.picture: [one(.picture, whole("hero.png")), one(.picture, whole("sheet.png"), 60), one(.picture, whole("font.png"), isWriting: true), one(.picture, part(1, "texture")), one(.picture, part(2, "texture", isFixed: true)), one(.picture, whole("wide.png"), 1000, tall: 100)],
                           .figure: [one(.figure, figure("red", 0), 62), one(.figure, figure("blue", 9), 66)],
                           .sound: [one(.sound, whole("a.wav"), seconds: 1), one(.sound, whole("b.mp3"), seconds: 1.2), one(.sound, part(3, "wav"), seconds: 1), one(.sound, part(4, "mp3", bytes: 3), seconds: 1), one(.sound, part(5, "mp3", bytes: 9, isFixed: true), seconds: 1)],
                           .song: [one(.song, whole("song.mp3"), seconds: 60)]]
        friend.exhibits = [.picture: [one(.picture, whole("x.png"), 70), one(.picture, part(7, "texture", isFixed: true), 900, tall: 90)],
                           .sound: [one(.sound, whole("x.wav"), seconds: 1), one(.sound, whole("x.mp3"), seconds: 2), one(.sound, whole("x.ogg"), seconds: 1.5), one(.sound, part(8, "mp3", bytes: 2), seconds: 0.9)],
                           .song: [one(.song, whole("long.mp3"), seconds: 70)]]
        let here: Remix.Game = (own.bundle, museum), there: Remix.Game = (away.bundle, friend)

        // Which picture goes where.
        var seen: Set<Remix.Loan> = []
        for _ in 0..<60 {
            let all = Remix.shuffled(here, using: &random)
            check(all.map(\.sheet) == [whole("hero.png"), part(1, "texture"), whole("sheet.png")], "every picture that can change gets another; the sheet's figures one each; letters, and what is like no other, stay: \(all.map(\.sheet.path))")
            check(all[2].puts.map(\.figure?.name).sorted { $0! < $1! } == ["blue", "red"] && all[0].puts.map(\.figure) == [nil], "on a sheet the figures are drawn over, else all of it")
            for repaint in all { for put in repaint.puts {
                var place = repaint.sheet
                place.figure = put.figure
                check(put.from.bundle == own.bundle && put.from.place != place && put.from.place != whole("sheet.png") && put.from.place.path != "font.png" && put.from.place.path != "wide.png", "never itself, a whole sheet or letters")
                seen.insert(put.from)
            } }
        }
        check(seen.count == 5, "also one that can only be looked at is seen elsewhere: \(seen.count)")
        let borrowed = Remix.shuffled(here, from: [there], using: &random)
        check(borrowed.count == 4 && borrowed.flatMap(\.puts).allSatisfy { $0.from.bundle == away.bundle } && borrowed.first { $0.sheet.path == "wide.png" }?.puts.first?.from.place.part == "-f@7+1", "from another game, a wide one for a wide one")
        // Many figures on a sheet come from a few others.
        var zoo = GameMuseum()
        zoo.exhibits = [.figure: (0..<3000).map { one(.figure, .init(path: "sheet\($0 / 50).png", figure: Figure(name: "\($0)", x: $0 % 50, y: 0, width: 9, height: 9), bytes: 1), $0 % 7 == 0 ? 30 : 60) }]
        let many = Remix.shuffled((own.bundle, zoo), using: &random)
        check(many.count == 60 && many.allSatisfy { one in one.puts.count == 50 && Set(one.puts.map(\.from.place.path)).count <= 6 }, "a sheet of many figures needs no more than six others")

        // Which sound goes where.
        for _ in 0..<40 {
            let mixed = Remix.mixed(museum, using: &random)
            check(mixed[whole("a.wav")] == part(3, "wav") && mixed[part(3, "wav")] == whole("a.wav") && mixed[part(5, "mp3", bytes: 9, isFixed: true)] == nil && mixed[whole("song.mp3")] == nil, "plain sounds change places, in a file or not")
            check(mixed[whole("b.mp3")]?.part != nil && mixed[part(4, "mp3", bytes: 3)] == nil, "a packed one inside a file only takes one that is no longer")
            let taken = Remix.borrowed(museum, from: [there], using: &random)
            check(taken.count == 5 && taken.values.allSatisfy { $0.bundle == away.bundle } && taken[whole("song.mp3")]?.place.path == "long.mp3", "sounds of another game, and a song for a song: \(taken.count)")
            check(taken[whole("b.mp3")]?.place.fileKind == "mp3" && taken[part(4, "mp3", bytes: 3)]?.place.part == "-f@8+1", "for a packed one the same kind, with room for it")
        }
        var slow = GameMuseum()
        slow.exhibits = [.sound: [one(.sound, whole("x.wav"), seconds: 9), one(.sound, whole("x.ogg"), seconds: 3.5)]]
        let near = Remix.borrowed(museum, from: [(away.bundle, slow)], using: &random)
        check(near[whole("a.wav")]?.place.path == "x.ogg" && near[whole("song.mp3")] == nil && near[whole("b.mp3")] == nil, "with none that is as long the nearest that is not much longer, or none")
        check(Remix.borrowed(museum, from: [(away.bundle, GameMuseum())], using: &random).isEmpty && Remix.shuffled(here, from: [(away.bundle, GameMuseum())], using: &random).isEmpty, "a game with nothing in it has nothing to give")

        // Made into a mod.
        func played(_ path: String) -> String? { own.launch.flatMap { fm.text($0.bundle.appendingPathComponent(path)) } }
        let hands = Workshop.Hands(paint: { file, repaint, look, _ in
            let text = repaint.puts.map { "\($0.figure?.name ?? "all")=\($0.from.bundle.path.contains("away") ? "away" : "own")" }.sorted().joined(separator: ",") + (look.map { "/" + $0.rawValue } ?? "")
            guard let part = repaint.sheet.part else { return .file(Data(text.utf8)) }
            return .patches([.init(at: UInt64(part.dropFirst(3).prefix(1))!, bytes: Data("P".utf8))])
        }, sound: { file, place, loan in
            guard let part = place.part else { return .file(Data("made from \(loan.place.path)".utf8)) }
            return part == "-f@4+1" ? nil : .patches([.init(at: UInt64(part.dropFirst(3).prefix(1))!, bytes: Data("S".utf8))])
        })
        let workshop = Workshop(store: own)
        // A failed conversion must try another compatible donor. Make the
        // first choice predictable by giving it the closest name and duration.
        var target = GameMuseum(), donors = GameMuseum()
        target.exhibits = [.picture: [one(.picture, whole("hero.png"))],
                           .sound: [one(.sound, whole("a.wav"), seconds: 1)]]
        target.exhibits[.sound]![0] = Exhibit(kind: .sound, title: "Footstep", places: [whole("a.wav")], seconds: 1)
        donors.exhibits = [.picture: [one(.picture, whole("hero1.png")), one(.picture, whole("player2.png")), one(.picture, whole("menu.png"))],
                           .sound: [one(.sound, whole("footstep.ogg"), seconds: 1), one(.sound, whole("steps.caf"), seconds: 1.5), one(.sound, whole("hit.wav"), seconds: 1)]]
        let retry = Remix(mixedSounds: true, mixedPictures: true, source: .library, seed: 123, focused: true)
        let attempts = Workshop.Hands(paint: { _, paint, _, _ in
            guard paint.puts.first?.from.place.path == "player2.png" else { return .patches([]) }
            return .file(Data("new hero".utf8))
        }, sound: { _, _, loan in
            loan.place.path == "steps.caf" ? .file(Data("new step".utf8)) : .file(Data())
        })
        let result = try workshop.remix(retry, of: target, from: [(away.bundle, donors)], with: attempts) { _ in true }
        check(result.pictures == 1 && result.sounds == 1 && played("hero.png") == "new hero" && played("a.wav") == "new step", "retry both failed encodings")
        let partial = Workshop.Hands(paint: attempts.paint, sound: { _, _, _ in nil })
        let report = try workshop.remix(retry, of: target, from: [(away.bundle, donors)], with: partial) { _ in true }
        check(report.skippedSounds == 1 && report.pictures == 1 && played("a.wav") == "a", "report partial conversion")
        var withLook = retry
        withLook.look = .night
        target.exhibits[.picture]?.append(one(.picture, whole("sheet.png"), isWriting: true))
        let filtersOnly = Workshop.Hands(paint: { _, _, _, drawn in drawn = 0; return .file(Data("filter".utf8)) }, sound: { _, _, _ in nil })
        do {
            try workshop.remix(withLook, of: target, from: [(away.bundle, donors)], with: filtersOnly) { _ in true }
            check(false, "a filter is not a swap")
        } catch {
            check(error as? WorkshopError == .conversionFailed && played("hero.png") == "new hero", "failed swaps preserve prior remix")
        }
        for name in ["wide.png", "font.png"] { try Data(name.utf8).write(to: own.bundle.appendingPathComponent(name)) }
        try workshop.remix(Remix(mixedPictures: true), of: museum, with: hands) { _ in true }
        check(played("hero.png") == "all=own" && played("sheet.png") == "blue=own,red=own" && played("pack") == "0P23456789" && played("a.wav") == "a" && played("font.png") == "font.png" && own.mods.map(\.info.name) == ["Remix: Mixed-up pictures"], "pictures of the game itself")
        try workshop.remix(Remix(look: .night, mixedSounds: true, mixedPictures: true, source: .library), of: museum, from: [there], with: hands) { _ in true }
        check(played("hero.png") == "all=away/night" && played("font.png") == "/night" && played("wide.png") == "all=away/night" && played("pack") == "0P2S456789", "all at once, from another game: letters get the look, but stay letters")
        check(["made from x.wav", "made from x.mp3", "made from x.ogg", "made from pack"].contains(played("a.wav")) && ["mp3", "made from pack"].contains(played("b.mp3")) && played("song.mp3") == "long", "a plain sound is made from any, a packed one is copied as it is")
        check(own.mods.map(\.info.name) == ["Remix: Night, Mixed-up pictures and sounds from other games"] && own.mods[0].remix?.source == .library, "its name says so")
        check(fm.text(own.bundle.appendingPathComponent("pack")) == "0123456789" && fm.text(away.bundle.appendingPathComponent("pack")) == "9876543210" && fm.text(away.bundle.appendingPathComponent("x.mp3")) == "mp3", "both games are only read")
        let same = own.mods
        do { try workshop.remix(Remix(mixedSounds: true, source: .games(["x"])), of: museum, from: [(away.bundle, GameMuseum())], with: hands) { _ in true }; check(false, "nothing to take") } catch { check(error as? WorkshopError == .nothingToRemix && own.mods == same, "nothing to take: the earlier remix stays") }
        // A packed file takes a moment to unpack, and only the last one stays open.
        final class Opened: @unchecked Sendable {
            private let lock = NSLock()
            private var files: [String] = []
            func now(_ file: String) { lock.withLock { files.append(file) } }
            var all: [String] { lock.withLock { files } }
        }
        let opened = Opened()
        var many60 = GameMuseum(), packed = GameMuseum()
        many60.exhibits = [.sound: (0..<60).map { one(.sound, whole("s\($0).wav"), seconds: 1) }]
        packed.exhibits = [.sound: (0..<60).map { one(.sound, .init(path: "pack\($0 % 3)", part: "bw1.1.1.1@\($0)+1", bytes: 5, type: "wav"), seconds: 1) }]
        try workshop.remix(Remix(mixedSounds: true, source: .library), of: many60, from: [(away.bundle, packed)], with: .init(paint: { _, _, _, _ in nil }, sound: { _, _, loan in
            opened.now(loan.place.path)
            return .file(Data("s".utf8))
        })) { _ in true }
        let times = zip(opened.all, opened.all.dropFirst()).filter { $0 != $1 }.count
        check(opened.all.count == 60 && times <= 8, "what comes out of the same packed file is made together: \(times) times another one")

        // What the page offers.
        check(Remix(look: .night, mixedSounds: true, mixedPictures: true).fitting(museum) == Remix(look: .night, mixedSounds: true, mixedPictures: true), "this game has something of everything")
        var lonely = GameMuseum()
        lonely.exhibits = [.picture: [one(.picture, whole("a.png"))], .sound: [one(.sound, whole("a.wav"))]]
        check(Remix(mixedSounds: true, mixedPictures: true).fitting(lonely).isNothing && Remix(mixedSounds: true, mixedPictures: true, source: .library).fitting(lonely) == Remix(mixedSounds: true, mixedPictures: true, source: .library), "a single picture can't change places, but can be another game's")
        // Two that are nothing alike, and two of which only one can change.
        for (other, can) in [(one(.picture, whole("b.png"), 1000, tall: 100), false), (one(.picture, part(2, "texture", isFixed: true)), true)] {
            var two = GameMuseum()
            two.exhibits = [.picture: [one(.picture, whole("a.png")), other]]
            check(two.canMixPictures == can && Remix.shuffled((own.bundle, two), using: &random).isEmpty != can, "whether two pictures can change places: \(can)")
        }
        friend.exhibits[.picture] = [one(.picture, part(7, "texture", isFixed: true)), one(.picture, part(8, "texture", isFixed: true))]
        check(!friend.canMixPictures && zoo.canMixPictures && museum.canMixPictures, "nor can two that are fixed")
        // A switch that is on does something: what the game can't mix by itself comes from others, and "This game" says what is left.
        check(Remix().mixing(pictures: true, in: museum) == Remix(mixedPictures: true) && Remix().mixing(pictures: true, in: lonely) == Remix(mixedPictures: true, source: .library), "switched on, for a game that can do it and for one that can't")
        check(Remix(mixedPictures: true, source: .games(["a"])).mixing(sounds: true, in: lonely).source == .games(["a"]) && Remix(mixedPictures: true, source: .library).mixing(pictures: false, in: lonely) == Remix(source: .library), "a choice that was made stays")
        var half = lonely
        half.exhibits[.sound] = [one(.sound, whole("a.wav"), seconds: 1), one(.sound, whole("b.wav"), seconds: 1)]
        let both = Remix(look: .night, mixedSounds: true).mixing(pictures: true, in: half)
        check(both == Remix(look: .night, mixedSounds: true, mixedPictures: true, source: .library) && both.withItsOwn(half) == Remix(look: .night, mixedSounds: true) && !both.withItsOwn(lonely).isMixed, "one of the two is left with the game's own")
        for remix in [Remix().mixing(pictures: true, in: lonely), both, both.withItsOwn(half)] { check([lonely, half].contains { remix.fitting($0) == remix }, "what the switches say is what is made") }
        let taken = Remix(look: .comic, mixedPictures: true, source: .games(["a", "b"]))
        check(taken.from(["b", "c"]) == Remix(look: .comic, mixedPictures: true, source: .games(["b"])) && taken.from(["c"]).source == .games([]) && Remix(source: .library).from(["c"]).source == .library, "games that are gone since")
        check(taken.from([]) == Remix(look: .comic, mixedPictures: true) && Remix(source: .library).from([]).source == .thisGame, "the only game left has itself to take from")
        let list = try JSONEncoder().encode([Remix(look: .comic, mixedPictures: true, source: .games(["a", "b"])), Remix(source: .library)])
        check(try JSONDecoder().decode([Remix].self, from: list) == [Remix(look: .comic, mixedPictures: true, source: .games(["a", "b"])), Remix(source: .library)], "it is written down and read again")
        check(try JSONDecoder().decode(Remix.self, from: Data(#"{"look":"night","mixedSounds":true}"#.utf8)) == Remix(look: .night, mixedSounds: true), "also one from an older version")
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
            let mixed = Dictionary(uniqueKeysWithValues: Remix.mixed(museum, using: &random).map { ($0.key.path, $0.value.path) })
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

        var music = GameMuseum()
        music.exhibits = [.song: [one(.song, "only.caf"), one(.song, "LOUD.WAV")]]
        let hands = Workshop.Hands(paint: { _, _, _, _ in nil }, sound: { _, place, loan in
            .file(Data("\(loan.place.fileKind) to \(place.fileKind)".utf8))
        })
        try workshop.remix(Remix(mixedSounds: true, focused: true), of: music, with: hands) { _ in true }
        check(played("only.caf") == "wav to caf" && played("LOUD.WAV") == "caf to wav", "convert even within the same game")
        try workshop.remix(Remix(), of: music, with: hands) { _ in true }

        // A change of the player's own first.
        try workshop.changing([.init(path: "a.png", bytes: 1)]) { _, _ in Data("mine".utf8) }
        try workshop.remixing(Remix(look: .night), of: museum, convert: convert) { _ in true }
        check(played("b.png") == "night b" && played("b@2x.png") == "night B" && played("figures.png") == "night f" && played("zoo.png") == "night z" && played("packed.pvr") == "p" && played("s1.wav") == "sound 1", "night falls on every picture that can be written")
        check(played("a.png") == "mine" && store.mods.map(\.info.name) == ["Remix: Night", "My mod"], "the player's own pictures stay on top")
        try workshop.remixing(Remix(look: nil, mixedSounds: true), of: museum, convert: convert) { _ in true }
        check(played("b.png") == "b" && played("s1.wav") != "sound 1" && played("only.caf") == "only" && store.mods.map(\.info.name) == ["Remix: Mixed-up sounds", "My mod"], "another remix takes the place of the first")
        try workshop.remixing(Remix(look: .comic, mixedSounds: true), of: museum, convert: convert) { _ in true }
        check(played("b.png") == "comic b" && played("song1.mp3") == "song 2" && store.mods[0].remix == Remix(look: .comic, mixedSounds: true), "both at once")

        try workshop.undoing([.init(path: "a.png", bytes: 1)]) { _, _, _ in nil }
        check(played("a.png") == "comic a" && store.mods.count == 1, "the player's own picture goes, the remix stays")
        try workshop.changing([.init(path: "a.png", bytes: 1)]) { _, _ in Data("mine".utf8) }
        check(played("a.png") == "mine" && store.mods.map(\.info.name) == ["Remix: Comic, Mixed-up sounds", "My mod"], "one that comes later is on top, too")

        let before = store.mods
        // The last word comes when everything is made, just before the list names it.
        final class Asked: @unchecked Sendable { var done = 0, isMade = false }
        let asked = Asked(), games = store.folder.appendingPathComponent("games")
        try workshop.remixing(Remix(look: .night), of: museum, convert: convert) {
            guard $0 == 1 else { return true }
            asked.done += 1
            asked.isMade = ((try? fm.all.contentsOfDirectory(at: games, includingPropertiesForKeys: nil)) ?? []).contains {
                fm.text($0.appendingPathComponent("Game.app/zoo.png")) == "night z" && fm.text($0.appendingPathComponent("Game.app/a.png")) == "mine"
            }
            return true
        }
        check(asked.done > 2 && asked.isMade && played("b.png") == "night b", "it asks to the end whether to go on")
        try workshop.remixing(before[0].remix!, of: museum, convert: convert) { _ in true }
        let same = store.mods, copy = store.launch?.bundle
        for stop in 1...asked.done {
            let now = Asked()
            do {
                try workshop.remixing(Remix(look: .night), of: museum, convert: convert) { if $0 == 1 { now.done += 1 }; return now.done < stop }
                check(false, "stopped at \(stop)")
            } catch { check(error is CancellationError && store.mods == same && store.launch?.bundle == copy && played("b.png") == "comic b", "stopped at \(stop) of \(asked.done), the earlier remix stays") }
        }
        check(ModStore.files(in: store.folder.appendingPathComponent("packages")) == ModStore.files(in: store.folder.appendingPathComponent("packages")).filter { path in store.mods.contains { path.hasPrefix($0.id) } }
            && (try? fm.all.contentsOfDirectory(atPath: games.path).count) == 1, "and nothing of the others")
        do { try workshop.remixing(Remix(look: .grey), of: museum, convert: convert) { $0 < 0.5 }; check(false, "stopped") } catch { check(error is CancellationError && store.mods == same && played("b.png") == "comic b", "stopped halfway, the earlier remix stays") }
        do { try workshop.remixing(Remix(look: .grey), of: museum, convert: convert) { $0 < 1 }; check(false, "stopped late") } catch { check(error is CancellationError && store.mods == same, "stopped at its last picture, too") }
        do { try workshop.remixing(Remix(look: nil, mixedSounds: true), of: museum, convert: convert) { _ in false }; check(false, "stopped sounds") } catch { check(error is CancellationError && store.mods == same, "and while sounds are mixed") }
        do { try workshop.remixing(Remix(look: .grey), of: GameMuseum(), convert: convert) { _ in true }; check(false, "nothing") } catch { check(error as? WorkshopError == .nothingToRemix && store.mods == same, "a game without pictures") }
        var lonely = GameMuseum()
        lonely.exhibits = [.sound: [one(.sound, "only.caf")]]
        do { try workshop.remixing(Remix(look: nil, mixedSounds: true), of: lonely, convert: convert) { _ in true }; check(false, "one sound") } catch { check(error as? WorkshopError == .nothingToRemix && store.mods == same, "a game with one sound") }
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

        try workshop.remixing(Remix(), of: museum, convert: convert) { _ in true }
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

        try workshop.changing([sky], make: put("photo"))
        check(shares(), "a picture of the player's own")
        try workshop.changing([red], make: put("me,blue"))
        check(refuses() && store.mods[0].gamesOwn == ["sheet.png": [""]], "a figure on the game's sheet")
        try workshop.changing([red], make: put("us,blue"))
        check(refuses(), "changed once more, the others are still the game's")
        try workshop.changing([sheet], make: put("me,you"))
        check(shares(), "a whole sheet of the player's own")
        try workshop.changing([red], make: put("us,you"))
        check(shares(), "and a figure on that one")
        try workshop.undoing([red]) { _, _, _ in Data("red,you".utf8) }
        check(refuses(), "the game's figure is back on it")
        try workshop.changing([blue], make: put("red,I"))
        check(refuses(), "and stays there when another one is changed")
        try workshop.undoing([blue]) { _, _, _ in Data("red,blue".utf8) }
        try workshop.changing([red], make: put("me,blue"))
        check(refuses(), "of two that are back, one is new again")
        try workshop.changing([blue], make: put("me,you"))
        check(shares(), "with both of them nothing on it is the game's")
        try workshop.undoing([red]) { _, _, _ in Data("red,you".utf8) }
        try workshop.undoing([sheet]) { _, _, _ in nil }
        check(shares() && store.mods[0].gamesOwn == nil, "the sheet isn't in it any more")
        try workshop.changing([a], isGames: true, make: put("b"))
        check(refuses(), "another sound of the game")
        try workshop.changing([a], make: put("moo"))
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
        try workshop.undoing([red, sheet]) { _, _, _ in nil }
        check(store.mods[0] == idle, "nothing to undo, nothing changed")
        let zip = try store.share(store.mods[0], as: "Old", into: top)
        let new = try game(top.appendingPathComponent("new"), files.merging(["Info.plist": about("2.0")]) { $1 }), old = try game(top.appendingPathComponent("old"), files)
        check(failure { _ = try new.add(zip) } as? ModError == .wrongVersion("1.0") && failure { _ = try old.add(zip) } == nil, "it says the version that it was made with")
        try workshop.changing([sky], make: put("photo 2"))
        let later = try store.share(store.mods[0], as: "New", into: top)
        check(failure { _ = try new.add(later) } == nil && failure { _ = try old.add(later) } as? ModError == .wrongVersion("2.0"), "and changed with the new one, it is for that")

        try workshop.changing([red], make: put("me,blue"))
        check(failure { try workshop.undoing([blue]) { _, _, _ in nil } } == nil && workshop.changes.has(red), "a figure that is the game's already, on a sheet with another change")

        // A game that doesn't say its version.
        try Data(about("").utf8).write(to: store.bundle.appendingPathComponent("Info.plist"))
        try store.rebuild()
        try workshop.undoing([sheet]) { _, _, _ in nil }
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
        try workshop.changing([red], make: put("cat,blue"))
        try workshop.changing([sky], make: put("my sky"))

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
        try workshop.changing([sea], make: put("my sea"))
        check(played("sea.png") == "my sea" && played("sky.png") == "my sky" && played("sheet.png") == "green,red,blue", "with the next change, the mod is one for the new version")
        check(store.mods[0].madeWith == "1.1" && store.mods[0].files == 2 && store.mods[0].changes?.keys.sorted() == ["sea.png", "sky.png"] && store.mods[0].isOwnWork, "without the old sheet, which has the game's art on it")
        try workshop.changing([red], make: { file, _ in Data(fm.text(file)!.replacingOccurrences(of: "red", with: "dog").utf8) })
        check(played("sheet.png") == "green,dog,blue", "a new figure goes on the new sheet")
        try install(["Info.plist": about("1.2")])
        try fm.all.removeItem(at: store.bundle.appendingPathComponent("sea.png"))
        try store.rebuild()
        check(played("sea.png") == nil && played("sheet.png") == "green,dog,blue", "a picture that the game doesn't have any more doesn't come back")

        // A sheet that was all the player's own gets a figure of the game back: from now on it is one for this version.
        try install(["Info.plist": about("2.0"), "sheet.png": "red,blue"])
        try workshop.changing([Exhibit.Place(path: "sheet.png", bytes: 8)], make: put("cat,dog"))
        try install(["Info.plist": about("2.1"), "sheet.png": "pink,blue"])
        try workshop.undoing([red]) { mine, games, _ in Data((fm.text(games)!.prefix(4) + fm.text(mine)!.dropFirst(3)).utf8) }
        check(played("sheet.png") == "pink,dog", "a figure of the new version is back on the player's sheet")
        // While it has such a figure, it stays known as that version's, also when the game's files were edited meanwhile.
        try install(["sheet.png": "edited by hand"])
        try workshop.changing([Exhibit.Place(path: "sheet.png", figure: Figure(name: "blue", x: 9, y: 0, width: 9, height: 9), bytes: 8)], make: put("pink,fox"))
        try install(["Info.plist": about("2.2"), "sheet.png": "pink,blue"])
        try store.rebuild()
        check(played("sheet.png") == "pink,fox" && workshop.changes.has(Exhibit.Place(path: "sheet.png", bytes: 8)), "and stays there with the next version, which has the same sheet")

        // A remix is all of the game's art, and made again in a moment.
        var museum = GameMuseum()
        museum.exhibits = [.picture: [Exhibit(kind: .picture, title: "sky", places: [sky])]]
        let convert: @Sendable (URL, Remix.Look) -> Data? = { url, look in Data("\(look.rawValue) \(fm.text(url)!)".utf8) }
        try store.remove(store.mods[0])
        try workshop.remixing(Remix(look: .night), of: museum, convert: convert) { _ in true }
        try install(["Info.plist": about("1.3"), "sky.png": "blue sky"])
        do { try store.rebuild(); check(false, "an old remix") } catch { check(error as? ModError == .oldRemix("Remix: Night") && store.launch == nil, "a remix of an old version says so, and the game starts without it") }
        try workshop.remixing(Remix(look: .night), of: museum, convert: convert) { _ in true }
        check(played("sky.png") == "night blue sky" && store.mods.count == 1, "made again, it fits")
    }

    /// What an app that was closed in the middle of a change left behind.
    static func leftovers(_ top: URL) throws {
        let store = try game(top, ["Info.plist": about("1.0"), "sky.png": "sky"]), workshop = Workshop(store: store), sky = Exhibit.Place(path: "sky.png", bytes: 3)
        let packages = store.folder.appendingPathComponent("packages"), list = store.folder.appendingPathComponent("list.json")
        func there() -> [String] { ((try? fm.all.contentsOfDirectory(atPath: packages.path)) ?? []).sorted() }
        try workshop.changing([sky]) { _, _ in Data("me".utf8) }
        let stray = packages.appendingPathComponent("stray")
        try fm.all.createDirectory(at: stray, withIntermediateDirectories: true)
        try Data("a photo".utf8).write(to: stray.appendingPathComponent("sky.png"))
        let half = store.folder.appendingPathComponent(".making")
        try fm.all.createDirectory(at: half.appendingPathComponent("x"), withIntermediateDirectories: true)
        store.removeOldCopies()
        check(there() == [store.mods[0].id], "a photo that no list names is deleted when a game starts")
        check(!fm.all.fileExists(atPath: half.path), "and what was still being put together")
        try workshop.changing([sky]) { _, _ in store.removeOldCopies(); return Data("me".utf8) }
        check(fm.text(store.package(store.mods[0]).appendingPathComponent("sky.png")) == "me", "but not while it is")

        let kept = try Data(contentsOf: list)
        try Data("{".utf8).write(to: list)
        store.removeOldCopies()
        check(there().count == 1, "but nothing is while the list can't be read")
        do { try workshop.changing([sky]) { _, _ in Data("you".utf8) }; check(false, "a list that can't be read") } catch { check(there().count == 1 && fm.text(list) == "{", "and nothing is changed") }
        try kept.write(to: list)

        // Mods arrive while games start.
        let zip = try store.share(store.mods[0], as: "One", into: top)
        final class Done: @unchecked Sendable { let lock = NSLock(); var isDone = false; var all: Bool { get { lock.withLock { isDone } } set { lock.withLock { isDone = newValue } } } }
        let done = Done(), group = DispatchGroup()
        DispatchQueue.global().async(group: group) { while !done.all { store.removeOldCopies() } }
        for n in 1...30 {
            if n.isMultiple(of: 2) { _ = try store.add(zip) } else { try workshop.changing([sky]) { _, _ in Data("me \(n)".utf8) } }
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
