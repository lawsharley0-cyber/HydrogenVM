import SwiftUI
import UniformTypeIdentifiers

// A game's files: backups first, then the saves, then every folder. Opened from the game's page and
// from inside a game after it has stopped. The rules (what is a save, what a backup is) are in
// SaveCatalog.swift; one folder is FolderView.swift; a tapped file opens in FileEditors.swift.

enum FilesRoute: Hashable {
    case folder(URL)
    case backups
}

/// `GameFilesView` as a sheet of its own, for a game that was just stopped.
struct GameFilesSheet: View {
    let app: InstalledApp
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            GameFilesView(app: app)
                .toolbar {
                    ToolbarItem(placement: .topBarLeading) { Button("Done") { dismiss() } }
                }
        }
    }
}

struct GameFilesView: View {
    let app: InstalledApp
    @State private var model: GameFilesModel
    @State private var recents = RecentSaveFiles()
    @State private var expanded: Set<SaveGroup> = []
    @State private var question: BackupQuestion?
    @State private var editing: FileItem?
    @State private var query = ""
    @State private var results: [FileItem]?

    init(app: InstalledApp) {
        self.app = app
        _model = State(initialValue: GameFilesModel(home: app.dataDir, bundle: app.bundleDir))
    }

    // One small section per property: a single long body is too much for the Swift type checker.
    var body: some View {
        List {
            if query.isEmpty {
                backupSection
                recentSection
                if model.loaded && model.saves.isEmpty { noSaves }
                ForEach(SaveGroup.allCases) { group in saveSection(group) }
                placeSection
            } else {
                resultSection
            }
        }
        .glossList()
        .navigationTitle("Files & Saves")
        .navigationBarTitleDisplayMode(.inline)
        .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .automatic), prompt: "Find a file")
        .textInputAutocapitalization(.never)
        .autocorrectionDisabled()
        .navigationDestination(for: FilesRoute.self) { route in
            switch route {
            case .folder(let url): FolderView(app: app, folder: url)
            case .backups: BackupsView(app: app)
            }
        }
        .sheet(item: $editing, onDismiss: { Task { await model.reload() } }) { FileEditorSheet(item: $0) }
        .modifier(BackupDialogs(model: model, question: $question))
        .modifier(FilesMessages(model: model))
        .refreshable { await model.reload() }
        .task {
            recents = RecentSaveFiles.load(bundleID: app.info.bundleIdentifier, container: app.dataDir)
            await model.reload()
        }
        .task(id: query) { await search() }
    }

    private var backupSection: some View {
        Section {
            BackUpNowRow(model: model)
            ForEach(model.backups.prefix(2)) { BackupRow(backup: $0, question: $question) }
            if model.backups.count > 2 {
                NavigationLink(value: FilesRoute.backups) {
                    LabeledContent("All backups", value: "\(model.backups.count)")
                }
                .accessibilityIdentifier("files-all-backups")
            }
        } header: {
            Text("Backups")
        } footer: {
            Text("A backup holds this game's saves and preferences. Make one before you change a file.")
        }
        .listRowBackground(Gloss.card)
    }

    /// The last few files opened here that still exist.
    private var recentFiles: [FileItem] {
        recents.visible(in: app.dataDir)
            .filter { FileManager.default.fileExists(atPath: $0.path(percentEncoded: false)) }
            .prefix(3).map(FileItem.init(url:))
    }

    @ViewBuilder private var recentSection: some View {
        let files = recentFiles
        if !files.isEmpty {
            Section("Recently opened") {
                ForEach(files) { item in fileButton(item, folder: nil) }
            }
            .listRowBackground(Gloss.card)
        }
    }

    private var noSaves: some View {
        Section("Saves") {
            Text("No saves yet. Play \(app.title) once and they show up here.")
                .foregroundStyle(Gloss.inkSoft)
        }
        .listRowBackground(Gloss.card)
    }

    private static let shortList = 5

    @ViewBuilder private func saveSection(_ group: SaveGroup) -> some View {
        let entries = model.saves.filter { $0.group == group }
        if !entries.isEmpty {
            let shown = expanded.contains(group) ? entries[...] : entries.prefix(Self.shortList)
            Section {
                ForEach(shown) { entry in fileButton(entry.item, folder: entry.folder) }
                if shown.count < entries.count {
                    Button("Show all \(entries.count)") { withAnimation { _ = expanded.insert(group) } }
                }
            } header: {
                Text(group.rawValue)
            } footer: {
                Text(group.explanation)
            }
            .listRowBackground(Gloss.card)
        }
    }

    private var placeSection: some View {
        Section {
            ForEach(FilePlace.allCases) { place in
                NavigationLink(value: FilesRoute.folder(place.url(home: app.dataDir, bundle: app.bundleDir))) {
                    PlaceRow(place: place, total: model.totals[place])
                }
                .accessibilityIdentifier("files-place-\(place.rawValue)")
            }
        } header: {
            Text("All files")
        }
        .listRowBackground(Gloss.card)
    }

    @ViewBuilder private var resultSection: some View {
        if let results {
            if results.isEmpty {
                ContentUnavailableView.search(text: query).listRowBackground(Color.clear)
            } else {
                Section("\(results.count) found") {
                    ForEach(results) { item in
                        let folder = (FilePlace.relativePath(of: item.url, below: app.dataDir) as NSString).deletingLastPathComponent
                        if item.isDirectory {
                            NavigationLink(value: FilesRoute.folder(item.url)) { FileRow(item: item, folder: folder) }
                        } else {
                            fileButton(item, folder: folder)
                        }
                    }
                }
                .listRowBackground(Gloss.card)
            }
        }
    }

    private func fileButton(_ item: FileItem, folder: String?) -> some View {
        Button {
            recents.record(item.url, container: app.dataDir)
            recents.save(bundleID: app.info.bundleIdentifier)
            editing = item
        } label: {
            FileRow(item: item, folder: folder)
        }
        .buttonStyle(.plain)
        .contextMenu { ShareLink(item: item.url) }
    }

    /// Waits for a pause in typing, then looks through the game's folders in the background.
    private func search() async {
        let text = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { results = nil; return }
        do { try await Task.sleep(for: .milliseconds(250)) } catch { return }
        let folders = [FilePlace.documents, .library].map { $0.url(home: app.dataDir, bundle: app.bundleDir) }
        let found = await Task.detached(priority: .userInitiated) { FolderListing.search(text, in: folders) }.value
        guard !Task.isCancelled else { return }
        results = FolderListing.sorted(found, by: .name)
    }
}

