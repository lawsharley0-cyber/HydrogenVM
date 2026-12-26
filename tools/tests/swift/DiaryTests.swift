import Foundation

@main
struct DiaryTests {
    nonisolated(unsafe) static var checks = 0
    static func check(_ condition: @autoclosure () -> Bool, _ message: String) {
        checks += 1
        precondition(condition(), message)
    }
    static let calendar: Calendar = {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "America/New_York")!
        return calendar
    }()
    static func at(_ year: Int, _ month: Int, _ day: Int, _ hour: Int = 12, _ minute: Int = 0) -> Date {
        calendar.date(from: DateComponents(year: year, month: month, day: day, hour: hour, minute: minute))!
    }
    static func visit(_ game: String, _ start: Date, minutes: Double) -> Visit { Visit(game: game, title: game.uppercased(), start: start, seconds: minutes * 60) }

    static func main() async throws {
        written()
        days()
        years()
        words()
        try file()
        try await pages()
        try await aPageThatGoes()
        print("Play diary: \(checks) checks passed")
    }

    static func written() {
        var diary = PlayDiary()
        diary.note(Visit(game: "a", title: "A", start: at(2026, 12, 1), seconds: 4))
        diary.note(Visit(game: "a", title: "A", start: at(2026, 12, 1), seconds: .infinity))
        check(diary.visits.isEmpty, "opened by mistake isn't played")
        diary.note(visit("a", at(2026, 12, 1), minutes: 1))
        diary.note(visit("b", at(2026, 12, 1), minutes: 5))
        diary.note(visit("a", at(2026, 12, 1), minutes: 2))
        diary.note(visit("a", at(2026, 12, 1), minutes: 1.5))   // written down late
        check(diary.visits.count == 2 && diary.seconds(of: "a") == 120 && diary.seconds(of: "b") == 300 && diary.seconds(of: "c") == 0, "a visit that goes on is one visit")
        diary.note(visit("a", at(2026, 12, 1, 13), minutes: 10))
        check(diary.seconds(of: "a") == 720 && diary.games.map(\.id) == ["a", "b"] && diary.games[0].visits == 2, "the next one is another")
        diary.note(Visit(game: "b", title: "New name", start: at(2026, 12, 2), seconds: 60))
        diary.note(Visit(game: "b", title: "Older", start: at(2026, 11, 2), seconds: 60))
        check(diary.games[1].title == "New name" && diary.games[1].last == at(2026, 12, 2), "a game goes by its last name")
        diary.forget("a")
        check(diary.games.map(\.id) == ["b"], "one game can be forgotten")
    }

    static func days() {
        var diary = PlayDiary()
        let today = at(2026, 3, 10, 18)
        check(diary.lastDays(7, today: today, calendar: calendar).map(\.seconds) == Array(repeating: 0, count: 7) && diary.streaks(today: today, calendar: calendar) == (0, 0), "an empty week is a week as well")
        diary.note(visit("a", at(2026, 3, 10, 0, 1), minutes: 3))
        diary.note(visit("b", at(2026, 3, 10, 17), minutes: 4))
        diary.note(visit("a", at(2026, 3, 9, 23, 59), minutes: 30))
        diary.note(visit("a", at(2026, 3, 8), minutes: 5))   // the day on which the clocks change
        diary.note(visit("a", at(2026, 3, 7), minutes: 6))
        diary.note(visit("a", at(2026, 3, 3, 23), minutes: 60))
        let week = diary.lastDays(7, today: today, calendar: calendar)
        check(week.map { $0.seconds / 60 } == [0, 0, 0, 6, 5, 30, 7] && week.last?.date == at(2026, 3, 10, 0), "each day has its own, also in a week with a day of 23 hours")
        check(diary.streaks(today: today, calendar: calendar) == (4, 4), "four days in a row")
        check(diary.streaks(today: at(2026, 3, 11), calendar: calendar) == (4, 4), "today can still come")
        check(diary.streaks(today: at(2026, 3, 12), calendar: calendar) == (0, 4), "a day without a game ends it")
        for day in 12...16 { diary.note(visit("a", at(2026, 3, day), minutes: 1)) }
        check(diary.streaks(today: at(2026, 3, 16), calendar: calendar) == (5, 5), "a longer one is the best one")
    }

    static func years() {
        var diary = PlayDiary()
        check(diary.year(2026, calendar: calendar) == nil && diary.years(calendar: calendar).isEmpty, "no year without a game")
        diary.note(visit("a", at(2025, 12, 31, 23, 50), minutes: 20))
        diary.note(visit("a", at(2026, 1, 1, 8), minutes: 20))
        diary.note(visit("b", at(2026, 1, 1, 21), minutes: 90))
        diary.note(visit("c", at(2026, 5, 2, 3), minutes: 30))
        diary.note(visit("a", at(2026, 5, 3, 21), minutes: 100))
        let year = diary.year(2026, calendar: calendar)!
        check(diary.years(calendar: calendar) == [2026, 2025], "the newest year first")
        check(year.seconds == 240 * 60 && year.days == 3 && year.games.map(\.id) == ["a", "b", "c"] && year.games[0].seconds == 7200, "a year has what began in it")
        check(year.longest.game == "a" && year.longest.seconds == 6000 && year.bestDay == .init(date: at(2026, 1, 1, 0), seconds: 6600) && year.bestStreak == 2 && year.hours == .evening, "and its best moments")
        check(diary.year(2025, calendar: calendar)?.seconds == 1200, "the night of New Year belongs to the old one")
        check((0..<24).map { PlayDiary.Hours(hour: $0) }.filter { $0 == .night }.count == 7 && PlayDiary.Hours(hour: 12) == .afternoon, "the times of a day")
    }

    static func words() {
        for (seconds, text) in [(0.0, "under a minute"), (59.9, "under a minute"), (60, "1 min"), (3599, "59 min"), (3600, "1 h"), (3661, "1 h 1 min"), (12_000, "3 h 20 min"), (-5, "under a minute")] {
            check(PlayDiary.text(seconds) == text, "\(seconds) seconds are \(text)")
        }
    }

    static func file() throws {
        let folder = FileManager.default.temporaryDirectory.appending(path: "diary-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: folder) }
        let file = DiaryFile(url: folder.appending(path: "Support/play-diary.json"))
        check(file.read() == PlayDiary() && !file.isThere, "no file is an empty diary")
        let start = Date()   // with all the digits that a clock has
        func note(_ game: String, _ start: Date, _ seconds: Double, since begun: Int? = nil) throws {
            try file.note(Visit(game: game, title: game.uppercased(), start: start, seconds: seconds), since: begun ?? file.begin(game))
        }
        // Whoever hears that it has changed finds the change in it, as a game's page does with the visit that just ended.
        let heard = Heard()
        let hearing = NotificationCenter.default.addObserver(forName: DiaryFile.changed, object: nil, queue: nil) { _ in heard.add(file.read().seconds(of: "a")) }
        try note("a", start, 60)
        try note("a", start, 120)
        try file.forget("a")
        try note("a", start, 120)
        check(heard.all == [60, 120, 0, 120], "a change is told when it is in the file: \(heard.all)")
        // Half of a change may be done when it fails: a page has to look again then, too.
        let blocked = DiaryFile(url: file.url.appending(path: "play-diary.json"))   // a file stands where its folder should be
        var failed = false
        do { try blocked.note(Visit(game: "a", title: "A", start: start, seconds: 60), since: 0) } catch { failed = true }
        check(failed && heard.all == [60, 120, 0, 120, 120], "one that fails is told as well: \(heard.all)")
        NotificationCenter.default.removeObserver(hearing)
        check(file.read().visits == [Visit(game: "a", title: "A", start: start, seconds: 120)], "a visit is found again in the file")
        DispatchQueue.concurrentPerform(iterations: 40) { n in
            try? file.note(Visit(game: "game \(n)", title: "", start: start, seconds: 60), since: 0)
        }
        check(file.read().visits.count == 41, "two at once don't lose each other's")
        try Data("not a diary".utf8).write(to: file.url)
        check(file.read() == PlayDiary() && file.isThere, "one that can't be read is empty, and there to be cleared")
        try note("b", start, 60)
        let aside = try Data(contentsOf: file.url.appendingPathExtension("unreadable"))
        check(file.read().visits.count == 1 && aside == Data("not a diary".utf8), "but it isn't written over")
        try FileManager.default.removeItem(at: file.url)
        check(file.isThere, "and what was put aside can be cleared as well")

        // The last note about a visit is written after the game has closed. The player may have been quicker. The phone's clock
        // can be set in between, forward or back: `later` begins after the player deleted, by a clock that says otherwise.
        for (first, later) in [(start, start + 1), (start + 7200, start - 7200)] {
            try file.clear()
            let b = file.begin("b"), c = file.begin("c")
            try note("b", first, 60, since: b)
            try note("c", first, 60, since: c)
            try file.forget("b")
            try note("b", first, 90, since: b)
            check(file.read().visits.map(\.game) == ["c"], "a deleted game's visit doesn't come back")
            try note("c", first, 90, since: c)
            try note("b", later, 60)
            check(file.read().visits.map(\.game).sorted() == ["b", "c"] && file.read().seconds(of: "c") == 90, "the next one is noted, and so are other games")
            try file.clear()
            let left = try FileManager.default.contentsOfDirectory(atPath: file.url.deletingLastPathComponent().path)
            check(left.isEmpty && !file.isThere, "clearing leaves nothing, not even what couldn't be read")
            try note("c", first, 120, since: c)
            check(file.read() == PlayDiary(), "nor does a visit come back after that")
            try note("c", later, 60)
            check(file.read().visits.count == 1, "and the diary goes on")
        }
    }
}

