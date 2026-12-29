import SwiftUI

/// "Change a number", between the page and the engine. It lives as long as the game does: a search goes on when the player
/// comes back from the game.
@MainActor @Observable
final class NumberHunter {
    private(set) var hunt = NumberHunt()
    var pad = NumberPad()
    /// What the player changed since the game started.
    private(set) var numbers: [FoundNumber] = []
    private(set) var picture: Still?
    private(set) var spots: [NumberSpot] = []
    /// The one that the player tapped, or the same one in a later picture.
    private(set) var chosen: NumberSpot?
    private(set) var isReading = false
    private(set) var isBusy = false
    /// The player tapped where the app can't read a number.
    private(set) var missedAt = 0
    /// Something was changed in this run, for a report.
    private(set) var hasChanged = false
    @ObservationIgnored weak var session: HVMSession?
    @ObservationIgnored private var hunted: NumberSpot?
    @ObservationIgnored private var reading: Task<Void, Never>?

    func reset(for session: HVMSession?) {
        reading?.cancel()
        self.session = session
        hunt = NumberHunt()
        pad = NumberPad()
        numbers = []
        (picture, spots, chosen, hunted) = (nil, [], nil, nil)
        (isReading, isBusy, hasChanged) = (false, false, false)
    }

    func opened(with picture: Still?) {
        hunt.cameBack()
        pad = NumberPad()
        self.picture = picture
        (spots, chosen, isReading) = ([], nil, false)
        reading?.cancel()
        reading = Task { await read() }
        Task { await refresh() }
    }

    private func read() async {
        guard let picture else { return }
        isReading = true
        let found = await NumberReader.shared.read(picture)
        guard !Task.isCancelled else { return }
        isReading = false
        spots = found
        // The number that is looked for, as it is now. What was typed meanwhile counts more.
        if hunt.step == .again, pad.text.isEmpty, let now = hunted?.later(in: found) { choose(now) }
    }

    func huntReturned() { hunt.cameBack() }
    func waitForReading() async { await reading?.value }

    func tap(at point: CGPoint) {
        guard hunt.step == .ask || hunt.step == .again else { return }
        if let spot = NumberSpot.at(point, in: spots) { return choose(spot) }
        guard let picture, !isReading else { return }
        isReading = true
        let (step, typed) = (hunt.step, pad)
        reading = Task {
            let part = CGRect(x: point.x - 0.15, y: point.y - 0.06, width: 0.3, height: 0.12).intersection(CGRect(x: 0, y: 0, width: 1, height: 1))
            let found = await NumberReader.shared.read(picture, part: part)
            guard !Task.isCancelled else { return }
            isReading = false
            let isMeant = hunt.step == step && pad == typed   // the player went on meanwhile: that counts more
            guard let spot = NumberSpot.at(point, in: found) else { if isMeant { missedAt += 1 }; return }
            spots.append(spot)
            if isMeant { choose(spot) }
        }
    }
    func choose(_ spot: NumberSpot) {
        chosen = spot
        pad.fill(spot.number.text)
    }

    // MARK: The steps

