import Foundation

/// How "Remix" changes a game's pictures. The maths is the engine's (runtime/graphics/ArtFile.hpp).
struct Remix: Codable, Equatable, Sendable {
    enum Look: String, Codable, CaseIterable, Identifiable, Sendable {
        case night, grey, comic, bigPixels = "big-pixels", otherColors = "other-colors"
        var id: String { rawValue }
        var title: String {
            switch self {
            case .night: "Night"
            case .grey: "Black and white"
            case .comic: "Comic"
            case .bigPixels: "Big pixels"
            case .otherColors: "Other colors"
            }
        }
        var detail: String {
            switch self {
            case .night: "Moonlight, and lamps that glow"
            case .grey: "Like a very old film"
            case .comic: "Bold colors, inked edges"
            case .bigPixels: "As if made for a much older console"
            case .otherColors: "Green tomatoes, blue pigs"
            }
        }
    }
    var look: Look?
    var mixedSounds = false

    var isNothing: Bool { look == nil && !mixedSounds }

    /// Where the page begins. Moonlight says best what a remix is, but not to a game that only has sounds.
    static func first(for museum: GameMuseum?) -> Remix { Remix(look: museum?.hasPictures == true ? .night : nil) }
    /// Without what this game has nothing of.
    func fitting(_ museum: GameMuseum?) -> Remix {
        Remix(look: museum?.hasPictures == true ? look : nil, mixedSounds: mixedSounds && museum?.canMixSounds == true)
    }
    var name: String { [look?.title, mixedSounds ? "Mixed-up sounds" : nil].compactMap { $0 }.joined(separator: ", ") }

    /// Which sound is heard in the place of which: every sound that has another like it gets one, and never its own.
    /// Songs only change places with songs, and a sound with one that is about as long: ten seconds of thunder for each step
    /// that somebody walks would be no fun, and more sounds at once than a game can play.
    static func mixed<R: RandomNumberGenerator>(_ museum: GameMuseum, using random: inout R) -> [String: String] {
        var result: [String: String] = [:]
        for alike in museum.soundsToMix {
            let order = alike.shuffled(using: &random)
            for (index, sound) in order.enumerated() {
                // In every language and size the same new one.
                for place in sound.places { result[place.path] = order[(index + 1) % order.count].best.path }
            }
        }
        return result
    }

    /// Groups of sounds that are about as long. One that is like no other is alone, and stays where it is.
    static func alike(_ sounds: [Exhibit]) -> [[Exhibit]] {
        let length = { (sound: Exhibit) in sound.seconds ?? 0 }
        var groups: [[Exhibit]] = []
        for sound in sounds.sorted(by: { (length($0), $0.id) < (length($1), $1.id) }) {
            if let shortest = groups.last?.first, length(sound) <= length(shortest) * 2 + 0.3 { groups[groups.count - 1].append(sound) }
            else { groups.append([sound]) }
        }
        // One that is alone may go to the closer neighbor if that is not much shorter or longer than it.
        func fit(_ short: Int, _ long: Int) -> Bool { length(groups[long].last!) <= length(groups[short][0]) * 4 + 0.6 }
        var index = 0
        while index < groups.count {
            guard groups[index].count == 1 else { index += 1; continue }
            let alone = length(groups[index][0])
            let before = index > 0 && fit(index - 1, index) ? alone - length(groups[index - 1].last!) : nil
            let after = index + 1 < groups.count && fit(index, index + 1) ? length(groups[index + 1][0]) - alone : nil
            if let before, before <= after ?? .infinity { groups[index - 1] += groups.remove(at: index) }
            else if after != nil { groups[index] += groups.remove(at: index + 1) }
            else { index += 1 }
        }
        return groups
    }
}

extension GameMuseum {
    /// Sounds that can change places with each other: songs only do with songs, and all only with their own kind of file.
    var soundsToMix: [[Exhibit]] {
        [Exhibit.Kind.sound, .song].flatMap { kind in
            Dictionary(grouping: all(kind), by: \.best.fileKind).sorted { $0.key < $1.key }.flatMap { Remix.alike($0.value) }.filter { $0.count > 1 }
        }
    }
    var canMixSounds: Bool { !soundsToMix.isEmpty }
}

/// Changes the player makes to a game in the museum. They are a mod like any other: "My mod" can be switched off, moved,
/// removed and shared, and the game itself is only ever read.
struct Workshop: Sendable {
    let store: ModStore

    private var mine: Mod? { store.mods.first { $0.changes != nil } }
    /// Which thing in a file: a figure on a sheet, or all of it.
    static func key(_ place: Exhibit.Place) -> String { place.figure.map { "\($0.name)/\($0.x)/\($0.y)" } ?? "" }