extension DiaryTests {
    typealias Page = @MainActor (DiaryFile, @escaping @Sendable (DiaryFile) -> Double, @escaping @MainActor (Double) -> Void) async -> Void

    @MainActor static func pages() async throws {
        let (shown, looked) = try await Self.shown(patience: 0.3) { file, look, show in await file.follow(look, show: show) }
        check(shown == [1, 3, 4], "an older look never comes after a newer one, and a late visit is seen: \(shown)")
        check(!looked.contains(5), "nothing is read for a page that has gone: \(looked)")
        // The same for a page that starts a look of its own at each change: that this test sees the difference.
        // One of its looks may come as late as after the last note, on a busy machine; that says nothing about the app.
        let (hasty, _) = try await Self.shown(patience: 30) { file, look, show in
            @Sendable func now() { Task.detached { await show(look(file)) } }
            nonisolated(unsafe) let hearing = NotificationCenter.default.addObserver(forName: DiaryFile.changed, object: nil, queue: nil) { _ in now() }
            now()
            while !Task.isCancelled { try? await Task.sleep(for: .milliseconds(10)) }
            NotificationCenter.default.removeObserver(hearing)
        }
        check(hasty.firstIndex(of: 1)! > hasty.firstIndex(of: 3)!, "a hasty page would show the older one last: \(hasty)")
    }

