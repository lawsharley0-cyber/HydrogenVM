import Foundation

@main
struct PlaySettingsTests {
    nonisolated(unsafe) static var checks = 0
    static func check(_ condition: @autoclosure () -> Bool, _ message: String) {
        checks += 1
        precondition(condition(), message)
    }

    static func calendar(_ zone: String) -> Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: zone)!
        return calendar
    }

    static func main() {
        choices()
        looks()
        days()
        occasions()
        buzzes()
        androids()
        print("Play settings: \(checks) checks passed")
    }

    static func androids() {
        let suite = "hvm.play.android.tests", id = "com.example.game", defaults = UserDefaults(suiteName: suite)!
        defaults.removePersistentDomain(forName: suite)
        defer { defaults.removePersistentDomain(forName: suite) }
        func android() -> Bool { PlaySettings.runsOnAndroid(id, defaults: defaults) }
        func learn(_ onAndroid: Bool, _ started: Bool?) { PlaySettings.learn(id, onAndroid: onAndroid, started: started, defaults: defaults) }
        func began(_ picture: Bool, _ seconds: Double, crashed: Bool = false, stopped: Bool = true) -> Bool? {
            PlaySettings.started(hasPicture: picture, seconds: seconds, crashed: crashed, wasStopped: stopped)
        }
        check(!android(), "a game begins on the engine's own system")
        learn(false, nil)
        check(!android(), "and a start that says nothing changes nothing")
        learn(false, false)
        check(android(), "one that didn't start there is tried on Android's")
        check(!PlaySettings.runsOnAndroid("com.example.other", defaults: defaults), "other games stay")
        learn(true, true)
        check(android(), "and stays when that works")
        learn(true, false)
        check(!android(), "neither works: the usual one")
        learn(false, true)
        check(!android(), "the usual one works after all")
        defaults.set("android", forKey: PlaySettings.key(.androidSystem, id))
        check(android(), "the player's choice counts, whatever failed")
        learn(false, false)
        defaults.set("engine", forKey: PlaySettings.key(.androidSystem, id))
        check(!android(), "the other way round too")
        PlaySettings.forget(id, defaults: defaults)
        check(!android() && defaults.string(forKey: PlaySettings.key(.androidFailed, id)) == nil, "nothing of it stays with a deleted game")
        check(began(true, 20, crashed: true, stopped: false) == false && began(false, 2, stopped: false) == false, "crashed or gone before it began")
        check(began(false, 45) == false && began(false, 8) == nil, "black for long, or closed at once")
        check(began(true, 300, crashed: true, stopped: false) == true && began(true, 90) == true && began(true, 20) == nil, "a game that was played")
        check(began(true, 20, crashed: true) == nil, "a crash while it closes is no failed start")
    }

    static func choices() {
        let suite = "hvm.play.settings.tests", id = "com.example.game", defaults = UserDefaults(suiteName: suite)!
        defaults.removePersistentDomain(forName: suite)
        defer { defaults.removePersistentDomain(forName: suite) }
        func set(_ value: Any, _ name: PlaySettings.Name, _ id: String = id) { defaults.set(value, forKey: PlaySettings.key(name, id)) }
        func now(_ id: String = id) -> PlaySettings.Choice { PlaySettings.choice(id, defaults: defaults) }

        check(now() == PlaySettings.Choice(vibration: true, dateDays: 0, language: "", tabletVersion: false, trophies: false, musicLevel: 1, effectLevel: 1, sharp2D: false, look: .none),
              "a game that nobody changed: it vibrates, and all else is as it always was")
        let legacy = "in.celest.xash3d.hl"
        check(now(legacy).gles1Emulate && !now("su.xash.engine.test").gles1Emulate, "only legacy FWGS defaults to the shader path")
        defaults.set(false, forKey: PlaySettings.key(.gles1Emulate, legacy))
        check(!now(legacy).gles1Emulate, "legacy FWGS accepts a native renderer override")
        check(PlaySettings.choice(id, defaults: defaults, sharpDefault: true).sharp2D, "pack default applies")
        set(false, .sharp2D)
        check(!PlaySettings.choice(id, defaults: defaults, sharpDefault: true).sharp2D, "explicit off beats the pack")
        defaults.removeObject(forKey: PlaySettings.key(.sharp2D, id))
        check(!now().sharp2D, "rollback restores the built-in default")
        set(false, .vibration); set(-40, .dateDays); set("pt-BR", .language); set(true, .tabletVersion); set(true, .trophies); set(0.25, .musicLevel); set(0.5, .effectLevel)
        set(true, .sharp2D); set("old-tv", .look)
        check(now() == PlaySettings.Choice(vibration: false, dateDays: -40, language: "pt-BR", tabletVersion: true, trophies: true, musicLevel: 0.25, effectLevel: 0.5, sharp2D: true, look: .oldTV),
              "every choice is read")
        check(now("com.example.game2") == PlaySettings.Choice(), "and is only this game's")
        set(7.0, .musicLevel); set(-1.0, .effectLevel)
        check(now().musicLevel == 1 && now().effectLevel == 0, "a level stays between silent and full")
        set("sepia", .look)
        check(now().look == .none, "a look that this version doesn't know is none")
        set("loud", .musicLevel); set(Double.nan, .effectLevel)
        check(now().musicLevel == 1 && now().effectLevel == 1, "something else there is no level")
        set(0.5, .musicLevel); set(0.5, .effectLevel)
        set(true, .corruptEnabled); set(1.5, .corruptInterval); set(25, .corruptLimit)
        set(false, .corruptMemory); set(true, .corruptGraphics); set(false, .corruptAudio)
        let corr = now()
        check(corr.corruptEnabled && corr.corruptInterval == 1.5 && corr.corruptLimit == 25 &&
              !corr.corruptMemory && corr.corruptGraphics && !corr.corruptAudio, "corruption settings round-trip")
        check(corr.corruptStrength == 2 && corr.corruptCode.isEmpty, "corruption is wild, with new glitches each time")
        set(9, .corruptStrength); set("00aB3F", .corruptCode)
        check(now().corruptStrength == 3 && PlaySettings.corruptSeed(now().corruptCode) == 0xAB3F && PlaySettings.corruptCode(0xAB3F) == "00AB3F", "a code comes back as the number it was made of")
        check(PlaySettings.corruptSeed("00 AB-3F") == 0xAB3F, "however it is written")
        check(["", "12345", "1234567", "GHIJKL", "000000", "+12345"].allSatisfy { PlaySettings.corruptSeed($0) == nil }, "and what is no code is none")
        set(-5.0, .corruptInterval); set(-10, .corruptLimit)
        check(now().corruptInterval == 0.5 && now().corruptLimit == 0, "corruption interval and limit clamp safely")
        PlaySettings.forget(id, defaults: defaults)
        check(now() == PlaySettings.Choice(), "a game that was deleted and comes back starts like a new one")
        check(Set(PlaySettings.Name.allCases.map { PlaySettings.key($0, id) }).count == PlaySettings.Name.allCases.count, "no two choices share a place")
    }

    static func looks() {
        // The engine goes by these names (lookNamed in runtime/gl/Finish.cpp).
        check(PictureLook.allCases.map(\.rawValue) == ["", "vivid", "old-tv", "comic", "protan", "deutan", "tritan"], "the looks have the engine's names")
        check(PictureLook.allCases.filter(\.helpsToSee) == [.protan, .deutan, .tritan], "three of them help color-blind players")
        check(Set(PictureLook.allCases.map(\.title)).count == 7 && Set(PictureLook.allCases.map(\.detail)).count == 7, "each says what it is")
        let fm = FileManager.default, bundle = fm.temporaryDirectory.appending(path: "hvm-look-tests-\(UUID().uuidString)")
        try! fm.createDirectory(at: bundle, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: bundle) }
        check(PictureLook.launchPicture(in: bundle) == nil, "a game without a picture for its start has none")
        for (name, best) in [("Default-Landscape.png", "Default-Landscape.png"), ("Default.png", "Default.png"), ("Default@2x.png", "Default@2x.png"), ("Default-568h@2x.png", "Default@2x.png")] {
            try! Data([1]).write(to: bundle.appending(path: name))
            check(PictureLook.launchPicture(in: bundle)?.lastPathComponent == best, "the best picture for the start is taken")
        }
    }

    static func days() {
        let berlin = calendar("Europe/Berlin")
        func at(_ calendar: Calendar, _ year: Int, _ month: Int, _ day: Int, _ hour: Int = 0, _ minute: Int = 0) -> Date {
            calendar.date(from: DateComponents(year: year, month: month, day: day, hour: hour, minute: minute))!
        }
        let now = at(berlin, 2026, 12, 25, 23, 50)
        check(GameDate.days(to: at(berlin, 2026, 12, 26, 0, 5), from: now, calendar: berlin) == 1, "a day is a date, not 24 hours")
        check(GameDate.days(to: now, from: now, calendar: berlin) == 0, "today is no day away")
        check(GameDate.days(to: at(berlin, 2025, 12, 25), from: now, calendar: berlin) == -365, "days back")
        check(GameDate.seconds(0, from: now, calendar: berlin) == 0, "today: the game's clock is the phone's")
        check(GameDate.seconds(-1, from: now, calendar: berlin) == -86_400, "yesterday")

        // From winter time to summer time and back.
        let summer = GameDate.days(to: at(berlin, 2026, 7, 15), from: now, calendar: berlin), seconds = GameDate.seconds(summer, from: now, calendar: berlin)
        let there = now.addingTimeInterval(TimeInterval(seconds)), parts = berlin.dateComponents([.year, .month, .day, .hour, .minute], from: there)
        check(parts.year == 2026 && parts.month == 7 && parts.day == 15 && parts.hour == 23 && parts.minute == 50, "in July it is ten to twelve at night too")
        check(seconds % 86_400 != 0, "which is not a whole number of 24 hours")

        for zone in ["Europe/Berlin", "America/New_York", "Pacific/Kiritimati", "Asia/Kolkata", "UTC"] {
            let calendar = calendar(zone), range = GameDate.range(calendar: calendar)
            for (year, month, day) in [(2008, 1, 1), (2012, 2, 29), (2019, 3, 31), (2030, 10, 27), (2037, 12, 31)] {
                let wanted = at(calendar, year, month, day, 5), days = GameDate.days(to: wanted, from: now, calendar: calendar)
                let found = calendar.dateComponents([.year, .month, .day], from: GameDate.date(days, from: now, calendar: calendar))
                check(found.year == year && found.month == month && found.day == day, "\(zone): \(year)-\(month)-\(day) is found again")
                let moved = calendar.dateComponents([.year, .month, .day], from: now.addingTimeInterval(TimeInterval(GameDate.seconds(days, from: now, calendar: calendar))))
                check(moved.year == year && moved.month == month && moved.day == day, "\(zone): and is what the game sees")
            }
            check(calendar.component(.year, from: range.lowerBound) == 2008 && calendar.component(.year, from: range.upperBound) == 2037, "\(zone): the years to choose from")
            let last = GameDate.days(to: .distantFuture, from: now, calendar: calendar)
            check(calendar.component(.year, from: GameDate.date(last, from: now, calendar: calendar)) == 2037, "\(zone): no further than a game can count")
            let end = now.addingTimeInterval(TimeInterval(GameDate.seconds(last + 5000, from: now, calendar: calendar))).timeIntervalSince1970
            check(end < Double(Int32.max), "\(zone): also when the days went on since it was chosen")
            check(calendar.component(.year, from: GameDate.date(GameDate.days(to: .distantPast, from: now, calendar: calendar), from: now, calendar: calendar)) == 2008, "\(zone): nor back before the first games")
        }
    }

    static func buzzes() {
        func buzz(_ start: Double, _ length: Double) -> BuzzPattern.Buzz { .init(start: start, length: length) }
        let single = BuzzPattern(milliseconds: [0, 250], repeatFrom: -1)
        check(single.once == [buzz(0, 0.25)] && single.onceLength == 0.25 && single.again.isEmpty, "one buzz")
        let two = BuzzPattern(milliseconds: [100, 200, 300, 400], repeatFrom: -1)
        check(two.once == [buzz(0.1, 0.2), buzz(0.6, 0.4)] && two.again.isEmpty, "waits come first and between")
        let loop = BuzzPattern(milliseconds: [500, 250, 250, 500], repeatFrom: 2)
        check(loop.once == [buzz(0.5, 0.25)] && loop.onceLength == 0.75 && loop.again == [buzz(0.25, 0.5)] && loop.againLength == 0.75, "a part that comes again and again")
        let odd = BuzzPattern(milliseconds: [500, 250, 250], repeatFrom: 1)
        check(odd.once.isEmpty && odd.onceLength == 0.5 && odd.again == [buzz(0, 0.25)] && odd.againLength == 0.5, "it may start over in a buzz")
        let whole = BuzzPattern(milliseconds: [0, 1000, 1000], repeatFrom: 0)
        check(whole.once.isEmpty && whole.onceLength == 0 && whole.again == [buzz(0, 1)] && whole.againLength == 2, "or from the beginning")
        for (pattern, from) in [([Int](), -1), ([], 0), ([500], 0), ([0, 0], 0), ([0, 1], 0), ([100, 0, 100], -1)] {
            check(BuzzPattern(milliseconds: pattern, repeatFrom: from).again.isEmpty, "\(pattern) from \(from) never goes on for ever")
        }
        check(BuzzPattern(milliseconds: [0, 50], repeatFrom: 9).once == [buzz(0, 0.05)], "a place that isn't there: it plays once")
        check(BuzzPattern(milliseconds: [0, 0, 10, 20], repeatFrom: -1).once == [buzz(0.01, 0.02)], "no buzz without a length")
        check(BuzzPattern(milliseconds: [.max, .max, .max, 10], repeatFrom: -1).once.count == 2, "numbers that no phone can count to")
        check(BuzzPattern(milliseconds: [-5, 90_000], repeatFrom: -1).once == [buzz(0, BuzzPattern.longest)], "no longer than the phone can")
    }

    static func occasions() {
        let utc = calendar("UTC")
        func day(_ occasion: GameDate.Occasion, _ year: Int) -> String { let day = occasion.day(in: year); return "\(day.month)-\(day.day)" }
        // From the church's and the government's lists.
        for (year, easter, thanks) in [(1954, "4-18", "11-25"), (2010, "4-4", "11-25"), (2012, "4-8", "11-22"), (2024, "3-31", "11-28"), (2026, "4-5", "11-26"), (2027, "3-28", "11-25")] {
            check(day(.easter, year) == easter, "Easter \(year)")
            check(day(.thanksgiving, year) == thanks, "Thanksgiving \(year)")
        }
        let now = utc.date(from: DateComponents(year: 2026, month: 12, day: 24, hour: 23))!
        func next(_ occasion: GameDate.Occasion) -> String {
            let parts = utc.dateComponents([.year, .month, .day], from: occasion.next(from: now, calendar: utc))
            return "\(parts.year!)-\(parts.month!)-\(parts.day!)"
        }
        check(next(.christmas) == "2026-12-24", "today counts")
        check(next(.newYear) == "2027-1-1" && next(.easter) == "2027-3-28" && next(.halloween) == "2027-10-31", "else the next one")
        for occasion in GameDate.Occasion.allCases { check(GameDate.days(to: occasion.next(from: now, calendar: utc), from: now, calendar: utc) < 366, "\(occasion.rawValue) is within a year") }
        var buddhist = Calendar(identifier: .buddhist)
        buddhist.timeZone = TimeZone(identifier: "UTC")!
        check(GameDate.Occasion.halloween.next(from: now, calendar: buddhist) == GameDate.Occasion.halloween.next(from: now, calendar: utc), "whatever calendar the phone shows")
        check(GameDate.range(calendar: buddhist) == GameDate.range(calendar: utc), "that goes for the years to choose from too")
    }
}
