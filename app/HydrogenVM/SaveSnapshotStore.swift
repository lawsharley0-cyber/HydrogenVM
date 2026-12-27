import Foundation

/// One save of a game, the game's own or the one it has with mods, and where the backups of it are.
struct GameSave: Hashable, Sendable {
    /// Documents, Library and tmp. The game can change and delete whatever is in here.
    let home: URL
    /// The backups that the player makes.
    let backups: URL
    /// The ones that the app makes and deletes by itself. Never in a home: a game has no say in which ones go.
    let automatic: URL

    /// What else the app keeps about this save, next to the automatic backups.
    private var about: URL { automatic.deletingLastPathComponent() }
    /// What the game looked like when the player left it last.
    var picture: URL { about.appendingPathComponent("picture.jpg") }
    /// The achievements and high scores that were reached with this save.
    var trophies: URL { about.appendingPathComponent("trophies.plist") }

    /// "Find it by its number" in the save editor. It is about this save as it is, and goes when another takes its place.
    var numberSearch: URL { about.appendingPathComponent("number-search.json") }

    /// Before another save comes. It says so when the search would still be there: then that save stays.
    func forgetNumberSearch() throws {
        guard unlink(numberSearch.path) != 0, errno != ENOENT else { return }
        throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno), userInfo: [NSFilePathErrorKey: numberSearch.path])
    }

    /// The game begins again. Its trophies stay: they are the player's.
    func startOver() throws {
        SaveSnapshotStore.working.lock()
        defer { SaveSnapshotStore.working.unlock() }
        try forgetNumberSearch()
        try SaveSnapshotStore.reset(home: home)
        try? FileManager.default.removeItem(at: picture)
    }
}

/// Copies, puts back and clears a game's Documents and Library as a whole.
enum SaveSnapshotStore {
    /// One at a time, whichever page or game start asks: a save isn't copied while it is put back, cleared or deleted.
    static let working = NSRecursiveLock()

    /// What the player asks for on any page, done in that order. The lock alone lets whoever comes by first through:
    /// Start Over could overtake a backup that still waits, and the progress would be gone. Call it right at the tap, not
    /// from a task: its place in line is taken before this returns.
    static func inTurn<Answer: Sendable>(_ work: @escaping @Sendable () -> Answer, then done: @escaping @MainActor (Answer) -> Void) {
        asked.async {
            let answer = work()
            Task { @MainActor in done(answer) }
        }
    }
    private static let asked = DispatchQueue(label: "HydrogenVM.saves", qos: .userInitiated)

    private static let roots = ["Documents", "Library"]
    /// An Android game's imported .obb files: part of the game, up to gigabytes, so they are in no
    /// backup and survive a restore and a reset.
    private static let gameData = "Library/Caches/sdcard/Android/obb"
    /// Where `home` has them: there, and in the folder that this really is, if the game keeps its card in another of its
    /// folders and has a link to that. Nowhere if it has none, or if the last folder itself is a link: then the game keeps
    /// them with its save, and they are saved, put back and cleared with it.
    private static func gameDataPlaces(in home: URL) -> [String] {
        let folder = home.appendingPathComponent(gameData)
        guard FileManager.default.fileExists(atPath: folder.path), !isLink(folder), let real = FolderWalk.path(of: folder.resolvingSymlinksInPath(), below: home) else { return [] }
        return real == gameData ? [gameData] : [gameData, real]
    }
    /// What isn't in a full backup either. Whoever offers a file of a save to be changed leaves it out too: no backup would
    /// bring back how it was.
    static func leftOut(in home: URL) -> Set<String> { Set(gameDataPlaces(in: home)) }
    private static func isLink(_ url: URL) -> Bool { (try? FileManager.default.destinationOfSymbolicLink(atPath: url.path)) != nil }

