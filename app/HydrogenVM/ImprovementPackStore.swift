import SwiftUI
import Synchronization
import UniformTypeIdentifiers

enum ImprovementPackStore {
    static let enabledKey = "hvm.improvementPacks.enabled"
    private static let file = URL.applicationSupportDirectory
        .appending(path: "HydrogenVM/ImprovementPacks/active-pack.hvmp.json")
    private static let installed = Mutex<SignedProfile?>(try? read(file))

    static var active: SignedProfile? { installed.withLock { $0 } }

    static func sharp(_ id: String) -> Bool {
        guard UserDefaults.standard.object(forKey: enabledKey) as? Bool != false else { return false }
        return active?.games[id] ?? false
    }

    private static func read(_ url: URL) throws -> SignedProfile {
        guard let raw = Bundle.main.object(forInfoDictionaryKey: "PackPublicKey") as? String,
              let key = Data(base64Encoded: raw), key.count == 32
        else { throw SignedProfile.Refusal("This build has no pack signing key. Update HydrogenVM to use packs.") }
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        let handle = try FileHandle(forReadingFrom: url)
        defer { try? handle.close() }
        let bytes = try handle.read(upToCount: SignedProfile.limit + 1) ?? Data()
        return try SignedProfile.verify(bytes, key: key)
    }

    static func preview(_ url: URL) throws -> SignedProfile {
        guard url.lastPathComponent.lowercased().hasSuffix(".hvmp.json") else {
            throw SignedProfile.Refusal("Choose a .hvmp.json file.")
        }
        let candidate = try read(url)
        try candidate.checkUpgrade(from: active?.version)
        return candidate
    }

    @MainActor static func install(_ candidate: SignedProfile) throws {
        try candidate.checkUpgrade(from: active?.version)
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try candidate.bytes.write(to: file, options: .atomic)
        installed.withLock { $0 = candidate }
    }

    @MainActor static func rollback() throws {
        try FileManager.default.removeItem(at: file)
        installed.withLock { $0 = nil }
    }
}

@MainActor @Observable final class PackImport {
    var preview: SignedProfile?
    var error: String?
    var installed = ImprovementPackStore.active

    func open(_ result: Result<URL, Error>) {
        do { preview = try ImprovementPackStore.preview(result.get()) }
        catch { self.error = error.localizedDescription }
    }
}

struct ImprovementPackSettingsSection: View {
    @Environment(PackImport.self) private var packs
    @AppStorage(ImprovementPackStore.enabledKey) private var enabled = true
    @State private var picking = false

    var body: some View {
        GlossSection {
            Toggle("Use signed improvement packs", isOn: $enabled)
            LabeledContent("Active pack", value: enabled ? packs.installed.map { String($0.version) } ?? "Built-in tables" : "Built-in tables")
            Button("Open improvement pack…") { picking = true }
                .fileImporter(isPresented: $picking, allowedContentTypes: [.json]) { packs.open($0) }
            if packs.installed != nil {
                Button("Roll back to built-in tables", role: .destructive) {
                    do {
                        try ImprovementPackStore.rollback()
                        packs.installed = nil
                    } catch { packs.error = error.localizedDescription }
                }
            }
        } header: {
            Text("Improvement packs")
        } footer: {
            Text("Open a signed .hvmp.json file to preview picture settings for the next launch. Your own choices always win.")
        }
    }
}

struct PackReview: View {
    let candidate: SignedProfile
    @Environment(PackImport.self) private var packs
    @AppStorage(ImprovementPackStore.enabledKey) private var enabled = true

    var body: some View {
        NavigationStack {
            List {
                Section("Sharper 2D defaults") {
                    ForEach(candidate.games.keys.sorted(), id: \.self) { id in
                        LabeledContent(id, value: candidate.games[id] == true ? "On" : "Off")
                    }
                }
            }
            .navigationTitle("Pack \(candidate.version)")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { packs.preview = nil } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Install") {
                        packs.preview = nil
                        do {
                            try ImprovementPackStore.install(candidate)
                            packs.installed = candidate
                            enabled = true
                        } catch { packs.error = error.localizedDescription }
                    }
                }
            }
        }
    }
}
