import Foundation
#if canImport(CryptoKit)
import CryptoKit
#endif

struct SignedProfile: Sendable, Identifiable {
    var id: Int { version }
    static let limit = 512 * 1024
    let bytes: Data
    let version: Int
    let games: [String: Bool]

    struct Refusal: LocalizedError {
        let reason: String
        init(_ reason: String) { self.reason = reason }
        var errorDescription: String? { reason }
    }

    private struct Envelope: Decodable {
        let format, algorithm: String
        let signature, payload: Data
    }

    private struct Payload: Decodable {
        let schema_version: Int
        let pack_version: String
        let sections: [String: [String: [String: Bool]]]
    }

    #if canImport(CryptoKit)
    static func verify(_ bytes: Data, key: Data) throws -> Self {
        let publicKey = try Curve25519.Signing.PublicKey(rawRepresentation: key)
        return try decode(bytes) { signature, payload in
            publicKey.isValidSignature(signature, for: payload)
        }
    }
    #endif

    static func decode(_ bytes: Data, authentic: (Data, Data) -> Bool) throws -> Self {
        guard bytes.count <= limit else { throw Refusal("The pack exceeds 512 KB.") }
        let decoder = JSONDecoder()
        guard let envelope = try? decoder.decode(Envelope.self, from: bytes),
              envelope.format == "hydrogenvm-improvement-pack", envelope.algorithm == "ed25519"
        else { throw Refusal("This is not a signed HydrogenVM pack.") }
        guard envelope.signature.count == 64, authentic(envelope.signature, envelope.payload)
        else { throw Refusal("The signature is invalid. The pack may have changed.") }
        guard let payload = try? decoder.decode(Payload.self, from: envelope.payload),
              payload.schema_version == 1, let version = Int(payload.pack_version),
              version > 0, String(version) == payload.pack_version,
              payload.sections.count == 1, let profiles = payload.sections["compat_profiles"],
              !profiles.isEmpty, profiles.count <= 1000,
              profiles.allSatisfy({ id, options in
                  !id.isEmpty && id.utf8.count <= 255 && id.utf8.allSatisfy {
                      (48...57).contains($0) || (65...90).contains($0) || (97...122).contains($0) || [45,46,95].contains($0)
                  } && options.count == 1 && options["sharp2D"] != nil
              })
        else { throw Refusal("Unsupported pack. Only numbered Sharper 2D profiles are supported.") }
        return Self(bytes: bytes, version: version, games: profiles.compactMapValues { $0["sharp2D"] })
    }

    func checkUpgrade(from current: Int?) throws {
        if let current, version <= current { throw Refusal("Version \(current) or newer is already installed.") }
    }
}
