import AVFoundation
import SwiftUI

/// What the player asked for besides the game itself, while it runs: effects, chaos mode, rules, "When this, then that", and
/// presents from and for other games. PlayEffect.swift and PlayRules.swift have the thinking.
@MainActor @Observable
final class PlayDirector {
    /// Words over the game for a moment.
    struct Banner: Equatable, Identifiable {
        let id: Int
        let text: String
        let symbol: String
    }
    /// A line of the game that changed the number, as the player reads it.
    struct Clue: Identifiable {
        let id: Int
        let line: GameRule.Line
        let fit: HVMRuleFit
        let down: Int, up: Int
        let before: Double, after: Double
    }
    enum Hunt { case none, watching(String), found(String, [Clue]), nothing(String) }

    let game: String
    private(set) var book = PlayBook()
    /// What is on now. Their time passes ten times a second, and nothing has to be drawn anew for that.
    private(set) var shown: [PlayEffect] = []
    private(set) var isChaos = false
    private(set) var chaosEvery = 30
    @ObservationIgnored private(set) var effects = RunningEffects()
    @ObservationIgnored private var chaos: ChaosMode
    private(set) var banner: Banner?
    private(set) var hunt = Hunt.none
    /// Rules that don't fit this version of the game.
    private(set) var strangers: Set<Int> = []
    @ObservationIgnored weak var session: HVMSession?
    /// The speed is the player's choice times that of an effect.
    @ObservationIgnored var speedChanged: () -> Void = {}
    @ObservationIgnored var buzz: () -> Void = {}
    @ObservationIgnored private let store = PlayRuleStore()
    @ObservationIgnored private var worlds = WorldMap()
    /// Presents that the game has, and that couldn't be crossed out yet: there was no room on the device.
    @ObservationIgnored private var taken: Set<UUID> = []
    @ObservationIgnored private var crossedOut = 0.0
    /// What waits for something: the player's own by their id, and those that reward in another game.
    private enum Name: Hashable { case happening(UUID), link(UUID) }
    @ObservationIgnored private var watch = MomentWatch<Name>()
    @ObservationIgnored private var random = SystemRandomNumberGenerator()
    @ObservationIgnored private var players: [AVAudioPlayer] = []
    @ObservationIgnored private var words: [(String, String)] = []
    @ObservationIgnored private var wordsLeft = 0.0
    @ObservationIgnored private var banners = 0
    @ObservationIgnored private var hasOpened = false
    @ObservationIgnored private var lastPass: TimeInterval?

    static let everyKey = "player.chaos.every"

    init(game: String) {
        self.game = game
        chaos = ChaosMode(every: UserDefaults.standard.integer(forKey: Self.everyKey))
        chaosEvery = chaos.every
    }

    /// Before the game starts, also for another try.
    func begin(_ session: HVMSession) {
        self.session = session
        book = store.book(game)
        try? changeWorlds()
        chaos = ChaosMode(every: chaos.every)
        effects = RunningEffects()
        (hunt, strangers, banner, words, hasOpened, lastPass) = (.none, [], nil, [], false, nil)
        (shown, isChaos) = ([], false)
        session.firstRules = book.rules.map(\.dictionary)
        session.pictureFolder = store.pictures(game).path(percentEncoded: false)
        watchAgain()
    }
    private func watchAgain() {
        watch = MomentWatch(book.happenings.filter(\.isOn).map { (.happening($0.id), $0.when) } + worlds.links.filter { $0.isOn && $0.from == game }.map { (.link($0.id), $0.when) })
    }

    // MARK: While the game runs

    /// Ten times a second or so, only while the player plays.
    func pass() {
        let now = ProcessInfo.processInfo.systemUptime
        defer { lastPass = now }
        guard let session, let lastPass, now - lastPass < 1 else { return }
        let seconds = now - lastPass
        if !hasOpened, session.framesPresented > 0 { open() }
        effects.pass(seconds)
        if let next = chaos.pass(seconds, using: &random) {
            effects.start(next, for: Double(chaos.every))
            show(next.title + "!", next.symbol, first: true)
        }
        if !book.rules.isEmpty {
            for event in session.takeRuleEvents() {
                if event.gift { unpacked(event.rule) }
                happen(watch.changed(rule: event.rule, before: event.before, after: event.after))
            }
        }
        happen(watch.pass(seconds))
        apply()
        if !taken.isEmpty, now - crossedOut > 5 { crossedOut = now; try? changeWorlds() }
        wordsLeft -= seconds
        if wordsLeft <= 0 {
            if let (text, symbol) = words.first {
                words.removeFirst()
                banners += 1
                banner = Banner(id: banners, text: text, symbol: symbol)
                wordsLeft = words.isEmpty ? 2.2 : 1.4
            } else if banner != nil { banner = nil }
        }
    }
    func trophy() { happen(watch.trophy()) }
    /// The game waits: so do the seconds.
    func paused() { lastPass = nil }

    /// Only when something begins or ends.
    private func apply() {
        let now = effects.all.map(\.effect)
        guard let session, now != shown else { return }
        shown = now
        session.screenEffect = effects.now(.picture)?.engineName
        session.soundEffect = effects.now(.sound)?.engineName
        speedChanged()
    }
    private func show(_ text: String, _ symbol: String, first: Bool = false) {
        if first { words.insert((text, symbol), at: 0); wordsLeft = 0 } else if words.count < 6 { words.append((text, symbol)) }
    }