/// What a Files screen shows, read in the background so a game with thousands of files opens at once.
@MainActor
@Observable
final class GameFilesModel {
    let home: URL
    let bundle: URL
    private(set) var saves: [SaveEntry] = []
    private(set) var backups: [SaveBackup] = []
    private(set) var totals: [FilePlace: FolderListing.Total] = [:]
    private(set) var loaded = false
    /// What is being done right now ("Backing up…"); one thing at a time.
    private(set) var working: String?
    var notice: String?
    var error: String?

    init(home: URL, bundle: URL) {
        self.home = home
        self.bundle = bundle
    }

    /// `sizes`: also add up each folder, which takes a while for a big game.
    func reload(sizes: Bool = true) async {
        let home = home, bundle = bundle
        saves = await Task.detached(priority: .userInitiated) { SaveCatalog.scan(home: home) }.value
        backups = await Task.detached(priority: .userInitiated) { SaveBackup.all(home: home) }.value
        loaded = true
        guard sizes else { return }
        for place in FilePlace.allCases {
            let folder = place.url(home: home, bundle: bundle)
            totals[place] = await Task.detached(priority: .utility) { FolderListing.total(of: folder) }.value
        }
    }

    func perform(_ doing: String, done: String, _ work: @escaping @Sendable () throws -> Void) {
        guard working == nil else { return }
        working = doing
        Task {
            let failure = await Task.detached(priority: .userInitiated) { () -> String? in
                do { try work() } catch { return error.localizedDescription }
                return nil
            }.value
            working = nil
            if let failure { error = failure } else { notice = done }
            await reload(sizes: !totals.isEmpty)
        }
    }

    func backUp() {
        let home = home
        perform("Backing up…", done: "Backed up") { try SaveBackup.create(home: home) }
    }
}

// MARK: - Backups

enum BackupQuestion {
    case restore(SaveBackup), delete(SaveBackup), rename(SaveBackup)
}

/// Every backup of one game.
struct BackupsView: View {
    let app: InstalledApp
    @State private var model: GameFilesModel
    @State private var question: BackupQuestion?

    init(app: InstalledApp) {
        self.app = app
        _model = State(initialValue: GameFilesModel(home: app.dataDir, bundle: app.bundleDir))
    }

