import Foundation

// Chaos mode, the player's rules, "When this, then that" and worlds that connect: PlayEffect.swift and PlayRules.swift.

@main struct PlayRuleTests {
    nonisolated(unsafe) static var failed = 0, count = 0
    static func check(_ condition: Bool, _ message: String) {
        count += 1
        if !condition { failed += 1; print("FAILED: \(message)") }
    }

    static func main() throws {
        effects()
        chaos()
        moments()
        book()
        worlds()
        try files()
        print("\(count) checks, \(failed) failed")
        exit(failed == 0 ? 0 : 1)
    }

    static func effects() {
        var now = RunningEffects()
        check(now.all.isEmpty && now.speed == 1 && RunningEffects.pose(nil, at: 5) == RunningEffects.Pose(), "at first a game is as it is")
        now.start(.slow, for: 5)
        now.start(.pixels, for: 10)
        check(now.speed == 0.5 && now.now(.picture) == .pixels && now.now(.sound) == nil, "two of different kinds go together")
        now.start(.rainbow, for: 3)
        check(now.all.count == 2 && now.now(.picture) == .rainbow, "a second picture takes the place of the first")
        now.pass(3)
        check(now.now(.picture) == nil && now.speed == 0.5, "each ends by itself")
        now.start(.slow, for: 1)
        now.pass(1.5)
        check(now.speed == 0.5, "the same one again never ends sooner")
        now.pass(0.5)
        check(now.all.isEmpty, "and then the game is as it was")
        now.start(.fast, for: 0); now.start(.fast, for: .infinity); now.start(.fast, for: -1)
        check(now.all.isEmpty, "none that never ends")
        now.start(.upsideDown, for: 5)
        let over = RunningEffects.pose(now.now(.place), at: 0)
        check(over.turn == 180 && over.width == 1, "upside down")
        let shaken = (0..<400).map { RunningEffects.pose(.shaking, at: Double($0) / 60) }, worst = shaken.map { max(abs($0.x), abs($0.y), abs($0.turn) / 100) }.max()!
        check(worst > 0.002 && worst < 0.02, "an earthquake shakes a little, so that everything can still be touched")
        check((0..<400).map { RunningEffects.light(at: Double($0) / 7) }.allSatisfy { (0.1...0.9).contains($0.x) && (0.1...0.9).contains($0.y) }, "the light stays on the screen")
        now.stop()
        check(now == RunningEffects(), "stopped at once")
        check(Set(PlayEffect.allCases.map(\.title)).count == PlayEffect.allCases.count && PlayEffect.allCases.allSatisfy { !$0.symbol.isEmpty }, "each has its own name")
        check(PlayEffect.allCases.filter { $0.engineName != nil }.count == 14 && PlayEffect.slow.engineName == nil, "the engine does the pictures and the sounds")
    }

    static func chaos() {
        var chaos = ChaosMode(every: 15), random = SeededRandom(7)
        check(chaos.pass(100, using: &random) == nil, "off: nothing happens")
        check(ChaosMode(every: 7).every == 30, "only times that can be chosen")
        chaos.set(on: true)
        check(chaos.pass(2, using: &random) == nil && chaos.pass(1, using: &random) != nil, "the first one comes after three seconds")
        var all: [PlayEffect] = [], waited = 0
        for _ in 0..<(400 * 15) {
            waited += 1
            if let next = chaos.pass(1, using: &random) { if waited != 15 { check(false, "every 15 seconds, not \(waited)") }; waited = 0; all.append(next) }
        }
        check(all.count == 400 && Set(all) == Set(PlayEffect.allCases), "sooner or later everything comes")
        check(zip(all, all.dropFirst()).allSatisfy { $0.kind != $1.kind }, "never the same kind twice in a row")
        check((6..<all.count).allSatisfy { !all[($0 - 6)..<$0].contains(all[$0]) }, "and nothing that was there lately")
        chaos.set(every: 60)
        check(chaos.left <= 15, "a longer time counts from the next one on")
        chaos.set(on: false); chaos.set(on: true)
        check(chaos.left == ChaosMode.firstAfter, "on again: from the beginning")
        var one = SeededRandom(1), same = SeededRandom(1), other = SeededRandom(2)
        let first = one.next()
        check(first == same.next() && first != other.next() && first == 10_451_216_379_200_822_465, "the same seed gives the same numbers on every phone")
    }

