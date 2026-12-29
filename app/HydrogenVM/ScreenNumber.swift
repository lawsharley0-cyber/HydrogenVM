import Foundation
#if canImport(CoreGraphics)
import CoreGraphics   // Apple platforms; Foundation on Linux exports the same geometry types
#endif

// "Change a number": reading what stands on the screen, and the steps from "350 coins" to "9,999 coins". No UI here:
// tools/tests/swift/NumberTests.swift tests it. The search itself is the engine's (runtime/NumberFinder.hpp).

/// A number as a game shows it: "1,440", "12.5K", "2.50" or "1:30".
struct ScreenNumber: Equatable, Sendable {
    let text: String
    let value: Double
    /// How much further the real number may be than what is shown: "12.5K" may be 12,512.
    let step: Double
    /// In minutes and seconds. The value is in seconds.
    let isTime: Bool

    init(value: Double, step: Double = 1, isTime: Bool = false, text: String? = nil) {
        self.value = value
        self.step = step
        self.isTime = isTime
        self.text = text ?? Self.text(value, isTime: isTime)
    }

    /// What the player typed. nil: that is no number. `pointIsDecimal`: 1.234 is a bit more than one, and not 1,234.
    init?(_ typed: String, pointIsDecimal: Bool = false) {
        let found = Self.all(in: typed, pointIsDecimal: pointIsDecimal)
        guard found.count == 1, let only = found.first, typed[..<only.range.lowerBound].allSatisfy(\.isWhitespace),
              typed[only.range.upperBound...].allSatisfy(\.isWhitespace) else { return nil }
        self = only.number
    }

    /// Every number in a line of text, such as "Level 3   1,440 coins".
    static func all(in line: String, pointIsDecimal: Bool = false) -> [(range: Range<String.Index>, number: ScreenNumber)] {
        var letters = Array(line)
        // A round letter beside a digit is a zero that was read wrongly.
        for i in letters.indices where letters[i] == "O" || letters[i] == "o" {
            if (i > 0 && isDigit(letters[i - 1])) || (i + 1 < letters.count && isDigit(letters[i + 1])) { letters[i] = "0" }
        }
        func digits(from start: Int) -> Int {
            var end = start
            while end < letters.count, isDigit(letters[end]) { end += 1 }
            return end - start
        }
        var found: [(Range<String.Index>, ScreenNumber)] = []
        var i = 0
        while i < letters.count {
            guard isDigit(letters[i]) else { i += 1; continue }
            var end = i + digits(from: i), marks: [(mark: Character, digits: Int)] = []
            let lead = end - i
            while end < letters.count, separators.contains(letters[end]) || letters[end] == ":", case let more = digits(from: end + 1), more > 0 {
                marks.append((letters[end], more))
                end += 1 + more
            }
            var many = 1.0
            if end < letters.count, let size = sizes[letters[end]], end + 1 == letters.count || !letters[end + 1].isLetter, !marks.contains(where: { $0.mark == ":" }) {
                many = size
                end += 1
            }
            var start = i
            if start > 0, letters[start - 1] == "-" || letters[start - 1] == "\u{2212}", start == 1 || letters[start - 2].isWhitespace { start -= 1 }
            if let (value, step, isTime) = read(letters[i..<end].filter { !sizes.keys.contains($0) }, lead: lead, marks: marks, many: many, pointIsDecimal: pointIsDecimal) {
                let range = line.index(line.startIndex, offsetBy: start)..<line.index(line.startIndex, offsetBy: end)
                found.append((range, ScreenNumber(value: start < i ? -value : value, step: step, isTime: isTime, text: String(letters[start..<end]))))
            }
            i = end
        }
        return found
    }

    private static let separators: Set<Character> = [",", ".", "'", "\u{2019}", "\u{00A0}", "\u{202F}", "\u{2009}"]
    // A small "m" is more often meters than millions.
    private static let sizes: [Character: Double] = ["K": 1e3, "k": 1e3, "M": 1e6, "B": 1e9]
    private static func isDigit(_ letter: Character) -> Bool { letter.isASCII && letter.isNumber }

