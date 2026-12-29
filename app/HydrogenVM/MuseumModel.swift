import AVFoundation
import ImageIO
import SwiftUI

extension Exhibit.Place {
    var art: HVMArtPlace {
        guard let figure else { return HVMArtPlace() }
        return HVMArtPlace(x: figure.x, y: figure.y, width: figure.width, height: figure.height, turn: figure.turn.rawValue)
    }
}

extension HVMArt {
    convenience init?(_ file: URL, _ place: Exhibit.Place) { self.init(path: file.path(percentEncoded: false), piece: place.part) }
    /// What to put in the place of the old one. nil: it can't be written there.
    var made: Workshop.Made? { patches.map(Workshop.Made.init) ?? file.map(Workshop.Made.file) }
}

extension Workshop.Made {
    init(_ patches: [HVMPatch]) { self = .patches(patches.map { .init(at: $0.at, bytes: $0.bytes) }) }
}

extension Finder {
    /// The app's own, which knows how Unity, archives and sound banks are made.
    static let engine = Finder(look: { folder, files in
        var unread = 0
        let all = HVMFinder.finds(in: folder.path(percentEncoded: false), files: files, unread: &unread).map { one in
            Find(kind: one.kind == .sound ? .sound : one.kind == .list ? .list : .picture, file: one.file, part: one.piece, name: one.name, type: one.type, bytes: one.bytes,
                 width: one.width, height: one.height, seconds: one.seconds, isFixed: one.isFixed, figures: one.figures.map {
                     Figure(name: $0.name, x: $0.place.x, y: $0.place.y, width: $0.place.width, height: $0.place.height, turn: Figure.Turn(rawValue: $0.place.turn) ?? .none)
                 })
        }
        return (all, unread)
    }, file: { HVMFinder.file(of: $1, in: $0.path(percentEncoded: false), most: $2) })
}

