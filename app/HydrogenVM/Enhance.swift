import Foundation

/// How smoothly a game ran, from the pictures it showed in each second.
struct PictureMeter: Equatable, Sendable {
    /// A start is always rough.
    static let settle = 10
    /// Fewer seconds than this say nothing.
    static let enough = 40

    private(set) var seconds: [Int] = []
    private var skip = settle

    /// Call once a second. `isPlaying`: not paused, and no window over the game.
    mutating func add(frames: Int, isPlaying: Bool) {
        guard isPlaying else { skip = max(skip, 2); return }
        guard skip == 0 else { skip -= 1; return }
        // It is loading, or shows a page on which nothing moves.
        guard frames > 0 else { return }
        seconds.append(frames)
        // The last ten minutes tell enough.
        if seconds.count > 600 { seconds.removeFirst() }
    }

    var hasEnough: Bool { seconds.count >= Self.enough }

    /// Made for 60 pictures a second: it ever got well above 30.
    var isFast: Bool { !seconds.isEmpty && seconds.sorted()[seconds.count * 9 / 10] > 33 }

    /// How close it came to 30 and to 60 pictures a second.
    var speed: Speed {
        func score(_ goal: Double) -> Double { seconds.isEmpty ? 0 : seconds.reduce(0) { $0 + min(1, Double($1) / goal) } / Double(seconds.count) }
        return Speed(of30: score(30), of60: score(60))
    }
    /// 0...1, for this visit alone.
    var score: Double { speed.score(isFast: isFast) }

    struct Speed: Codable, Equatable, Sendable {
        var of30 = 0.0, of60 = 0.0
        /// 0...1: how close it came to the speed that the game was made for.
        func score(isFast: Bool) -> Double { isFast ? of60 : of30 }
    }
}

/// "Enhance for me": begins with the best picture that the app can make, and takes back what this phone is too slow for or
/// what doesn't suit the game. It measures while the player simply plays, and asks afterwards what no program can tell:
/// whether a game looks right. What changes how a game plays, 60 pictures a second or another shape of the screen, it only
/// offers, one after the other, and each stays only if it went well.
struct Enhancement: Codable, Equatable, Sendable {
    /// The settings it chooses between.
    struct Setup: Codable, Equatable, Sendable {
        /// Times the game's own resolution: 1...3.
        var scale = 1
        var fills = false
        var sharp = false
        /// "Unlock frame rate": 60 pictures a second in a game that holds itself at 30.
        var unlocked = false

        /// "the sharpest picture, a full screen and crisp edges"
        var words: String {
            let parts = [scale > 2 ? "the sharpest picture" : scale > 1 ? "a sharper picture" : nil, fills ? "a full screen" : nil, sharp ? "crisp edges" : nil,
                         unlocked ? "60 pictures a second" : nil].compactMap { $0 }
            switch parts.count {
            case 0: return "the game\u{2019}s own picture"
            case 1: return parts[0]
            default: return parts.dropLast().joined(separator: ", ") + " and " + parts.last!
            }
        }
    }
    enum Answer: Sendable { case right, wrong }
    enum Ending: String, Codable, Sendable {
        /// Smooth, and it looks right.
        case best
        /// Nothing smoother is left to try.
        case slowest
        /// Less picture didn't make it smoother, so it is the game itself that is slow.
        case notThePicture
        /// Nothing was left that looked right.
        case original
    }
    /// What it offers once the game runs well.
    enum Extra: String, Codable, Sendable { case sharper, smoother, fuller }
    enum Question: Equatable, Sendable { case looksRight, offer(Extra), result(Extra) }

    /// How a game ran before, with the settings that the player had.
    struct Known: Codable, Equatable, Sendable {
        let setup: Setup
        let speed: PictureMeter.Speed
        let isFast: Bool
    }

