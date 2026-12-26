import Foundation

/// "Enhance for me": how smooth a game ran, and which picture the player ends up with. Every way through it is walked.
@main
struct EnhanceTests {
    nonisolated(unsafe) static var checks = 0
    static func check(_ condition: Bool, _ message: String) {
        checks += 1
        if !condition { print("FAILED: \(message)"); exit(1) }
    }

    static func meter(_ frames: [Int], start: Int = PictureMeter.settle) -> PictureMeter {
        var meter = PictureMeter()
        for _ in 0..<start { meter.add(frames: 1, isPlaying: true) }
        for one in frames { meter.add(frames: one, isPlaying: true) }
        return meter
    }
    static func steady(_ frames: Int, _ seconds: Int = 60) -> PictureMeter { meter(Array(repeating: frames, count: seconds)) }

    static func main() {
        meters()
        ways()
        every()
        meanwhile()
        kept()
        print("enhance: \(checks) checks passed")
    }

    static func meters() {
        check(PictureMeter().score == 0 && !PictureMeter().hasEnough, "nothing yet")
        check(steady(60).score == 1 && steady(30).score == 1 && steady(64).score == 1, "games made for 60 and for 30 are smooth at that")
        check(abs(steady(45).score - 0.75) < 0.001, "45 is what is left of 60")
        check(abs(steady(24).score - 0.8) < 0.001, "24 is what is left of 30")
        check(steady(60, 39).hasEnough == false && steady(60, 40).hasEnough, "forty seconds")
        check(meter(Array(repeating: 60, count: 45) + Array(repeating: 30, count: 15)).score < 0.9, "a quarter of the time at half the speed is noticed")
        check(meter(Array(repeating: 60, count: 57) + [5, 5, 5]).score > 0.9, "three rough seconds are not")
        // One second at 60 on a menu doesn't make a 30-pictures game slow.
        check(meter([60, 60] + Array(repeating: 30, count: 58)).score == 1, "a quick menu in a slower game")

        var one = PictureMeter()
        for _ in 0..<PictureMeter.settle { one.add(frames: 3, isPlaying: true) }
        check(one.seconds.isEmpty, "the start doesn't count")
        one.add(frames: 0, isPlaying: true)
        check(one.seconds.isEmpty, "nor does a page that stands still")
        one.add(frames: 60, isPlaying: true)
        one.add(frames: 9, isPlaying: false)
        for _ in 0..<2 { one.add(frames: 9, isPlaying: true) }
        check(one.seconds == [60], "nor a pause and what comes right after it")
        one.add(frames: 58, isPlaying: true)
        check(one.seconds == [60, 58], "then it goes on")
        var early = PictureMeter()
        early.add(frames: 1, isPlaying: false)
        for _ in 0..<PictureMeter.settle { early.add(frames: 1, isPlaying: true) }
        check(early.seconds.isEmpty, "a pause at the start doesn't shorten it")
        check(meter([1] + Array(repeating: 60, count: 600)).seconds.count == 600 && meter([1] + Array(repeating: 60, count: 600)).score == 1, "the last ten minutes")
    }

    typealias Setup = Enhancement.Setup
    static func new(gpu: Bool = true, fill: Bool = true) -> Enhancement { Enhancement(before: Setup(), drawsWithGPU: gpu, canFill: fill) }
    static func after(_ one: inout Enhancement, _ frames: Int, _ answer: Enhancement.Answer) { one.played(steady(frames)); one.answer(answer) }

