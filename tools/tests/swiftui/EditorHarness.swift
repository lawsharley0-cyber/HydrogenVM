import SwiftUI

// Only the isolated test app uses this model; no emulator or guest assets run.
struct InstalledApp {
    var id: String { info.bundlePath }
    let dataDir: URL
    let bundleDir: URL
    let title: String
    var homeURL: URL { dataDir }
    let playsAsTablet = false
    var info: HarnessAppInfo { HarnessAppInfo(bundlePath: bundleDir.path) }
    // As in LibraryStore.swift and ModsView.swift, which are not part of this app. It never has mods.
    var keptDir: URL { dataDir.appendingPathComponent("kept") }
    var saves: PlayerSaves {
        PlayerSaves(first: GameSave(home: dataDir, backups: dataDir.appendingPathComponent("SaveBackups"), automatic: keptDir.appendingPathComponent("AutomaticBackups")),
                    folder: keptDir.appendingPathComponent("Saves", isDirectory: true))
    }
    var save: GameSave { saves.current.save }
    var modStore: ModStore { ModStore(home: dataDir, bundle: bundleDir, gameID: info.bundleIdentifier, folder: keptDir.appendingPathComponent("Mods")) }
}

/// The real one reads every installed game.
@Observable @MainActor
final class LibraryStore {
    static let shared = LibraryStore()
    let apps: [InstalledApp] = []
    var savesChanged = 0
}

/// Nothing is copied out of the test app.
@MainActor
final class BackupFolder {
    static let shared = BackupFolder()
    func run() {}
    func notCopied(of app: InstalledApp, only save: PlayerSave? = nil) -> String { "" }
}

@main
struct EditorHarness: App {
    init() { GlossBars.installSegments() }   // as in the app, whose bars LibraryUITests sees

    var body: some Scene {
        WindowGroup {
            if ProcessInfo.processInfo.environment["PLAYER_COUNTER_TEST"] == "1" {
                FrameCounterHarness()
            } else {
                HarnessHome()
            }
        }
    }
}

private struct FrameCounterHarness: View {
    @State private var session: HVMSession?
    @State private var count: UInt64 = 0

    var body: some View {
        VStack {
            Text("\(count)").accessibilityIdentifier("frame-counter")
            Button("Deliver Test Frame") {
                guard let session else { return }
                session.deliverFrame()
                count = session.framesPresented
            }
        }
        .onAppear {
            let newSession = HVMSession(bundlePath: "", homePath: "")
            session = newSession
            count = newSession.framesPresented
        }
    }
}

struct HarnessHome: View {
    @State private var showPlayer = false
    @State private var file: FileItem?
    @State private var nestedEnabled = false
    @State private var diskText = ""
    @State private var prepared = false
    private let root = URL.documentsDirectory.appendingPathComponent("EditorFixtures")

    var body: some View {
        NavigationStack {
            List {
                Button("Open Player") { showPlayer = true }
                Text("\(PlayerProbe.shared.stopCount)").accessibilityIdentifier("probe-stop-count")
                Button("Open JSON") { open("sample.json") }
                Button("Open Text") { open("sample.txt") }
                Text("nested=\(nestedEnabled ? "true" : "false")").accessibilityIdentifier("disk-json")
                Text(diskText).accessibilityIdentifier("disk-text")
            }
            .navigationTitle("Editor Test Fixtures")
        }
        .fullScreenCover(isPresented: $showPlayer) {
            PlayerHarness(app: InstalledApp(dataDir: root, bundleDir: root.appendingPathComponent("Harness.app"), title: "Synthetic Player"))
        }
        .onAppear {
            guard !prepared else { return }
            PlayerTools.forget("com.hvm.player-harness")   // what an earlier walk chose for the made-up game
            prepared = true
            UserDefaults.standard.set("Aspect Fit", forKey: "player.scaleMode")
            PlayerSettings.clearScaleMode(bundleID: "com.hvm.player-harness")
            UserDefaults.standard.set("Bilinear", forKey: "player.filter")
            UserDefaults.standard.set(false, forKey: "fileEditor.autoSave")
            do {
                try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
                try Data("{\"nested\":{\"enabled\":false}}".utf8).write(to: root.appendingPathComponent("sample.json"), options: .atomic)
                try Data("original".utf8).write(to: root.appendingPathComponent("sample.txt"), options: .atomic)
                refresh()
            } catch { diskText = error.localizedDescription }
        }
        .sheet(item: $file, onDismiss: refresh) { item in FileEditorSheet(item: item) }
    }

    private func open(_ name: String) {
        file = FileItem(url: root.appendingPathComponent(name), isDirectory: false, size: 0, modified: nil)
    }

    private func refresh() {
        if let data = try? Data(contentsOf: root.appendingPathComponent("sample.json")),
           let object = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
           let nested = object["nested"] as? [String: Any] {
            nestedEnabled = nested["enabled"] as? Bool ?? false
        }
        diskText = (try? String(contentsOf: root.appendingPathComponent("sample.txt"), encoding: .utf8)) ?? "read failed"
    }
}