    static func moments() {
        let low = PlayMoment.below(rule: 1, 20), rich = PlayMoment.reaches(rule: 1, 100)
        check(low.isMet(1, before: 25, after: 15) && low.isMet(1, before: 20, after: 19), "below: when it gets there")
        check(!low.isMet(1, before: 15, after: 10) && !low.isMet(1, before: 25, after: 20) && !low.isMet(2, before: 25, after: 15), "not while it is there, and not another number")
        check(rich.isMet(1, before: 99, after: 100) && !rich.isMet(1, before: 100, after: 101) && !rich.isMet(1, before: 101, after: 100), "reaches: only on the way up")
        check(PlayMoment.less(rule: 1).isMet(1, before: 2, after: 1) && !PlayMoment.less(rule: 1).isMet(1, before: 1, after: 1) && PlayMoment.more(rule: 1).isMet(1, before: 1, after: 2), "down and up")

        var watch = MomentWatch<String>([("low", low), ("hit", .less(rule: 1)), ("cup", .trophy), ("two", .minutes(2))])
        check(watch.changed(rule: 1, before: 30, after: 10) == ["low", "hit"], "one change can be several moments")
        check(watch.changed(rule: 1, before: 10, after: 5).isEmpty, "not again in the same second")
        _ = watch.pass(1)
        check(watch.changed(rule: 1, before: 5, after: 4) == ["hit"], "but in the next")
        check(watch.trophy() == ["cup"], "a trophy")
        var minutes: [Int] = []
        for second in 2...600 where watch.pass(1) == ["two"] { minutes.append(second) }
        check(minutes == [120, 240, 360, 480, 600], "every two minutes, not \(minutes)")
        var tenths = MomentWatch<Int>([(1, .minutes(1))]), met = 0
        for _ in 0..<3000 { met += tenths.pass(0.1).count }
        check(met == 5, "also in small steps, not \(met)")
    }

    static let line = GameRule.Line(program: "Game", line: 4097, code: "00ff00ff00ff00ff", skip: 0, size: 4, fraction: false, scale: 1, most: 12)

    static func book() {
        var book = PlayBook()
        check(book.isEmpty, "at first there is nothing")
        let health = book.add(line, name: "Health", way: .down, does: .times(0.5)), coins = book.add(line, name: "Coins", way: .up, does: .nothing)
        check(health == 1 && coins == 2, "each rule has its number")
        check(book.rules.map(\.text) == ["Health goes down half as much", "Coins goes up as the game wants"], "and says what it does")
        check(GameRule(id: 1, name: "Ammo", line: line, does: .times(0)).text == "Ammo never goes down" && GameRule(id: 1, name: "Damage", line: line, way: .both, does: .exactly(12.5)).text == "Damage changes by 12.5 each time", "in words")
        let all = book.rules[0].dictionary
        check(all["does"] as? Int == 1 && all["amount"] as? Double == 0.5 && all["way"] as? Int == -1 && all["line"] as? Int == 4097 && all["code"] as? String == line.code, "for the engine")
        book.rules[0].isOn = false
        check(book.rules[0].dictionary["does"] as? Int == 0, "switched off it only watches")
        check(GameRule.Line(["program": "Game", "line": NSNumber(value: 4097), "code": line.code, "skip": NSNumber(value: 0), "size": NSNumber(value: 4), "fraction": NSNumber(value: false),
                             "scale": NSNumber(value: 1.0), "most": NSNumber(value: 12.0)]) == line && GameRule.Line(["program": "Game"]) == nil, "from the engine")
        book.happenings = [Happening(when: .below(rule: health, 20), then: [.effect(.slow, seconds: 5), .say("Oh no!")]), Happening(when: .trophy, then: [.give(rule: health, 50)]),
                           Happening(when: .trophy, then: [.give(rule: health, 5), .buzz])]
        check(book.happenings[0].text(book.rules) == "When Health drops below 20: slow motion for 5 seconds, say \u{201C}Oh no!\u{201D}", "a rule of the player's in words: \(book.happenings[0].text(book.rules))")
        check(book.happenings[1].text(book.rules) == "When I earn a trophy: +50 Health", "with a gift")
        let copy = try? JSONDecoder().decode(PlayBook.self, from: JSONEncoder().encode(book))
        check(copy == book, "all of it can be kept")
        book.remove(rule: health)
        check(book.rules.map(\.id) == [coins] && book.happenings.map(\.then) == [[.buzz]], "a rule goes with whatever needs it")
        check(book.add(line, name: "New", way: .both, does: .nothing) == 3, "a number is never given twice")
    }

