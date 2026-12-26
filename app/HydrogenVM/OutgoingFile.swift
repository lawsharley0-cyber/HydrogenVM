import Foundation

/// A picture on its way out of the app: to the share sheet, or to Photos. It has a folder of its own, as an earlier one of
/// that name may still be on its way, and it is deleted when nobody holds it any more: or at the next start, if the app was
/// ended before. No UI here: tools/tests/swift/PlayerTests.swift tests it.
final class OutgoingFile: Identifiable, Sendable {
    let url: URL
    private let folder: URL

    init(_ data: Data, named name: String, in place: URL = FileManager.default.temporaryDirectory) throws {
        folder = place.appending(path: Self.prefix + UUID().uuidString)
        url = folder.appending(path: name)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try data.write(to: url)
    }
    deinit { try? FileManager.default.removeItem(at: folder) }

    private static let prefix = "Outgoing-"
    /// What the last run of the app didn't get to delete. Only at the start: later there may be some on their way.
    static func deleteLeftovers(in place: URL = FileManager.default.temporaryDirectory) {
        for name in (try? FileManager.default.contentsOfDirectory(atPath: place.path)) ?? [] where name.hasPrefix(prefix) {
            try? FileManager.default.removeItem(at: place.appending(path: name))
        }
    }
}
