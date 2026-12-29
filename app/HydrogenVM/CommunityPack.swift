import Foundation

/// Only these fields can reach the player. Never copy arbitrary keys into defaults.
struct CommunityPack: Codable, Identifiable, Sendable {
    static let limit = 512 * 1024
    let id: String
    let version: Int
    let games: [String: Profile]

    struct Profile: Codable, Sendable {
        let softwareRenderer: Bool?
        let higherResolution: Bool?
        let sharp2D: Bool?
        let controls: [String: [Double]]?

        var summary: [String] {
            var rows: [String] = []
            if let softwareRenderer { rows.append(softwareRenderer ? "Software renderer" : "GPU renderer") }
            if let higherResolution { rows.append(higherResolution ? "Higher resolution on" : "Higher resolution off") }
            if let sharp2D { rows.append(sharp2D ? "Sharper 2D on" : "Sharper 2D off") }
            if let controls {
                for key in controls.keys.sorted() {
                    guard let point = controls[key], point.count == 2 else { continue }
                    rows.append("\(key) at \(point[0]), \(point[1])")
                }
            }
            return rows
        }
    }

    struct Refusal: LocalizedError {
        let reason: String
        init(_ reason: String) { self.reason = reason }
        var errorDescription: String? { reason }
    }

    private static func validID(_ id: String) -> Bool {
        (1...255).contains(id.utf8.count) && id.utf8.allSatisfy {
            (48...57).contains($0) || (65...90).contains($0) || (97...122).contains($0) || [45,46,95].contains($0)
        }
    }

    static func decode(_ bytes: Data) throws -> Self {
        guard bytes.count <= limit else { throw Refusal("The pack exceeds 512 KB.") }
        guard let pack = try? JSONDecoder().decode(Self.self, from: bytes),
              validID(pack.id), pack.version > 0, (1...1000).contains(pack.games.count)
        else { throw Refusal("Check the pack name, version and game settings.") }

        // Codable normally ignores unknown keys. Reject any fields lost in decoding,
        // including null settings, before presenting or saving anything.
        let clean = try JSONEncoder().encode(pack)
        guard clean.count <= limit,
              let original = try JSONSerialization.jsonObject(with: bytes) as? NSDictionary,
              original.isEqual(try JSONSerialization.jsonObject(with: clean))
        else { throw Refusal("The pack contains unsupported settings.") }

        for (game, profile) in pack.games {
            guard validID(game), profile.softwareRenderer != nil || profile.higherResolution != nil ||
                    profile.sharp2D != nil || profile.controls != nil
            else { throw Refusal("Each game needs a bundle ID and at least one setting.") }
            if let controls = profile.controls {
                guard !controls.isEmpty, controls.allSatisfy({ name, pair in
                    ["A", "B", "X", "Y", "Stick"].contains(name) && pair.count == 2 &&
                        pair.allSatisfy { (0.04...0.96).contains($0) }
                }) else { throw Refusal("Use A, B, X, Y or Stick with two coordinates from 0.04 to 0.96.") }
            }
        }
        return pack
    }

    static func read(from file: URL) throws -> Self {
        let handle = try FileHandle(forReadingFrom: file)
        defer { try? handle.close() }
        return try decode(handle.read(upToCount: limit + 1) ?? Data())
    }

    func write(to file: URL, replacing current: Self?) throws {
        try checkUpgrade(from: current)
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONEncoder().encode(self).write(to: file, options: .atomic)
    }

    func checkUpgrade(from current: Self?) throws {
        if let current, current.id == id, version <= current.version {
            throw Refusal("Version \(current.version) of this pack is already installed. Choose a newer version.")
        }
    }
}