    /// What the museum shows: which files the player has changed, and where those are.
    struct Changes: Equatable, Sendable {
        fileprivate var changes: [String: [String]] = [:]
        fileprivate var package: URL?
        let bundle: URL
        /// The player's version of a file, or the game's own.
        func file(_ path: String) -> URL { (changes[path] == nil ? bundle : package ?? bundle).appendingPathComponent(path) }
        /// Changed itself: not the sheet it lies on because of another figure.
        func has(_ place: Exhibit.Place) -> Bool { changes[place.path]?.contains { $0 == Workshop.key(place) || $0.isEmpty } ?? false }
        var isEmpty: Bool { changes.isEmpty }
    }
    var changes: Changes {
        let mod = mine.map(store.fitting)
        return Changes(changes: mod?.changes ?? [:], package: mod.map(store.package), bundle: store.bundle)
    }

    /// Puts new files in the place of the game's: `make` gets what is there now, the player's version or the game's own, and
    /// answers the new file, or nil when this one can't be changed. `places` are what the change is about. `isGames`: what is
    /// put there is the game's own too, from another place.
    func change(_ places: [Exhibit.Place], isGames: Bool = false, make: (URL, [Exhibit.Place]) throws -> Data?) throws {
        try edit { folder, changes, gamesOwn in
            var done = 0
            for (path, places) in Self.byPath(places) {
                let own = folder.appendingPathComponent(path), has = changes[path] != nil
                guard let data = try make(has ? own : store.bundle.appendingPathComponent(path), places) else { continue }
                try FileManager.default.createDirectory(at: own.deletingLastPathComponent(), withIntermediateDirectories: true)
                try data.write(to: own)
                let keys = places.map(Self.key)
                // A new figure on the game's sheet leaves all the others there. A whole new file leaves nothing.
                let left = keys.contains("") ? [] : has ? gamesOwn[path] ?? [] : [""], games = left.filter { !keys.contains($0) } + (isGames ? keys : [])
                gamesOwn[path] = games.isEmpty ? nil : games
                changes[path] = keys.contains("") ? [""] : (changes[path] ?? []).filter { !keys.contains($0) } + keys
                done += 1
            }
            guard done > 0 else { throw WorkshopError.cannotChange }
        }
    }

    /// Back to the game's own. A file with other changes on it stays; `restore` puts the old figures back on it: it gets the
    /// player's file, the game's own, and the places. What is the game's already, because another page was faster, is left alone.
    func undo(_ places: [Exhibit.Place], restore: (URL, URL, [Exhibit.Place]) throws -> Data?) throws {
        struct NothingToDo: Error {}
        do { try edit { folder, changes, gamesOwn in
            var done = 0
            for (path, places) in Self.byPath(places) {
                guard let before = changes[path] else { continue }
                // On a whole new sheet some figures can be the game's again.
                let places = places.filter { let key = Self.key($0); return key.isEmpty || before.contains(key) || (before.contains("") && gamesOwn[path]?.contains(key) != true) }
                let keys = places.map(Self.key)
                guard !keys.isEmpty else { continue }
                done += 1
                let left = before.filter { !keys.contains($0) }, own = folder.appendingPathComponent(path)
                if left.isEmpty || keys.contains("") {
                    changes[path] = nil
                    gamesOwn[path] = nil
                    try FileManager.default.removeItem(at: own)
                } else {
                    guard let data = try restore(own, store.bundle.appendingPathComponent(path), places) else { throw WorkshopError.cannotChange }
                    try data.write(to: own)
                    changes[path] = left
                    gamesOwn[path] = (gamesOwn[path] ?? []).filter { !keys.contains($0) } + keys
                }
            }
            guard done > 0 else { throw NothingToDo() }
        } } catch is NothingToDo {}
    }

    private static func byPath(_ places: [Exhibit.Place]) -> [(String, [Exhibit.Place])] {
        Dictionary(grouping: places, by: \.path).sorted { $0.key < $1.key }
    }

