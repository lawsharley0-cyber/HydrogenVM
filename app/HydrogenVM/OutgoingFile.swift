import Foundation

/// A picture on its way out of the app: to the share sheet, or to Photos. It has a folder of its own, as an earlier one of
/// that name may still be on its way, and it is deleted when nobody holds it any more: or at the next start, if the app was
/// ended before, or another app has it now. No UI here: tools/tests/swift/PlayerTests.swift tests it.
final class OutgoingFile: Identifiable, Sendable {
    /// How the names of their folders begin.
    enum Kind: String { case any = "Outgoing-", ofTheDiary = "Outgoing-diary-" }

    let url: URL
    private let folder: URL

    init(_ data: Data, named name: String, _ kind: Kind = .any, in place: URL = FileManager.default.temporaryDirectory) throws {
        folder = place.appending(path: kind.rawValue + UUID().uuidString)
        url = folder.appending(path: name)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try data.write(to: url)
    }
    deinit { delete() }
    /// Nobody needs it any more, even if somebody still holds it.
    func delete() { try? FileManager.default.removeItem(at: folder) }
    /// Another app has it now, and may read it later than we are told: it stays until the next start.
    @MainActor func handOn() { Self.handedOn.append(self) }
    @MainActor private static var handedOn: [OutgoingFile] = []

    /// What the last run of the app didn't get to delete, and what was handed on. Only when none of that kind can be on its way.
    static func deleteLeftovers(_ kind: Kind = .any, in place: URL = FileManager.default.temporaryDirectory) {
        for name in (try? FileManager.default.contentsOfDirectory(atPath: place.path)) ?? [] where name.hasPrefix(kind.rawValue) {
            try? FileManager.default.removeItem(at: place.appending(path: name))
        }
    }
}
