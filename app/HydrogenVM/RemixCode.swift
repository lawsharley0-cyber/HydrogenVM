import Foundation

/// A remix in ten letters: whoever has the same version of the same game types them and gets the same remix. There is nothing of
/// the game in it, only how it was mixed. tools/tests/swift/WorkshopTests.swift tests it.
struct RemixCode: Equatable, Sendable {
    /// None that look alike.
    private static let letters = Array("0123456789ABCDEFGHJKMNPQRSTVWXYZ")
    private static let version: UInt64 = 1

    let remix: Remix
    /// Which game, and which version of it.
    let game: UInt32

    /// nil: it has things of other games in it, and a friend has other games.
    init?(_ remix: Remix, for bundle: URL) {
        guard remix.scope == .all, remix.locked.isEmpty, remix.rolls.isEmpty, remix.strictness == 0, !remix.isNothing, !remix.isMixed || remix.source == .thisGame, !remix.isMixed || remix.seed != nil else { return nil }
        self.remix = remix
        game = Self.mark(bundle)
    }
    static func mark(_ bundle: URL) -> UInt32 {
        var hash: UInt32 = 2_166_136_261
        for byte in GameFolder.edition(of: bundle).utf8 { hash = (hash ^ UInt32(byte)) &* 16_777_619 }
        return (hash ^ hash >> 16) & 0xFFF
    }

    /// 2 bits version, 4 look, 2 what is mixed, 24 seed, 12 game, 6 to notice a wrong letter: 50.
    var text: String {
        let look = remix.look.flatMap { Remix.Look.allCases.firstIndex(of: $0) }.map { UInt64($0 + 1) } ?? 0
        var bits = (remix.focused ? UInt64(2) : Self.version) << 42 | look << 38 | (remix.mixedPictures ? 1 << 37 : 0) | (remix.mixedSounds ? 1 << 36 : 0)
        bits |= UInt64((remix.seed ?? 0) & 0xFFFFFF) << 12 | UInt64(game)
        bits = bits << 6 | Self.check(bits)
        let all = (0..<10).map { Self.letters[Int(bits >> (45 - UInt64($0) * 5) & 31)] }
        return String(all[..<5]) + "-" + String(all[5...])
    }
    init?(text: String) {
        var bits: UInt64 = 0, count = 0
        for letter in text.uppercased() where !letter.isWhitespace && letter != "-" {
            let one: Character = letter == "O" ? "0" : letter == "I" || letter == "L" ? "1" : letter
            guard let value = Self.letters.firstIndex(of: one), count < 10 else { return nil }
            bits = bits << 5 | UInt64(value)
            count += 1
        }
        let all = bits >> 6, look = Int(all >> 38 & 15)
        guard count == 10, bits & 63 == Self.check(all), (all >> 42 == Self.version || all >> 42 == 2), look <= Remix.Look.allCases.count else { return nil }
        remix = Remix(look: look == 0 ? nil : Remix.Look.allCases[look - 1], mixedSounds: all >> 36 & 1 == 1, mixedPictures: all >> 37 & 1 == 1, seed: UInt32(all >> 12 & 0xFFFFFF), focused: all >> 42 == 2)
        game = UInt32(all & 0xFFF)
        guard remix.scope == .all, remix.locked.isEmpty, remix.rolls.isEmpty, remix.strictness == 0, !remix.isNothing else { return nil }
    }
    private static func check(_ bits: UInt64) -> UInt64 {
        var random = SeededRandom(bits)
        return random.next() >> 58
    }
    func fits(_ bundle: URL) -> Bool { game == Self.mark(bundle) }
}
extension Remix {
    /// Another one each time.
    static var newSeed: UInt32 { UInt32.random(in: 1...0xFFFFFF) }
}
