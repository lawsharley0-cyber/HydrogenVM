import Foundation

/// What the player chose for one game: what it is told about the phone, how it looks, feels and sounds. No UI here: tools/tests/swift/PlaySettingsTests.swift tests it.
enum PlaySettings {
    enum Name: String, CaseIterable {
        case gles1Emulate, vibration, dateDays, language, tabletVersion, trophies, musicLevel, effectLevel, sharp2D, look, scale, enhance, speed
        case corruptEnabled, corruptInterval, corruptLimit, corruptMemory, corruptGraphics, corruptAudio, corruptStrength, corruptCode, androidSystem, androidFailed
    }

    static func key(_ name: Name, _ bundleID: String) -> String { "play.\(name.rawValue).\(bundleID)" }

    /// What one start of a game goes by. A game that nobody changed anything for gets what it always got.
    struct Choice: Equatable, Sendable {
        var vibration = true
        /// Whole days between today and the game's day.
        var dateDays = 0
        /// As the game names it, such as "pt-BR". "" is English.
        var language = ""
        var tabletVersion = false
        var trophies = false
        var musicLevel = 1.0
        var effectLevel = 1.0
        var gles1Emulate = false
        var sharp2D = false
        var look = PictureLook.none
        /// How many times its own resolution a game draws in with "Higher resolution": 2 or 3.
        var scale = 3
        /// Progressive Real-Time Corruption Mode: off by default.
        var corruptEnabled = false
        /// Seconds between newly added corruptions (0.5...30).
        var corruptInterval = 5.0
        /// Maximum stacked corruptions (0 = unlimited).
        var corruptLimit = 0
        var corruptMemory = true
        var corruptGraphics = true
        var corruptAudio = true
        /// 1 a little, 2 wild, 3 total chaos.
        var corruptStrength = 2
        /// Six characters: the same ones give the same glitches in the same order. "": new ones each time.
        var corruptCode = ""
    }

    /// The number behind a code, or nil for one that can't be right. A code is what "Copy code" gives: six digits or A to F.
    static func corruptSeed(_ code: String) -> UInt32? {
        let clean = code.filter { !$0.isWhitespace && $0 != "-" }
        guard clean.count == 6, let seed = UInt32(clean, radix: 16), seed != 0, !clean.hasPrefix("+") else { return nil }
        return seed
    }
    static func corruptCode(_ seed: UInt32) -> String { String(format: "%06X", seed & 0xFFFFFF) }

    static func choice(_ bundleID: String, defaults: UserDefaults = .standard) -> Choice {
        #if os(iOS)
        let sharpDefault = ImprovementPackStore.sharp(bundleID)
        #else
        let sharpDefault = false
        #endif
        return choice(bundleID, defaults: defaults, sharpDefault: sharpDefault)
    }

    static func choice(_ bundleID: String, defaults: UserDefaults, sharpDefault: Bool) -> Choice {
        func value<Value>(_ name: Name, _ usual: Value) -> Value { defaults.object(forKey: key(name, bundleID)) as? Value ?? usual }
        func level(_ name: Name) -> Double {
            let level: Double = value(name, 1)
            return level.isFinite ? min(max(level, 0), 1) : 1
        }
        let usual = Choice()
        let rawInterval: Double = value(.corruptInterval, usual.corruptInterval)
        let interval = rawInterval.isFinite ? min(max(rawInterval, 0.5), 30.0) : usual.corruptInterval
        let limit = max(0, min(value(.corruptLimit, usual.corruptLimit), 500))
        return Choice(vibration: value(.vibration, usual.vibration), dateDays: value(.dateDays, 0), language: value(.language, ""),
                      tabletVersion: value(.tabletVersion, false), trophies: value(.trophies, false),
                      musicLevel: level(.musicLevel), effectLevel: level(.effectLevel),
                      gles1Emulate: value(.gles1Emulate, bundleID == "in.celest.xash3d.hl"),
                      sharp2D: value(.sharp2D, sharpDefault), look: PictureLook(rawValue: value(.look, "")) ?? .none, scale: value(.scale, 3) == 2 ? 2 : 3,
                      corruptEnabled: value(.corruptEnabled, false), corruptInterval: interval, corruptLimit: limit,
                      corruptMemory: value(.corruptMemory, true), corruptGraphics: value(.corruptGraphics, true), corruptAudio: value(.corruptAudio, true),
                      corruptStrength: min(max(value(.corruptStrength, usual.corruptStrength), 1), 3), corruptCode: value(.corruptCode, ""))
    }

    /// What an Android game runs on: HydrogenVM's own stand-in for Android, or the real one's open-source framework.
    /// Both go on with the same save.
    enum AndroidSystem: String, CaseIterable, Sendable { case automatic = "", engine, android }