    static func ways() {
        var good = new()
        check(good.setup == Setup(scale: 3, fills: true, sharp: true) && good.isTrying && !good.asks, "the best comes first")
        good.played(steady(60, 20))
        check(!good.asks && good.isTrying, "a short visit doesn't count")
        good.answer(.right)
        check(good.isTrying, "an answer to nothing")
        good.played(steady(60))
        check(good.asks && good.isTrying, "then there is one question")
        good.answer(.right)
        check(good.ending == .best && good.setup.scale == 3 && !good.asks, "fast, and right: that is it")
        let done = good
        good.played(steady(10)); good.answer(.wrong); good.crashed()
        check(good == done, "nothing changes any more")

        var slow = new()
        after(&slow, 40, .right)
        check(slow.setup == Setup(scale: 2, fills: true, sharp: true) && slow.isTrying, "too slow: a little less")
        let once = slow
        slow.answer(.right)
        check(slow == once, "one answer to one question")
        after(&slow, 60, .right)
        check(slow.ending == .best && slow.setup.scale == 2, "smooth now")

        var slower = new()
        after(&slower, 36, .right); after(&slower, 42, .right)
        check(slower.setup == Setup(scale: 1, fills: true, sharp: true), "less again")
        after(&slower, 48, .right)
        check(slower.setup == Setup(scale: 1, fills: true, sharp: false) && slower.isTrying, "and the edges")
        after(&slower, 53, .right)
        check(slower.ending == .slowest && slower.setup == Setup(scale: 1, fills: true, sharp: false), "nothing is left to take back")

        var heavy = new()
        after(&heavy, 40, .right); after(&heavy, 41, .right)
        check(heavy.ending == .notThePicture && heavy.setup == Setup(scale: 3, fills: true, sharp: true), "less picture didn't help, so the player gets it back")
        var second = new()
        after(&second, 36, .right); after(&second, 42, .right); after(&second, 42, .right)
        check(second.ending == .notThePicture && second.setup.scale == 2, "it goes back one step, not all of them")

        // Less to draw, and only now the game shows that it was made for 60 pictures a second.
        var hidden = new()
        after(&hidden, 25, .right); after(&hidden, 45, .right)
        check(hidden.isTrying && hidden.setup == Setup(scale: 1, fills: true, sharp: true), "nearly twice as fast isn't \"no better\"")
        after(&hidden, 60, .right)
        check(hidden.ending == .best && hidden.setup.scale == 1, "and it goes on until it is smooth")
        var fallen = new()
        after(&fallen, 45, .right); after(&fallen, 30, .right)
        check(fallen.ending == .notThePicture && fallen.setup.scale == 3, "once it was seen above 30, an even 30 isn't smooth any more")

        var odd = new()
        after(&odd, 60, .wrong)
        check(odd.setup == Setup(scale: 3, fills: false, sharp: true) && odd.isTrying, "it looked wrong: the full screen is the first suspect")
        after(&odd, 60, .wrong)
        check(odd.setup == Setup(scale: 1, fills: false, sharp: true), "then the resolution, all of it")
        after(&odd, 60, .right)
        check(odd.ending == .best && odd.setup == Setup(scale: 1, fills: false, sharp: true), "the rest is right")
        var none = new()
        for _ in 0..<3 { after(&none, 60, .wrong) }
        check(none.ending == .original && none.setup == Setup(), "nothing suits it")

        var both = new()
        after(&both, 40, .right); after(&both, 40, .wrong)
        check(both.setup == Setup(scale: 2, fills: false, sharp: true) && both.isTrying, "slow first, then wrong")
        after(&both, 40, .right)
        check(both.setup.scale == 1 && both.isTrying, "how fast it was with a wrong picture doesn't count")

        var crash = new()
        crash.crashed()
        check(crash.setup.fills == false && crash.isTrying && !crash.asks, "a game that stopped needs no question")
        var late = new()
        late.played(steady(60)); late.crashed()
        check(!late.asks && late.setup.fills == false, "nor one about the visit before")

        check(new(gpu: false).setup == Setup(scale: 1, fills: true, sharp: false), "the software renderer has only the full screen")
        check(new(fill: false).setup == Setup(scale: 3, fills: false, sharp: true), "a game that is known to break on it")
        check(new(gpu: false, fill: false).ending == .best, "nothing to try at all")
    }

    /// Whatever is measured and answered, it ends, and never with more than the best.
    static func every() {
        var ends = 0, longest = 0
        func walk(_ one: Enhancement, _ depth: Int) {
            guard one.isTrying else { ends += 1; longest = max(longest, depth); return }
            check(depth < 9, "it comes to an end")
            for frames in [15, 38, 45, 60] {
                for answer in [Enhancement.Answer.right, .wrong] { var next = one; after(&next, frames, answer); check(next != one, "every answer leads on"); walk(next, depth + 1) }
            }
            var next = one; next.crashed(); walk(next, depth + 1)
        }
        for gpu in [true, false] { for fill in [true, false] { walk(new(gpu: gpu, fill: fill), 0) } }
        check(ends > 100 && longest <= 6, "after \(longest) visits at the most")
    }

