import Foundation

// The play diary: when which game was played, and for how long. It is a file on this phone, and the app sends it nowhere.
// No UI here: tools/tests/swift/DiaryTests.swift tests it.

/// From opening a game to leaving it.
struct Visit: Codable, Equatable, Sendable {
    let game: String      // its bundle id
    var title: String
    let start: Date
    /// Without the time that it was paused or put away.
    var seconds: Double
}

struct PlayDiary: Codable, Equatable, Sendable {
    /// Whoever opens a game by mistake didn't play it.
    static let leastSeconds = 10.0
    private(set) var visits: [Visit] = []

    /// A visit is written down more than once while it lasts, so that a crash doesn't lose it.
    mutating func note(_ visit: Visit) {
        guard visit.seconds >= Self.leastSeconds, visit.seconds.isFinite else { return }
        if let same = visits.lastIndex(where: { $0.game == visit.game && $0.start == visit.start }) {
            if visit.seconds > visits[same].seconds { visits[same] = visit }   // an earlier note can be written later
        } else { visits.append(visit) }
    }
    mutating func forget(_ game: String) { visits.removeAll { $0.game == game } }

    func seconds(of game: String) -> Double { visits.reduce(0) { $1.game == game ? $0 + $1.seconds : $0 } }

    struct Day: Equatable, Identifiable {
        let date: Date
        var seconds: Double
        var id: Date { date }
    }
    /// Each of the last days with what was played on it, today last. A visit belongs to the day on which it began.
    func lastDays(_ count: Int, today: Date = Date(), calendar: Calendar = .current) -> [Day] {
        let all = played(calendar), end = calendar.startOfDay(for: today)
        return (0..<count).reversed().compactMap { back in
            calendar.date(byAdding: .day, value: -back, to: end).map { Day(date: $0, seconds: all[$0] ?? 0) }
        }
    }
    private func played(_ calendar: Calendar) -> [Date: Double] {
        visits.reduce(into: [:]) { $0[calendar.startOfDay(for: $1.start), default: 0] += $1.seconds }
    }

    /// How many days in a row there was a game: up to now (today can still come), and at the best of times.
    func streaks(today: Date = Date(), calendar: Calendar = .current) -> (now: Int, best: Int) {
        let days = played(calendar).keys.sorted()
        var best = 0, run = 0, last: Date?
        for day in days {
            run = last.flatMap { calendar.date(byAdding: .day, value: 1, to: $0) } == day ? run + 1 : 1
            best = max(best, run)
            last = day
        }
        let start = calendar.startOfDay(for: today)
        let isOn = last == start || (last != nil && last == calendar.date(byAdding: .day, value: -1, to: start))
        return (isOn ? run : 0, best)
    }

    struct Game: Equatable, Identifiable {
        let id: String
        var title: String
        var seconds: Double
        var visits: Int
        var last: Date
    }
    /// The one played longest first.
    var games: [Game] {
        var found: [String: Game] = [:]
        for visit in visits {
            var game = found[visit.game] ?? Game(id: visit.game, title: visit.title, seconds: 0, visits: 0, last: visit.start)
            game.seconds += visit.seconds
            game.visits += 1
            if visit.start >= game.last { game.last = visit.start; game.title = visit.title }
            found[visit.game] = game
        }
        return found.values.sorted { ($0.seconds, $1.id) > ($1.seconds, $0.id) }
    }

    /// When in a day somebody likes to play.
    enum Hours: String, CaseIterable {
        case morning, afternoon, evening, night
        init(hour: Int) {
            switch hour {
            case 5..<12: self = .morning
            case 12..<17: self = .afternoon
            case 17..<22: self = .evening
            default: self = .night
            }
        }
        var title: String {
            switch self {
            case .morning: "in the morning"
            case .afternoon: "in the afternoon"
            case .evening: "in the evening"
            case .night: "at night"
            }
        }
    }
    struct Year: Equatable {
        let year: Int
        let seconds: Double
        let games: [Game]
        let days: Int
        let longest: Visit
        let bestDay: Day
        let bestStreak: Int
        let hours: Hours
    }
    /// Nil: nothing was played in that year.
    func year(_ year: Int, calendar: Calendar = .current) -> Year? {
        var part = PlayDiary()
        part.visits = visits.filter { calendar.component(.year, from: $0.start) == year }
        let days = part.played(calendar)
        guard let longest = part.visits.max(by: { $0.seconds < $1.seconds }), let best = days.max(by: { ($0.value, $1.key) < ($1.value, $0.key) }) else { return nil }
        let hours = part.visits.reduce(into: [Hours: Double]()) { $0[Hours(hour: calendar.component(.hour, from: $1.start)), default: 0] += $1.seconds }
        return Year(year: year, seconds: part.visits.reduce(0) { $0 + $1.seconds }, games: part.games, days: days.count, longest: longest,
                    bestDay: Day(date: best.key, seconds: best.value), bestStreak: part.streaks(today: .distantFuture, calendar: calendar).best,
                    hours: Hours.allCases.max { (hours[$0] ?? 0) < (hours[$1] ?? 0) } ?? .evening)
    }
    func years(calendar: Calendar = .current) -> [Int] { Set(visits.map { calendar.component(.year, from: $0.start) }).sorted(by: >) }