/// A sound that lies in a game's folder, or inside one of its files.
struct SoundSource: Sendable {
    let file: URL
    let part: String?
    /// Off the main thread: it may have to be unpacked.
    func data() -> Data? { part.map { HVMFinder.file(of: $0, in: file.path(percentEncoded: false), most: .max) } ?? (try? Data(contentsOf: file)) }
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
        museum = await Task.detached(priority: .userInitiated) { GameMuseum.look(in: bundle, with: .engine) }.value
        if let museum, museum.isEmpty || museum.unread > 0 { await deepScan() }
    }
    func deepScan() async {
        guard !isWorking else { return }
        isWorking = true
        defer { isWorking = false }
        let bundle = app.bundleDir
        museum = await Task.detached(priority: .utility) {
            let decoder = Finder(look: { root, files in
                let base = Finder.engine.look(root, files)
                var found = base.finds
                let handled = Set(found.map(\.file))
                var budget = 4096
                for path in files where !handled.contains(path) {
                    if budget == 0 || Task.isCancelled { break }
                    let url = root.appendingPathComponent(path)
                    guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size > 64, size <= 64 << 20 else { continue }
                    budget -= 1
                    autoreleasepool {
                        if let source = CGImageSourceCreateWithURL(url as CFURL, nil),
                           let meta = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
                           let w = meta[kCGImagePropertyPixelWidth] as? Int, let h = meta[kCGImagePropertyPixelHeight] as? Int,
                           w >= 8, h >= 8, w <= 16384, h <= 16384 {
                            found.append(Finder.Find(kind: .picture, file: path, name: url.lastPathComponent, bytes: size, width: w, height: h))
                        } else if let audio = try? AVAudioFile(forReading: url), audio.length > 0, audio.processingFormat.sampleRate > 0 {
                            let seconds = Double(audio.length) / audio.processingFormat.sampleRate
                            if seconds.isFinite && seconds > 0 {
                                found.append(Finder.Find(kind: .sound, file: path, name: url.lastPathComponent, bytes: size, seconds: seconds, isFixed: true))
                            }
                        }
                    }
                }
                return (found, base.unread)
            }, file: Finder.engine.file)
            return GameMuseum.look(in: bundle, with: decoder, deep: true)
        }.value
    }

    /// What was unpacked for the player to look at goes.
    func close() { Task { await pictures.close() } }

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
    func sound(_ exhibit: Exhibit) -> SoundSource { SoundSource(file: file(exhibit), part: exhibit.best.part) }
    func originalSound(_ exhibit: Exhibit) -> SoundSource { SoundSource(file: original(exhibit), part: exhibit.best.part) }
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
                guard let art = HVMArt(file, places[0]) else { return nil }
                for place in places where !art.put(photo.image, at: place.art, fill: fill) { return nil }
                return art.made
            }
        }
    }

    func undo(_ exhibit: Exhibit) async -> String? {
        await perform { workshop in
            try workshop.undo(exhibit.places) { own, original, places in
                // All of a part: just as it lies in the game.
                if let part = places[0].part, places[0].figure == nil { return HVMFinder.patches(toRestore: part, from: original.path(percentEncoded: false)).map(Workshop.Made.init) }
                guard let art = HVMArt(own, places[0]), let old = HVMArt(original, places[0]) else { return nil }
                for place in places where !art.putBack(from: old, at: place.art) { return nil }
                return art.made
            }
        }
    }

    // MARK: Sounds

    /// `made`: any sound file. The game gets one of the kind it has there. `isGames`: another one of its own.
    func put(_ made: Data, on exhibit: Exhibit, isGames: Bool) async -> String? {
        await perform { workshop in
            try workshop.change(exhibit.places, isGames: isGames) { file, places in try SoundFiles.make(made, for: places[0], in: file) }
        }
    }

    // MARK: Remix

    /// The games to take pictures and sounds from.
    static func others(than app: InstalledApp) -> [InstalledApp] { LibraryStore.shared.apps.filter { $0.id != app.id } }

    func make(_ remix: Remix, telling progress: RemixProgress) async -> String? {
        guard let museum else { return nil }
        var others: [Remix.Game] = []
        if remix.isMixed, remix.source != .thisGame {
            let all = Self.others(than: app)
            let chosen: [InstalledApp] = if case .games(let ids) = remix.source { all.filter { ids.contains($0.info.bundleIdentifier) } } else { Array(all.shuffled().prefix(Self.mostGames)) }
            for one in chosen {
                progress.isLooking(in: one.title)
                let bundle = one.bundleDir
                others.append((bundle, await Task.detached(priority: .userInitiated) { GameMuseum.look(in: bundle, with: .engine) }.value))
                if progress.isOver { return "" }
            }
            progress.isLooking(in: nil)
            guard others.contains(where: { !$0.museum.isEmpty }) else { return "Nothing was found in \(chosen.isEmpty ? "your library" : "the other games") that could be put in here." }
        }
        return await perform { [others] workshop in
            defer { HVMFinder.forget() }
            var target = museum, donors = others
            if remix.focused && remix.mixedPictures {
                progress.isLooking(in: "texture previews")
                target = try Self.sample(museum, in: workshop.store.bundle, progress: progress)
                for i in donors.indices {
                    let game = donors[i]
                    donors[i].museum = try Self.sample(game.museum, in: game.bundle, progress: progress)
                }
                progress.isLooking(in: nil)
            }
            let outcome = try workshop.remix(remix, of: target, from: donors, with: Self.hands, progress: progress.report)
            progress.complete(outcome)
        }
    }
    /// Use the original sprite, not the entire atlas or an earlier mod. Keep
    /// only one source sheet open and bound decoding work for large libraries.
    nonisolated static func sample(_ museum: GameMuseum, in bundle: URL, progress: RemixProgress) throws -> GameMuseum {
        var result = museum
        let wanted = Set(museum.picturesToMix.map(\.best))
        var sheet: Exhibit.Place?, art: HVMArt?
        var remaining = 2048
        for kind in [Exhibit.Kind.figure, .picture] {
            var items = museum.all(kind)
            for i in items.indices.sorted(by: { items[$0].id < items[$1].id }) {
                if progress.isOver { throw CancellationError() }
                if remaining == 0 { break }
                let place = items[i].best
                guard wanted.contains(place) else { continue }
                remaining -= 1
                if sheet != place.sheet {
                    sheet = place.sheet
                    art = HVMArt(bundle.appendingPathComponent(place.path), place)
                }
                items[i].preview = autoreleasepool { () -> [UInt8]? in
                    guard let image = art?.picture(at: place.art, longest: 16),
                          let ctx = CGContext(data: nil, width: 6, height: 6, bitsPerComponent: 8, bytesPerRow: 24,
                                              space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue | CGBitmapInfo.byteOrder32Big.rawValue),
                          let bytes = ctx.data else { return nil }
                    ctx.draw(image, in: CGRect(x: 0, y: 0, width: 6, height: 6))
                    return Array(UnsafeBufferPointer(start: bytes.assumingMemoryBound(to: UInt8.self), count: 144))
                }
            }
            result.exhibits[kind] = items
        }
        return result
    }

    /// So many of the library's are looked through for one remix.
    static let mostGames = 4

    /// A loose, single-frame image may have a system writer even when the
    /// game texture writer cannot encode it. Never change an archive's layout.
    nonisolated private static func encodeImage(_ art: HVMArt, like file: URL) -> Workshop.Made? {
        guard let input = CGImageSourceCreateWithURL(file as CFURL, nil),
              CGImageSourceGetCount(input) == 1, let type = CGImageSourceGetType(input),
              let image = art.picture(at: HVMArtPlace(), longest: 0) else { return nil }
        guard let data = CFDataCreateMutable(nil, 0) else { return nil }
        guard let out = CGImageDestinationCreateWithData(data, type, 1, nil) else { return nil }
        CGImageDestinationAddImage(out, image, nil)
        guard CGImageDestinationFinalize(out), CFDataGetLength(data) > 0,
              let check = CGImageSourceCreateWithData(data, nil),
              let decoded = CGImageSourceCreateImageAtIndex(check, 0, nil),
              decoded.width == art.width, decoded.height == art.height else { return nil }
        return .file(data as Data)
    }

    nonisolated private static let hands = Workshop.Hands(paint: { file, repaint, look, drawn in
        guard let art = HVMArt(file, repaint.sheet) else { return nil }
        drawn = 0
        var pending = repaint.puts
        // Retry just the missing figures on a partially drawn sheet.
        for _ in 0..<3 {
            if pending.isEmpty { break }
            let groups = Dictionary(grouping: pending) { Remix.Loan(bundle: $0.from.bundle, place: $0.from.place.sheet) }
            pending.removeAll()
            for (from, puts) in groups {
                autoreleasepool {
                    let url = from.bundle.appendingPathComponent(from.place.path)
                    let other = HVMArt(url, from.place)
                    var decoded: CGImage?
                    if other == nil, from.place.part == nil, let source = CGImageSourceCreateWithURL(url as CFURL, nil),
                       CGImageSourceGetCount(source) == 1 {
                        let options = [kCGImageSourceCreateThumbnailFromImageAlways: true,
                                       kCGImageSourceThumbnailMaxPixelSize: max(art.width, art.height)] as [CFString: Any]
                        decoded = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
                    }
                    for var put in puts {
                        var place = repaint.sheet
                        place.figure = put.figure
                        let fill = put.figure == nil
                        let ok: Bool
                        if let other {
                            ok = art.put(from: other, there: put.from.place.art, at: place.art, fill: fill)
                        } else if let decoded, put.from.place.figure == nil {
                            ok = art.put(decoded, at: place.art, fill: fill)
                        } else { ok = false }
                        if ok { drawn += 1 }
                        else if !put.alternatives.isEmpty {
                            put.from = put.alternatives.removeFirst()
                            pending.append(put)
                        }
                    }
                }
            }
        }
        guard repaint.puts.isEmpty || drawn > 0 else { return nil }
        if let look, !art.remix(look.rawValue) { return nil }
        if let made = art.made, made.hasContent { return made }
        return repaint.sheet.part == nil ? MuseumModel.encodeImage(art, like: file) : nil
    }, sound: { file, place, loan in
        SoundSource(file: loan.bundle.appendingPathComponent(loan.place.path), part: loan.place.part).data().flatMap { try? SoundFiles.make($0, for: place, in: file) }
    })
}