    static func worlds() {
        var map = WorldMap()
        let link = WorldLink(from: "birds", when: .trophy, to: "surfers", reward: .give(rule: 1, 100)), fun = WorldLink(from: "birds", when: .minutes(5), to: "goat", reward: .effect(.rainbow, seconds: 20))
        map.links = [link, fun]
        map.send(link); map.send(link); map.send(fun)
        check(map.parcels.count == 2 && map.waiting(for: "surfers").map(\.count) == [2] && map.waiting(for: "birds").isEmpty, "more of the same is one parcel")
        map.opened(Set(map.waiting(for: "surfers").map(\.id)))
        check(map.waiting(for: "surfers").isEmpty && map.waiting(for: "goat").count == 1, "opened, and gone")
        for _ in 0..<2000 { map.send(link) }
        check(map.waiting(for: "surfers")[0].count == WorldMap.mostOfOne, "not without an end")
        map.forget(game: "surfers", rule: 2)
        check(map.links.count == 2, "another rule stays")
        map.forget(game: "surfers", rule: 1)
        check(map.links == [fun] && map.parcels.map(\.to) == ["goat"], "without its rule a link is gone, and what was on its way")
        map.forget(game: "goat")
        check(map.links.isEmpty && map.parcels.isEmpty, "and without its game")
    }

    static func files() throws {
        let folder = FileManager.default.temporaryDirectory.appending(path: "hvm-play-rules-\(UUID().uuidString)", directoryHint: .isDirectory)
        defer { try? FileManager.default.removeItem(at: folder) }
        let store = PlayRuleStore(folder: folder)
        check(store.book("com.a.game").isEmpty && store.worlds() == WorldMap(), "nothing there is nothing set up")
        try store.save(PlayBook(), "com.a.game")
        check(!FileManager.default.fileExists(atPath: folder.path), "and leaves no file")
        var book = PlayBook()
        _ = book.add(line, name: "Health", way: .down, does: .times(0))
        try store.save(book, "com.a.game")
        try store.save(book, "../../evil/game")
        check(store.book("com.a.game") == book && store.book("../../evil/game") == book && store.book("com.b.game").isEmpty, "kept for each game")
        check((try FileManager.default.contentsOfDirectory(atPath: folder.path)).count == 2, "and never outside of the folder")
        let names = ["com.a.game+demo", "com.a.game_demo", "com.a.game%2bdemo", ".com.a", "com.a", "com.\u{e9}", "com.e\u{301}", "com.\u{1}a", "com.\u{1a}"].map { store.things($0).lastPathComponent }
        check(Set(names).count == names.count && names.allSatisfy { !$0.contains("/") && !$0.hasPrefix(".") && $0.utf8.allSatisfy { $0 < 128 } }, "and no two games share their rules")
        var map = WorldMap()
        map.links = [WorldLink(from: "com.a.game", when: .trophy, to: "x", reward: .effect(.small, seconds: 5))]
        try store.save(map)
        check(store.worlds() == map, "worlds are kept")
        try FileManager.default.createDirectory(at: store.sounds("com.a.game"), withIntermediateDirectories: true)
        store.forget("com.a.game")
        check(store.book("com.a.game").isEmpty && store.worlds().links.isEmpty && !FileManager.default.fileExists(atPath: store.things("com.a.game").path) && !store.book("../../evil/game").isEmpty, "a deleted game leaves nothing behind")
        try Data("not json".utf8).write(to: folder.appending(path: "com.a.game.json"))
        check(store.book("com.a.game").isEmpty, "a broken file is none")
    }
}