    /// "3 h 20 min", "12 min", "under a minute"
    static func text(_ seconds: Double) -> String {
        let minutes = Int((max(seconds, 0) / 60).rounded(.down))
        if minutes < 1 { return "under a minute" }
        if minutes < 60 { return "\(minutes) min" }
        return minutes % 60 == 0 ? "\(minutes / 60) h" : "\(minutes / 60) h \(minutes % 60) min"
    }
}

/// The diary's file. Every change reads it, changes it and writes it, one after the other.
struct DiaryFile: Sendable {
    static let offKey = "diary.off"
    static var isOn: Bool { !UserDefaults.standard.bool(forKey: offKey) }
    /// Posted when the file may have changed, on the thread that did it.
    static let changed = Notification.Name("HydrogenVM.diary.changed")
    let url: URL
    private static let changing = NSLock()
    private let forgotten = Forgotten()
    /// How often the player had visits deleted: of one game, and of all. Guarded by `changing`.
    private final class Forgotten: @unchecked Sendable {
        var games: [String: Int] = [:]
        var all = 0
        func times(_ game: String) -> Int { all + games[game, default: 0] }
    }

    init(url: URL) { self.url = url }

    static let usual = DiaryFile(url: FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appending(path: "HydrogenVM/play-diary.json"))

    func read() -> PlayDiary {
        guard let data = try? Data(contentsOf: url) else { return PlayDiary() }
        return (try? Self.decoder.decode(PlayDiary.self, from: data)) ?? PlayDiary()
    }
    /// There is something to clear, even if it can't be read.
    var isThere: Bool { [url, aside].contains { FileManager.default.fileExists(atPath: $0.path) } }

    /// What a page shows of it: now, and again each time it may have changed, as with the visit that has just ended, which is
    /// written a moment later. One look after the other, so that an older one never comes after a newer one.
    @MainActor func follow<What: Sendable>(_ look: @escaping @Sendable (DiaryFile) -> What, show: (What) -> Void) async {
        let told = AsyncStream(Void.self, bufferingPolicy: .bufferingNewest(1)) { told in
            // Listens before the first look, so that no change falls in between.
            nonisolated(unsafe) let hearing = NotificationCenter.default.addObserver(forName: Self.changed, object: nil, queue: nil) { _ in told.yield() }
            told.onTermination = { _ in NotificationCenter.default.removeObserver(hearing) }
            told.yield()
        }
        for await _ in told {
            let now = await Task.detached(priority: .userInitiated) { look(self) }.value
            // The page went during that look. It may be back by now, with newer looks of its own.
            guard !Task.isCancelled else { return }
            show(now)
        }
    }

    /// For a visit that begins, and then for each note about it. The last one is written after the game has closed, maybe
    /// later than the player deleted that visit: it doesn't come back then. Counted, as the phone's clock can be set.
    func begin(_ game: String) -> Int { Self.changing.withLock { forgotten.times(game) } }
    func note(_ visit: Visit, since begun: Int) throws {
        try work {
            guard forgotten.times(visit.game) == begun else { return }
            try change { $0.note(visit) }
        }
    }
    func forget(_ game: String) throws {
        try work {
            forgotten.games[game, default: 0] += 1
            try change { $0.forget(game) }
        }
    }
    /// All of it, also what couldn't be read.
    func clear() throws {
        try work {
            forgotten.all += 1
            for file in [url, aside] where FileManager.default.fileExists(atPath: file.path) { try FileManager.default.removeItem(at: file) }
        }
    }
    private var aside: URL { url.appendingPathExtension("unreadable") }

    private func work(_ work: () throws -> Void) throws {
        defer { NotificationCenter.default.post(name: Self.changed, object: nil) }   // half of it may be done when it fails
        try Self.changing.withLock(work)
    }
    private func change(_ change: (inout PlayDiary) -> Void) throws {
        // One that can't be read is put aside, not written over.
        if let data = try? Data(contentsOf: url), (try? Self.decoder.decode(PlayDiary.self, from: data)) == nil {
            try? FileManager.default.removeItem(at: aside)
            try FileManager.default.moveItem(at: url, to: aside)
        }
        var diary = read()
        let before = diary
        change(&diary)
        guard diary != before else { return }
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Self.encoder.encode(diary).write(to: url, options: .atomic)
    }
    // The dates are seconds since 2001 with all their digits: a visit is found again by when it began.
    private static let decoder = JSONDecoder(), encoder = JSONEncoder()
}
