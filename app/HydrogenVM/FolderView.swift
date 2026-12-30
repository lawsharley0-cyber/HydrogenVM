import SwiftUI
import UniformTypeIdentifiers

/// One folder of a game: open, sort, find, select, import, rename and delete. Deleting always asks.
struct FolderView: View {
    let app: InstalledApp
    let save: GameSave
    let folder: URL

    @AppStorage("files.sort") private var sort = FolderSort.name
    @State private var items: [FileItem] = []
    @State private var loaded = false
    @State private var query = ""
    @State private var selecting = false
    @State private var selection: Set<URL> = []
    @State private var naming: Naming?
    @State private var newName = ""
    @State private var deleting: [URL] = []
    @State private var importing = false
    @State private var importingFolder = false
    @State private var editing: FileItem?
    @State private var error: String?

    private enum Naming: Equatable {
        case folder, file, rename(FileItem)
        var title: String {
            switch self {
            case .folder: "New Folder"
            case .file: "New File"
            case .rename: "Rename"
            }
        }
    }

    /// "Documents › slot1"; one part for the four top folders.
    private var trail: String { FilePlace.trail(to: folder, home: save.home, bundle: app.bundleDir) }
    private var title: String { trail.contains(" › ") ? folder.lastPathComponent : trail }
    private var isGameContents: Bool { trail.hasPrefix(FilePlace.game.title) }
    private var shown: [FileItem] {
        FolderListing.sorted(query.isEmpty ? items : items.filter { $0.name.localizedCaseInsensitiveContains(query) }, by: sort)
    }

    var body: some View {
        Group {
            if selecting {
                List(selection: $selection) {
                    ForEach(shown) { FileRow(item: $0).listRowBackground(Gloss.card) }
                }
                .environment(\.editMode, .constant(.active))
            } else {
                List { rows }
            }
        }
        .glossList()
        .overlay { if loaded && shown.isEmpty { empty } }
        .navigationTitle(selecting ? "\(selection.count) selected" : title)
        .navigationBarTitleDisplayMode(.inline)
        .glossSearch($query, "Find in this folder")
        .textInputAutocapitalization(.never)
        .autocorrectionDisabled()
        .toolbar { ToolbarItem(placement: .topBarTrailing) { options } }
        .safeAreaInset(edge: .bottom) { if selecting { selectionBar } }
        .toolbar(selecting ? .hidden : .automatic, for: .tabBar)
        .modifier(dialogs)
        .refreshable { await reload() }
        .task { await reload() }
    }

    @ViewBuilder private var rows: some View {
        GlossSection {
            ForEach(shown) { item in
                row(item)
                    .contextMenu { menu(item) }
                    .swipeActions(allowsFullSwipe: false) {
                        // Not a destructive role: that would take the row away before the question is answered.
                        Button("Delete", systemImage: "trash") { deleting = [item.url] }.tint(.red)
                        Button("Rename", systemImage: "pencil") { startNaming(.rename(item)) }.tint(.orange)
                    }
            }
        } header: {
            // Always there, so that the first row keeps its distance from the top bar.
            Text(trail.contains(" › ") ? trail : " ").textCase(nil).accessibilityHidden(!trail.contains(" › "))
        } footer: {
            if isGameContents {
                Text("These files are the game itself. Changing them can stop it from working. Reinstall, on the game's page under Fix a problem, puts them back.")
            }
        }
        .listRowBackground(Gloss.card)
    }

    @ViewBuilder private func row(_ item: FileItem) -> some View {
        if item.isDirectory {
            NavigationLink(value: FilesRoute.folder(item.url)) { FileRow(item: item) }
        } else {
            Button {
                var recents = RecentSaveFiles.load(bundleID: app.recentsID(save), container: save.home)
                recents.record(item.url, container: save.home)
                recents.save(bundleID: app.recentsID(save))
                editing = item
            } label: { FileRow(item: item) }
                .buttonStyle(.plain)
        }
    }

    private var empty: some View {
        Group {
            if query.isEmpty {
                ContentUnavailableView("Nothing here", systemImage: "folder", description: Text("Use the menu at the top to add files."))
            } else {
                ContentUnavailableView.search(text: query)
            }
        }
        .allowsHitTesting(false)
    }

    @ViewBuilder private var options: some View {
        if selecting {
            Button("Done") { selecting = false; selection = [] }.barButton(.done)
        } else {
            Menu {
                Button("Select", systemImage: "checkmark.circle") { selecting = true }.disabled(shown.isEmpty)
                Section {
                    Button("Add files…", systemImage: "square.and.arrow.down") { importingFolder = false; importing = true }
                    Button("Add folder…", systemImage: "folder") { importingFolder = true; importing = true }
                    Button("New folder…", systemImage: "folder.badge.plus") { startNaming(.folder) }
                    Button("New file…", systemImage: "doc.badge.plus") { startNaming(.file) }
                }
                Picker("Sort by", selection: $sort) {
                    ForEach(FolderSort.allCases) { Text($0.rawValue).tag($0) }
                }
            } label: {
                Label("Folder options", systemImage: "ellipsis").labelStyle(.iconOnly)
            }
            .barMenu()
            .accessibilityIdentifier("folder-options")
        }
    }