    /// What the next start of the game uses, and what the player keeps in the end.
    private(set) var setup: Setup
    /// As it was before, for "Undo".
    let before: Setup
    private(set) var ending: Ending?
    private var stage = Stage.picture
    private enum Stage: Codable, Equatable, Sendable {
        case picture
        /// The search for speed is over, and the player says whether it looks right. Then it is this.
        case settles(Ending, Setup)
        case offers(Extra)
        /// `from`: what it goes back to.
        case tries(Extra, from: Kept)
        case asks(Extra, from: Kept)
    }
    /// Settings that went well, and how smooth the game was with them.
    private struct Kept: Codable, Equatable, Sendable { let setup: Setup; let fine: PictureMeter.Speed? }
    private var extras: [Extra] = []
    /// One that this phone was too slow for.
    private(set) var tooMuch: Extra?
    private let known: Known?
    /// One visit has shown that the game was made for 60 pictures a second. From then on every visit is measured by that,
    /// those before it too: with less to draw, a game may only then get above 30.
    private var isFast = false
    /// How smooth it was with what is kept.
    private var fine: PictureMeter.Speed?
    /// What was taken back for speed, and how smooth it was with it.
    private var slower: Slower?
    private struct Slower: Codable, Equatable, Sendable { let setup: Setup; let speed: PictureMeter.Speed }
    /// Set while the settings are being written.
    private var move: Move?
    /// What becomes of the record when they are.
    private enum Move: String, Codable, Sendable { case stays, goes }

    static let smooth = 0.9, better = 0.05
    /// 42 pictures a second are still more than 30.
    static let worthIt = 0.7

    /// `drawsWithGPU`: the software renderer always draws in the game's own size. `canUnlock`: an iPhone game. `canFill`: the
    /// player hasn't found out before that this game breaks on a taller screen, it isn't an iPad game, which has a screen of
    /// another shape, and it doesn't play inside the old phone.
    init(before: Setup, drawsWithGPU: Bool, canUnlock: Bool, canFill: Bool, known: Known? = nil) {
        self.before = before
        // It is only about the picture, so it counts for that one alone.
        self.known = known?.setup == before ? known : nil
        isFast = self.known?.isFast ?? false
        setup = before
        // Whoever unlocked the frame rate wants speed first, and gets the sharper picture offered when there is some to spare.
        setup.scale = drawsWithGPU && !before.unlocked ? 3 : 1
        setup.sharp = drawsWithGPU
        if drawsWithGPU, before.unlocked { extras.append(.sharper) }
        if canUnlock, !before.unlocked { extras.append(.smoother) }
        if canFill, !before.fills { extras.append(.fuller) }
        if setup.scale == 1, !setup.sharp, extras.isEmpty { ending = .best }
    }
    /// One that is over, and went well.
    private init(finished setup: Setup, before: Setup) { (self.setup, self.before, known, ending) = (setup, before, nil, .best) }

    var isTrying: Bool { ending == nil }
    var question: Question? {
        guard isTrying else { return nil }
        switch stage {
        case .picture, .tries: return nil
        case .settles: return .looksRight
        case .offers(let extra): return .offer(extra)
        case .asks(let extra, _): return .result(extra)
        }
    }

    /// The game was closed. Too short a visit counts as none, and so does one that ended with an answer still to come.
    /// `drawn`: how many times its own size the game was drawn in, as the engine stops where this display has no use for more.
    mutating func played(_ meter: PictureMeter, drawn: Int = 3) {
        guard isTrying, meter.hasEnough else { return }
        let speed = meter.speed
        switch stage {
        case .picture:
            setup.scale = min(setup.scale, max(drawn, 1))
            isFast = isFast || meter.isFast
            measured(speed)
        case .tries(let extra, let from):
            setup.scale = min(setup.scale, max(drawn, 1))
            tried(extra, from, speed)
        case .settles, .offers, .asks: return
        }
    }

    /// The game stopped by itself, which can't be right. No question is needed.
    mutating func crashed() {
        guard isTrying else { return }
        switch stage {
        case .picture, .settles: looksWrong()
        case .tries(_, let from), .asks(_, let from): goBack(to: from)
        case .offers: return   // it had run well with this already
        }
    }