    var body: some View {
        List {
            Section {
                BackUpNowRow(model: model)
                ForEach(model.backups) { BackupRow(backup: $0, question: $question) }
            } footer: {
                Text("Backups stay when you reset a game. Deleting the game deletes them too, so share the ones you want to keep.")
            }
            .listRowBackground(Gloss.card)
        }
        .glossList()
        .navigationTitle("Backups")
        .navigationBarTitleDisplayMode(.inline)
        .modifier(BackupDialogs(model: model, question: $question))
        .modifier(FilesMessages(model: model))
        .task { await model.reload() }
    }
}

private struct BackUpNowRow: View {
    let model: GameFilesModel

    var body: some View {
        Button(action: model.backUp) {
            HStack {
                Label(model.working ?? "Back up now", systemImage: "plus.square.on.square")
                Spacer()
                if model.working != nil { ProgressView() }
            }
            .fontWeight(.semibold)
            .contentShape(.rect)
        }
        .disabled(model.working != nil)
        .accessibilityIdentifier("files-back-up")
    }
}

private struct BackupRow: View {
    let backup: SaveBackup
    @Binding var question: BackupQuestion?

    var body: some View {
        HStack(spacing: 10) {
            VStack(alignment: .leading, spacing: 2) {
                Text(backup.name).foregroundStyle(Gloss.ink).lineLimit(1)
                Text(backup.created.formatted(date: .abbreviated, time: .shortened))
                    .font(.footnote).foregroundStyle(Gloss.inkSoft)
            }
            .accessibilityElement(children: .combine)
            Spacer(minLength: 8)
            Button("Restore") { question = .restore(backup) }
                .buttonStyle(.bordered)
                .controlSize(.small)
            Menu {
                Button("Rename…", systemImage: "pencil") { question = .rename(backup) }
                ShareLink("Share as .zip…", item: BackupArchive(backup: backup), preview: SharePreview(backup.name))
                Button("Delete…", systemImage: "trash", role: .destructive) { question = .delete(backup) }
            } label: {
                Image(systemName: "ellipsis.circle").font(.title3).frame(width: 36, height: 36)
            }
            .buttonStyle(.borderless)
            .accessibilityLabel("More for \(backup.name)")
        }
    }
}

/// A backup as one .zip, made only when the player really shares it.
struct BackupArchive: Transferable {
    let backup: SaveBackup

    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(exportedContentType: .zip) { (archive: BackupArchive) in
            let zip = FileManager.default.temporaryDirectory.appendingPathComponent("\(archive.backup.name).zip")
            try SaveSnapshotStore.exportZip(snapshot: archive.backup.url, destination: zip)
            return SentTransferredFile(zip)
        }
    }
}

private struct BackupDialogs: ViewModifier {
    let model: GameFilesModel
    @Binding var question: BackupQuestion?
    @State private var newName = ""

    private var restoring: SaveBackup? { if case .restore(let backup) = question { backup } else { nil } }
    private var deleting: SaveBackup? { if case .delete(let backup) = question { backup } else { nil } }
    private var renaming: SaveBackup? { if case .rename(let backup) = question { backup } else { nil } }

    private func shown(_ backup: SaveBackup?) -> Binding<Bool> {
        Binding(get: { backup != nil }, set: { if !$0 { question = nil } })
    }

    func body(content: Content) -> some View {
        content
            .confirmationDialog("Go back to this backup?", isPresented: shown(restoring), titleVisibility: .visible,
                                presenting: restoring) { backup in
                Button("Restore Backup") {
                    let home = model.home
                    model.perform("Restoring…", done: "Restored") { try backup.restore(home: home) }
                }
                Button("Cancel", role: .cancel) {}
            } message: { backup in
                Text("The game's saves become what they were on \(backup.created.formatted(date: .abbreviated, time: .shortened)). What you have now is backed up first, so you can undo this.")
            }
            .confirmationDialog("Delete this backup?", isPresented: shown(deleting), titleVisibility: .visible,
                                presenting: deleting) { backup in
                Button("Delete Backup", role: .destructive) {
                    model.perform("Deleting…", done: "Backup deleted") { try backup.delete() }
                }
                Button("Cancel", role: .cancel) {}
            } message: { _ in
                Text("The game's current saves are not touched.")
            }
            .alert("Rename Backup", isPresented: shown(renaming), presenting: renaming) { backup in
                TextField("Name", text: $newName)
                Button("Rename") {
                    let name = newName
                    model.perform("Renaming…", done: "Renamed") { try backup.rename(to: name) }
                }
                Button("Cancel", role: .cancel) {}
            }
            .onChange(of: renaming) { _, backup in if let backup { newName = backup.name } }
    }
}

