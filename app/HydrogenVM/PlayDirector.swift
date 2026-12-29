import SwiftUI

/// The live Game Tweaks session. Older play books remain readable, but automatic
/// actions and cross-game rewards are no longer scheduled.
@MainActor @Observable
final class PlayDirector {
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
    let bridge = GameBridge()
    private(set) var book = PlayBook()
    private(set) var hunt = Hunt.none
    /// Rules that don't fit this version of the game.
    private(set) var strangers: Set<Int> = []
    @ObservationIgnored weak var session: HVMSession?
    @ObservationIgnored private let store = PlayRuleStore()
    private(set) var latest: [Int: String] = [:]

    init(game: String) { self.game = game }

    func begin(_ session: HVMSession) {
        self.session = session
        book = store.book(game)
        hunt = .none
        strangers = []
        latest = [:]
        session.firstRules = book.rules.map(\.dictionary)
        session.pictureFolder = store.pictures(game).path(percentEncoded: false)
    }

    func pass() {
        guard let session, !book.rules.isEmpty else { return }
        let invalid = Set(session.strangeRules.map(\.intValue))
        if invalid != strangers { strangers = invalid }
        for event in session.takeRuleEvents() {
            if bridge.shareChanges, bridge.selectedRule == nil || bridge.selectedRule == event.rule { bridge.send(.change) }
            latest[event.rule] = "\(GameRule.short(event.before)) → \(GameRule.short(event.after))"
        }
    }

    func change(_ book: PlayBook) throws {
        let isNew = book.rules != self.book.rules
        self.book = book
        if isNew, let session {
            session.setRules(book.rules.map(\.dictionary)) { [weak self] strangers in
                MainActor.assumeIsolated { self?.strangers = Set(strangers.map(\.intValue)) }
            }
        }
        try store.save(book, game)
    }
    /// From now on the engine looks which line of the game changes this number. nil: it does, else why not.
    func startHunt(of id: Int, name: String) async -> String? {
        guard let session else { return "The game isn't running." }
        let answer = await withCheckedContinuation { go in session.huntRule(of: id) { answer in go.resume(returning: answer.kind) } }
        switch answer {
        case .done: hunt = .watching(name); return nil
        case .internet: return "Game tweaks are off while a game may use the internet."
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