    private static func read(_ letters: [Character], lead: Int, marks: [(mark: Character, digits: Int)], many: Double, pointIsDecimal: Bool) -> (Double, Double, Bool)? {
        let parts = String(letters).split { !$0.isASCII || !$0.isNumber }.map(String.init)
        if marks.contains(where: { $0.mark == ":" }) {
            guard marks.count <= 2, marks.allSatisfy({ $0.mark == ":" && $0.digits == 2 }), lead <= 3 else { return nil }
            var seconds = 0.0
            for (n, part) in parts.enumerated() {
                guard let value = Double(part), n == 0 || value < 60 else { return nil }
                seconds = seconds * 60 + value
            }
            return (seconds, 1, true)
        }
        var fraction = 0
        if let last = marks.last, last.mark == "." || last.mark == "," {
            let isAlone = !marks.dropLast().contains { $0.mark == last.mark }
            // 1.500 is fifteen hundred in half of the world, and games don't show thousandths.
            let isGroup = !(pointIsDecimal && last.mark == ".") && last.digits == 3 && marks.allSatisfy { $0.mark == last.mark } && parts[0] != "0" && lead <= 3 && !(many > 1 && last.mark == "." && isAlone)
            if !isGroup {
                guard isAlone else { return nil }   // 1.2.3 is a version
                fraction = last.digits
            }
        }
        let groups = fraction > 0 ? marks.dropLast() : marks[...]
        guard groups.allSatisfy({ $0.digits == 3 }), groups.isEmpty || lead <= 3 else { return nil }
        let all = parts.joined()
        guard all.count <= 15, let value = Double(all) else { return nil }
        let step = many / pow(10, Double(fraction))
        // Not times the step: 2.5 is exact, and 25 * 0.1 is not.
        return (value * many / pow(10, Double(fraction)), step, false)
    }

    static func text(_ value: Double, isTime: Bool = false) -> String {
        guard isTime, value >= 0, value < 360_000 else { return value.formatted(.number.precision(.fractionLength(0...2))) }
        let seconds = Int(value)
        func two(_ n: Int) -> String { n < 10 ? "0\(n)" : "\(n)" }
        return seconds < 3600 ? "\(seconds / 60):\(two(seconds % 60))" : "\(seconds / 3600):\(two(seconds / 60 % 60)):\(two(seconds % 60))"
    }

    /// A few new numbers to choose from, each larger than the last.
    var suggestions: [Double] {
        if isTime { return [300, 600, 3599] }
        var next = 9.0
        while next <= abs(value) { next = next * 10 + 9 }
        return [next, next * 10 + 9, next * 100 + 99].filter { $0 < 1e12 }
    }
}

/// What the player types with the page's own keys.
struct NumberPad: Equatable {
    static let keys: [[Character]] = [["1", "2", "3", Self.back], ["4", "5", "6", "K"], ["7", "8", "9", "M"], [".", "0", ":", "B"]]
    static let back: Character = "\u{232B}"

    private(set) var text = ""
    /// It stands there already, from the picture or a suggestion: the first key starts another number.
    private(set) var isFilled = false
    /// The point in it, if there is one, comes from the "." key. On a game's screen, 1.440 is a large number.
    private var hasTypedPoint = false

    var number: ScreenNumber? { ScreenNumber(text, pointIsDecimal: hasTypedPoint) }
    /// With the thousands apart, as soon as there are any.
    var shown: String {
        guard text.count > 3, text.allSatisfy(\.isNumber), let value = Double(text) else { return text }
        return ScreenNumber.text(value)
    }

    mutating func fill(_ text: String) {
        self.text = text
        isFilled = !text.isEmpty
        hasTypedPoint = false
    }
    mutating func press(_ key: Character) {
        if key == Self.back {
            if isFilled { text = "" } else { _ = text.popLast() }
            isFilled = false
            return
        }
        if isFilled, key.isNumber || text.isEmpty { text = "" }
        isFilled = false
        let hasSize = text.last?.isLetter == true
        switch key {
        case "K", "M", "B":
            guard !text.isEmpty, !text.contains(":"), text.last != "." else { return }
            if hasSize { text.removeLast() }
            text.append(key)
        case ".":
            guard !hasSize, !text.contains("."), !text.contains(":") else { return }
            text += text.isEmpty ? "0." : "."
            hasTypedPoint = true
        case ":":
            guard !hasSize, let last = text.last, last.isNumber, !text.contains("."), text.count(where: { $0 == ":" }) < 2 else { return }
            text.append(key)
        default:
            guard key.isNumber, !hasSize, text.count < 15 else { return }
            if text == "0" { text = "" }
            text.append(key)
        }
    }
}

/// A number that was read in the picture of the game.
struct NumberSpot: Identifiable, Equatable, Sendable {
    var id: String { "\(number.text) \(place.minX) \(place.minY)" }
    let number: ScreenNumber
    /// As parts of the picture's width and height, from its upper left corner.
    let place: CGRect

