import SwiftUI
import Synchronization
import UniformTypeIdentifiers

enum ImprovementPackStore {
    static let enabledKey = "hvm.improvementPacks.enabled"
    private static let file = URL.applicationSupportDirectory
        .appending(path: "HydrogenVM/ImprovementPacks/active-pack.hvmp.json")
    private static let installed = Mutex<CommunityPack?>(try? read(file))

    static var active: CommunityPack? { installed.withLock { $0 } }

    static func profile(_ id: String) -> CommunityPack.Profile? {
        guard UserDefaults.standard.object(forKey: enabledKey) as? Bool != false else { return nil }
        return active?.games[id]
    }

    static func sharp(_ id: String) -> Bool { profile(id)?.sharp2D ?? false }

    private static func read(_ url: URL) throws -> CommunityPack {
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        return try CommunityPack.read(from: url)
    }

    static func preview(_ url: URL) throws -> CommunityPack {
        guard url.lastPathComponent.lowercased().hasSuffix(".hvmp.json") else {
            throw CommunityPack.Refusal("Choose a .hvmp.json file.")
        }
        let candidate = try read(url)
        try candidate.checkUpgrade(from: active)
        return candidate
    }

    @MainActor static func install(_ candidate: CommunityPack) throws {
        try candidate.write(to: file, replacing: active)
        installed.withLock { $0 = candidate }
    }

    @MainActor static func rollback() throws {
        try FileManager.default.removeItem(at: file)
        installed.withLock { $0 = nil }
    }
}

@MainActor @Observable final class PackImport {
    var preview: CommunityPack?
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
            Toggle("Use community packs", isOn: $enabled)
            LabeledContent("Active pack", value: enabled ? packs.installed.map { "\($0.id) v\($0.version)" } ?? "Built-in tables" : "Built-in tables")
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
            Text("Anyone can make a .hvmp.json file. Preview its settings before installing. Your saved choices take priority when you next start a game.")
        }
    }
}

struct PackReview: View {
    let candidate: CommunityPack
    @Environment(PackImport.self) private var packs
    @AppStorage(ImprovementPackStore.enabledKey) private var enabled = true

    var body: some View {
        NavigationStack {
            List {
                Section {
                    Text("Anyone can make a pack. HydrogenVM checks its settings but cannot verify the author.")
                    if let current = packs.installed {
                        Text("Replaces \(current.id) v\(current.version). Rollback restores the built-in settings.")
                    }
                    Text("Your saved settings win. Control mappings only apply when you turn on the virtual controller.")
                }
                Section("Game defaults") {
                    ForEach(candidate.games.keys.sorted(), id: \.self) { id in
                        VStack(alignment: .leading, spacing: 4) {
                            Text(id).bold()
                            ForEach(candidate.games[id]?.summary ?? [], id: \.self) { row in
                                Text(row).font(.subheadline)
                            }
                        }
                    }
                }
            }
            .navigationTitle("\(candidate.id) v\(candidate.version)")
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