    /// On automatic it is the engine's own, until a game didn't start there. Then it is Android's, unless that was no better.
    static func runsOnAndroid(_ bundleID: String, defaults: UserDefaults = .standard) -> Bool {
        switch AndroidSystem(rawValue: defaults.string(forKey: key(.androidSystem, bundleID)) ?? "") ?? .automatic {
        case .engine: false
        case .android: true
        case .automatic: androidFailures(bundleID, defaults) == [.engine]
        }
    }
    private static func androidFailures(_ bundleID: String, _ defaults: UserDefaults) -> Set<AndroidSystem> {
        Set((defaults.string(forKey: key(.androidFailed, bundleID)) ?? "").split(separator: " ").compactMap { AndroidSystem(rawValue: String($0)) })
    }

    /// Whether a game started at all. nil: it was over too soon to say.
    static func started(hasPicture: Bool, seconds: TimeInterval, crashed: Bool, wasStopped: Bool) -> Bool? {
        if crashed && !wasStopped && seconds <= 60 { return false }
        if !hasPicture { return !wasStopped || seconds >= 30 ? false : nil }
        return seconds >= 60 ? true : nil
    }
    static func learn(_ bundleID: String, onAndroid: Bool, started: Bool?, defaults: UserDefaults = .standard) {
        guard let started else { return }
        var failed = androidFailures(bundleID, defaults)
        let this = onAndroid ? AndroidSystem.android : .engine
        if started { failed.remove(this) } else { failed.insert(this) }
        let text = failed.map(\.rawValue).sorted().joined(separator: " ")
        if text.isEmpty { defaults.removeObject(forKey: key(.androidFailed, bundleID)) } else { defaults.set(text, forKey: key(.androidFailed, bundleID)) }
    }

    /// Nothing of a deleted game stays behind.
    static func forget(_ bundleID: String, defaults: UserDefaults = .standard) {
        for name in Name.allCases { defaults.removeObject(forKey: key(name, bundleID)) }
    }
}

/// How a game's finished picture is changed on its way to the display. The raw values are the engine's names.
enum PictureLook: String, CaseIterable, Identifiable, Sendable {
    case none = "", vivid, oldTV = "old-tv", comic, protan, deutan, tritan
    var id: String { rawValue }

    var title: String {
        switch self {
        case .none: "As it is"
        case .vivid: "Strong colors"
        case .oldTV: "Old TV"
        case .comic: "Comic"
        case .protan: "Red is hard to see"
        case .deutan: "Green is hard to see"
        case .tritan: "Blue is hard to see"
        }
    }
    var detail: String {
        switch self {
        case .none: "The game's own picture"
        case .vivid: "Richer, with a little more contrast"
        case .oldTV: "Fine lines across, and dim corners"
        case .comic: "Black outlines and fewer shades"
        case .protan: "Protanopia: reds get a blue tint"
        case .deutan: "Deuteranopia: reds and greens drift apart"
        case .tritan: "Tritanopia: blues get lighter and warmer"
        }
    }
    /// Colors that a color-blind player mixes up are moved apart.
    var helpsToSee: Bool { self == .protan || self == .deutan || self == .tritan }

    /// The picture that a game shows while it starts, for a game that has no other yet. iPhone games keep it under one of
    /// these names; the larger one is the better one.
    static func launchPicture(in bundle: URL) -> URL? {
        ["Default@2x.png", "Default-568h@2x.png", "Default.png", "Default-Landscape@2x.png", "Default-Landscape.png", "Default-Portrait.png", "LaunchImage@2x.png", "LaunchImage.png"]
            .map { bundle.appending(path: $0) }
            .first { FileManager.default.fileExists(atPath: $0.path(percentEncoded: false)) }
    }
}

