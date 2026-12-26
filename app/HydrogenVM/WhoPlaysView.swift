import SwiftUI

/// "Who plays?": the saves of one game, one for each player. A tap says whose turn it is. The rules are in PlayerSaves.swift.
struct WhoPlaysView: View {
    let app: InstalledApp
    @State private var saves: [PlayerSave] = []
    @State private var current: PlayerSave?
    /// "Saved 2 minutes ago", by save.
    @State private var saved: [String: String] = [:]
    @State private var modsOn = false
    @State private var working: String?
    @State private var trouble: String?
    @State private var naming: Naming?
    @State private var name = ""
    @State private var deleting: PlayerSave?

    /// What a name is asked for.
    private enum Naming: Equatable {
        case new, copy(PlayerSave), rename(PlayerSave)
        var title: String {
            switch self {
            case .new: "New save"
            case .copy(let save): "Copy \u{201C}\(save.name)\u{201D}"
            case .rename: "Rename"
            }
        }
        var button: String {
            switch self {
            case .new: "Start"
            case .copy: "Copy"
            case .rename: "Rename"
            }
        }
    }

    var body: some View {
        List {
            Section {
                ForEach(saves) { row($0) }
            } header: {
                Text("Tap whose turn it is")
            } footer: {
                Text(modsOn ? "Mods are on. With mods the game keeps one save of its own, so these are used again once the mods are off."
                            : "Every save has its own progress, backups and trophies. The game starts with the one that is ticked.")
            }
            .listRowBackground(Gloss.card)
            Section {
                Button("New save…", systemImage: "plus") { ask(.new, name: "") }
                    .accessibilityIdentifier("players-new")
            } footer: {
                Text("The game begins again there, as if it had just been installed. To try something and be able to go back, copy a save instead, in the menu beside it.")
            }
            .listRowBackground(Gloss.card)
        }
        .glossList()
        .disabled(working != nil)
        .overlay(alignment: .bottom) { if let working { WorkingNote(text: working) } }
        .navigationTitle("Who plays?")
        .navigationBarTitleDisplayMode(.inline)
        .task { await reload() }
        .alert(naming?.title ?? "", isPresented: shown($naming), presenting: naming) { naming in
            TextField("Name", text: $name)
            Button(naming.button) { finish(naming) }
            Button("Cancel", role: .cancel) {}
        }
        .alert("Delete \u{201C}\(deleting?.name ?? "")\u{201D}?", isPresented: shown($deleting), presenting: deleting) { save in
            Button("Delete Save", role: .destructive) { change("Deleting…") { try $0.delete(save) } }
            Button("Cancel", role: .cancel) {}
        } message: { save in
            Text(whatGoes(with: save))
        }
        .alert("That didn't work", isPresented: shown($trouble)) {
            Button("OK", role: .cancel) {}
        } message: { Text(trouble ?? "") }
    }

    private func whatGoes(with save: PlayerSave) -> String {
        "Its progress, backups and trophies are removed." + BackupFolder.shared.notCopied(of: app, only: save) + " This can't be undone. The other saves are not touched."
    }

    private func shown<Value>(_ value: Binding<Value?>) -> Binding<Bool> {
        Binding(get: { value.wrappedValue != nil }, set: { if !$0 { value.wrappedValue = nil } })
    }

    private func row(_ save: PlayerSave) -> some View {
        let isCurrent = save.id == current?.id
        return HStack(spacing: 12) {
            Button {
                if !isCurrent { change(nil) { try $0.choose(save) } }
            } label: {
                HStack(spacing: 12) {
                    SavePicture(url: save.save.picture, width: 64)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(save.name).fontWeight(.semibold).foregroundStyle(Gloss.ink).lineLimit(1)
                        Text(saved[save.id] ?? "Nothing saved yet").font(.footnote).foregroundStyle(Gloss.inkSoft)
                    }
                    Spacer(minLength: 0)
                    if isCurrent { Image(systemName: "checkmark").fontWeight(.bold).foregroundStyle(Gloss.link) }
                }
                .contentShape(.rect)
            }
            .buttonStyle(.plain)
            .accessibilityAddTraits(isCurrent ? .isSelected : [])
            Menu { choices(save) } label: { Image(systemName: "ellipsis.circle").font(.title3).frame(width: 36, height: 36) }
                .buttonStyle(.borderless)
                .accessibilityLabel("More for \(save.name)")
        }
        .contextMenu { choices(save) }
    }

    @ViewBuilder private func choices(_ save: PlayerSave) -> some View {
        Button("Rename…", systemImage: "pencil") { ask(.rename(save), name: save.name) }
        Button("Copy…", systemImage: "plus.square.on.square") { ask(.copy(save), name: "") }
        if !save.isFirst { Button("Delete…", systemImage: "trash", role: .destructive) { deleting = save } }
    }

    private func ask(_ what: Naming, name: String) {
        self.name = name
        naming = what
    }

    private func finish(_ what: Naming) {
        let name = name
        switch what {
        case .new: change("Making a new save…") { try $0.add(name) }
        case .copy(let save): change("Copying…") { try $0.add(name, copyOf: save.save) }
        case .rename(let save): change(nil) { try $0.rename(save, to: name) }
        }
    }

    private func change(_ doing: String?, _ work: @escaping @Sendable (PlayerSaves) throws -> Void) {
        guard working == nil else { return }
        let saves = app.saves
        working = doing ?? ""
        SaveSnapshotStore.inTurn({ () -> String? in
            do { try work(saves) } catch { return error.localizedDescription }
            return nil
        }, then: { failure in
            working = nil
            trouble = failure
            LibraryStore.shared.savesChanged += 1
            Task { await reload() }
        })
    }

    private func reload() async {
        let all = app.saves, mods = app.modStore
        let found = await Task.detached(priority: .userInitiated) { (all.all, all.current, mods.mods.contains(where: \.isOn) && !mods.needsRebuild) }.value
        (saves, current, modsOn) = found
        for save in found.0 {
            saved[save.id] = await Task.detached(priority: .userInitiated) { SaveCatalog.savedText(SaveCatalog.lastSaved(in: SaveCatalog.scan(home: save.save.home))) }.value
        }
    }
}

/// What the game looked like when that save was left, or a quiet sign that nobody knows yet.
struct SavePicture: View {
    let url: URL
    let width: CGFloat
    @State private var image: UIImage?

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 6, style: .continuous).fill(Gloss.rowRule)
            if let image {
                Image(uiImage: image).resizable().scaledToFill()
            } else {
                Image(systemName: "gamecontroller").foregroundStyle(Gloss.chevron)
            }
        }
        .frame(width: width, height: width * 0.7)
        .clipShape(.rect(cornerRadius: 6, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 6, style: .continuous).strokeBorder(Gloss.cardEdge, lineWidth: 1))
        .accessibilityHidden(true)
        // Another picture can come to the same place.
        .task(id: LibraryStore.shared.savesChanged) {
            let path = url.path(percentEncoded: false), size = CGSize(width: width * 3, height: width * 3)
            image = await Task.detached(priority: .utility) { UIImage(contentsOfFile: path)?.preparingThumbnail(of: size) }.value
        }
    }
}

/// "Copying…" at the bottom of a page, while it can't be used.
struct WorkingNote: View {
    let text: String
    var body: some View {
        if !text.isEmpty {
            HStack(spacing: 10) {
                ProgressView()
                Text(text).font(.subheadline.weight(.semibold))
            }
            .padding(.horizontal, 16).padding(.vertical, 10)
            .background(.regularMaterial, in: .capsule)
            .padding(.bottom, 16)
        }
    }
}