    mutating func answer(_ answer: Answer) {
        guard isTrying else { return }
        switch (stage, answer) {
        case (.picture, _), (.tries, _): return
        case (.settles, .wrong): looksWrong()
        case (.settles(let end, let last), .right):
            setup = last
            if end == .best { offerNext() } else { ending = end }
        case (.offers(let extra), .right):
            let from = Kept(setup: setup, fine: fine)
            switch extra {
            case .sharper: setup.scale = 3
            case .smoother: setup.unlocked = true
            case .fuller: setup.fills = true
            }
            stage = .tries(extra, from: from)
        case (.offers, .wrong), (.asks, .right): offerNext()
        case (.asks(_, let from), .wrong): goBack(to: from)
        }
    }

    /// What the visit that began with this has shown. `now`: the one that fits the settings as they are when it ends. nil: it
    /// is another one or none, as the player changed something meanwhile, and that stays.
    func ended(_ meter: PictureMeter, drawn: Int = 3, crashed: Bool, now: Enhancement?) -> Enhancement? {
        guard isTrying, self == now else { return nil }
        var new = self
        if crashed { new.crashed() } else { new.played(meter, drawn: drawn) }
        return new
    }

    /// The same for the question, which may have been on the page for a while.
    func answered(_ answer: Answer, now: Enhancement?) -> Enhancement? {
        guard self == now else { return nil }
        var new = self
        new.answer(answer)
        return new
    }

    /// With the frame rate unlocked it is about 60 pictures a second, also in a game that comes nowhere near them.
    private func score(_ speed: PictureMeter.Speed) -> Double { speed.score(isFast: isFast || setup.unlocked) }

    /// What can go wrong, the most likely first. How fast it was with that doesn't count any more.
    private mutating func looksWrong() {
        slower = nil
        stage = .picture
        extras.removeAll { $0 == .sharper }
        if setup.scale > 1 { setup.scale = 1 } else { setup.sharp = false }
        if setup.scale == 1, !setup.sharp { ending = .original }
    }

    /// Speed is not asked about: a picture that is too much for the phone is gone the next time.
    private mutating func measured(_ speed: PictureMeter.Speed) {
        let score = score(speed)
        if let last = slower, score < self.score(last.speed) + Self.better {
            stage = .settles(.notThePicture, last.setup)   // then the player may as well have the better picture
        } else if score >= Self.smooth {
            stage = .settles(.best, setup)
            fine = speed
        } else if slower == nil, let known, score >= self.score(known.speed) - Self.better {
            stage = .settles(.notThePicture, setup)   // it was no faster before
        } else {
            let was = setup
            if setup.scale > 1 { setup.scale -= 1 } else if setup.sharp { setup.sharp = false } else { stage = .settles(.slowest, setup); return }
            slower = Slower(setup: was, speed: speed)
        }
    }

    private mutating func tried(_ extra: Extra, _ from: Kept, _ speed: PictureMeter.Speed) {
        let score = score(speed)
        // A game that has settled for a little less than 60 doesn't have to do better with the next one.
        let enough = extra == .smoother ? (setup.scale == 1 ? Self.worthIt : Self.smooth) : min(Self.smooth, fine.map { self.score($0) - Self.better } ?? 1)
        if score >= enough { stage = .asks(extra, from: from); fine = speed; return }
        // For 60 pictures a second the others may be a little smaller.
        if extra == .smoother, setup.scale > 1 { setup.scale = 1; return }
        if extra == .sharper, setup.scale > 2 { setup.scale = 2; return }
        tooMuch = extra
        goBack(to: from)
    }

    private mutating func goBack(to kept: Kept) {
        (setup, fine, stage) = (kept.setup, kept.fine, .picture)
        offerNext()
    }