    /// The one that a finger meant, if it was near one.
    static func at(_ point: CGPoint, in spots: [NumberSpot], reach: CGFloat = 0.06) -> NumberSpot? {
        spots.map { ($0, $0.distance(to: point)) }.filter { $0.1 <= reach }.min { $0.1 < $1.1 }?.0
    }
    /// The same number later: it stands about where it stood, but may have more digits now, or fewer.
    func later(in spots: [NumberSpot]) -> NumberSpot? {
        spots.filter { $0.number.isTime == number.isTime && $0.place.height < place.height * 1.6 && $0.place.height > place.height * 0.6 }
            .map { ($0, $0.apart(from: place)) }.filter { $0.1 <= 0.04 }.min { $0.1 < $1.1 }?.0
    }
    /// Require one unambiguous reading before automatically narrowing a search.
    /// A manual correction is safer than losing all matches to a neighbouring counter.
    func observedChange(in spots: [NumberSpot]) -> NumberSpot? {
        let candidates = spots.filter { later(in: [$0]) != nil }
        guard let first = candidates.first, first.number.value != number.value,
              candidates.allSatisfy({ $0.number.value == first.number.value }) else { return nil }
        return later(in: candidates)
    }

    private func distance(to point: CGPoint) -> CGFloat {
        hypot(max(place.minX - point.x, 0, point.x - place.maxX), max(place.minY - point.y, 0, point.y - place.maxY))
    }
    /// How far one of its edges or its middle went, whichever stayed best.
    private func apart(from other: CGRect) -> CGFloat {
        min(abs(place.minX - other.minX), abs(place.midX - other.midX), abs(place.maxX - other.maxX)) + abs(place.midY - other.midY)
    }
}

/// What the engine says.
struct NumberAnswer: Equatable, Sendable {
    enum Kind: Int, Sendable { case done, nothing, everywhere, tooBig, internet, notNow, partly }
    var kind: Kind
    var places = 0
    var most = 0.0
    var id = 0

    /// After "put back": nothing of the change is left. What is gone needs nothing more.
    var isUndone: Bool { kind == .done || kind == .nothing }
}

/// A number that the player changed. It can be changed again, put back, or kept as it is.
struct FoundNumber: Identifiable, Equatable, Sendable {
    static let names = ["Coins", "Gems", "Lives", "Energy", "Points", "Health", "Speed", "Ammo"]
    let id: Int
    var name: String
    var value: Double
    /// What the game had. That may be more than its screen showed: 12,512 for 12.5K.
    var before: Double
    var isKept = false
    /// The game threw away what the number was in.
    var isLost = false
    var isTime = false

    var shown: String { ScreenNumber.text(value, isTime: isTime) }
}

/// From the number that stands on the screen to the one that the player wants.
struct NumberHunt: Equatable {
    enum Step: Equatable {
        /// Which number is it?
        case ask
        /// Too many places have it. The player goes back to the game, where it has to become another number.
        case play
        /// What does it say now?
        case again
        /// Few enough places: what should it be?
        case choose
        /// It is changed: go and look.
        case look(Int)
        /// Back from there: did it work?
        case check(Int)
        /// Another new number for one that was found before.
        case edit(Int)
    }
    enum Note: Equatable {
        case zero, tooMany, notThere, notTogether(String, String), tooBig(Double), internet, notNow, gone, didNotWork, changed(String, String), putBack(String), notAllBack(String)
    }

    /// So many places at most are changed without asking for another round.
    static let few = 20
    /// As many as the engine changes at once.
    static let most = 1000

    private(set) var step = Step.ask
    private(set) var note: Note?
    /// What the player typed so far.
    private(set) var seen: [ScreenNumber] = []
    private(set) var places = 0
    /// Another round left as many places as there were: they all belong to the number.
    private(set) var isStuck = false
    private var behind = Step.ask   // the edit

    /// It said something else before: only then places drop out for sure.
    var hasMoved: Bool { seen.contains { $0.value != seen.first?.value } }
    /// The round button stands over the game, to come back with.
    var isUnderway: Bool {
        switch step {
        case .ask, .edit: false
        default: true
        }
    }
    /// Nobody has to wait for the last place to be found.
    var canTryNow: Bool { step == .play && places > 0 && places <= (hasMoved ? Self.most : 10) }
    var typesNumber: Bool {
        switch step {
        case .ask, .again, .choose, .edit: true
        default: false
        }
    }
    var isTime: Bool { seen.last?.isTime == true }

    mutating func searched(_ shown: ScreenNumber, _ answer: NumberAnswer) {
        note = nil
        switch answer.kind {
        case .done:
            isStuck = !seen.isEmpty && seen.last?.value != shown.value && answer.places == places
            seen.append(shown)
            places = answer.places
            step = hasMoved && (places <= Self.few || isStuck && places <= Self.most) ? .choose : .play
        case .nothing:
            if let last = seen.last { note = .notTogether(last.text, shown.text) } else { note = .notThere }
        case .everywhere:
            self = NumberHunt()
            note = shown.value == 0 ? .zero : .tooMany
        case .internet: note = .internet
        case .notNow, .tooBig, .partly: note = .notNow
        }
    }
    mutating func tryNow() { if canTryNow { step = .choose; note = nil } }
    /// To the round before, for one more.
    mutating func moreRounds() { if step == .choose { step = .play; note = nil } }