    /// The player moved a switch while the game ran, or while the question was on the page.
    static func meanwhile() {
        let defaults = UserDefaults(suiteName: "meanwhile-\(UUID().uuidString)")!
        func now() -> Enhancement? {
            Enhancement.valid("g", now: Enhancement.current("g", higherResolution: defaults.bool(forKey: "higher"), fills: defaults.bool(forKey: "fills"), defaults: defaults), defaults: defaults)
        }
        let one = new()
        Enhancement.save(one, "g", defaults: defaults)
        check(now() == nil, "what doesn't fit the settings doesn't count")
        defaults.set(true, forKey: "higher"); defaults.set(true, forKey: "fills"); defaults.set(true, forKey: PlaySettings.key(.sharp2D, "g"))
        check(now() == one, "it does when it fits")

        let short = PictureMeter()
        check(one.ended(short, crashed: false, now: now()) == one, "a short visit leaves it as it was")
        let visited = one.ended(steady(40), crashed: false, now: now())!
        check(visited.asks && visited.setup == one.setup, "a visit brings the question")
        check(one.ended(steady(40), crashed: true, now: now())?.setup.fills == false, "a crash brings the next try")
        Enhancement.save(visited, "g", defaults: defaults)
        check(visited.answered(.right, now: now())?.setup.scale == 2, "an answer too")

        defaults.set(false, forKey: "higher")   // by hand
        for meter in [short, steady(40)] { for crashed in [false, true] {
            check(one.ended(meter, crashed: crashed, now: now()) == nil, "a visit that began before that changes nothing")
        } }
        check(visited.answered(.right, now: now()) == nil && visited.answered(.wrong, now: now()) == nil, "nor does an answer")
        defaults.set(true, forKey: "higher")
        Enhancement.save(nil, "g", defaults: defaults)
        check(one.ended(steady(40), crashed: false, now: now()) == nil && visited.answered(.right, now: now()) == nil, "nor after Undo")
        var done = new(); after(&done, 60, .right)
        check(done.ended(steady(20), crashed: true, now: done) == nil, "what is found stays")
    }

    static func kept() {
        let defaults = UserDefaults(suiteName: "enhance-\(UUID().uuidString)")!
        check(Enhancement.load("a", defaults: defaults) == nil, "nothing is kept")
        var one = Enhancement(before: Setup(scale: 2, fills: false, sharp: true), drawsWithGPU: true, canFill: true)
        after(&one, 40, .right); one.played(steady(50))
        Enhancement.save(one, "a", defaults: defaults)
        check(Enhancement.load("a", defaults: defaults) == one && Enhancement.load("b", defaults: defaults) == nil, "each game has its own, with the question")
        PlaySettings.forget("a", defaults: defaults)
        check(Enhancement.load("a", defaults: defaults) == nil, "gone with the game")
        Enhancement.save(one, "a", defaults: defaults); Enhancement.save(nil, "a", defaults: defaults)
        check(Enhancement.load("a", defaults: defaults) == nil, "or when the player takes it back")
        defaults.set(Data("no".utf8), forKey: PlaySettings.key(.enhance, "a"))
        check(Enhancement.load("a", defaults: defaults) == nil, "something unreadable is nothing")

        check(Enhancement.current("g", higherResolution: false, fills: true, defaults: defaults) == Setup(scale: 1, fills: true, sharp: false), "as it is now")
        check(Enhancement.current("g", higherResolution: true, fills: false, defaults: defaults).scale == 3, "Higher resolution is three times")
        defaults.set(2, forKey: PlaySettings.key(.scale, "g")); defaults.set(true, forKey: PlaySettings.key(.sharp2D, "g"))
        check(Enhancement.current("g", higherResolution: true, fills: false, defaults: defaults) == Setup(scale: 2, fills: false, sharp: true), "or twice")
        defaults.set(7, forKey: PlaySettings.key(.scale, "g"))
        check(PlaySettings.choice("g", defaults: defaults).scale == 3, "and nothing else")

        check(Setup().words == "the game\u{2019}s own picture" && Setup(scale: 2).words == "a sharper picture"
            && Setup(scale: 3, fills: true, sharp: true).words == "the sharpest picture, a full screen and crisp edges"
            && Setup(fills: true, sharp: true).words == "a full screen and crisp edges", "in words")
        check(one.detail.contains("question") && new().detail.contains("Just play"), "what the page says")
        var good = new(); after(&good, 60, .right)
        check(good.detail == "Runs smoothly with the sharpest picture, a full screen and crisp edges", good.detail)
    }
}