    private mutating func offerNext() {
        while !extras.isEmpty {
            let extra = extras.removeFirst()
            if extra == .smoother, isFast { continue }   // it doesn't hold itself back
            stage = .offers(extra)
            return
        }
        ending = .best
    }
}

extension Enhancement.Question {
    var title: String {
        switch self {
        case .looksRight, .result(.sharper): "Did everything look right?"
        case .offer(.sharper): "Try a sharper picture?"
        case .offer(.smoother): "Try 60 pictures a second?"
        case .offer(.fuller): "Try the full screen?"
        case .result(.smoother): "Was the speed right?"
        case .result(.fuller): "Could you reach every button?"
        }
    }
    func message(_ setup: Enhancement.Setup) -> String {
        switch self {
        case .looksRight, .result(.sharper): "The game ran with \(setup.words). Buttons in the wrong place or a broken picture mean no. How fast it is gets measured, so don\u{2019}t mind that."
        case .offer(.sharper): "The game runs smoothly in its own size. How much more this iPhone can draw is measured while you play."
        case .offer(.smoother): "The game runs smoothly at the 30 it was made for. With 60, a few games play too fast, so you\u{2019}re asked afterwards."
        case .offer(.fuller): "The game gets a screen shaped like this iPhone. In a few games buttons then end up outside of it, so you\u{2019}re asked afterwards."
        case .result(.smoother): "If everything moved too fast, say no, and the game goes back to 30 pictures a second."
        case .result(.fuller): "If something was cut off, or there was a black strip, say no, and the game gets its own screen back."
        }
    }
    var yes: String { if case .offer = self { "Try it" } else { "Yes" } }
    var no: String {
        switch self {
        case .looksRight, .result(.sharper): "No, something was off"
        case .offer: "No, leave it"
        case .result(.smoother): "No, too fast"
        case .result(.fuller): "No, something was missing"
        }
    }
}

extension Enhancement {
    private static let prefix = PlaySettings.key(.enhance, "")
    private static func key(_ bundleID: String) -> String { PlaySettings.key(.enhance, bundleID) }
    private static func read<Kept: Decodable>(_ key: String, _ defaults: UserDefaults) -> Kept? {
        defaults.data(forKey: key).flatMap { try? JSONDecoder().decode(Kept.self, from: $0) }
    }
    private static func write(_ one: (some Encodable)?, _ key: String, _ defaults: UserDefaults) {
        if let one, let data = try? JSONEncoder().encode(one) { defaults.set(data, forKey: key) } else { defaults.removeObject(forKey: key) }
    }

    static func load(_ bundleID: String, defaults: UserDefaults = .standard) -> Enhancement? { read(key(bundleID), defaults) }
    static func save(_ one: Enhancement?, _ bundleID: String, defaults: UserDefaults = .standard) { write(one, key(bundleID), defaults) }

    /// Keeps the record and the settings that belong to it. What is about to be written is in the record before, so if the
    /// phone goes dark in the middle, `finishMoves` does the rest: a try is never on without its question, and one that was
    /// taken back never stays on.
    func keep(_ bundleID: String, defaults: UserDefaults = .standard, settings: (Setup) -> Void) { moves(.stays, bundleID, defaults, settings) }

    /// "Undo": what the player had before, and no record.
    func undo(_ bundleID: String, defaults: UserDefaults = .standard, settings: (Setup) -> Void) { moves(.goes, bundleID, defaults, settings) }

    private func moves(_ move: Move, _ bundleID: String, _ defaults: UserDefaults, _ settings: (Setup) -> Void) {
        var done = self
        done.move = move
        Self.save(done, bundleID, defaults: defaults)
        settings(move == .goes ? before : setup)
        done.move = nil
        Self.save(move == .goes ? nil : done, bundleID, defaults: defaults)
    }

    /// Call once, when the app starts.
    static func finishMoves(defaults: UserDefaults = .standard, settings: (Setup, _ bundleID: String) -> Void) {
        for key in defaults.dictionaryRepresentation().keys where key.hasPrefix(prefix) {
            guard let one: Enhancement = read(key, defaults), let move = one.move else { continue }
            let id = String(key.dropFirst(prefix.count))
            one.moves(move, id, defaults) { settings($0, id) }
        }
    }