/// How far a remix is, and whether the player still wants it. Several threads tell.
final class RemixProgress: @unchecked Sendable {
    private let lock = NSLock()
    private var done = 0.0, isCancelled = false, game: String?

    private var result = ""
    func complete(_ outcome: Workshop.Outcome) { lock.withLock { result = outcome.summary } }
    var summary: String { lock.withLock { result } }
    var value: Double { lock.withLock { done } }
    var isOver: Bool { lock.withLock { isCancelled } }
    /// The other game that is being looked through.
    var lookedAt: String? { lock.withLock { game } }
    func isLooking(in game: String?) { lock.withLock { self.game = game } }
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
    private var open: [(name: String, art: HVMArt?)] = []
    private let drawn = NSCache<NSString, Drawn>()

    func picture(_ file: URL, _ place: Exhibit.Place, longest: Int) -> Still? {
        let path = file.path(percentEncoded: false), key = "\(path)#\(Workshop.key(place))#\(longest)" as NSString
        if let old = drawn.object(forKey: key) { return old.still }
        // It has left the screen while it waited for its turn.
        guard !Task.isCancelled, let still = art(file, place)?.picture(at: place.art, longest: longest).map(Still.init) else { return nil }
        drawn.setObject(Drawn(still), forKey: key, cost: still.image.bytesPerRow * still.image.height)
        return still
    }

