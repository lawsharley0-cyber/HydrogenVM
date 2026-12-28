import Foundation

// pack_sign.py sample with café and 1.0. Only the throwaway public key is retained.
@main enum ProfileTests {
    static func main() throws {
        let bytes = Data(#"{"format": "hydrogenvm-improvement-pack", "algorithm": "ed25519", "payload": "eyJub3RlIjoiY2FmXHUwMGU5IiwicGFja192ZXJzaW9uIjoiMTAiLCJyYXRpbyI6MS4wLCJzY2hlbWFfdmVyc2lvbiI6MSwic2VjdGlvbnMiOnsiY29tcGF0X3Byb2ZpbGVzIjp7InRlc3QuZXhhbXBsZSI6eyJzaGFycDJEIjp0cnVlfX19fQ==", "signature": "MGbLVXjqqBHN5qMyFV3uOLbUO3Y5xIZVJrV1vi89LJveCnWnW0o9pb1APvCVti2jYjtpKGzFJDbaw9G69pbxDg=="}"#.utf8)
        let key = Data(base64Encoded: "51KVF+IC4hYhHuNJhBPMW8bF1P6njrwROkmFChe3Fkw=")!
        #if canImport(CryptoKit)
        let pack = try SignedProfile.verify(bytes, key: key)
        #else
        // Linux exercises the decoder and checks exact signed bytes. Apple verifies with CryptoKit.
        let pack = try SignedProfile.decode(bytes) { _, raw in
            String(decoding: raw, as: UTF8.self).contains(#"caf\u00e9","pack_version":"10","ratio":1.0"#)
        }
        precondition(key.count == 32)
        #endif
        precondition(pack.games == ["test.example": true])
        try pack.checkUpgrade(from: 9)
        precondition((try? pack.checkUpgrade(from: 10)) == nil)
        precondition((try? pack.checkUpgrade(from: 11)) == nil)
        precondition((try? SignedProfile.decode(bytes) { _, _ in false }) == nil)
        precondition((try? SignedProfile.decode(Data(count: SignedProfile.limit + 1)) { _, _ in true }) == nil)
        var envelope = try JSONDecoder().decode([String: String].self, from: bytes)
        for unsupported in [#"{"other":{}}"#, #"{"compat_profiles":{"test":{"internet":true}}}"#] {
            let payload = #"{"schema_version":1,"pack_version":"11","sections":\#(unsupported)}"#
            envelope["payload"] = Data(payload.utf8).base64EncodedString()
            let altered = try JSONEncoder().encode(envelope)
            precondition((try? SignedProfile.decode(altered) { _, _ in true }) == nil)
            #if canImport(CryptoKit)
            precondition((try? SignedProfile.verify(altered, key: key)) == nil)
            #endif
        }
        print("Signed profile tests passed")
    }
}