    @ViewBuilder private func menu(_ item: FileItem) -> some View {
        ShareLink(item: item.url)
        Button("Rename…", systemImage: "pencil") { startNaming(.rename(item)) }
        Button("Duplicate", systemImage: "plus.square.on.square") { change { try FileChanges.duplicate(item.url) } }
        Button("Delete…", systemImage: "trash", role: .destructive) { deleting = [item.url] }
    }

    private var selectionBar: some View {
        HStack {
            ShareLink(items: Array(selection)) { Label("Share", systemImage: "square.and.arrow.up") }
            Spacer()
            Button(selection.count == shown.count ? "Select none" : "Select all") {
                selection = selection.count == shown.count ? [] : Set(shown.map(\.url))
            }
            Spacer()
            Button("Delete", systemImage: "trash", role: .destructive) { deleting = Array(selection) }
        }
        .disabled(shown.isEmpty)
        .padding(.horizontal, 20).padding(.vertical, 12)
        .background(.bar)
    }

    private var dialogs: FolderDialogs {
        let folder = folder
        return FolderDialogs(naming: Binding(get: { naming != nil }, set: { if !$0 { naming = nil } }), title: naming?.title ?? "",
                      newName: $newName, commitName: commitName, deleting: $deleting, delete: delete,
                      importing: $importing, importingFolder: importingFolder, add: { urls in change { try FileChanges.copy(urls, into: folder) } },
                      editing: $editing, closedEditor: { Task { await reload() } }, error: $error)
    }

    private func startNaming(_ what: Naming) {
        switch what {
        case .folder: newName = "New Folder"
        case .file: newName = "untitled.txt"
        case .rename(let item): newName = item.name
        }
        naming = what
    }

    private func commitName() {
        guard let what = naming else { return }
        let name = newName, folder = folder
        change {
            switch what {
            case .folder: try FileChanges.newFolder(name, in: folder)
            case .file: try FileChanges.newFile(name, in: folder)
            case .rename(let item): try FileChanges.rename(item.url, to: name)
            }
        }
    }

    private func delete(_ urls: [URL]) {
        change { try FileChanges.delete(urls) }
        selecting = false
        selection = []
    }

    private func change(_ work: @escaping @Sendable () throws -> Void) {
        Task {
            let failure = await Task.detached(priority: .userInitiated) { () -> String? in
                do { try work() } catch { return error.localizedDescription }
                return nil
            }.value
            error = failure
            await reload()
        }
    }

    private func reload() async {
        let folder = folder
        do {
            items = try await Task.detached(priority: .userInitiated) { try FolderListing.load(folder) }.value
        } catch CocoaError.fileReadNoSuchFile {
            items = []   // the game has not made this folder yet
        } catch {
            items = []
            self.error = error.localizedDescription
        }
        loaded = true
    }
}

/// The questions and sheets of a folder, kept apart so its body stays small.
private struct FolderDialogs: ViewModifier {
    @Binding var naming: Bool
    let title: String
    @Binding var newName: String
    let commitName: () -> Void
    @Binding var deleting: [URL]
    let delete: ([URL]) -> Void
    @Binding var importing: Bool
    let importingFolder: Bool
    let add: ([URL]) -> Void
    @Binding var editing: FileItem?
    let closedEditor: () -> Void
    @Binding var error: String?

    private var deleteTitle: String {
        deleting.count == 1 ? "Delete “\(deleting[0].lastPathComponent)”?" : "Delete \(deleting.count) items?"
    }

    private func deleteLabel(_ urls: [URL]) -> String {
        guard urls.count == 1 else { return "Delete \(urls.count) Items" }
        return urls[0].hasDirectoryPath ? "Delete Folder" : "Delete File"
    }

    func body(content: Content) -> some View {
        content
            .sheet(item: $editing, onDismiss: closedEditor) { FileEditorSheet(item: $0) }
            .fileImporter(isPresented: $importing, allowedContentTypes: importingFolder ? [.folder] : [.item], allowsMultipleSelection: !importingFolder) { result in
                switch result {
                case .success(let urls): add(urls)
                case .failure(let failure): error = failure.localizedDescription
                }
            }
            .alert(title, isPresented: $naming) {
                TextField("Name", text: $newName)
                    .autocorrectionDisabled()
                    .textInputAutocapitalization(.never)
                Button("OK", action: commitName)
                Button("Cancel", role: .cancel) {}
            }
            .alert(deleteTitle, isPresented: Binding(get: { !deleting.isEmpty }, set: { if !$0 { deleting = [] } }),
                   presenting: deleting) { urls in
                Button(deleteLabel(urls), role: .destructive) { delete(urls) }
                Button("Cancel", role: .cancel) {}
            } message: { _ in
                Text("This can't be undone. A backup made earlier still has saves and preferences.")
            }
            .alert("That didn't work", isPresented: Binding(get: { error != nil }, set: { if !$0 { error = nil } })) {
                Button("OK", role: .cancel) {}
            } message: { Text(error ?? "") }
    }
}
