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
                    ToolbarItem(placement: .topBarLeading) { Button("Done") { dismiss() }.barButton() }
                }
        }
    }
}

extension InstalledApp {
    /// The save that the game has with mods, and no player's.
    func isModded(_ save: GameSave) -> Bool {
        save != saves.first && !save.home.path.hasPrefix(saves.folder.path + "/")   // `path` never ends in a slash
    }
    /// The name under which the recently opened files of `save` are remembered: each save has its own list.
    func recentsID(_ save: GameSave) -> String {
        if save == saves.first { return info.bundleIdentifier }
        return info.bundleIdentifier + "+" + (isModded(save) ? "mods" : save.home.deletingLastPathComponent().lastPathComponent)
    }
    /// What a backup's .zip says about the game it is for.
    var label: SavePackage.Label.Game { .init(id: info.bundleIdentifier, name: title, version: info.version) }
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
        _model = State(initialValue: GameFilesModel(save: save, bundle: app.bundleDir, isModded: app.isModded(save)))
    }

    /// Whose save this is, when the game has several.
    private var player: String? {
        let all = app.saves.all
        return all.count > 1 ? all.first { $0.save == save }?.name : nil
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
        .navigationTitle(app.isModded(save) ? "Modded Files & Saves" : player.map { "Files of \($0)" } ?? "Files & Saves")
        .navigationBarTitleDisplayMode(.inline)
        .glossSearch($query, "Find a file")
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
        GlossSection {
            BackUpNowRow(model: model)
            ForEach(model.backups.prefix(2)) { BackupRow(app: app, backup: $0, question: $question) }
            if model.backups.count > 2 {
                NavigationLink(value: FilesRoute.backups) {
                    LabeledContent("All backups", value: "\(model.backups.count)")
                }
                .accessibilityIdentifier("files-all-backups")
            }
            AddSaveRow(app: app, model: model)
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
            GlossSection("Recently opened") {
                ForEach(files) { item in fileButton(item, folder: nil) }
            }
            .listRowBackground(Gloss.card)
        }
    }

    private var noSaves: some View {
        GlossSection("Saves") {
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
            GlossSection {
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
        GlossSection {
            ForEach(model.places) { place in
                NavigationLink(value: FilesRoute.folder(place.url(home: save.home, bundle: app.bundleDir))) {
                    PlaceRow(place: place, total: model.totals[place])
                }
                .accessibilityIdentifier("files-place-\(place.rawValue)")
            }
        } header: {
            Text("All files")
        } footer: {
            if app.isModded(save) { Text("The files of the game itself are on its normal Files & Saves page.") }
            if app.info.bundleIdentifier == "com.valvesoftware.source" {
                Text("Half-Life 2 needs your game files. In Documents, choose Add folder… and select srceng with hl2/gameinfo.txt, the VPK files and the platform folder. A loose OBB file won’t load.")
            } else if ["in.celest.xash3d.hl", "su.xash.engine", "su.xash.engine.test"].contains(app.info.bundleIdentifier) {
                Text("Half-Life needs your game files. In Documents, choose Add folder… and select your valve folder, including liblist.gam or gameinfo.txt and the game archives. Avoid nesting valve inside valve.")
            }
        }
        .listRowBackground(Gloss.card)
    }

    @ViewBuilder private var resultSection: some View {
        if let results {
            if results.isEmpty {
                ContentUnavailableView.search(text: query).listRowBackground(Color.clear)
            } else {
                GlossSection("\(results.count) found") {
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
    private(set) var save: GameSave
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
    /// A save that came as a file, looked through and waiting for the player's word.
    var incoming: SavePackage.Incoming?
    @ObservationIgnored private var reloads = 0

    init(save: GameSave, bundle: URL, isModded: Bool = false) {
        self.save = save
        self.bundle = bundle
        places = FilePlace.allCases.filter { $0 != .game || !isModded }
    }

    /// `sizes`: also add up each folder, which takes a while for a big game. `of`: from now on this save is shown.
    func reload(sizes: Bool = true, of other: GameSave? = nil) async {
        if let other { save = other }
        reloads += 1
        let save = save, bundle = bundle, turn = reloads
        let found = await Task.detached(priority: .userInitiated) { (SaveCatalog.scan(home: save.home), SaveBackup.all(of: save)) }.value
        guard turn == reloads else { return }   // a later one knows better, such as when it is another player's turn by now
        (saves, backups) = found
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
        SaveSnapshotStore.inTurn({ () -> String? in
            do { try work() } catch { return error.localizedDescription }
            return nil
        }, then: { [self] failure in
            working = nil
            if let failure { error = failure } else { notice = done }
            BackupFolder.shared.run()
            LibraryStore.shared.savesChanged += 1
            Task { await reload(sizes: !totals.isEmpty) }
        })
    }

    func backUp() {
        let save = save
        perform("Backing up…", done: "Backed up") { try SaveBackup.create(of: save) }
    }

    /// The app may read the file that the player picked only for a moment, so it works on a copy: each in a folder of its own,
    /// so that the one the player says yes to is the one that was looked through.
    private nonisolated static let picked = FileManager.default.temporaryDirectory.appendingPathComponent("PickedSave", isDirectory: true)
    private var pickedCopy: URL?

    /// Looks through a .zip that the player picked. Nothing of it is unpacked yet.
    func look(into url: URL, for gameID: String) {
        guard working == nil else { return }
        working = "Looking into the file…"
        forgetPicked()
        let own = Self.picked.appendingPathComponent(UUID().uuidString, isDirectory: true)
        pickedCopy = own
        Task {
            let found = await Task.detached(priority: .userInitiated) { () -> Result<SavePackage.Incoming, any Error> in
                Result {
                    let allowed = url.startAccessingSecurityScopedResource()
                    defer { if allowed { url.stopAccessingSecurityScopedResource() } }
                    Self.tidyPicked()
                    let copy = own.appendingPathComponent(url.lastPathComponent)
                    try FileManager.default.createDirectory(at: own, withIntermediateDirectories: true)
                    try FileManager.default.copyItem(at: url, to: copy)
                    return try SavePackage.read(copy, for: gameID)
                }
            }.value
            working = nil
            switch found {
            case .success(let save): incoming = save
            case .failure(let trouble):
                forgetPicked()
                error = trouble.localizedDescription
            }
        }
    }

    func forgetPicked() {
        if let pickedCopy { try? FileManager.default.removeItem(at: pickedCopy) }
        pickedCopy = nil
    }
    /// What was left when the app was closed in the middle. Another page can be waiting for the player's word right now.
    private nonisolated static func tidyPicked() {
        for old in (try? FileManager.default.contentsOfDirectory(at: picked, includingPropertiesForKeys: [.creationDateKey])) ?? [] {
            guard let made = try? old.resourceValues(forKeys: [.creationDateKey]).creationDate, made < Date(timeIntervalSinceNow: -86_400) else { continue }
            try? FileManager.default.removeItem(at: old)
        }
    }

    enum Use: Sendable { case now, keep, own(PlayerSaves, String) }
    /// Every way starts as one more backup in the list: of this save, or of a new one.
    func take(_ incoming: SavePackage.Incoming, _ use: Use) {
        let save = save, copy = pickedCopy
        pickedCopy = nil
        let done = switch use {
        case .now: "In use"
        case .keep: "Added to your backups"
        case .own(_, let name): "\u{201C}\(name)\u{201D} plays next"
        }
        perform("Adding the save…", done: done) {
            defer { if let copy { try? FileManager.default.removeItem(at: copy) } }
            switch use {
            case .now: try SavePackage.add(incoming, to: save).backup.restore(to: save)
            case .keep: try SavePackage.add(incoming, to: save)
            case .own(let saves, let name): try saves.add(name, from: incoming)
            }
        }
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
        _model = State(initialValue: GameFilesModel(save: save, bundle: app.bundleDir, isModded: app.isModded(save)))
    }

    var body: some View {
        List {
            GlossSection {
                BackUpNowRow(model: model)
                ForEach(model.backups) { BackupRow(app: app, backup: $0, question: $question) }
                AddSaveRow(app: app, model: model)
            } footer: {
                Text("Backups stay when you reset a game. Deleting the game deletes them too. To keep them for good, choose a folder for copies in Settings.")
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

/// "Add a save from a file…": one that a friend sent, or a backup from another phone.
private struct AddSaveRow: View {
    let app: InstalledApp
    @Bindable var model: GameFilesModel
    @State private var picking = false
    @State private var naming: SavePackage.Incoming?
    @State private var name = ""

    var body: some View {
        Button("Add a save from a file…", systemImage: "square.and.arrow.down") { picking = true }
            .disabled(model.working != nil)
            .accessibilityIdentifier("files-add-save")
            .fileImporter(isPresented: $picking, allowedContentTypes: [.zip]) { result in
                if case .success(let url) = result { model.look(into: url, for: app.info.bundleIdentifier) }
            }
            .confirmationDialog(model.incoming.map { "\u{201C}\($0.name)\u{201D}" } ?? "", isPresented: shown($model.incoming), titleVisibility: .visible,
                                presenting: model.incoming) { incoming in
                Button("Play with It Now") { model.take(incoming, .now) }
                if !app.isModded(model.save) {
                    Button("Make It a Save of Its Own…") {
                        name = String(incoming.name.prefix(PlayerSaves.longestName))
                        naming = incoming
                    }
                }
                Button("Only Keep It as a Backup") { model.take(incoming, .keep) }
                Button("Cancel", role: .cancel) { model.forgetPicked() }
            } message: { Text(Self.facts($0)) }
            .alert("A name for the new save", isPresented: shown($naming), presenting: naming) { incoming in
                TextField("Name", text: $name)
                Button("Add") { model.take(incoming, .own(app.saves, name)) }
                Button("Cancel", role: .cancel) { model.forgetPicked() }
            }
    }

    private func shown<Value>(_ value: Binding<Value?>) -> Binding<Bool> {
        Binding(get: { value.wrappedValue != nil }, set: { if !$0 { value.wrappedValue = nil } })
    }

    private static func facts(_ incoming: SavePackage.Incoming) -> String {
        let size = "\(incoming.files) file\(incoming.files == 1 ? "" : "s"), \(incoming.bytes.formatted(.byteCount(style: .file)))"
        guard let label = incoming.label else {
            return "\(size). The file doesn't say which game it is from. If you play with it now, what you have is backed up first."
        }
        return "From \(label.created.formatted(date: .abbreviated, time: .shortened)), \(size). If you play with it now, what you have is backed up first."
    }
}

private struct BackupRow: View {
    let app: InstalledApp
    let backup: SaveBackup
    @Binding var question: BackupQuestion?

    var body: some View {
        HStack(spacing: 10) {
            SavePicture(url: backup.picture, width: 52)
            VStack(alignment: .leading, spacing: 2) {
                Text(backup.name).foregroundStyle(Gloss.ink).lineLimit(1)
                Text(backup.created.formatted(date: .abbreviated, time: .shortened))
                    .font(.old(13)).foregroundStyle(Gloss.inkSoft)
            }
            .accessibilityElement(children: .combine)
            Spacer(minLength: 8)
            Button("Restore") { question = .restore(backup) }
                .glassButton(.white)
            Menu {
                Button("Rename…", systemImage: "pencil") { question = .rename(backup) }
                ShareLink("Share as .zip…", item: BackupArchive(backup: backup, game: app.label), preview: SharePreview(backup.name))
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
    let game: SavePackage.Label.Game

    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(exportedContentType: .zip) { (archive: BackupArchive) in
            let zip = FileManager.default.temporaryDirectory.appendingPathComponent(BackupCopies.fileName("\(archive.game.name), \(archive.backup.name)") + ".zip")
            try SavePackage.write(archive.backup, of: archive.game, .toShare, to: zip)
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
                        .font(.old(15, .semibold))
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
                Text(place.explanation).font(.old(13)).foregroundStyle(Gloss.inkSoft)
            }
            Spacer(minLength: 8)
            if let total {
                Text(total.files == 0 ? "Empty" : total.bytes.formatted(.byteCount(style: .file)))
                    .font(.old(13)).foregroundStyle(Gloss.inkSoft)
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
                Text(facts).font(.old(13)).foregroundStyle(Gloss.inkSoft).lineLimit(1)
                if let folder, !folder.isEmpty {
                    Text(folder.replacingOccurrences(of: "/", with: " › "))
                        .font(.old(12)).foregroundStyle(Gloss.inkSoft).lineLimit(1).truncationMode(.head)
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