    mutating func changed(to value: Double, _ answer: NumberAnswer, name: String = "") {
        note = nil
        switch answer.kind {
        case .done, .partly:
            if case .edit(let id) = step {
                step = behind
                note = .changed(name.isEmpty ? "Number \(id)" : name, ScreenNumber.text(value, isTime: isTime))
            } else { step = .look(answer.id) }
        case .tooBig: note = .tooBig(answer.most)
        case .internet: note = .internet
        case .notNow: note = .notNow
        case .nothing, .everywhere:
            if case .edit = step { step = behind } else { self = NumberHunt() }
            note = .gone
        }
    }
    /// From the list, or because it didn't work.
    mutating func putBack(_ name: String, _ answer: NumberAnswer) {
        switch answer.kind {
        case .done: note = .putBack(name)
        case .nothing: note = .gone
        case .partly: note = .notAllBack(name)
        case .internet: note = .internet
        default: note = .notNow
        }
    }
    mutating func edit(_ id: Int) {
        if case .edit = step {} else { behind = step }
        step = .edit(id)
        note = nil
    }
    mutating func leaveEdit() { if case .edit = step { step = behind; note = nil } }

    /// The page opens again.
    mutating func cameBack() {
        leaveEdit()
        note = nil
        switch step {
        case .play: step = .again
        case .look(let id): step = .check(id)
        default: break
        }
    }
    mutating func startOver(_ note: Note? = nil) {
        self = NumberHunt()
        self.note = note
    }

    // MARK: Words

    func title(_ numbers: [FoundNumber] = []) -> String {
        switch step {
        case .ask: return "Which number do you want to change?"
        case .play:
            let last = seen.last?.text ?? ""
            return places == 1 ? "One place in the game says \(last)." : "\(places.formatted()) places in the game say \(last)."
        case .again: return "What does it say now?"
        case .choose: return "Got it! What should it be?"
        case .look(let id):
            return "Done! It\u{2019}s \(numbers.first { $0.id == id }?.shown ?? "changed") now."
        case .check: return "Did it work?"
        case .edit(let id): return "What should \(numbers.first { $0.id == id }?.name ?? "it") be?"
        }
    }
    func hint(hasPicture: Bool) -> String {
        let last = seen.last?.text ?? ""
        switch step {
        case .ask: return hasPicture ? "Tap it in the picture, or type what the screen shows." : "Type what the screen shows."
        case .play:
            return places == 1 ? "To be sure that it\u{2019}s the right one, let it change in the game: spend a few, or earn some. Then come back with the round 123 button."
                : "Now let it change in the game: spend a few, or earn some. Then come back with the round 123 button, and the app sees which place went along."
        case .again: return "It said \(last) before."
        case .choose: return "It says \(last) now."
        case .look, .check: return "Many games only draw a number when it next changes. If it still looks the same, spend or earn a little."
        case .edit: return "It changes right away."
        }
    }
    /// 1...3, for the steps that lead to a new number.
    var stage: Int? {
        switch step {
        case .ask: 1
        case .play, .again: 2
        case .choose: 3
        default: nil
        }
    }
}

extension NumberHunt.Note {
    var text: String {
        switch self {
        case .zero: "0 is everywhere in a game. Earn a few first, then look for that number."
        case .tooMany: "Too many places have that number. Try again when it\u{2019}s a larger one."
        case .notThere: "The app can\u{2019}t find that number in the game. Check that you typed it as it stands there."
        case .notTogether(let before, let now): "No place went from \(before) to \(now). Check the number, or start over."
        case .tooBig(let most): "The game only has room for \(ScreenNumber.text(most)) there."
        case .internet: "This game may use the internet, so its numbers stay as they are: other people play there too. Switch off \u{201C}Allow internet\u{201D} under More, and start the game again."
        case .notNow: "The game isn\u{2019}t ready for that yet. Try again in a moment."
        case .gone: "The game keeps that number somewhere else now. Look for it once more."
        case .didNotWork: "Everything is as it was. Coins, gems and lives usually work. A total, like a score, may not: some games add it up anew all the time."
        case .changed(let name, let value): "\(name): \(value) from now on."
        case .putBack(let name): "\(name) is as it was."
        case .notAllBack(let name): "\(name) isn't all back yet. Try it once more."
        }
    }
    var isGood: Bool {
        switch self {
        case .changed, .putBack: true
        default: false
        }
    }
}