    /// A folder or file that a game keeps outside Documents and Library, with a link there that leads to it.
    struct Moved: Equatable { let link: String, real: String }
    /// A game can move its Library into another of its own folders and leave a link: what it saves is in there from then on,
    /// so that is part of its save. By the path of the link and where it really is, both from `home`. Never the backups
    /// or the game's program, nothing outside the home, and nothing twice. A link among what is left out leads to no save.
    static func movedPlaces(in home: URL, leavingOut: Set<String> = []) -> [Moved] {
        var found: [Moved] = [], open = roots.map { Moved(link: $0, real: $0) }
        while let place = open.popLast() {
            var links = isLink(home.appendingPathComponent(place.real)) ? [""] : []
            if links.isEmpty {
                FolderWalk.files(below: home.appendingPathComponent(place.real), of: [.typeSymbolicLink], skipping: { leavingOut.contains(place.real + "/" + $0) }) { path, _ in links.append("/" + path) }
            }
            for link in links {
                let target = home.appendingPathComponent(place.real + link)
                guard FileManager.default.fileExists(atPath: target.path), let real = FolderWalk.path(of: target.resolvingSymlinksInPath(), below: home),
                      belongsToGame(real), !(roots + found.map(\.real)).contains(where: { real == $0 || real.hasPrefix($0 + "/") }) else { continue }
                found.removeAll { $0.real.hasPrefix(real + "/") }   // this one has it
                found.append(Moved(link: place.link + link, real: real))
                open.append(Moved(link: place.link + link, real: real))
            }
        }
        return found
    }
    /// Whether what is at this path of a home is the game's own to keep things in: not the backups, its program, or a copy
    /// that is just being put back.
    static func belongsToGame(_ path: String) -> Bool {
        let top = path.split(separator: "/").first.map { $0.lowercased() } ?? ""
        return !top.isEmpty && !top.hasPrefix(".") && !top.hasSuffix(".app") && top != "savebackups"
    }
    /// Everywhere that a save is.
    private static func places(in home: URL, leavingOut: Set<String> = []) -> [String] { roots + movedPlaces(in: home, leavingOut: leavingOut).map(\.real) }

    /// The game's caches. An Android game's card is in there too, and is a save.
    private static func caches(in home: URL) -> [String] {
        let all = (try? FileManager.default.contentsOfDirectory(atPath: home.appendingPathComponent("Library/Caches").path)) ?? []
        return all.filter { $0 != "sdcard" }.map { "Library/Caches/" + $0 }
    }
    /// The emulator's own recordings and code cache.
    private static let recordings = "Library/HydrogenVM"

    /// What lies in Documents and Library but is no save. Also by the path where it really is, if the game moved the folder
    /// that it is in. If it is a link itself, the link is left out and not what it leads to: the save may link to that too.
    static func notSaved(home: URL) -> Set<String> {
        let paths = caches(in: home) + [recordings]
        return Set(paths + paths.compactMap { path in
            let name = (path as NSString).lastPathComponent, folder = home.appendingPathComponent((path as NSString).deletingLastPathComponent)
            return FolderWalk.path(of: folder.resolvingSymlinksInPath(), below: home).map { $0 + "/" + name }
        } + gameDataPlaces(in: home))
    }

    enum Kind {
        case everything     // the save that a modded game starts with
        case backup         // all but an Android game's data
        case saveOnly       // an automatic backup: no recordings and caches either
    }
    /// A file in every `saveOnly` copy. Without it, one of a game that had no caches yet looks like a full backup.
    /// Whoever makes the copy can leave a note in it, which is there as soon as the copy is.
    private static let saveOnlyMark = ".save-only"
    static func note(in snapshot: URL) -> Data? { try? Data(contentsOf: snapshot.appendingPathComponent(saveOnlyMark)) }
    static func markSaveOnly(_ snapshot: URL, note: Data = Data()) throws { try note.write(to: snapshot.appendingPathComponent(saveOnlyMark)) }
    /// The picture that belongs to a copy.
    static func picture(in snapshot: URL) -> URL { snapshot.appendingPathComponent(".picture.jpg") }

