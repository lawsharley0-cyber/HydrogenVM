import SwiftUI
import UniformTypeIdentifiers

/// One game's mods: add a .zip, switch it on, play. The rules are in ModPackage.swift (what a mod may
/// contain) and ModStore.swift (the modded copy and its own saves).
struct ModsView: View {
    let app: InstalledApp
    @State private var model: ModsModel
    @State private var adding = false
    @State private var removing: Mod?
    @State private var restarting = false
    @State private var sharing: Mod?
    @State private var sharedName = ""

    init(app: InstalledApp) {
        self.app = app
        _model = State(initialValue: ModsModel(app: app))
    }

    // One small section per property: a single long body is too much for the Swift type checker.
    var body: some View {
        List {
            if model.needsRebuild { updatedSection }
            modsSection
            if !model.conflicts.isEmpty { conflictSection }
            if model.hasSave { saveSection }
            helpSection
        }
        .glossList()
        .navigationTitle("Game Workshop")
        .navigationBarTitleDisplayMode(.inline)
        .overlay(alignment: .bottom) { if let doing = model.working { ModsWorking(text: doing) } }
        .fileImporter(isPresented: $adding, allowedContentTypes: [.zip]) { result in
            if case .success(let url) = result { model.add(url) }
        }
        .alert("Remove this mod?", isPresented: shown($removing), presenting: removing) { mod in
            Button("Remove Mod", role: .destructive) { model.remove(mod) }
            Button("Cancel", role: .cancel) {}
        } message: { mod in
            Text("\u{201C}\(mod.info.name)\u{201D} is taken off this iPhone. The game and its saves are not touched.")
        }
        .alert("Share this mod", isPresented: shown($sharing), presenting: sharing) { mod in
            TextField("Name", text: $sharedName)
            Button("Share…") { model.share(mod, as: sharedName) }
            Button("Cancel", role: .cancel) {}
        } message: { _ in
            Text("It is sent as a .zip that others add on their own Mods page. They need the game too: only your own pictures and sounds are in it.")
        }
        .sheet(item: Binding(get: { model.shared }, set: { model.shared = $0 })) { ShareSheet(items: [$0.url]) }
        .alert("Start the modded save over?", isPresented: $restarting) {
            Button("Start Over", role: .destructive) { model.resetSave() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Progress made with mods is removed, and replaced by a copy of your normal save. Its backups stay.")
        }
        .alert(model.message?.title ?? "", isPresented: Binding(get: { model.message != nil }, set: { if !$0 { model.message = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(model.message?.text ?? "") }
        .onAppear { model.reload() }
    }

    private func share(_ mod: Mod) {
        guard mod.isOwnWork else {
            model.message = .init(title: "This one can't be shared", text: ModError.gamesOwn(mod.info.name).localizedDescription)
            return
        }
        sharedName = mod.info.name
        sharing = mod
    }

    private func shown(_ mod: Binding<Mod?>) -> Binding<Bool> {
        Binding(get: { mod.wrappedValue != nil }, set: { if !$0 { mod.wrappedValue = nil } })
    }

    private var updatedSection: some View {
        GlossSection {
            Button("Switch the mods on again") { model.rebuild() }
        } footer: {
            Text("The game was updated, or its files were edited, so it runs without mods for now.")
        }
        .listRowBackground(Gloss.card)
    }

    private var modsSection: some View {
        GlossSection {
            ForEach(model.mods) { mod in
                ModRow(mod: mod, isFirst: mod.id == model.mods.first?.id, isLast: mod.id == model.mods.last?.id,
                       model: model, share: { share(mod) }, remove: { removing = mod })
            }
            Button { adding = true } label: { Label("Add a mod…", systemImage: "plus") }
                .accessibilityIdentifier("mods-add")
        } footer: {
            Text("Changes apply the next time the game starts. With a mod on, the game keeps a separate save, so your normal one is safe.")
        }
        .disabled(model.working != nil)
        .listRowBackground(Gloss.card)
    }

    private var conflictSection: some View {
        GlossSection {
            ForEach(model.conflicts.prefix(5), id: \.path) { conflict in
                VStack(alignment: .leading, spacing: 2) {
                    Text((conflict.path as NSString).lastPathComponent).foregroundStyle(Gloss.ink)
                    Text("From \u{201C}\(conflict.mods.last ?? "")\u{201D}").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                }
                .accessibilityElement(children: .combine)
            }
        } header: {
            Text("Changed by more than one mod")
        } footer: {
            Text("The mod lower in the list wins. Move mods up or down in their menu.")
        }
        .listRowBackground(Gloss.card)
    }

    private var saveSection: some View {
        GlossSection {
            NavigationLink(value: LibraryRoute.moddedFiles(app)) { Text("Modded files and backups") }
                .accessibilityIdentifier("mods-files")
            Button("Start the modded save over…", role: .destructive) { restarting = true }
        }
        .disabled(model.working != nil)
        .listRowBackground(Gloss.card)
    }

    private var helpSection: some View {
        GlossSection {
            NavigationLink(value: LibraryRoute.museum(app)) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Open the game museum").foregroundStyle(Gloss.ink)
                    Text("Tap a picture or a sound, and put in your own.").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                }
            }
            .accessibilityIdentifier("mods-museum")
            NavigationLink(value: LibraryRoute.remix(app)) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Remix the whole game").foregroundStyle(Gloss.ink)
                    Text("A new look for every picture, or pictures and sounds that trade places.").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                }
            }
            .accessibilityIdentifier("mods-remix")
            NavigationLink(value: LibraryRoute.tweaks(app)) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Game tweaks").foregroundStyle(Gloss.ink)
                    Text("How hard things hit, how fast they are, and what they cost.").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                }
            }
            .accessibilityIdentifier("mods-tweaks")
            Text("A mod is a .zip with pictures, sounds or other files that have the same names as the game's own. To see those names, open Files & Saves, then Game contents.")
                .font(.old(13))
                .foregroundStyle(Gloss.inkSoft)
        } header: {
            Text("Mod creator")
        } footer: {
            Text("Mods can't change a game's program. Only add mods from people you trust, and share only your own work.")
        }
        .listRowBackground(Gloss.card)
    }
}

