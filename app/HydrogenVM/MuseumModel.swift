import AVFoundation
import SwiftUI

/// A picture that can go from one thread to another: an image never changes.
struct Still: @unchecked Sendable, Equatable {
    let image: CGImage
}

extension Exhibit.Place {
    var art: HVMArtPlace {
        guard let figure else { return HVMArtPlace() }
        return HVMArtPlace(x: figure.x, y: figure.y, width: figure.width, height: figure.height, turn: figure.turn.rawValue)
    }
}

/// What the museum shows of one game, and what the player changes there.
@MainActor
@Observable
final class MuseumModel {
    let app: InstalledApp
    let pictures = MuseumPictures()
    private let workshop: Workshop
    private(set) var museum: GameMuseum?
    private(set) var changes: Workshop.Changes
    private(set) var remix: Remix?
    /// Goes up with every change, so that what is on the screen is drawn again.
    private(set) var version = 0
    private(set) var isWorking = false

    init(app: InstalledApp) {
        self.app = app
        workshop = Workshop(store: app.modStore)
        changes = workshop.changes
        remix = Self.remix(of: workshop)
    }

    private static func remix(of workshop: Workshop) -> Remix? { workshop.store.mods.first { $0.remix != nil }?.remix }

    func load() async {
        guard museum == nil else { return }
        let bundle = app.bundleDir
        museum = await Task.detached(priority: .userInitiated) { GameMuseum.look(in: bundle) }.value
    }

    /// Mods can change on their own page too.
    func reload() async {
        let new = workshop.changes, newRemix = Self.remix(of: workshop)
        remix = newRemix
        guard new != changes else { return }
        await show(new)
    }
    private func show(_ new: Workshop.Changes) async {
        await pictures.forget()
        changes = new
        version += 1
    }

    func isMine(_ exhibit: Exhibit) -> Bool { exhibit.places.contains(where: changes.has) }
    func file(_ exhibit: Exhibit) -> URL { changes.file(exhibit.best.path) }
    /// The game's own, whatever the player has put there.
    func original(_ exhibit: Exhibit) -> URL { changes.bundle.appendingPathComponent(exhibit.best.path) }

    /// Answers what went wrong, in words for the player, or nil when it worked.
    private func perform(_ work: @escaping @Sendable (Workshop) throws -> Void) async -> String? {
        guard !isWorking else { return "The last change is still being made. Try again in a moment." }
        isWorking = true
        defer { isWorking = false }
        let workshop = workshop
        let problem = await Task.detached(priority: .userInitiated) { () -> String? in
            do { try work(workshop); return nil } catch { return error is CancellationError ? "" : error.localizedDescription }
        }.value
        await show(workshop.changes)
        remix = Self.remix(of: workshop)
        return problem
    }

    // MARK: Pictures

    func put(_ photo: Still, on exhibit: Exhibit, fill: Bool) async -> String? {
        await perform { workshop in
            try workshop.change(exhibit.places) { file, places in
                guard let art = HVMArt(path: file.path(percentEncoded: false)) else { return nil }
                for place in places where !art.put(photo.image, at: place.art, fill: fill) { return nil }
                return art.file
            }
        }
    }

    func undo(_ exhibit: Exhibit) async -> String? {
        await perform { workshop in
            try workshop.undo(exhibit.places) { own, original, places in
                guard let art = HVMArt(path: own.path(percentEncoded: false)), let old = HVMArt(path: original.path(percentEncoded: false)) else { return nil }
                for place in places where !art.putBack(from: old, at: place.art) { return nil }
                return art.file
            }
        }
    }

    // MARK: Sounds

    /// `made`: any sound file. The game gets one of the kind it has there. `isGames`: another one of its own.
    func put(_ made: Data, on exhibit: Exhibit, isGames: Bool) async -> String? {
        await perform { workshop in
            try workshop.change(exhibit.places, isGames: isGames) { file, _ in try SoundFiles.make(made, like: file) }
        }
    }

    // MARK: Remix

    func make(_ remix: Remix, telling progress: RemixProgress) async -> String? {
        guard let museum else { return nil }
        return await perform { workshop in
            try workshop.remix(remix, of: museum, convert: { file, look in
                guard let art = HVMArt(path: file.path(percentEncoded: false)), art.remix(look.rawValue) else { return nil }
                return art.file
            }, progress: progress.report)
        }
    }
}

/// How far a remix is, and whether the player still wants it. Several threads tell.
final class RemixProgress: @unchecked Sendable {
    private let lock = NSLock()
    private var done = 0.0, isCancelled = false