    private func art(_ file: URL, _ place: Exhibit.Place) -> HVMArt? {
        let name = file.path(percentEncoded: false) + "#" + Workshop.key(place.sheet)
        if let index = open.firstIndex(where: { $0.name == name }) {
            open.append(open.remove(at: index))
            return open.last?.art
        }
        if open.count > 1 { open.removeFirst() }
        let art = HVMArt(file, place)
        open.append((name, art))
        return art
    }

    /// How `photo` would look there.
    func trial(_ photo: Still, on file: URL, _ place: Exhibit.Place, fill: Bool) -> Still? {
        guard let art = HVMArt(file, place), art.put(photo.image, at: place.art, fill: fill) else { return nil }
        return art.picture(at: place.art, longest: 1024).map(Still.init)
    }

    /// How it looks remixed. The whole sheet is changed, as in the remix itself.
    func remixed(_ file: URL, _ place: Exhibit.Place, _ look: Remix.Look?, longest: Int) -> Still? {
        guard let look else { return picture(file, place, longest: longest) }
        guard !Task.isCancelled, let art = HVMArt(file, place), art.remix(look.rawValue) else { return nil }
        return art.picture(at: place.art, longest: longest).map(Still.init)
    }

    /// Whether this one can be written again. The engine has said so already of what lies inside a file.
    func canChange(_ file: URL, _ place: Exhibit.Place) -> Bool { place.part == nil ? art(file, place)?.file != nil : !place.isFixed }

    func forget() {
        close()
        drawn.removeAllObjects()
    }
    func close() {
        open = []
        HVMFinder.forget()
    }
}

/// Plays sounds, one or many in turn.
@MainActor
@Observable
final class SoundPlayer {
    private(set) var playing: String?
    private(set) var isPlayingAll = false
    var looping = false { didSet { player?.numberOfLoops = looping ? -1 : 0 } }
    var speed = 1.0 { didSet { player?.rate = Float(speed) } }
    /// The last one that couldn't be played.
    private(set) var failed: String?
    @ObservationIgnored private var player: AVAudioPlayer?
    @ObservationIgnored private var task: Task<Void, Never>?

    func play(_ id: String, _ sound: SoundSource) { play([(id, sound)]) }
    func play(_ data: Data, as id: String) {
        stop()
        try? AVAudioSession.sharedInstance().setCategory(.playback, options: .mixWithOthers)
        task = Task { await listen(try? AVAudioPlayer(data: data), id); finish() }
    }

    func play(_ sounds: [(id: String, source: SoundSource)]) {
        stop()
        isPlayingAll = sounds.count > 1
        // A game sets it again when it starts.
        try? AVAudioSession.sharedInstance().setCategory(.playback, options: .mixWithOthers)
        task = Task {
            for sound in sounds {
                await listen(await Self.player(sound.source), sound.id)
                if Task.isCancelled { return }
            }
            finish()
        }
    }

    /// iOS plays most of them from the file; the engine reads the others, such as .ogg.
    private static func player(_ sound: SoundSource) async -> AVAudioPlayer? {
        if sound.part == nil, let player = try? AVAudioPlayer(contentsOf: sound.file) { return player }
        let data = await Task.detached(priority: .userInitiated) { sound.data() }.value
        guard let data else { return nil }
        if let player = try? AVAudioPlayer(data: data) { return player }
        let wave = await Task.detached(priority: .userInitiated) { HVMEngine.wave(ofSound: data) }.value
        return wave.flatMap { try? AVAudioPlayer(data: $0) }
    }

    private func listen(_ player: AVAudioPlayer?, _ id: String) async {
        guard !Task.isCancelled else { return }
        self.player = player
        playing = id
        player?.enableRate = true
        player?.rate = Float(speed)
        player?.numberOfLoops = looping ? -1 : 0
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