    /// A copy that is complete the moment it appears at `destination`.
    static func create(home: URL, destination: URL, _ kind: Kind = .backup, note: Data = Data(), picture: URL? = nil) throws {
        working.lock()
        defer { working.unlock() }
        let fm = FileManager.default
        // A page can still show a save that was started over since. That is no empty save.
        guard fm.fileExists(atPath: home.path) else { throw CocoaError(.fileNoSuchFile, userInfo: [NSFilePathErrorKey: home.path]) }
        let leavingOut: Set<String> = switch kind { case .everything: []; case .backup: leftOut(in: home); case .saveOnly: notSaved(home: home) }
        let parent = destination.deletingLastPathComponent()
        try fm.createDirectory(at: parent, withIntermediateDirectories: true)
        let stage = parent.appendingPathComponent(".snapshot-\(UUID().uuidString)")
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: stage) }
        for name in places(in: home, leavingOut: leavingOut) {
            let source = home.appendingPathComponent(name)
            let target = stage.appendingPathComponent(name)
            try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
            if fm.fileExists(atPath: source.path) { try copy(name, from: home, to: stage, leavingOut: leavingOut) }
            else { try fm.createDirectory(at: target, withIntermediateDirectories: false) }
        }
        try detachLinks(in: stage, copiedFrom: home)
        if kind == .saveOnly { try markSaveOnly(stage, note: note) }
        if let picture, fm.fileExists(atPath: picture.path) { try? fm.copyItem(at: picture, to: self.picture(in: stage)) }   // nice to have, no reason to fail
        try fm.moveItem(at: stage, to: destination)
    }

    /// A home without any save at `destination`, as after a first import: with the data of an Android game, wherever `home`
    /// has that, unless it is among what the game saves.
    static func createEmpty(_ destination: URL, withDataOf home: URL) throws {
        working.lock()
        defer { working.unlock() }
        let fm = FileManager.default
        for folder in roots + ["tmp"] { try fm.createDirectory(at: destination.appendingPathComponent(folder), withIntermediateDirectories: true) }
        guard let real = gameDataPlaces(in: home).last, belongsToGame(real) else { return }
        try fm.copyItem(at: home.appendingPathComponent(real), to: place(for: gameData, in: destination))
    }

    /// A link that a game made with a full path leads into `home`, so from the copy back into the save that was copied.
    /// It becomes a relative one, which stays in the copy, wherever that goes. Relative ones do that already.
    private static func detachLinks(in copy: URL, copiedFrom home: URL) throws {
        let fm = FileManager.default
        var links: [String] = []
        FolderWalk.files(below: copy, of: [.typeSymbolicLink]) { path, _ in links.append(path) }
        for path in links {
            let link = copy.appendingPathComponent(path).path, target = try fm.destinationOfSymbolicLink(atPath: link)
            guard target.hasPrefix("/"), let inside = FolderWalk.path(of: URL(fileURLWithPath: target), below: home) else { continue }
            try fm.removeItem(atPath: link)
            try fm.createSymbolicLink(atPath: link, withDestinationPath: String(repeating: "../", count: path.split(separator: "/").count - 1) + inside)
        }
    }

    /// Puts a finished file in its place, over an older one if there is one: whoever looks finds a whole file.
    private static func put(_ file: URL, at place: URL) throws {
        guard rename(file.path, place.path) == 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
    }

    /// Fails if `folder`, in a game's `home`, is a link that the game made to somewhere else, such as another game's save,
    /// its own backups or its program.
    private static func checkInside(_ folder: URL, _ home: URL) throws {
        guard let real = FolderWalk.path(of: folder.resolvingSymlinksInPath(), below: home), belongsToGame(real)
        else { throw CocoaError(.fileWriteNoPermission, userInfo: [NSFilePathErrorKey: folder.path]) }
    }
    /// Where the file or folder at `path` belongs. The folders on the way are made if they aren't there. Each one is checked
    /// before the next is made in it, so nothing is made behind such a link either.
    private static func place(for path: String, in home: URL) throws -> URL {
        let fm = FileManager.default
        try fm.createDirectory(at: home, withIntermediateDirectories: true)
        var folder = home
        for name in path.split(separator: "/").dropLast() {
            folder.appendPathComponent(String(name))
            if !fm.fileExists(atPath: folder.path) { try fm.createDirectory(at: folder, withIntermediateDirectories: false) }
            try checkInside(folder, home)
        }
        return folder.appendingPathComponent((path as NSString).lastPathComponent)
    }

    /// Another save of a game. It has its own copy of the game's data.
    struct OtherSave {
        let home: URL
        /// The player whose save it is, or nil for the game with mods.
        var player: String?
    }
    /// The game has the imported file, but one of its other saves, such as the one for the game with mods, doesn't.
    struct NotEverywhere: LocalizedError {
        let player: String?, reason: Error
        var errorDescription: String? {
            let (who, how) = player.map { ("the save \u{201C}\($0)\u{201D}", "Import it again.") } ?? ("the game with mods", "Import it again, or choose Start Over on its Mods page.")
            return "The game has this data now, but \(who) couldn't get it. \(how) (\(reason.localizedDescription))"
        }
    }

    /// Moves an imported file to `path` in a game's data, and a copy into the data of each of its `others`. The game itself
    /// never misses out for something that is wrong there. `others` is only asked when it is this import's turn: an import
    /// can wait long, and Start Over gives the game with mods a new save.
    static func importGameData(_ file: URL, to path: String, home: URL, others: () -> [OtherSave] = { [] }) throws {
        // While a save is put back, the file would be in a folder that is thrown away right after.
        working.lock()
        defer { working.unlock() }
        try put(file, at: place(for: gameData + "/" + path, in: home))
        try shareGameData([path], of: home, others: others)
    }

    /// Gives the game's other saves a copy of what the game has at `paths` in its data. One that can't get it doesn't keep it from the rest.
    static func shareGameData(_ paths: [String], of home: URL, others: () -> [OtherSave]) throws {
        guard !paths.isEmpty else { return }
        working.lock()
        defer { working.unlock() }
        var trouble: NotEverywhere?
        for other in others() {
            for path in paths {
                do { try share(path, of: home, with: other.home) } catch { trouble = trouble ?? NotEverywhere(player: other.player, reason: error) }
            }
        }
        if let trouble { throw trouble }
    }
    private static func share(_ path: String, of home: URL, with other: URL) throws {
        let fm = FileManager.default
        // The whole game may have been deleted in the meantime. Its save would come back with nothing else in it.
        guard fm.fileExists(atPath: other.path) else { return }
        let second = try place(for: gameData + "/" + path, in: other)
        // Outside the game's folders, where any name can be the game's own. And always the same one, so what is left
        // when the app is closed halfway makes room for the next try.
        let stage = fm.temporaryDirectory.appendingPathComponent("HydrogenVM-game-data")
        try? fm.removeItem(at: stage)
        defer { try? fm.removeItem(at: stage) }
        try fm.copyItem(at: home.appendingPathComponent(gameData + "/" + path), to: stage)
        try put(stage, at: second)
    }

    /// Copies `path`. What is left out is never copied, so nothing has to be removed again afterwards.
    private static func copy(_ path: String, from home: URL, to stage: URL, leavingOut: Set<String>) throws {
        let fm = FileManager.default
        let source = home.appendingPathComponent(path), target = stage.appendingPathComponent(path)
        guard leavingOut.contains(where: { $0.hasPrefix(path + "/") }),
              try fm.attributesOfItem(atPath: source.path)[.type] as? FileAttributeType == .typeDirectory
        else { return try fm.copyItem(at: source, to: target) }
        try fm.createDirectory(at: target, withIntermediateDirectories: false)
        for name in try fm.contentsOfDirectory(atPath: source.path) where !leavingOut.contains(path + "/" + name) {
            try copy(path + "/" + name, from: home, to: stage, leavingOut: leavingOut)
        }
    }

    /// Prepare every replacement first. Old folders remain available until all
    /// replacements succeed, and are moved back if installation fails. `each`: after every move, for the tests.
    static func restore(snapshot: URL, home: URL, each: () -> Void = {}) throws {
        working.lock()
        defer { working.unlock() }
        let fm = FileManager.default
        let stage = home.appendingPathComponent(".restore-\(UUID().uuidString)")
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        var preserveRecovery = false
        defer { if !preserveRecovery { try? fm.removeItem(at: stage) } }
        // Under their own names, so that a link from one folder to the other leads there while they are in here too.
        let fresh = stage.appendingPathComponent("new"), old = stage.appendingPathComponent("old")
        for folder in [fresh, old] { try fm.createDirectory(at: folder, withIntermediateDirectories: false) }
        let moved = movedPlaces(in: snapshot)
        for name in roots {
            // The folder, or a link to where the backup has it. That can be in the other one.
            let source = snapshot.appendingPathComponent(name)
            var isFolder: ObjCBool = false
            guard fm.fileExists(atPath: source.path, isDirectory: &isFolder), isFolder.boolValue,
                  !isLink(source) || FolderWalk.path(of: source.resolvingSymlinksInPath(), below: snapshot).map(belongsToGame) == true else { throw CocoaError(.fileReadCorruptFile) }
        }
        for name in roots + moved.map(\.real) {
            let target = fresh.appendingPathComponent(name)
            try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.copyItem(at: snapshot.appendingPathComponent(name), to: target)
        }
        try detachLinks(in: fresh, copiedFrom: home)   // backups are made without such links, but older ones can have them
        // What the backup left out stays as it is now. A game may keep things in its caches that it can't download again.
        let saveOnly = fm.fileExists(atPath: snapshot.appendingPathComponent(saveOnlyMark).path)
        for path in (saveOnly ? caches(in: home) : []) + [recordings] + gameDataPlaces(in: home).prefix(1) {
            let current = home.appendingPathComponent(path)
            // Not where a link that the game made leads to another game's.
            guard fm.fileExists(atPath: current.path), (try? checkInside(current.deletingLastPathComponent(), home)) != nil else { continue }
            let kept = try place(for: path, in: fresh)
            if fm.fileExists(atPath: kept.path) || isLink(kept) {
                // From an older backup. Game data isn't part of the save, and what is there now can be newer. An empty folder isn't.
                var some = false
                FolderWalk.files(below: current) { _, _ in some = true }
                guard path == gameData, some else { continue }
                try fm.removeItem(at: kept)
            }
            try fm.copyItem(at: current, to: kept)
        }
        // Where the save is now, and where it is in the backup. A folder in another one goes with that. Caches that the game
        // moved stay where they are, too, when the backup left them out.
        var all: [String] = roots
        for name in Set(places(in: home, leavingOut: Set(saveOnly ? Array(notSaved(home: home)) : gameDataPlaces(in: home))) + moved.map(\.real)).sorted() where !all.contains(where: { name == $0 || name.hasPrefix($0 + "/") }) { all.append(name) }
        // The app can end between any two of them. So what says that there is half a change (see `changeSign`) goes when
        // everything else is from the backup, and comes before everything else when the backup is of such a save.
        func signed(_ home: URL) -> [String]? {
            guard let sign = changeSign(in: home), fm.fileExists(atPath: home.appendingPathComponent(sign).path) else { return nil }
            return ["Library"] + all.filter { $0 != "Library" && sign.hasPrefix($0 + "/") }   // that can lead there
        }
        if let first = signed(fresh) { all = first + all.filter { !first.contains($0) } }
        else if let last = signed(home) { all = all.filter { !last.contains($0) } + last.reversed() }
        var movedOld: [String] = []
        var installed: [String] = []
        do {
            for name in all {
                let target = try place(for: name, in: home)
                if fm.fileExists(atPath: target.path) || isLink(target) {
                    let kept = old.appendingPathComponent(name)
                    try fm.createDirectory(at: kept.deletingLastPathComponent(), withIntermediateDirectories: true)
                    try fm.moveItem(at: target, to: kept)
                    movedOld.append(name)
                    each()
                }
                let new = fresh.appendingPathComponent(name)
                guard fm.fileExists(atPath: new.path) || isLink(new) else { continue }   // the backup is from before the game moved it
                try fm.moveItem(at: new, to: target)
                installed.append(name)
                each()
            }
        } catch {
            let installError = error
            do {
                for name in installed.reversed() { try fm.removeItem(at: home.appendingPathComponent(name)) }
                for name in movedOld.reversed() {
                    try fm.moveItem(at: old.appendingPathComponent(name), to: home.appendingPathComponent(name))
                }
            } catch {
                preserveRecovery = true
                throw NSError(domain: "HydrogenVM.Snapshot", code: 1,
                    userInfo: [NSLocalizedDescriptionKey: "Restore failed: \(installError.localizedDescription). Recovery files remain at \(stage.path): \(error.localizedDescription)"])
            }
            throw installError
        }
    }

    /// Removes everything the game has saved, as if it was just imported.
    static func reset(home: URL) throws {
        working.lock()
        defer { working.unlock() }
        // What the game keeps elsewhere goes before the links that lead there. Without them, a second try after one that
        // failed wouldn't find it any more.
        let kept = gameDataPlaces(in: home), all = movedPlaces(in: home).map(\.real).reversed() + roots + ["tmp"]
        // Last of all: when something else can't be removed, what is left is still a save with half a change.
        if let sign = changeSign(in: home), FileManager.default.fileExists(atPath: home.appendingPathComponent(sign).path) {
            for name in all { try clear(name, in: home, keeping: kept + [sign]) }
        }
        for name in all { try clear(name, in: home, keeping: kept) }
    }

    /// Where a save says what a change to it is about to do (see `SaveHunt.change`): in Library, or in the folder of the
    /// game's that this leads to. It is there until the change is whole. A save that has only a part of it takes that along,
    /// into every copy and back from there, and it ends with the save, not before. A name with a dot is in no list of files.
    static func changeSign(in home: URL) -> String? {
        FolderWalk.path(of: home.appendingPathComponent("Library").resolvingSymlinksInPath(), below: home).map { $0 + "/.number-change.json" }
    }

    /// Empties the folder at `path` except for what is in `keeping`. Where a game has put a link in a folder's place, it is
    /// not gone through, as it can lead to another game. It stays if it leads to what is kept, else it goes.
    private static func clear(_ path: String, in home: URL, keeping: [String]) throws {
        let fm = FileManager.default, folder = home.appendingPathComponent(path)
        func leadsToKept(_ path: String) -> Bool { keeping.contains { $0.hasPrefix(path + "/") } }
        if isLink(folder) {
            let real = FolderWalk.path(of: folder.resolvingSymlinksInPath(), below: home)
            if real.map(leadsToKept) != true { try fm.removeItem(at: folder) }
            return
        }
        var isFolder: ObjCBool = false
        guard fm.fileExists(atPath: folder.path, isDirectory: &isFolder) else { return }
        guard isFolder.boolValue else { return try fm.removeItem(at: folder) }   // a single file that the game keeps elsewhere
        for name in try fm.contentsOfDirectory(atPath: folder.path) {
            let inside = path + "/" + name
            if keeping.contains(inside) { continue }
            if leadsToKept(inside) || isLink(home.appendingPathComponent(inside)) { try clear(inside, in: home, keeping: keeping) }
            else { try fm.removeItem(at: home.appendingPathComponent(inside)) }
        }
    }
}