    func search() async {
        guard let shown = pad.number, let session, !isBusy else { return }
        let answer = await ask { session.findNumber(shown.value, step: shown.step, then: $0) }
        guard self.session === session else { return }
        if hunt.step == .ask || chosen != nil { hunted = chosen }
        hunt.searched(shown, answer)
        if answer.kind == .done { pad = NumberPad(); chosen = nil }
    }
    func change() async {
        guard let shown = pad.number, let session, !isBusy else { return }
        if case .edit(let id) = hunt.step {
            let answer = await ask { session.setNumber(id, to: shown.value, then: $0) }
            guard self.session === session else { return }
            hunt.changed(to: shown.value, answer, name: name(id))
        } else {
            let isTime = hunt.isTime, answer = await ask { session.changeNumber(to: shown.value, then: $0) }
            guard self.session === session else { return }
            if answer.kind == .done {
                numbers.append(FoundNumber(id: answer.id, name: "Number \(answer.id)", value: shown.value, before: hunt.seen.last?.value ?? 0, isTime: isTime))
                hasChanged = true
            }
            hunt.changed(to: shown.value, answer)
        }
        if hunt.note == nil || hunt.note?.isGood == true { pad = NumberPad() }
        await refresh()
    }
    func tryNow() { hunt.tryNow() }
    func moreRounds() { hunt.moreRounds() }
    func startOver(_ note: NumberHunt.Note? = nil) {
        session?.startNumberSearchOver()
        hunt.startOver(note)
        pad = NumberPad()
        (chosen, hunted) = (nil, nil)
    }
    /// It is the right number: the search is over.
    func worked() { startOver() }
    /// It is not: everything as it was, and from the beginning.
    func failed(_ id: Int) async {
        guard await putBack(id) else { return }
        forget(id)
        startOver(.didNotWork)
    }

    // MARK: Numbers that were changed

    func edit(_ id: Int) {
        hunt.edit(id)
        pad = NumberPad()
    }
    func leaveEdit() {
        hunt.leaveEdit()
        pad = NumberPad()
    }
    func rename(_ id: Int, _ name: String) {
        let name = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty, let at = numbers.firstIndex(where: { $0.id == id }) else { return }
        numbers[at].name = String(name.prefix(24))
    }
    func keep(_ id: Int, _ on: Bool) async {
        guard let session, let at = numbers.firstIndex(where: { $0.id == id }) else { return }
        numbers[at].isKept = on   // at once: it is a switch
        _ = await ask { session.holdNumber(id, on: on, then: $0) }
        await refresh()
    }
    /// true: nothing of the change is left, and it's still the same game.
    @discardableResult func putBack(_ id: Int) async -> Bool {
        guard let session, !isBusy else { return false }
        let answer = await ask { session.putNumberBack(id, then: $0) }
        guard self.session === session else { return false }
        hunt.putBack(name(id), answer)
        await refresh()
        return answer.isUndone && self.session === session
    }
    func forget(_ id: Int) {
        session?.forgetNumber(id)
        numbers.removeAll { $0.id == id }
        if hunt.step == .edit(id) { leaveEdit() }
        if hunt.step == .look(id) || hunt.step == .check(id) { startOver() }
    }
    private func name(_ id: Int) -> String { numbers.first { $0.id == id }?.name ?? "" }

    private func refresh() async {
        guard let session, !numbers.isEmpty else { return }
        let now = await withCheckedContinuation { (done: CheckedContinuation<[FoundNumber], Never>) in
            session.listNumbers { all in
                done.resume(returning: all.map { FoundNumber(id: $0.identifier, name: "", value: $0.value, before: $0.before, isKept: $0.held, isLost: $0.lost) })
            }
        }
        guard self.session === session else { return }
        for one in now {
            guard let at = numbers.firstIndex(where: { $0.id == one.id }) else { continue }
            numbers[at].isKept = one.isKept
            numbers[at].isLost = one.isLost
            numbers[at].before = one.before
            if !one.isLost { numbers[at].value = one.value }
        }
    }

    private func ask(_ work: (@escaping (HVMNumberAnswer) -> Void) -> Void) async -> NumberAnswer {
        isBusy = true
        defer { isBusy = false }
        return await withCheckedContinuation { done in
            work { answer in
                done.resume(returning: NumberAnswer(kind: NumberAnswer.Kind(answer.kind), places: answer.places, most: answer.most, id: answer.identifier))
            }
        }
    }
}

private extension NumberAnswer.Kind {
    init(_ kind: HVMNumberAnswerKind) {
        switch kind {
        case .done: self = .done
        case .nothing: self = .nothing
        case .everywhere: self = .everywhere
        case .tooBig: self = .tooBig
        case .internet: self = .internet
        case .notNow: self = .notNow
        case .partly: self = .partly
        @unknown default: self = .notNow
        }
    }
}