/// The day that a game thinks it is. Only the day moves: the time of day stays the player's, and the game's clock runs on,
/// so tomorrow is the game's next day too.
enum GameDate {
    /// Whatever calendar the phone shows, a game's years are these.
    private static func gregorian(_ zone: TimeZone) -> Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = zone
        return calendar
    }

    /// From the first games to the last day that a game with a 32-bit clock can tell.
    static func range(calendar: Calendar = .current) -> ClosedRange<Date> {
        let calendar = gregorian(calendar.timeZone)
        func day(_ year: Int, _ month: Int, _ day: Int) -> Date { calendar.date(from: DateComponents(year: year, month: month, day: day, hour: 12)) ?? Date(timeIntervalSince1970: 0) }
        return day(2008, 1, 1)...day(2037, 12, 31)
    }

    static func days(to date: Date, from now: Date = Date(), calendar: Calendar = .current) -> Int {
        let range = range(calendar: calendar), date = min(max(date, range.lowerBound), range.upperBound)
        return calendar.dateComponents([.day], from: calendar.startOfDay(for: now), to: calendar.startOfDay(for: date)).day ?? 0
    }

    static func date(_ days: Int, from now: Date = Date(), calendar: Calendar = .current) -> Date {
        calendar.date(byAdding: .day, value: days, to: now) ?? now
    }

    /// The same in seconds. Not simply 86,400 for each day: the clocks may change in between. A day that has passed out of
    /// the range since it was chosen is its last one.
    static func seconds(_ days: Int, from now: Date = Date(), calendar: Calendar = .current) -> Int64 {
        guard days != 0 else { return 0 }
        let days = Self.days(to: date(days, from: now, calendar: calendar), from: now, calendar: calendar)
        return Int64(date(days, from: now, calendar: calendar).timeIntervalSince(now).rounded())
    }

    /// The days that games like to celebrate.
    enum Occasion: String, CaseIterable, Identifiable {
        case newYear = "New Year", valentine = "Valentine's Day", patrick = "St. Patrick's Day", easter = "Easter",
             summer = "Summer", halloween = "Halloween", thanksgiving = "Thanksgiving", christmas = "Christmas"
        var id: String { rawValue }

        /// In a year of the Gregorian calendar.
        func day(in year: Int) -> (month: Int, day: Int) {
            switch self {
            case .newYear: return (1, 1)
            case .valentine: return (2, 14)
            case .patrick: return (3, 17)
            case .easter:
                // The usual rule in whole numbers (Meeus, Jones and Butcher).
                let a = year % 19, b = year / 100, c = year % 100
                let h = (19 * a + b - b / 4 - (b - (b + 8) / 25 + 1) / 3 + 15) % 30
                let l = (32 + 2 * (b % 4) + 2 * (c / 4) - h - c % 4) % 7
                let m = (a + 11 * h + 22 * l) / 451, n = h + l - 7 * m + 114
                return (n / 31, n % 31 + 1)
            case .summer: return (7, 15)
            case .halloween: return (10, 31)
            case .thanksgiving:
                // The fourth Thursday of November.
                let calendar = GameDate.gregorian(.gmt)
                let first = calendar.date(from: DateComponents(year: year, month: 11, day: 1)).map { calendar.component(.weekday, from: $0) } ?? 1
                return (11, 22 + (5 - first + 7) % 7)
            case .christmas: return (12, 24)   // many games celebrate until the 25th
            }
        }

        /// The next one from today; today counts.
        func next(from now: Date = Date(), calendar: Calendar = .current) -> Date {
            let gregorian = GameDate.gregorian(calendar.timeZone)
            let today = gregorian.startOfDay(for: now), year = gregorian.component(.year, from: now)
            for year in [year, year + 1] {
                let (month, day) = day(in: year)
                if let date = gregorian.date(from: DateComponents(year: year, month: month, day: day, hour: 12)), gregorian.startOfDay(for: date) >= today { return date }
            }
            return now
        }
    }
}

/// An Android vibration as single buzzes. The game gives it as wait, buzz, wait, buzz... in milliseconds.
struct BuzzPattern: Equatable, Sendable {
    /// In seconds, from the start of its part.
    struct Buzz: Equatable, Sendable { let start: Double; let length: Double }
    /// Played first, and `onceLength` long.
    let once: [Buzz]
    let onceLength: Double
    /// Then this over and over, until the game says stop. Empty: that was all.
    let again: [Buzz]
    let againLength: Double

    /// The phone can't hold a single buzz any longer than this.
    static let longest = 30.0

    init(milliseconds: [Int], repeatFrom: Int) {
        func part(_ range: Range<Int>) -> (buzzes: [Buzz], length: Double) {
            var at = 0, buzzes: [Buzz] = []
            for index in range {
                let length = min(max(0, milliseconds[index]), 1_000_000_000)
                if index % 2 == 1 && length > 0 { buzzes.append(Buzz(start: Double(at) / 1000, length: min(Double(length) / 1000, Self.longest))) }
                at += length
            }
            return (buzzes, Double(at) / 1000)
        }
        let turn = milliseconds.indices.contains(repeatFrom) ? repeatFrom : milliseconds.count
        (once, onceLength) = part(0..<turn)
        let rest = part(turn..<milliseconds.count)
        // Without a buzz in it, or with no length at all, there is nothing to go on with.
        (again, againLength) = rest.buzzes.isEmpty || rest.length < 0.01 ? ([], 0) : rest
    }
}