private struct ModRow: View {
    let mod: Mod
    let isFirst: Bool
    let isLast: Bool
    let model: ModsModel
    let share: () -> Void
    let remove: () -> Void

    private var detail: String {
        [mod.info.detail, "\(mod.files) file\(mod.files == 1 ? "" : "s")"].filter { !$0.isEmpty }.joined(separator: " · ")
    }

    var body: some View {
        HStack(spacing: 10) {
            Toggle(isOn: Binding(get: { mod.isOn }, set: { model.setOn($0, mod) })) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(mod.info.name).foregroundStyle(Gloss.ink).lineLimit(2)
                    Text(detail).font(.old(13)).foregroundStyle(Gloss.inkSoft)
                    if model.outgrown.contains(mod.id) {
                        Text("Some of it doesn't fit the updated game and is left out. You can put it in again in the museum; your next change there removes the old one for good.").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                    }
                }
            }
            .accessibilityIdentifier("mod-switch-\(mod.info.name)")
            Menu {
                Button("Move up", systemImage: "arrow.up") { model.move(mod, by: -1) }.disabled(isFirst)
                Button("Move down", systemImage: "arrow.down") { model.move(mod, by: 1) }.disabled(isLast)
                // Made in the workshop. A remix is the game's own art in another color, which isn't the player's to give away.
                if mod.changes != nil { Button("Share…", systemImage: "square.and.arrow.up", action: share) }
                Button("Remove…", systemImage: "trash", role: .destructive, action: remove)
            } label: {
                Image(systemName: "ellipsis.circle").font(.title3).frame(width: 36, height: 36)
            }
            .buttonStyle(.borderless)
            .accessibilityLabel("More for \(mod.info.name)")
        }
    }
}

private struct ModsWorking: View {
    let text: String
    var body: some View {
        HStack(spacing: 10) {
            ProgressView()
            Text(text).font(.old(15, .semibold))
        }
        .padding(.horizontal, 16).padding(.vertical, 10)
        .background(.regularMaterial, in: .capsule)
        .padding(.bottom, 16)
    }
}

extension InstalledApp {
    /// `save`: whose progress a game with mods begins with. That is the save of whoever plays now.
    var modStore: ModStore { Self.modStore(home: homeURL, bundle: bundleDir, gameID: info.bundleIdentifier, save: save.home) }
    static func modStore(home: URL, bundle: URL, gameID: String, save: URL? = nil) -> ModStore {
        ModStore(home: save ?? home, bundle: bundle, gameID: gameID, folder: keptDir(home.lastPathComponent).appending(path: "Mods", directoryHint: .isDirectory))
    }
}