    /// How the game ran on a visit without a search, for one that begins later.
    static func note(_ meter: PictureMeter, with setup: Setup, _ bundleID: String, defaults: UserDefaults = .standard) {
        guard meter.hasEnough else { return }
        write(Known(setup: setup, speed: meter.speed, isFast: meter.isFast), PlaySettings.key(.speed, bundleID), defaults)
    }
    static func known(_ bundleID: String, defaults: UserDefaults = .standard) -> Known? { read(PlaySettings.key(.speed, bundleID), defaults) }

    /// The one for this game, as long as nobody moved a switch by hand since: then the player knows better.
    static func valid(_ bundleID: String, now: Setup, defaults: UserDefaults = .standard) -> Enhancement? {
        load(bundleID, defaults: defaults).flatMap { $0.setup == now ? $0 : nil }
    }

    /// The settings as they are now.
    static func current(_ bundleID: String, higherResolution: Bool, fills: Bool, unlocked: Bool, defaults: UserDefaults = .standard) -> Setup {
        let choice = PlaySettings.choice(bundleID, defaults: defaults)
        return Setup(scale: higherResolution ? choice.scale : 1, fills: fills, sharp: choice.sharp2D, unlocked: unlocked)
    }

    /// The first version (December 2026) turned the full screen on without asking, and it left slow games with nine times as
    /// much to draw. What it had not finished well goes back to what the player had, and `restore` gets that. What it had
    /// stays, and so does "Undo". Not where the player has moved a switch since: then it is as they want it. `now`: the
    /// settings as they are.
    static func takeBackFirstVersion(defaults: UserDefaults = .standard, now: (_ bundleID: String) -> Setup, restore: (_ before: Setup, _ bundleID: String) -> Void) {
        struct First: Decodable {
            struct Setup: Decodable { let scale: Int, fills: Bool, sharp: Bool }
            let setup: Setup, before: Setup, ending: Ending?
        }
        for key in defaults.dictionaryRepresentation().keys where key.hasPrefix(prefix) {
            let current: Enhancement? = read(key, defaults)
            guard current == nil else { continue }
            var kept: Enhancement?
            // Last of all. If the app is closed in the middle, the next start has the first version's record, or one to finish.
            defer { write(kept, key, defaults) }
            guard let first: First = read(key, defaults) else { continue }
            let id = String(key.dropFirst(prefix.count)), now = now(id)
            guard now.scale == first.setup.scale, now.fills == first.setup.fills, now.sharp == first.setup.sharp else { continue }
            // It knew nothing of the frame rate, so that stays.
            let before = Setup(scale: first.before.scale, fills: first.before.fills, sharp: first.before.sharp, unlocked: now.unlocked)
            let done = Enhancement(finished: now, before: before)
            if first.ending == .best { kept = done } else { done.undo(id, defaults: defaults) { restore($0, id) } }
        }
    }

    /// For the game's page.
    var detail: String {
        let known = tooMuch.map { extra in
            switch extra {
            case .sharper: ". A sharper picture was too much for it"
            case .smoother: ". 60 pictures a second were too much for it"
            case .fuller: ". A full screen was too much for it"
            }
        } ?? ""
        switch ending {
        case nil:
            switch question {
            case nil: return "Trying \(setup.words). Just play for a minute or two"
            case .offer: return "It runs smoothly. Tap to see what else it can do"
            case .looksRight, .result: return "One question about your last game"
            }
        case .best: return "Runs smoothly with \(setup.words)\(known)"
        case .slowest: return "Chosen: \(setup.words), as this game needs all the speed there is"
        case .notThePicture: return "Chosen: \(setup.words). The game is a little slow, but not because of the picture"
        case .original: return "The game\u{2019}s own picture suits it best"
        }
    }
}
