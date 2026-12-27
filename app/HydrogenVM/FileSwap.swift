import Foundation

/// Several files of a save that belong together, changed as one: all of them, or none.
enum FileSwap {
    struct Change: Sendable {
        /// The save's folder, and the file's path from there.
        let home: URL, path: String
        let old: Data, new: Data
        var file: URL { home.appendingPathComponent(path) }
    }
    enum Trouble: LocalizedError, Equatable {
        case changedOnDisk, noCopy, overwritten
        /// Files that couldn't be put back, by name.
        case halfDone([String])
        var errorDescription: String? {
            switch self {
            case .changedOnDisk: "The game has written its save again since. Nothing was changed. Try it once more."
            case .noCopy: "The phone couldn't write the change down. Nothing was changed. Is there storage left?"
            case .overwritten: "The game wrote its save again in the same moment, and the change is gone from it, or a part of it. Close the game, and look at the values once more."
            case .halfDone(let names): "Only a part of the save was changed, and \(names.formatted(.list(type: .and).locale(Locale(identifier: "en_US")))) couldn't be put back. Go back to the backup \u{201C}Before editing\u{201D} under Files & Saves before you play."
            }
        }
    }

    /// `staging`: a folder of its own for this, on the same volume. What needs room or can fail for other reasons is done
    /// there first, for the new files and for the way back; then the files only take each other's places. That needs no
    /// room, and each file has either all of its old bytes or all of its new ones at any time.
    static func perform(_ changes: [Change], staging: URL, move: (_ from: URL, _ to: Place) throws -> Void = { try $1.take($0) }) throws {
        let fm = FileManager.default
        try? fm.removeItem(at: staging)   // of one that was cut short
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: staging) }
        var ready: [(place: Place, change: Change, new: URL, old: URL)] = [], folders: [String: Folder] = [:]
        for (index, one) in changes.enumerated() where one.old != one.new {
            let place = try Place(one.path, below: one.home, &folders), mode = try place.mode()
            func copy(_ data: Data, _ name: String) throws -> URL {
                let url = staging.appendingPathComponent("\(index).\(name)")
                try data.write(to: url)
                guard chmod(url.path, mode) == 0, try Data(contentsOf: url) == data else { throw Trouble.noCopy }
                return url
            }
            ready.append((place, one, try copy(one.new, "new"), try copy(one.old, "old")))
        }
        func check(_ place: Place, has bytes: Data) throws { guard try place.bytes(most: bytes.count) == bytes else { throw Trouble.changedOnDisk } }
        for one in ready { try check(one.place, has: one.change.old) }
        for (index, one) in ready.enumerated() {
            do {
                // A game that is still closing can write between two of them.
                try check(one.place, has: one.change.old)
                try move(one.new, one.place)
            } catch {
                let stuck = ready[..<index].reversed().filter { done in
                    do {
                        // What the game has put there since is newer than both, and stays.
                        if try done.place.bytes(most: done.change.new.count) == done.change.new { try move(done.old, done.place) }
                        return false
                    } catch { return true }
                }
                throw stuck.isEmpty ? error : Trouble.halfDone(stuck.map(\.place.name).sorted())
            }
        }
        // What the game writes in this moment is newer, and stays. But then nobody says that the change is there.
        for one in ready where try one.place.bytes(most: one.change.new.count) != one.change.new { throw Trouble.overwritten }
    }

    /// The bytes of a file of the save. nil also when a link leads there: what is behind it can be another game's.
    static func read(_ path: String, below home: URL, most: Int) -> Data? {
        var folders: [String: Folder] = [:]
        return try? Place(path, below: home, &folders).bytes(most: most)
    }

    /// A file of the app's own among those of the save, whole or not at all.
    static func put(_ data: Data, at path: String, below home: URL) throws {
        var folders: [String: Folder] = [:]
        let place = try Place(path, below: home, &folders), made = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: made) }
        try data.write(to: made)
        try place.take(made)
    }
    static func remove(_ path: String, below home: URL) throws {
        var folders: [String: Folder] = [:]
        let place = try Place(path, below: home, &folders)
        guard unlinkat(place.folder.opened, place.name, 0) == 0 || errno == ENOENT else { throw trouble(place.name) }
    }

    /// A file by its name in a folder that is kept open. Neither it nor a folder on the way from the home is a link, and
    /// whatever the game moves around later, this stays the place that was looked at.
    struct Place {
        fileprivate let folder: Folder
        let name: String

        fileprivate init(_ path: String, below home: URL, _ folders: inout [String: Folder]) throws {
            var parts = path.split(separator: "/", omittingEmptySubsequences: false).map(String.init)
            guard let name = parts.popLast(), !(parts + [name]).contains(where: { ["", ".", ".."].contains($0) }) else { throw Trouble.changedOnDisk }
            let key = ([home.path] + parts).joined(separator: "/"), folder = try folders[key] ?? Folder(parts, below: home)
            folders[key] = folder
            (self.folder, self.name) = (folder, name)
        }

        /// nil: nothing is there any more, or no file, or one of more than `most` bytes.
        func bytes(most: Int) throws -> Data? {
            let file = openat(folder.opened, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
            guard file >= 0 else { if errno == ENOENT || errno == ELOOP { return nil } else { throw trouble(name) } }
            defer { close(file) }
            var facts = stat()
            guard fstat(file, &facts) == 0, facts.st_mode & S_IFMT == S_IFREG, facts.st_size <= most else { return nil }
            // The file can get longer while it is read.
            var all = Data(capacity: Int(facts.st_size)), part = [UInt8](repeating: 0, count: 1 << 18)
            while all.count <= most {
                let count = pread(file, &part, part.count, off_t(all.count))
                if count == 0 { return all }
                if count < 0 { if errno == EINTR { continue } else { throw trouble(name) } }
                all.append(contentsOf: part[..<count])
            }
            return nil
        }
        /// Who may read and write it.
        fileprivate func mode() throws -> mode_t {
            var facts = stat()
            guard fstatat(folder.opened, name, &facts, AT_SYMLINK_NOFOLLOW) == 0, facts.st_mode & S_IFMT == S_IFREG else { throw Trouble.changedOnDisk }
            return facts.st_mode & 0o7777
        }
        /// `from` instead of what is there, at once. `FileManager` has nothing that does this alone.
        func take(_ from: URL) throws {
            guard renameat(AT_FDCWD, from.path, folder.opened, name) == 0 else { throw trouble(name) }
        }
    }

    fileprivate final class Folder {
        let opened: Int32
        init(_ parts: [String], below home: URL) throws {
            var at = open(home.path, O_RDONLY | O_DIRECTORY | O_CLOEXEC)
            for part in parts where at >= 0 {
                let next = openat(at, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), why = errno
                close(at)
                (at, errno) = (next, why)
            }
            guard at >= 0 else { throw [ENOENT, ELOOP, ENOTDIR].contains(errno) ? Trouble.changedOnDisk : trouble(parts.last ?? "") }
            opened = at
        }
        deinit { close(opened) }
    }
    private static func trouble(_ name: String) -> any Error { NSError(domain: NSPOSIXErrorDomain, code: Int(errno), userInfo: [NSFilePathErrorKey: name]) }
}
