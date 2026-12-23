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
    /// The one that was played.
    let save: GameSave
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            GameFilesView(app: app, save: save)
                .toolbar {
                    ToolbarItem(placement: .topBarLeading) { Button("Done") { dismiss() } }
                }
        }
    }
}

extension InstalledApp {
    /// The name under which the recently opened files of `save` are remembered: each save has its own list.
    func recentsID(_ save: GameSave) -> String { save == self.save ? info.bundleIdentifier : info.bundleIdentifier + "+mods" }
}

struct GameFilesView: View {
    let app: InstalledApp
    let save: GameSave
    @State private var model: GameFilesModel
    @State private var recents = RecentSaveFiles()
    @State private var expanded: Set<SaveGroup> = []
    @State private var question: BackupQuestion?
    @State private var editing: FileItem?
    @State private var query = ""
    @State private var results: [FileItem]?

    init(app: InstalledApp, save: GameSave) {
        self.app = app
        self.save = save
        _model = State(initialValue: GameFilesModel(save: save, bundle: app.bundleDir, isModded: save != app.save))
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
        .navigationTitle(save == app.save ? "Files & Saves" : "Modded Files & Saves")
        .navigationBarTitleDisplayMode(.inline)
        .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .automatic), prompt: "Find a file")
        .textInputAutocapitalization(.never)
        .autocorrectionDisabled()
        .navigationDestination(for: FilesRoute.self) { route in
            switch route {
            case .folder(let url): FolderView(app: app, save: save, folder: url)
            case .backups: BackupsView(app: app, save: save)
            }
        }
        .sheet(item: $editing, onDismiss: { Task { await model.reload() } }) { FileEditorSheet(item: $0) }
        .modifier(BackupDialogs(model: model, question: $question))
        .modifier(FilesMessages(model: model))
        .refreshable { await model.reload() }
        .task {
            recents = RecentSaveFiles.load(bundleID: app.recentsID(save), container: save.home)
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
            Text("A backup holds this game's saves and preferences. \u{201C}Automatic\u{201D} ones are made when a game starts; make your own before you change a file.")
        }
        .listRowBackground(Gloss.card)
    }

    /// The last few files opened here that still exist.
    private var recentFiles: [FileItem] {
        recents.visible(in: save.home)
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
            ForEach(model.places) { place in
                NavigationLink(value: FilesRoute.folder(place.url(home: save.home, bundle: app.bundleDir))) {
                    PlaceRow(place: place, total: model.totals[place])
                }
                .accessibilityIdentifier("files-place-\(place.rawValue)")
            }
        } header: {
            Text("All files")
        } footer: {
            if save != app.save { Text("The files of the game itself are on its normal Files & Saves page.") }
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
                        let folder = (FilePlace.relativePath(of: item.url, below: save.home) as NSString).deletingLastPathComponent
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
            recents.record(item.url, container: save.home)
            recents.save(bundleID: app.recentsID(save))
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
        let folders = [FilePlace.documents, .library].map { $0.url(home: save.home, bundle: app.bundleDir) }
        let found = await Task.detached(priority: .userInitiated) { FolderListing.search(text, in: folders) }.value
        guard !Task.isCancelled else { return }
        results = FolderListing.sorted(found, by: .name)
    }
}

/// What a Files screen shows, read in the background so a game with thousands of files opens at once.
@MainActor
@Observable
final class GameFilesModel {
    let save: GameSave
    let bundle: URL
    /// The folders to show. With mods, the game itself is a copy that the next change of a mod replaces: no place to edit it.
    let places: [FilePlace]
    private(set) var saves: [SaveEntry] = []
    private(set) var backups: [SaveBackup] = []
    private(set) var totals: [FilePlace: FolderListing.Total] = [:]
    private(set) var loaded = false
    /// What is being done right now ("Backing up…"); one thing at a time.
    private(set) var working: String?
    var notice: String?
    var error: String?

    init(save: GameSave, bundle: URL, isModded: Bool = false) {
        self.save = save
        self.bundle = bundle
        places = FilePlace.allCases.filter { $0 != .game || !isModded }
    }

    /// `sizes`: also add up each folder, which takes a while for a big game.
    func reload(sizes: Bool = true) async {
        let save = save, bundle = bundle
        saves = await Task.detached(priority: .userInitiated) { SaveCatalog.scan(home: save.home) }.value
        backups = await Task.detached(priority: .userInitiated) { SaveBackup.all(of: save) }.value
        loaded = true
        guard sizes else { return }
        for place in places {
            let folder = place.url(home: save.home, bundle: bundle)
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
        let save = save
        perform("Backing up…", done: "Backed up") { try SaveBackup.create(of: save) }
    }
}

// MARK: - Backups

enum BackupQuestion {
    case restore(SaveBackup), delete(SaveBackup), rename(SaveBackup)
}

/// Every backup of one game.
struct BackupsView: View {
    let app: InstalledApp
    let save: GameSave
    @State private var model: GameFilesModel
    @State private var question: BackupQuestion?

    init(app: InstalledApp, save: GameSave) {
        self.app = app
        self.save = save
        _model = State(initialValue: GameFilesModel(save: save, bundle: app.bundleDir, isModded: save != app.save))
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
            .alert("Go back to this backup?", isPresented: shown(restoring), presenting: restoring) { backup in
                Button("Restore Backup") {
                    let save = model.save
                    model.perform("Restoring…", done: "Restored") { try backup.restore(to: save) }
                }
                Button("Cancel", role: .cancel) {}
            } message: { backup in
                Text("The game's saves become what they were on \(backup.created.formatted(date: .abbreviated, time: .shortened)). What you have now is backed up first, so you can undo this.")
            }
            .alert("Delete this backup?", isPresented: shown(deleting), presenting: deleting) { backup in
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
                    let name = newName, save = model.save
                    model.perform("Renaming…", done: "Renamed") { try backup.rename(to: name, of: save) }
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