    private func edit(_ work: (URL, inout [String: [String]], inout [String: [String]]) throws -> Void) throws {
        try store.make(replacing: { $0.changes != nil }, atTop: false) { folder, old in
            let old = old.map(store.fitting)
            var changes = old?.changes ?? [:], gamesOwn = old?.gamesOwn ?? [:]
            for path in ModStore.files(in: folder) where changes[path] == nil { try FileManager.default.removeItem(at: folder.appendingPathComponent(path)) }
            try work(folder, &changes, &gamesOwn)
            guard !changes.isEmpty else { return nil }
            var mod = old ?? Mod(id: "", info: ModInfo(name: "My mod"), versions: nil, isOn: true, files: 0)
            mod.changes = changes
            mod.gamesOwn = gamesOwn.isEmpty ? nil : gamesOwn
            mod.madeWith = GameFolder.version(of: store.bundle)
            mod.originals = Dictionary(uniqueKeysWithValues: changes.keys.compactMap { path in
                // Of the version that the game's part of the file is from. There was none on it before? Then it is this one.
                let kept = old?.gamesOwn?[path] == nil ? nil : old?.originals?[path]
                return (kept ?? ModStore.mark(store.bundle.appendingPathComponent(path))).map { (path, $0) }
            })
            return mod
        }
    }

    /// Makes the remix, in the place of an earlier one. It is the first mod in the list, so whatever else is changed shows.
    /// `convert` answers a picture's file in the new look, or nil when it stays as it is; it is called from several threads.
    /// `progress` gets 0...1 and answers whether to go on.
    func remix(_ remix: Remix, of museum: GameMuseum, convert: @escaping @Sendable (URL, Remix.Look) -> Data?, progress: @escaping @Sendable (Double) -> Bool) throws {
        var random = SystemRandomNumberGenerator()
        let sounds = remix.mixedSounds ? Remix.mixed(museum, using: &random) : [:]
        let bundle = store.bundle
        try store.make(replacing: { $0.remix != nil }, atTop: true, goOn: { progress(1) }) { folder, old in
            let fm = FileManager.default
            // Nothing of the earlier one is used.
            try fm.removeItem(at: folder)
            try fm.createDirectory(at: folder, withIntermediateDirectories: true)
            guard !remix.isNothing else { return nil }
            @Sendable func place(_ path: String) throws -> URL {
                let url = folder.appendingPathComponent(path)
                try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
                return url
            }
            for (path, other) in sounds { try fm.copyItem(at: bundle.appendingPathComponent(other), to: place(path)) }
            if let look = remix.look {
                let paths = Set((museum.all(.picture) + museum.all(.figure)).flatMap { $0.places.map(\.path) }).sorted()
                let work = Work(paths)
                // No more at once than there are fast processors on a phone: a large sheet needs 64 MB while it is changed.
                DispatchQueue.concurrentPerform(iterations: 2) { _ in
                    while let path = work.next(progress) {
                        autoreleasepool {
                            guard let data = convert(bundle.appendingPathComponent(path), look) else { return }
                            work.failing { try data.write(to: place(path)) }
                        }
                    }
                }
                if let error = work.error { throw error }
                if work.changed == 0, sounds.isEmpty { throw WorkshopError.nothingToRemix }
            } else if sounds.isEmpty { throw WorkshopError.nothingToRemix }
            guard progress(1) else { throw CancellationError() }
            return Mod(id: "", info: ModInfo(name: "Remix: " + remix.name), versions: nil, isOn: true, files: 0, madeWith: GameFolder.version(of: bundle), remix: remix)
        }
    }

    /// The pictures still to do, for the threads that do them.
    private final class Work: @unchecked Sendable {
        private let lock = NSLock()
        private let paths: [String]
        private var index = 0
        private(set) var changed = 0
        private(set) var error: (any Error)?
        init(_ paths: [String]) { self.paths = paths }

        func next(_ progress: (Double) -> Bool) -> String? {
            lock.withLock {
                guard error == nil, index < paths.count else { return nil }
                guard progress(Double(index) / Double(paths.count)) else { error = CancellationError(); return nil }
                index += 1
                return paths[index - 1]
            }
        }
        func failing(_ write: () throws -> Void) {
            do { try write(); lock.withLock { changed += 1 } } catch { lock.withLock { self.error = self.error ?? error } }
        }
    }
}

enum WorkshopError: LocalizedError, Equatable {
    case cannotChange, nothingToRemix, noSound
    /// The game's sound is packed, and the new one isn't of the same kind.
    case needs(kind: String)
    var errorDescription: String? {
        switch self {
        case .cannotChange: "This one is packed in a way that can't be written again, so it can only be looked at."
        case .nothingToRemix: "Nothing was found in this game that can be remixed."
        case .needs(let kind): "The game's own sound is a .\(kind) file, and it may read it with code of its own. So only another .\(kind) file can take its place."
        case .noSound: "There is no sound in this file that can be read."
        }
    }
}

#if !canImport(ObjectiveC)
private func autoreleasepool(_ work: () -> Void) { work() }   // the tests also run on Linux
#endif