    var value: Double { lock.withLock { done } }
    func cancel() { lock.withLock { isCancelled = true } }
    func report(_ value: Double) -> Bool {
        lock.withLock {
            done = max(done, value)
            return !isCancelled
        }
    }
}

/// Opens the museum's pictures one after the other, as a large sheet needs 64 MB while it is open. The last ones stay open:
/// the figures on one sheet are shown together.
actor MuseumPictures {
    private final class Drawn { let still: Still; init(_ still: Still) { self.still = still } }
    private var open: [(path: String, art: HVMArt?)] = []
    private let drawn = NSCache<NSString, Drawn>()

    func picture(_ file: URL, _ place: Exhibit.Place, longest: Int) -> Still? {
        let path = file.path(percentEncoded: false), key = "\(path)#\(Workshop.key(place))#\(longest)" as NSString
        if let old = drawn.object(forKey: key) { return old.still }
        // It has left the screen while it waited for its turn.
        guard !Task.isCancelled, let still = art(path)?.picture(at: place.art, longest: longest).map(Still.init) else { return nil }
        drawn.setObject(Drawn(still), forKey: key, cost: still.image.bytesPerRow * still.image.height)
        return still
    }

    private func art(_ path: String) -> HVMArt? {
        if let index = open.firstIndex(where: { $0.path == path }) {
            open.append(open.remove(at: index))
            return open.last?.art
        }
        if open.count > 1 { open.removeFirst() }
        let art = HVMArt(path: path)
        open.append((path, art))
        return art
    }

    /// How `photo` would look there.
    func trial(_ photo: Still, on file: URL, _ place: Exhibit.Place, fill: Bool) -> Still? {
        guard let art = HVMArt(path: file.path(percentEncoded: false)), art.put(photo.image, at: place.art, fill: fill) else { return nil }
        return art.picture(at: place.art, longest: 1024).map(Still.init)
    }

    /// How it looks remixed. The whole sheet is changed, as in the remix itself.
    func remixed(_ file: URL, _ place: Exhibit.Place, _ look: Remix.Look?, longest: Int) -> Still? {
        guard let look else { return picture(file, place, longest: longest) }
        guard !Task.isCancelled, let art = HVMArt(path: file.path(percentEncoded: false)), art.remix(look.rawValue) else { return nil }
        return art.picture(at: place.art, longest: longest).map(Still.init)
    }

    /// Whether this file can be written again.
    func canChange(_ file: URL) -> Bool { art(file.path(percentEncoded: false))?.file != nil }

    func forget() {
        open = []
        drawn.removeAllObjects()
    }
}

/// Plays sounds, one or many in turn.
@MainActor
@Observable
final class SoundPlayer {
    private(set) var playing: String?
    private(set) var isPlayingAll = false
    /// The last one that couldn't be played.
    private(set) var failed: String?
    @ObservationIgnored private var player: AVAudioPlayer?
    @ObservationIgnored private var task: Task<Void, Never>?

    func play(_ id: String, _ file: URL) { play([(id, file)]) }
    func play(_ data: Data, as id: String) {
        stop()
        try? AVAudioSession.sharedInstance().setCategory(.playback, options: .mixWithOthers)
        task = Task { await listen(try? AVAudioPlayer(data: data), id); finish() }
    }

    func play(_ sounds: [(id: String, file: URL)]) {
        stop()
        isPlayingAll = sounds.count > 1
        // A game sets it again when it starts.
        try? AVAudioSession.sharedInstance().setCategory(.playback, options: .mixWithOthers)
        task = Task {
            for sound in sounds {
                await listen(await Self.player(sound.file), sound.id)
                if Task.isCancelled { return }
            }
            finish()
        }
    }

    /// iOS plays most of them from the file; the engine reads the others, such as .ogg.
    private static func player(_ file: URL) async -> AVAudioPlayer? {
        if let player = try? AVAudioPlayer(contentsOf: file) { return player }
        let path = file.path(percentEncoded: false)
        let wave = await Task.detached(priority: .userInitiated) { HVMEngine.wave(ofSoundAt: path) }.value
        return wave.flatMap { try? AVAudioPlayer(data: $0) }
    }

    private func listen(_ player: AVAudioPlayer?, _ id: String) async {
        guard !Task.isCancelled else { return }
        self.player = player
        playing = id
        guard let player, player.play() else { failed = id; return }
        failed = nil
        while player.isPlaying, !Task.isCancelled { try? await Task.sleep(for: .milliseconds(80)) }
    }

    private func finish() {
        guard !Task.isCancelled else { return }
        player = nil
        playing = nil
        isPlayingAll = false
    }

    func stop() {
        task?.cancel()
        task = nil
        player?.stop()
        player = nil
        playing = nil
        isPlayingAll = false
        failed = nil
    }
}