    private func happen(_ names: [Name]) {
        for name in names {
            switch name {
            case .happening(let id): for deed in book.happenings.first(where: { $0.id == id })?.then ?? [] { perform(deed) }
            case .link(let id):
                guard let link = worlds.links.first(where: { $0.id == id }) else { continue }
                do {
                    try changeWorlds { $0.send(link) }
                    show("A present is on its way to \(Self.title(link.to))", "gift.fill")
                } catch { show("No room on this device for a present", "exclamationmark.triangle.fill") }
            }
        }
    }
    private func perform(_ deed: PlayDeed) {
        switch deed {
        case .effect(let effect, let seconds): effects.start(effect, for: Double(seconds)); apply()
        case .buzz: buzz()
        case .say(let text): show(text, "quote.bubble.fill")
        case .sound(let name): play(store.sounds(game).appending(path: (name as NSString).lastPathComponent))
        case .give(let rule, let much): session?.give(toRule: rule, amount: much)
        }
    }
    private func play(_ file: URL) {
        players.removeAll { !$0.isPlaying }
        guard players.count < 4, let player = try? AVAudioPlayer(contentsOf: file) else { return }
        player.play()
        players.append(player)
    }

    // MARK: Presents from other games

    /// The game shows something now.
    private func open() {
        hasOpened = true
        strangers = Set((session?.strangeRules ?? []).map(\.intValue))
        var opened: Set<UUID> = []
        for parcel in worlds.waiting(for: game) {
            switch parcel.reward {
            case .effect(let effect, let seconds):
                effects.start(effect, for: Double(min(seconds * parcel.count, 120)))
                show("From \(Self.title(parcel.from)): \(effect.title)", "gift.fill")
                opened.insert(parcel.id)
            case .give(let rule, let much):
                guard let own = book.rules.first(where: { $0.id == rule }), !strangers.contains(rule) else { continue }
                session?.give(toRule: rule, amount: much * Double(parcel.count))
                show("From \(Self.title(parcel.from)): \(GameRule.short(much * Double(parcel.count))) \(own.name), as soon as that changes", "gift.fill")
            }
        }
        if !opened.isEmpty { take(opened) }
        apply()
    }
    /// The game has it now. Until then it waits, also for the next visit.
    private func unpacked(_ rule: Int) {
        let ids = worlds.waiting(for: game).filter { $0.reward.rule == rule }.map(\.id)
        guard !ids.isEmpty else { return }
        take(Set(ids))
        show("Your present is in the game!", "gift.fill")
    }
    private func take(_ ids: Set<UUID>) {
        taken.formUnion(ids)
        try? changeWorlds()
    }
    /// Another part of the app may have changed them meanwhile. What couldn't be crossed out is with the next time.
    private func changeWorlds(_ change: (inout WorldMap) -> Void = { _ in }) throws {
        let kept = store.worlds()
        worlds = kept
        worlds.opened(taken)
        change(&worlds)
        if worlds != kept { try store.save(worlds) }
        taken = []
    }
    static func title(_ game: String) -> String { LibraryStore.shared.apps.first { $0.info.bundleIdentifier == game }?.title ?? "another game" }

    // MARK: Chaos mode

    func setChaos(on: Bool) {
        chaos.set(on: on)
        isChaos = on
        if !on { effects.stop(); apply() }
    }
    func setChaos(every seconds: Int) {
        chaos.set(every: seconds)
        chaosEvery = chaos.every
        UserDefaults.standard.set(chaos.every, forKey: Self.everyKey)
    }

    // MARK: Rules

    /// Only while the game waits. `book` comes from the page. Throws when it couldn't be kept: then it is only for this time, and
    /// the next change tries again with all of it.
    func change(_ book: PlayBook) throws {
        let isNew = book.rules != self.book.rules
        let gone = Set(self.book.rules.map(\.id)).subtracting(book.rules.map(\.id))
        self.book = book
        let isKept = Result {
            try store.save(book, game)
            if !gone.isEmpty { try changeWorlds { for rule in gone { $0.forget(game: game, rule: rule) } } }
        }
        watchAgain()
        if isNew, let session {
            session.setRules(book.rules.map(\.dictionary)) { [weak self] strangers in
                MainActor.assumeIsolated { self?.strangers = Set(strangers.map(\.intValue)) }
            }
        }
        try isKept.get()
    }
    /// From now on the engine looks which line of the game changes this number. nil: it does, else why not.
    func startHunt(of id: Int, name: String) async -> String? {
        guard let session else { return "The game isn't running." }
        let answer = await withCheckedContinuation { go in session.huntRule(of: id) { answer in go.resume(returning: answer.kind) } }
        switch answer {
        case .done: hunt = .watching(name); return nil
        case .internet: return "Rules are off while a game may use the internet."
        case .everywhere, .tooBig: return "It\u{2019}s still in too many places. Do another round first."
        default: return "That number is gone. Look for it again."
        }
    }
    func takeClues() async {
        guard case .watching(let name) = hunt, let session else { return }
        let all = await withCheckedContinuation { (go: CheckedContinuation<[Clue], Never>) in
            session.takeRuleClues { clues in
                go.resume(returning: clues.enumerated().compactMap { index, one in
                    GameRule.Line(one.rule).map { Clue(id: index, line: $0, fit: one.fit, down: one.down, up: one.up, before: one.before, after: one.after) }
                })
            }
        }
        hunt = all.isEmpty ? .nothing(name) : .found(name, all)
    }
    func endHunt() { hunt = .none }
    var isHunting: Bool { if case .watching = hunt { true } else { false } }
}
