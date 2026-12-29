import Foundation

@main enum ProfileTests {
    static func main() throws {
        func read(_ settings: String, id: String = "community", version: Int = 2) throws -> CommunityPack {
            let json = #"{"id":"\#(id)","version":\#(version),"games":{"test.game":\#(settings)}}"#
            return try CommunityPack.decode(Data(json.utf8))
        }
        let example = try CommunityPack.read(from: URL(fileURLWithPath: "docs/example.hvmp.json"))
        precondition(example.games["test.hydrogenvm.skyracer"]?.controls?["A"] == [0.85, 0.75])
        let pack = try read(#"{"softwareRenderer":true,"higherResolution":false,"sharp2D":true,"controls":{"A":[0.8,0.72],"Stick":[0.2,0.6]}}"#)
        let profile = pack.games["test.game"]!
        precondition(profile.controls?["A"] == [0.8,0.72] && profile.softwareRenderer == true)
        precondition(profile.sharp2D == true && profile.higherResolution == false && profile.summary.count == 5)
        let restored = try CommunityPack.decode(JSONEncoder().encode(pack))
        precondition(restored.games["test.game"]?.summary == profile.summary)
        let simple = #"{"sharp2D":true}"#
        try pack.checkUpgrade(from: read(simple, version: 1))
        try pack.checkUpgrade(from: read(simple, id: "other", version: 10))
        precondition((try? pack.checkUpgrade(from: pack)) == nil)
        precondition((try? pack.checkUpgrade(from: read(simple, version: 3))) == nil)
        precondition((try? read(simple, version: 0)) == nil)
        precondition((try? read(simple, id: "../bad")) == nil)
        precondition((try? CommunityPack.decode(Data(count: CommunityPack.limit + 1))) == nil)
        for bad in ["{}", #"{"internet":true,"sharp2D":false}"#, #"{"controls":{}}"#,
                    #"{"controls":{"Start":[0.1,0.2]}}"#, #"{"controls":{"A":[0.1]}}"#,
                    #"{"controls":{"A":[0.1,2]}}"#, #"{"softwareRenderer":1}"#, #"{"sharp2D":"yes"}"#,
                    #"{"sharp2D":true,"save":"file"}"#, #"{"higherResolution":false,"code":null}"#] {
            precondition((try? read(bad)) == nil, bad)
        }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: folder) }
        let file = folder.appendingPathComponent("active.hvmp.json")
        try pack.write(to: file, replacing: nil)
        let old = try read(simple, version: 1)
        precondition((try? old.write(to: file, replacing: pack)) == nil)
        let saved = try CommunityPack.read(from: file)
        precondition(saved.version == 2 && saved.games["test.game"]?.controls == profile.controls)
        try FileManager.default.removeItem(at: file)
        precondition((try? CommunityPack.read(from: file)) == nil)
        print("Community pack tests passed")
    }
}