/// The regular files (or what else is `wanted`) below a folder, by their path inside it.
enum FolderWalk {
    /// Where `url` is below `home`, or nil. iOS names the same folder with and without /private, so both count.
    static func path(of url: URL, below home: URL) -> String? {
        for (path, root) in [(url.path, home.path), (url.path, "/private" + home.path),
                             (url.resolvingSymlinksInPath().path, home.resolvingSymlinksInPath().path)] {
            if path.hasPrefix(root + "/") { return String(path.dropFirst(root.count + 1)) }
        }
        return nil
    }

    /// `skipping` gets each path; a folder it skips is not entered. Paths come from the enumerator itself:
    /// cutting a folder's own path off a file's fails on iOS, where the same place is both
    /// "/var/…" and "/private/var/…".
    static func files(below folder: URL, of wanted: Set<FileAttributeType> = [.typeRegular], skipping: (String) -> Bool = { _ in false },
                      each: (String, [FileAttributeKey: Any]) -> Void) {
        guard let all = FileManager.default.enumerator(atPath: folder.resolvingSymlinksInPath().path) else { return }
        while let path = all.nextObject() as? String {
            let attributes = all.fileAttributes ?? [:]
            let type = attributes[.type] as? FileAttributeType ?? .typeUnknown
            if skipping(path) {
                if type == .typeDirectory { all.skipDescendants() }
            } else if wanted.contains(type) {
                each(path, attributes)
            }
        }
    }
}
