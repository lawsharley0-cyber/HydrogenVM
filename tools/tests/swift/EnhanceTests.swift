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
        whatWasKnown()
        offers()
        every()
        meanwhile()
        kept()
        interrupted()
        firstVersion()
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
    typealias Question = Enhancement.Question
    static func new(before: Setup = Setup(), gpu: Bool = true, unlock: Bool = false, fill: Bool = false, known: Enhancement.Known? = nil) -> Enhancement {
        Enhancement(before: before, drawsWithGPU: gpu, canUnlock: unlock, canFill: fill, known: known)
    }
    static func after(_ one: inout Enhancement, _ frames: Int, _ answer: Enhancement.Answer? = nil, drawn: Int = 3) {
        one.played(steady(frames), drawn: drawn)
        if let answer { one.answer(answer) }
    }

    static func ways() {
        var good = new()
        check(good.setup == Setup(scale: 3, sharp: true) && good.isTrying && good.question == nil, "the best picture comes first, and nothing that changes how the game plays")
        good.played(steady(60, 20))
        check(good.question == nil && good.isTrying, "a short visit doesn't count")
        good.answer(.right)
        check(good.isTrying, "an answer to nothing")
        good.played(steady(60))
        check(good.question == .looksRight && good.isTrying, "then there is one question")
        good.played(steady(20))
        check(good.question == .looksRight && good.setup.scale == 3, "it waits for its answer")
        good.answer(.right)
        check(good.ending == .best && good.setup.scale == 3 && good.question == nil, "fast, and right: that is it")
        let done = good
        good.played(steady(10)); good.answer(.wrong); good.crashed()
        check(good == done, "nothing changes any more")

        // Goat Simulator: three times the resolution brought it from 60 to 20.
        var slow = new()
        after(&slow, 40)
        check(slow.setup == Setup(scale: 2, sharp: true) && slow.question == nil && slow.isTrying, "too slow: a little less the next time, without a question")
        after(&slow, 60, .right)
        check(slow.ending == .best && slow.setup.scale == 2, "smooth now")
        var limited = new()
        after(&limited, 20, drawn: 2)
        check(limited.setup.scale == 1 && limited.isTrying, "it was drawn in twice its size at most, so less than that is once")

        var slower = new()
        after(&slower, 36); after(&slower, 42)
        check(slower.setup == Setup(scale: 1, sharp: true), "less again")
        after(&slower, 48)
        check(slower.setup == Setup() && slower.isTrying, "and the edges")
        after(&slower, 53)
        check(slower.question == .looksRight && slower.isTrying, "nothing is left to take back, so it asks")
        slower.answer(.right)
        check(slower.ending == .slowest && slower.setup == Setup(), "as it was")

        var heavy = new()
        after(&heavy, 40); after(&heavy, 41)
        check(heavy.question == .looksRight && heavy.setup.scale == 2, "less picture didn't help")
        heavy.answer(.right)
        check(heavy.ending == .notThePicture && heavy.setup == Setup(scale: 3, sharp: true), "so the player gets it back")
        var second = new()
        after(&second, 36); after(&second, 42); after(&second, 42, .right)
        check(second.ending == .notThePicture && second.setup.scale == 2, "it goes back one step, not all of them")

        // Less to draw, and only now the game shows that it was made for 60 pictures a second.
        var hidden = new()
        after(&hidden, 25); after(&hidden, 45)
        check(hidden.isTrying && hidden.setup == Setup(scale: 1, sharp: true), "nearly twice as fast isn't \"no better\"")
        after(&hidden, 60, .right)
        check(hidden.ending == .best && hidden.setup.scale == 1, "and it goes on until it is smooth")
        var fallen = new()
        after(&fallen, 45); after(&fallen, 30, .right)
        check(fallen.ending == .notThePicture && fallen.setup.scale == 3, "once it was seen above 30, an even 30 isn't smooth any more")

        var odd = new()
        after(&odd, 60, .wrong)
        check(odd.setup == Setup(scale: 1, sharp: true) && odd.isTrying && odd.question == nil, "it looked wrong: the resolution is the first suspect, all of it")
        after(&odd, 60, .right)
        check(odd.ending == .best && odd.setup == Setup(scale: 1, sharp: true), "the rest is right")
        var none = new()
        for _ in 0..<2 { after(&none, 60, .wrong) }
        check(none.ending == .original && none.setup == Setup(), "nothing suits it")
        var both = new()
        after(&both, 40); after(&both, 60, .wrong)
        check(both.setup == Setup(scale: 1, sharp: true) && both.isTrying, "slow first, then wrong")
        after(&both, 40)
        check(both.setup == Setup() && both.isTrying, "how fast it was with a wrong picture doesn't count")

        var crash = new()
        crash.crashed()
        check(crash.setup.scale == 1 && crash.isTrying && crash.question == nil, "a game that stopped needs no question")
        var late = new()
        late.played(steady(60)); late.crashed()
        check(late.question == nil && late.setup.scale == 1, "nor one about the visit before")

        check(new(gpu: false).ending == .best, "the software renderer has no other picture: nothing to try at all")
        let own = Setup(scale: 1, fills: true, sharp: false)
        check(new(before: own).setup == Setup(scale: 3, fills: true, sharp: true), "what the player chose by hand stays")
        var takenBack = new(before: own)
        for _ in 0..<2 { after(&takenBack, 60, .wrong) }
        check(takenBack.setup == own && takenBack.ending == .original, "also when nothing else suits the game")
    }

    static func whatWasKnown() {
        func known(_ frames: Int, _ setup: Setup = Setup()) -> Enhancement.Known { .init(setup: setup, speed: steady(frames).speed, isFast: steady(frames).isFast) }
        var same = new(known: known(40))
        after(&same, 40, .right)
        check(same.ending == .notThePicture && same.setup.scale == 3, "it was no faster before, so the picture isn't what slows it down")
        var worse = new(known: known(60))
        after(&worse, 30)
        check(worse.setup.scale == 2 && worse.isTrying, "an even 30 is slow for a game that had 60")
        var other = new(known: known(60, Setup(sharp: true)))
        after(&other, 30)
        check(other.question == .looksRight, "with other settings it says nothing")

        let defaults = UserDefaults(suiteName: "known-\(UUID().uuidString)")!
        Enhancement.note(steady(60, 20), with: Setup(), "g", defaults: defaults)
        check(Enhancement.known("g", defaults: defaults) == nil, "a short visit isn't noted")
        Enhancement.note(steady(40), with: Setup(), "g", defaults: defaults)
        check(Enhancement.known("g", defaults: defaults) == known(40), "a longer one is")
        PlaySettings.forget("g", defaults: defaults)
        check(Enhancement.known("g", defaults: defaults) == nil, "gone with the game")
    }

    /// 60 pictures a second and the full screen are only offered, and each has to prove itself.
    static func offers() {
        var one = new(unlock: true, fill: true)
        after(&one, 30, .right)
        check(one.question == .offer(.smoother) && one.setup == Setup(scale: 3, sharp: true) && one.isTrying, "a game that holds itself at 30 may try 60")
        let offered = one
        one.played(steady(30)); one.crashed()
        check(one == offered, "until the player has decided, nothing changes")
        one.answer(.right)
        check(one.setup == Setup(scale: 3, sharp: true, unlocked: true) && one.question == nil, "yes: with the same picture first")
        after(&one, 60)
        check(one.question == .result(.smoother), "was it the right speed?")
        one.answer(.right)
        check(one.question == .offer(.fuller) && one.setup.unlocked, "it stays, and there is one more")
        one.answer(.right); after(&one, 60)
        check(one.question == .result(.fuller) && one.setup.fills, "was every button there?")
        one.answer(.wrong)
        check(one.ending == .best && one.setup == Setup(scale: 3, sharp: true, unlocked: true), "no: only that goes back")

        var fast = new(unlock: true, fill: true)
        after(&fast, 60, .right)
        check(fast.question == .offer(.fuller), "a game that has 60 is offered none")
        fast.answer(.wrong)
        check(fast.ending == .best && !fast.setup.fills && fast.tooMuch == nil, "no, thanks")

        var heavy = new(unlock: true)
        after(&heavy, 30, .right); heavy.answer(.right); after(&heavy, 40)
        check(heavy.setup == Setup(scale: 1, sharp: true, unlocked: true) && heavy.isTrying, "for 60 the picture may be a little smaller")
        let small = heavy
        after(&heavy, 45, .right)
        check(heavy.ending == .best && heavy.setup.unlocked, "45 are still more than 30")
        heavy = small
        after(&heavy, 35)
        check(heavy.ending == .best && heavy.setup == Setup(scale: 3, sharp: true) && heavy.tooMuch == .smoother, "35 aren't worth it: everything as it was")
        check(heavy.detail.hasSuffix("60 pictures a second were too much for it"), heavy.detail)
        var tooFast = new(unlock: true)
        after(&tooFast, 30, .right); tooFast.answer(.right); after(&tooFast, 60, .wrong)
        check(tooFast.ending == .best && tooFast.setup == Setup(scale: 3, sharp: true), "a game that then plays too fast gets its 30 back")

        // Who has unlocked it by hand had speed in mind.
        let unlocked = Setup(unlocked: true)
        var speed = new(before: unlocked, unlock: true)
        check(speed.setup == Setup(sharp: true, unlocked: true), "so the picture starts small")
        after(&speed, 28)
        check(speed.setup == unlocked && speed.isTrying, "and 28 aren't smooth there")
        speed = new(before: unlocked, unlock: true)
        after(&speed, 60, .right)
        check(speed.question == .offer(.sharper), "with speed to spare there may be more")
        speed.answer(.right)
        check(speed.setup.scale == 3, "all of it")
        after(&speed, 20)
        check(speed.setup.scale == 2 && speed.isTrying, "then less")
        after(&speed, 38)
        check(speed.setup == Setup(sharp: true, unlocked: true) && speed.ending == .best && speed.tooMuch == .sharper, "and none, if it costs speed")

        var stopped = new(fill: true)
        after(&stopped, 60, .right); stopped.answer(.right); stopped.crashed()
        check(stopped.ending == .best && !stopped.setup.fills, "a crash is an answer too")
        // What it was with something that the player didn't like says nothing about the next one: 51 are too few after 55.
        var picky = new(before: unlocked, unlock: true, fill: true)
        after(&picky, 55, .right); picky.answer(.right); after(&picky, 53, .wrong)
        check(picky.question == .offer(.fuller) && picky.setup == Setup(sharp: true, unlocked: true), "sharper looked wrong, and there is one more")
        var broken = picky
        picky.answer(.right); after(&picky, 51)
        check(picky.ending == .best && picky.tooMuch == .fuller && !picky.setup.fills, "it has to be as good as what is kept")
        broken.answer(.right); after(&broken, 53)
        check(broken.question == .result(.fuller), "and 53 are")
        // A game that has settled for 45 isn't measured by 60 with the next one.
        var slowly = new(unlock: true, fill: true)
        after(&slowly, 30, .right); slowly.answer(.right); after(&slowly, 40); after(&slowly, 45, .right)
        slowly.answer(.right); after(&slowly, 44)
        check(slowly.question == .result(.fuller), "about as fast as before is fast enough")
        slowly.crashed()
        check(slowly.ending == .best && slowly.setup.unlocked && !slowly.setup.fills, "what was found before stays")
        check(new(gpu: false, fill: true).setup == Setup(), "without the graphics chip it only looks first")
    }

    /// Whatever is measured and answered, it ends, never with something that the player said no to.
    static func every() {
        var ends = 0, longest = 0
        func walk(_ one: Enhancement, _ visits: Int, _ refused: Set<String>) {
            guard one.isTrying else {
                ends += 1; longest = max(longest, visits)
                check(!(one.setup.unlocked && refused.contains("60")) && !(one.setup.fills && refused.contains("full")), "a no stays a no")
                return
            }
            check(visits < 14, "it comes to an end")
            if let question = one.question {
                for answer in [Enhancement.Answer.right, .wrong] {
                    var next = one; next.answer(answer)
                    check(next != one, "every answer leads on")
                    var refused = refused
                    if answer == .wrong {
                        if question == .offer(.smoother) || question == .result(.smoother) { refused.insert("60") }
                        if question == .offer(.fuller) || question == .result(.fuller) { refused.insert("full") }
                    }
                    walk(next, visits, refused)
                }
            } else {
                for frames in [15, 30, 45, 60] { var next = one; after(&next, frames); check(next != one, "every visit leads on"); walk(next, visits + 1, refused) }
                var next = one; next.crashed(); walk(next, visits + 1, refused)
            }
        }
        for gpu in [true, false] { for unlock in [true, false] { for fill in [true, false] { walk(new(gpu: gpu, unlock: unlock, fill: fill), 0, []) } } }
        walk(new(before: Setup(unlocked: true), unlock: true, fill: true), 0, [])
        check(ends > 100 && longest <= 8, "after \(longest) visits at the most")
    }

    /// The player moved a switch while the game ran, or while the question was on the page.
    static func meanwhile() {
        let defaults = UserDefaults(suiteName: "meanwhile-\(UUID().uuidString)")!
        func now() -> Enhancement? {
            Enhancement.valid("g", now: Enhancement.current("g", higherResolution: defaults.bool(forKey: "higher"), fills: defaults.bool(forKey: "fills"), unlocked: defaults.bool(forKey: "unlocked"), defaults: defaults), defaults: defaults)
        }
        let one = new()
        Enhancement.save(one, "g", defaults: defaults)
        check(now() == nil, "what doesn't fit the settings doesn't count")
        defaults.set(true, forKey: "higher"); defaults.set(true, forKey: PlaySettings.key(.sharp2D, "g"))
        check(now() == one, "it does when it fits")
        for key in ["fills", "unlocked"] { defaults.set(true, forKey: key); check(now() == nil, "\(key) by hand"); defaults.set(false, forKey: key) }

        let short = PictureMeter()
        check(one.ended(short, crashed: false, now: now()) == one, "a short visit leaves it as it was")
        let visited = one.ended(steady(60), crashed: false, now: now())!
        check(visited.question == .looksRight && visited.setup == one.setup, "a visit brings the question")
        check(one.ended(steady(40), crashed: false, now: now())?.setup.scale == 2 && one.ended(steady(40), drawn: 2, crashed: false, now: now())?.setup.scale == 1, "or the next try")
        check(one.ended(steady(40), crashed: true, now: now())?.setup.scale == 1, "and so does a crash")
        Enhancement.save(visited, "g", defaults: defaults)
        check(visited.answered(.right, now: now())?.ending == .best, "an answer too")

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
        var one = Enhancement(before: Setup(scale: 2, sharp: true), drawsWithGPU: true, canUnlock: true, canFill: true)
        after(&one, 30, .right); one.answer(.right); one.played(steady(60))
        Enhancement.save(one, "a", defaults: defaults)
        check(one.question == .result(.smoother) && Enhancement.load("a", defaults: defaults) == one && Enhancement.load("b", defaults: defaults) == nil, "each game has its own, with the question")
        PlaySettings.forget("a", defaults: defaults)
        check(Enhancement.load("a", defaults: defaults) == nil, "gone with the game")
        Enhancement.save(one, "a", defaults: defaults); Enhancement.save(nil, "a", defaults: defaults)
        check(Enhancement.load("a", defaults: defaults) == nil, "or when the player takes it back")
        defaults.set(Data("no".utf8), forKey: PlaySettings.key(.enhance, "a"))
        check(Enhancement.load("a", defaults: defaults) == nil, "something unreadable is nothing")

        func current(_ higher: Bool, _ fills: Bool, _ unlocked: Bool = false) -> Setup { Enhancement.current("g", higherResolution: higher, fills: fills, unlocked: unlocked, defaults: defaults) }
        check(current(false, true, true) == Setup(scale: 1, fills: true, sharp: false, unlocked: true), "as it is now")
        check(current(true, false).scale == 3, "Higher resolution is three times")
        defaults.set(2, forKey: PlaySettings.key(.scale, "g")); defaults.set(true, forKey: PlaySettings.key(.sharp2D, "g"))
        check(current(true, false) == Setup(scale: 2, sharp: true), "or twice")
        defaults.set(7, forKey: PlaySettings.key(.scale, "g"))
        check(PlaySettings.choice("g", defaults: defaults).scale == 3, "and nothing else")

        check(Setup().words == "the game\u{2019}s own picture" && Setup(scale: 2).words == "a sharper picture"
            && Setup(scale: 3, fills: true, sharp: true).words == "the sharpest picture, a full screen and crisp edges"
            && Setup(sharp: true, unlocked: true).words == "crisp edges and 60 pictures a second", "in words")
        check(one.detail.contains("question") && new().detail.contains("Just play"), "what the page says")
        var good = new(fill: true); after(&good, 60, .right)
        check(good.detail.contains("Tap"), good.detail)
        good.answer(.wrong)
        check(good.detail == "Runs smoothly with the sharpest picture and crisp edges", good.detail)
        for question in [Question.looksRight, .offer(.sharper), .offer(.smoother), .offer(.fuller), .result(.sharper), .result(.smoother), .result(.fuller)] {
            check(question.title.hasSuffix("?") && question.message(Setup(scale: 2)).count > 60 && question.no.hasPrefix("No") && question.yes != question.no, "\(question) is a whole question")
        }
    }

    /// The phone goes dark while the settings are being written. At the next start they and the record belong together again,
    /// however far it came.
    static func interrupted() {
        let defaults = UserDefaults(suiteName: "interrupted-\(UUID().uuidString)")!, key = PlaySettings.key(.enhance, "g")
        var phone = Setup()
        /// Writes one thing after the other, and stops after so many. Returns whether that was before the end.
        func write(_ one: Enhancement, undoes: Bool = false, stopsAfter: Int) -> Bool {
            var written = 0
            var kept: (Data?, Setup)?
            func step(_ change: () -> Void) {
                if written == stopsAfter, kept == nil { kept = (defaults.data(forKey: key), phone) }
                change()
                written += 1
            }
            let settings: (Setup) -> Void = { new in
                step { phone.scale = new.scale }; step { phone.sharp = new.sharp }; step { phone.unlocked = new.unlocked }; step { phone.fills = new.fills }
                step {}   // and here only the record's last line is missing
            }
            if undoes { one.undo("g", defaults: defaults, settings: settings) } else { one.keep("g", defaults: defaults, settings: settings) }
            guard let kept else { return false }
            defaults.set(kept.0, forKey: key)
            phone = kept.1
            return true
        }
        func start() { Enhancement.finishMoves(defaults: defaults) { new, id in check(id == "g", "its own game"); phone = new } }

        // One that runs well at 30, and is tried with 60: too slow with the sharpest picture, then too slow with its own.
        var fine = new(unlock: true); after(&fine, 30, .right)
        var tries = fine; tries.answer(.right)
        var smaller = tries; smaller.played(steady(40))
        var back = smaller; back.played(steady(40))
        check(tries.setup.unlocked && tries.setup.scale == 3 && smaller.setup.unlocked && smaller.setup.scale == 1 && !back.setup.unlocked && back.setup.scale == 3, "what is tried here")
        for (was, new) in [(fine, tries), (tries, smaller), (smaller, back), (back, smaller)] {
            var stops = 0
            while true {
                check(!write(was, stopsAfter: .max) && phone == was.setup, "as before")
                guard write(new, stopsAfter: stops) else { break }
                start()
                check(phone == new.setup && Enhancement.valid("g", now: phone, defaults: defaults) == new, "after \(stops) of the settings: \(phone)")
                stops += 1
            }
            check(stops == 5 && phone == new.setup && Enhancement.load("g", defaults: defaults) == new, "and when nothing comes in between")
        }
        for stops in 0..<5 {
            _ = write(smaller, stopsAfter: .max)
            check(write(smaller, undoes: true, stopsAfter: stops), "in the middle of Undo")
            start()
            check(phone == Setup() && defaults.data(forKey: key) == nil, "Undo is done after \(stops) of the settings")
        }
        // Without an interruption a start changes nothing, also what the player has set by hand.
        _ = write(tries, stopsAfter: .max)
        phone = Setup(scale: 2)
        start()
        check(phone == Setup(scale: 2) && Enhancement.load("g", defaults: defaults) == tries, "a start leaves the rest alone")
    }

    /// What the version of December 2026 kept: it had turned the full screen on by itself.
    static func firstVersion() {
        let defaults = UserDefaults(suiteName: "first-\(UUID().uuidString)")!
        func keep(_ id: String, _ setup: String, _ ending: String?) {
            let text = "{\"setup\":\(setup),\"before\":{\"scale\":1,\"fills\":false,\"sharp\":false},\"isFast\":false\(ending.map { ",\"ending\":\"\($0)\"" } ?? "")}"
            defaults.set(Data(text.utf8), forKey: PlaySettings.key(.enhance, id))
        }
        let all = "{\"scale\":3,\"fills\":true,\"sharp\":true}"
        keep("goat", all, "notThePicture"); keep("trying", all, nil); keep("fine", all, "best"); keep("moved", all, nil); keep("quick", all, nil)
        func now(_ id: String) -> Setup { Setup(scale: 3, fills: id != "moved", sharp: true, unlocked: id == "quick") }
        defaults.set(Data("no".utf8), forKey: PlaySettings.key(.enhance, "broken"))
        Enhancement.save(new(), "new", defaults: defaults)
        var back: [String: Setup] = [:]
        Enhancement.takeBackFirstVersion(defaults: defaults, now: now) {
            back[$1] = $0
            check(defaults.data(forKey: PlaySettings.key(.enhance, $1)) != nil, "it is forgotten when it is done, not before")
        }
        check(back == ["goat": Setup(), "trying": Setup(), "quick": Setup(unlocked: true)], "what wasn't good goes back to what the player had: \(back)")
        check(Enhancement.load("new", defaults: defaults) == new(), "a new one stays")
        let fine = Enhancement.valid("fine", now: now("fine"), defaults: defaults)
        check(fine?.ending == .best && fine?.setup == now("fine") && fine?.before == Setup(), "what was good stays, and can still be undone")
        check(["goat", "trying", "moved", "quick", "broken"].allSatisfy { defaults.data(forKey: PlaySettings.key(.enhance, $0)) == nil }, "of the others nothing is left")
        back = [:]
        Enhancement.takeBackFirstVersion(defaults: defaults, now: now) { back[$1] = $0 }
        check(back.isEmpty, "once")

        // The phone goes dark when only the first setting is back.
        keep("dark", all, nil)
        var dark = Setup(scale: 3, fills: true, sharp: true), then: Data?
        Enhancement.takeBackFirstVersion(defaults: defaults, now: { _ in dark }) { new, id in
            dark.scale = new.scale
            then = defaults.data(forKey: PlaySettings.key(.enhance, id))
        }
        defaults.set(then, forKey: PlaySettings.key(.enhance, "dark"))
        Enhancement.finishMoves(defaults: defaults) { new, id in if id == "dark" { dark = new } }
        Enhancement.takeBackFirstVersion(defaults: defaults, now: { _ in dark }) { new, _ in dark = new }
        check(dark == Setup() && defaults.data(forKey: PlaySettings.key(.enhance, "dark")) == nil, "the next start brings back the rest: \(dark)")
    }
}
