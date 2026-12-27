import Foundation

/// Several files that belong together, changed as one: all of them, or none.
enum FileSwap {
    struct Change: Sendable {
        let file: URL
        let old: Data, new: Data
    }
    enum Trouble: LocalizedError, Equatable {
        case changedOnDisk, noCopy
        /// Files that couldn't be put back, by name.
        case halfDone([String])
        var errorDescription: String? {
            switch self {
            case .changedOnDisk: "The game has written its save again since. Nothing was changed. Try it once more."
            case .noCopy: "The phone couldn't write the change down. Nothing was changed. Is there storage left?"
            case .halfDone(let names): "Only a part of the save was changed, and \(names.formatted(.list(type: .and).locale(Locale(identifier: "en_US")))) couldn't be put back. Go back to the backup \u{201C}Before editing\u{201D} under Files & Saves before you play."
            }
        }
    }

    /// `staging`: a folder of its own for this, on the same volume. What needs room or can fail for other reasons is done
    /// there first, for the new files and for the way back; then the files only take each other's places. That needs no
    /// room, and each file has either all of its old bytes or all of its new ones at any time.
    static func perform(_ changes: [Change], staging: URL, move: (_ from: URL, _ to: URL) throws -> Void = move) throws {
        let fm = FileManager.default
        try? fm.removeItem(at: staging)   // of one that was cut short
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: staging) }
        var ready: [(file: URL, new: URL, old: URL)] = []
        for (index, one) in changes.enumerated() where one.old != one.new {
            let file = one.file.resolvingSymlinksInPath(), permissions = try fm.attributesOfItem(atPath: file.path)[.posixPermissions]
            func copy(_ data: Data, _ name: String) throws -> URL {
                let url = staging.appendingPathComponent("\(index).\(name)")
                try data.write(to: url)
                if let permissions { try fm.setAttributes([.posixPermissions: permissions], ofItemAtPath: url.path) }
                guard try Data(contentsOf: url) == data else { throw Trouble.noCopy }
                return url
            }
            ready.append((file, try copy(one.new, "new"), try copy(one.old, "old")))
        }
        for one in changes { guard try Data(contentsOf: one.file) == one.old else { throw Trouble.changedOnDisk } }
        for (index, one) in ready.enumerated() {
            do { try move(one.new, one.file) } catch {
                let stuck = ready[..<index].reversed().filter { done in (try? move(done.old, done.file)) == nil }
                throw stuck.isEmpty ? error : Trouble.halfDone(stuck.map(\.file.lastPathComponent).sorted())
            }
        }
    }

    /// Over what is there, at once. `FileManager` has nothing that does this alone.
    static func move(_ from: URL, _ to: URL) throws {
        guard rename(from.path, to.path) == 0 else { throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno), userInfo: [NSFilePathErrorKey: to.path]) }
    }
}