/// A short "done" note at the bottom that goes away by itself, and an alert for anything that failed.
struct FilesMessages: ViewModifier {
    @Bindable var model: GameFilesModel

    func body(content: Content) -> some View {
        content
            .overlay(alignment: .bottom) {
                if let notice = model.notice {
                    Label(notice, systemImage: "checkmark.circle.fill")
                        .font(.subheadline.weight(.semibold))
                        .foregroundStyle(Gloss.ok)
                        .padding(.horizontal, 16).padding(.vertical, 10)
                        .background(.regularMaterial, in: .capsule)
                        .padding(.bottom, 16)
                        .transition(.move(edge: .bottom).combined(with: .opacity))
                        .accessibilityIdentifier("files-notice")
                }
            }
            .animation(.easeOut(duration: 0.2), value: model.notice)
            .task(id: model.notice) {
                guard let notice = model.notice else { return }
                AccessibilityNotification.Announcement(notice).post()
                do { try await Task.sleep(for: .seconds(2.5)) } catch { return }
                model.notice = nil
            }
            .alert("That didn't work", isPresented: Binding(get: { model.error != nil }, set: { if !$0 { model.error = nil } })) {
                Button("OK", role: .cancel) {}
            } message: { Text(model.error ?? "") }
    }
}

// MARK: - Rows

private struct PlaceRow: View {
    let place: FilePlace
    let total: FolderListing.Total?

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: place.symbol).font(.title3).foregroundStyle(Gloss.link).frame(width: 32)
            VStack(alignment: .leading, spacing: 2) {
                Text(place.title).foregroundStyle(Gloss.ink)
                Text(place.explanation).font(.footnote).foregroundStyle(Gloss.inkSoft)
            }
            Spacer(minLength: 8)
            if let total {
                Text(total.files == 0 ? "Empty" : total.bytes.formatted(.byteCount(style: .file)))
                    .font(.footnote).foregroundStyle(Gloss.inkSoft)
            }
        }
    }
}

/// One file or folder: a picture of it, its name, and what, how big and how old it is.
struct FileRow: View {
    let item: FileItem
    /// Where it is, for lists that mix folders.
    var folder: String? = nil

    private var facts: String {
        [item.isDirectory ? nil : item.kind.label,
         item.isDirectory ? nil : item.size.formatted(.byteCount(style: .file)),
         item.modified?.formatted(.relative(presentation: .named))]
            .compactMap { $0 }.joined(separator: " · ")
    }

    var body: some View {
        HStack(spacing: 12) {
            FileThumbnail(item: item)
            VStack(alignment: .leading, spacing: 2) {
                Text(item.name).foregroundStyle(Gloss.ink).lineLimit(1).truncationMode(.middle)
                Text(facts).font(.footnote).foregroundStyle(Gloss.inkSoft).lineLimit(1)
                if let folder, !folder.isEmpty {
                    Text(folder.replacingOccurrences(of: "/", with: " › "))
                        .font(.caption).foregroundStyle(Gloss.inkSoft).lineLimit(1).truncationMode(.head)
                }
            }
            Spacer(minLength: 0)
        }
        .contentShape(.rect)
        .accessibilityElement(children: .combine)
    }
}

/// A small copy of a picture, or the symbol for the file's kind.
private struct FileThumbnail: View {
    let item: FileItem
    @State private var image: UIImage?

    var body: some View {
        Group {
            if let image {
                Image(uiImage: image).resizable().scaledToFit()
            } else {
                Image(systemName: item.kind.symbol).font(.title3)
                    .foregroundStyle(item.isDirectory ? Gloss.link : Gloss.inkSoft)
            }
        }
        .frame(width: 32, height: 32)
        .accessibilityHidden(true)
        .task(id: item) {
            guard item.kind == .image, item.size < 4_000_000 else { return }
            let path = item.url.path(percentEncoded: false)
            image = await Task.detached(priority: .utility) {
                AppIcon.decode(path)?.preparingThumbnail(of: CGSize(width: 96, height: 96))
            }.value
        }
    }
}
