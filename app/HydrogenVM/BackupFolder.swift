import SwiftUI

/// The folder outside the app, such as one in iCloud Drive, that all backups are copied to. The rules are in BackupCopies.swift.
///
/// It never holds anything up: what couldn't be copied is copied the next time the app comes to the front, a backup is made
/// or a game is left.
@MainActor
@Observable
final class BackupFolder {
    static let shared = BackupFolder()
    private nonisolated static let key = "saves.folder"

    private(set) var name: String?
    private(set) var waiting = 0
    private(set) var copying = false
    private(set) var trouble: String?
    @ObservationIgnored private var again = false
    @ObservationIgnored private var bookmark: Data?
    /// A new one with every choice, also of the same folder again. What still runs for an earlier one stops.
    @ObservationIgnored private var choice: String?
    @ObservationIgnored private let copies = BackupCopies(record: URL.applicationSupportDirectory.appending(path: "HydrogenVM/BackupCopies.json"))

    private init() {
        bookmark = UserDefaults.standard.data(forKey: Self.key)
        choice = UserDefaults.standard.string(forKey: Self.key + ".choice")
        name = UserDefaults.standard.string(forKey: Self.key + ".name")
    }

    func choose(_ url: URL) {
        let allowed = url.startAccessingSecurityScopedResource()
        defer { if allowed { url.stopAccessingSecurityScopedResource() } }
        do {
            let data = try url.bookmarkData(), id = UUID().uuidString
            UserDefaults.standard.set(data, forKey: Self.key)
            UserDefaults.standard.set(id, forKey: Self.key + ".choice")
            UserDefaults.standard.set(url.lastPathComponent, forKey: Self.key + ".name")
            (bookmark, choice, name, trouble) = (data, id, url.lastPathComponent, nil)
            run()
        } catch { trouble = error.localizedDescription }
    }

    /// The copies in the folder stay.
    func stopUsing() {
        for part in ["", ".choice", ".name"] { UserDefaults.standard.removeObject(forKey: Self.key + part) }
        (bookmark, choice, name, trouble, waiting) = (nil, nil, nil, nil, 0)
        copies.forget()
    }

    /// For the question before a game or one of its saves goes: how many of its backups are only on this iPhone so far.
    /// Nothing if they are all copied, or without a folder: then nobody expects them elsewhere.
    func notCopied(of app: InstalledApp, only save: PlayerSave? = nil) -> String {
        guard let choice else { return "" }
        var game = Self.game(app)
        if let save { game.saves.removeAll { $0.id != save.id } }
        let count = copies.waiting([game], in: choice)
        return count == 0 ? "" : " \(count) backup\(count == 1 ? " isn't" : "s aren't") in your backup folder yet."
    }

    /// The game was deleted here. It never waits: a copy that is under way can take a while.
    func keepCopies(of game: String) {
        let copies = copies
        Task.detached(priority: .utility) { copies.keep(game) }
    }

    func run() {
        guard let bookmark, let choice else { return }
        if copying { again = true; return }
        copying = true
        let apps = LibraryStore.shared.apps, copies = copies
        Task {
            let answer = await Task.detached(priority: .utility) { Self.copy(apps, bookmark, choice, copies) }.value
            copying = false
            // Another folder may have been chosen in the meantime.
            guard self.choice == choice else {
                if self.choice == nil { copies.forget() }   // it may have noted one more after the player stopped it
                self.run()
                return
            }
            (waiting, trouble) = (answer.waiting, answer.trouble)
            if let fresh = answer.fresh { self.bookmark = fresh; UserDefaults.standard.set(fresh, forKey: Self.key) }
            if again { again = false; run() }
        }
    }

    private struct Answer: Sendable { var waiting = 0; var trouble: String?; var fresh: Data? }

    private nonisolated static func game(_ app: InstalledApp) -> BackupCopies.Game {
        // The first save keeps its place when a second one joins it.
        BackupCopies.Game(id: app.info.bundleIdentifier, name: app.title, version: app.info.version,
                          saves: app.saves.all.map { (id: $0.id, player: $0.isFirst ? nil : $0.name, save: $0.save) } + (app.modStore.moddedSave.map { [(id: "with mods", player: "With mods", save: $0)] } ?? []))
    }

    private nonisolated static func copy(_ apps: [InstalledApp], _ bookmark: Data, _ choice: String, _ copies: BackupCopies) -> Answer {
        let games = apps.map(game)
        var answer = Answer()
        do {
            var stale = false
            let folder = try URL(resolvingBookmarkData: bookmark, bookmarkDataIsStale: &stale)
            let allowed = folder.startAccessingSecurityScopedResource()
            defer { if allowed { folder.stopAccessingSecurityScopedResource() } }
            if stale { answer.fresh = try? folder.bookmarkData() }
            guard copies.waiting(games, in: choice) > 0 else { return answer }
            var refused: NSError?, failed: Error?
            NSFileCoordinator().coordinate(writingItemAt: folder, options: [], error: &refused) { place in
                // Until the player stops it or chooses another folder.
                do { try copies.copy(games, to: place, name: choice, while: { UserDefaults.standard.string(forKey: key + ".choice") == choice }) } catch { failed = error }
            }
            if let error = refused ?? failed { throw error }
        } catch { answer.trouble = error.localizedDescription }
        answer.waiting = copies.waiting(games, in: choice)
        return answer
    }
}

/// In the Settings tab, under Saves.
struct BackupFolderRows: View {
    @State private var folder = BackupFolder.shared
    @State private var choosing = false
    @State private var stopping = false

    private var status: String {
        if folder.copying { return "Copying…" }
        let left = folder.waiting == 0 ? "All backups on this iPhone are copied" : "\(folder.waiting) backup\(folder.waiting == 1 ? " waits" : "s wait") to be copied"
        return folder.trouble.map { "\(left). \($0)" } ?? left
    }

    var body: some View {
        Button { choosing = true } label: {
            LabeledContent("Copy backups to", value: folder.name ?? "Choose a folder…").foregroundStyle(Gloss.ink)
        }
        .fileImporter(isPresented: $choosing, allowedContentTypes: [.folder]) { result in
            if case .success(let url) = result { folder.choose(url) }
        }
        .accessibilityIdentifier("settings-backup-folder")
        if folder.name != nil {
            Text(status).font(.footnote).foregroundStyle(folder.trouble == nil ? Gloss.inkSoft : Gloss.warn)
            Button("Stop copying", role: .destructive) { stopping = true }
                .confirmationDialog("Stop copying backups?", isPresented: $stopping, titleVisibility: .visible) {
                    Button("Stop Copying", role: .destructive) { folder.stopUsing() }
                } message: { Text("The copies that are in the folder already stay there.") }
        }
    }
}