    /// What a page shows. Its first look is slow: before it is done, the minutes go from 1 to 2 and 3. When the page has shown
    /// that, the game that was just left writes its last note. Then the page goes, and there is one more.
    @MainActor static func shown(patience: Double, by page: @escaping Page) async throws -> (shown: [Double], looked: [Double]) {
        let folder = FileManager.default.temporaryDirectory.appending(path: "diary-page-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: folder) }
        let file = DiaryFile(url: folder.appending(path: "play-diary.json")), start = Date()
        @Sendable func note(minutes: Double) { try! file.note(Visit(game: "a", title: "A", start: start, seconds: minutes * 60), since: 0) }
        note(minutes: 1)
        let hasRead = DispatchSemaphore(value: 0), goOn = DispatchSemaphore(value: 0), looked = Heard(), shown = Heard(), gone = Heard()
        DispatchQueue.global().async {
            hasRead.wait()
            note(minutes: 2)
            note(minutes: 3)
            let limit = Date() + patience   // for another look to overtake it, if it can
            while !shown.all.contains(3), Date() < limit { Thread.sleep(forTimeInterval: 0.01) }
            goOn.signal()
        }
        DispatchQueue.global().asyncAfter(deadline: .now() + 60) { preconditionFailure("a page isn't told of a change") }
        let task = Task {
            await page(file, { file in
                let minutes = file.read().seconds(of: "a") / 60
                looked.add(minutes)
                if minutes == 1 { hasRead.signal(); goOn.wait() }
                return minutes
            }) { minutes in
                shown.add(minutes)
                if minutes == 4 { gone.add(1) }
                else if shown.all.contains(1), shown.all.contains(3) { DispatchQueue.global().asyncAfter(deadline: .now() + 0.1) { note(minutes: 4) } }
            }
        }
        while gone.all.isEmpty { try await Task.sleep(for: .milliseconds(10)) }
        task.cancel()
        await task.value
        note(minutes: 5)
        try await Task.sleep(for: .milliseconds(200))
        return (shown.all, looked.all)
    }

    @MainActor static func aPageThatGoes() async throws {
        let file = DiaryFile(url: FileManager.default.temporaryDirectory.appending(path: "no-diary-\(UUID().uuidString).json"))
        let looks = Heard(), shown = Heard(), goOn = DispatchSemaphore(value: 0)
        let page = Task {
            await file.follow({ _ in looks.add(1); goOn.wait(); return 1.0 }) { shown.add($0) }
        }
        while looks.all.isEmpty { try await Task.sleep(for: .milliseconds(10)) }
        page.cancel()
        goOn.signal()
        await page.value
        check(shown.all.isEmpty, "a look that ends after its page has gone shows nothing: \(shown.all)")
    }
}

final class Heard: @unchecked Sendable {
    private let lock = NSLock()
    private var heard: [Double] = []
    func add(_ seconds: Double) { lock.withLock { heard.append(seconds) } }
    var all: [Double] { lock.withLock { heard } }
}