/// The list as shown, and the work behind it: copying a game can take a moment, so it is never done
/// on the main thread.
@MainActor
@Observable
final class ModsModel {
    struct Message { let title: String; let text: String }
    struct Shared: Identifiable { let url: URL; var id: URL { url } }

    private let store: ModStore
    private(set) var mods: [Mod] = []
    private(set) var conflicts: [(path: String, mods: [String])] = []
    private(set) var needsRebuild = false
    private(set) var hasSave = false
    /// The player's own mods that the game changed under, with an update.
    private(set) var outgrown: Set<String> = []
    private(set) var working: String?
    var message: Message?
    /// A mod's .zip, ready to be sent.
    var shared: Shared?

    init(app: InstalledApp) {
        store = app.modStore
    }

    func reload() {
        mods = store.mods
        conflicts = store.conflicts()
        needsRebuild = store.needsRebuild
        hasSave = store.moddedSave != nil
        outgrown = Set(mods.filter { store.fitting($0).changes != $0.changes }.map(\.id))
    }

    /// `work` answers something to tell the player, or nil. `onSave`: it changes the save, so it waits for a backup that the
    /// player asked for before.
    private func perform(_ doing: String, failure: String, onSave: Bool = false, finished: @escaping () -> Void = {}, _ work: @escaping @Sendable () throws -> Message?) {
        guard working == nil else { return }
        working = doing
        let job: @Sendable () -> Message? = {
            do { return try work() } catch { return Message(title: failure, text: error.localizedDescription) }
        }
        let done: @MainActor (Message?) -> Void = { [self] answer in
            message = answer
            working = nil
            reload()
            finished()
        }
        if onSave { SaveSnapshotStore.inTurn(job, then: done) } else { Task { done(await Task.detached(priority: .userInitiated, operation: job).value) } }
    }

    func add(_ url: URL) {
        let store = store
        perform("Checking the mod…", failure: "This mod can't be added") {
            let allowed = url.startAccessingSecurityScopedResource()
            defer { if allowed { url.stopAccessingSecurityScopedResource() } }
            let added = try store.add(url)
            do { try store.setOn(true, added.mod) } catch {
                return Message(title: "Added, but not switched on", text: error.localizedDescription)
            }
            let count = "\(added.mod.files) file\(added.mod.files == 1 ? "" : "s") of the game will be changed."
            return Message(title: "\u{201C}\(added.mod.info.name)\u{201D} is on",
                           text: added.skipped == 0 ? count : "\(count) \(added.skipped) in the .zip have no match in this game and are left out.")
        }
    }

    func setOn(_ isOn: Bool, _ mod: Mod) {
        let store = store
        perform(isOn ? "Applying…" : "Switching off…", failure: "That didn't work") { try store.setOn(isOn, mod); return nil }
    }
    func move(_ mod: Mod, by offset: Int) {
        let store = store
        perform("Applying…", failure: "That didn't work") { try store.move(mod, by: offset); return nil }
    }
    func remove(_ mod: Mod) {
        let store = store
        perform("Removing…", failure: "That didn't work") { try store.remove(mod); return nil }
    }
    func share(_ mod: Mod, as name: String) {
        let store = store, name = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard working == nil else { return }
        working = "Packing it…"
        Task {
            let made = await Task.detached(priority: .userInitiated) {
                Result { try store.share(mod, as: name.isEmpty ? mod.info.name : name, into: FileManager.default.temporaryDirectory) }
            }.value
            working = nil
            switch made {
            case .success(let url): shared = Shared(url: url)
            case .failure(let error): message = Message(title: "That didn't work", text: error.localizedDescription)
            }
        }
    }
    func rebuild() {
        let store = store
        perform("Applying…", failure: "That didn't work") { try store.rebuild(); return nil }
    }
    func resetSave() {
        let store = store
        // Its files may be on the screen by then.
        perform("Copying your save…", failure: "That didn't work", onSave: true, finished: { LibraryStore.shared.savesChanged += 1 }) { try store.resetSave(); return nil }
    }
}
