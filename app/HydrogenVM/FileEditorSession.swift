import SwiftUI

@MainActor
@Observable
final class FileEditorSession {
    let store: SaveFileStore
    var dirty = false
    var ready = false
    var editVersion = 0
    var resetID = UUID()
    var saved = false
    var saveError: String?
    /// The list of earlier versions of this file is open.
    var showingBackups = false
    @ObservationIgnored var saveAction: (() -> Bool)?
    @ObservationIgnored var requestClose: (() -> Void)?

    func saveChanges() -> Bool {
        guard ready, let saveAction else { return false }
        let success = saveAction()
        if success { UIImpactFeedbackGenerator(style: .medium).impactOccurred() }
        return success
    }

    init(url: URL) { store = SaveFileStore(url: url) }

    func markChanged() {
        dirty = true
        saved = false
        editVersion += 1
    }

    func commit(_ bytes: Data) throws {
        try store.save(bytes)
        dirty = false
        saved = true
    }

    func revert() {
        dirty = false
        ready = false
        saved = false
        resetID = UUID()
    }
}

/// Shared by every buffered editor, including when a child tree is visible.
struct FileEditorControls: ViewModifier {
    @Environment(FileEditorSession.self) private var document
    @Environment(\.dismiss) private var dismiss
    @AppStorage("fileEditor.autoSave") private var autoSave = false
    @State private var showingClose = false
    @State private var showingRevert = false
    @State private var showingRunningWarning = false
    /// Warn once per editor session, not on every save.
    @State private var warnedAboutRunning = false

    private func commit() -> Bool { document.saveChanges() }

    func body(content: Content) -> some View {
        @Bindable var document = document
        VStack(spacing: 0) {
            content
            if document.ready || document.dirty {
                VStack(spacing: 8) {
                    HStack {
                        Label(document.dirty ? "Unsaved Changes" : (document.saved ? "Saved ✓" : "No Changes"),
                              systemImage: document.dirty ? "pencil.circle" : "checkmark.circle")
                            .foregroundStyle(document.saved ? Gloss.ok : Gloss.inkSoft)
                        Spacer()
                        Toggle("Auto-save edits", isOn: $autoSave).fixedSize()
                    }
                    .font(.caption)
                    HStack(spacing: 12) {
                        Button("Revert", role: .destructive) { showingRevert = true }
                            .buttonStyle(.bordered)
                            .disabled(!document.dirty)
                        // These screens open after a game has stopped, but one that is slow to end is
                        // still in memory and can write its own save over this edit.
                        Button {
                            if !warnedAboutRunning && HVMEngine.liveGuestArenaCount() > 0 { showingRunningWarning = true }
                            else { _ = commit() }
                        } label: {
                            Label("Save Changes", systemImage: "square.and.arrow.down.fill")
                                .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.borderedProminent)
                        .accessibilityIdentifier("save-changes")
                        .disabled(!document.dirty || !document.ready)
                    }
                    .controlSize(.large)
                }
                .padding(12)
                .background(.bar)
            }
        }
            .onAppear {
                document.requestClose = {
                    if document.dirty { showingClose = true } else { dismiss() }
                }
            }
            .sheet(isPresented: $document.showingBackups) { FileBackupHistoryView(document: document) }
            .interactiveDismissDisabled(document.dirty)
            .confirmationDialog("Unsaved Changes", isPresented: $showingClose, titleVisibility: .visible) {
                Button("Save & Close") { if commit() { dismiss() } }
                Button("Discard Changes", role: .destructive) { document.revert(); dismiss() }
                Button("Cancel", role: .cancel) {}
            }
            .confirmationDialog("Discard edits and reload from disk?", isPresented: $showingRevert,
                                titleVisibility: .visible) {
                Button("Discard Changes", role: .destructive) { document.revert() }
                Button("Cancel", role: .cancel) {}
            }
            .alert("Game Still Running", isPresented: $showingRunningWarning) {
                Button("Save Anyway") { warnedAboutRunning = true; _ = commit() }
                Button("Cancel", role: .cancel) {}
            } message: {
                Text("A game is still in memory and can write its own save over this one when it ends. Quit it first to be sure.")
            }
            .alert("Save Failed", isPresented: Binding(get: { document.saveError != nil },
                set: { if !$0 { document.saveError = nil } })) {
                Button("OK", role: .cancel) { document.saveError = nil }
            } message: { Text(document.saveError ?? "") }
            .task(id: document.editVersion) {
                guard autoSave, document.dirty, document.ready else { return }
                do { try await Task.sleep(for: .milliseconds(700)) } catch { return }
                guard !Task.isCancelled else { return }
                _ = commit()
            }
    }
}

/// The sheet owns the controls so they remain visible throughout nested
/// navigation. Update the serializer whenever a user mutation changes state.
struct FileEditorRegistration: ViewModifier {
    @Environment(FileEditorSession.self) private var document
    let save: () -> Bool

    func body(content: Content) -> some View {
        content
            .toolbar { FileEditorToolbar() }
            .onAppear { document.saveAction = save }
            .onChange(of: document.editVersion) { _, _ in document.saveAction = save }
    }
}

/// Navigation bars and keyboard accessories belong to the visible destination,
/// while close confirmation and the persistent save bar belong to the sheet.
@MainActor
struct FileEditorToolbar: ToolbarContent {
    @Environment(FileEditorSession.self) private var document

    var body: some ToolbarContent {
        ToolbarItem(id: "file-editor-close", placement: .topBarLeading) {
            Button("Close") { document.requestClose?() }
                .accessibilityIdentifier("editor-close")
        }
        ToolbarItem(id: "file-editor-save", placement: .topBarTrailing) {
            Button("Save") { _ = document.saveChanges() }.bold()
                .disabled(!document.dirty || !document.ready)
                .accessibilityIdentifier("navigation-save")
        }
        ToolbarItemGroup(placement: .keyboard) {
            Button("Done") {
                UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
            }
            Spacer()
            Button("Save") { _ = document.saveChanges() }.bold()
                .disabled(!document.dirty || !document.ready)
                .accessibilityIdentifier("keyboard-save")
        }
    }
}

private struct FileBackupHistoryView: View {
    let document: FileEditorSession
    @Environment(\.dismiss) private var dismiss
    @State private var backups: [URL] = []
    @State private var selected: URL?
    @State private var error: String?

    var body: some View {
        NavigationStack {
            List {
                if backups.isEmpty { Text("No earlier versions yet. Saving here keeps the last 10.") }
                ForEach(backups, id: \.self) { backup in
                    HStack {
                        let date = (try? backup.resourceValues(forKeys: [.creationDateKey]).creationDate) ?? .distantPast
                        Text(date.formatted(date: .abbreviated, time: .standard)).font(.caption)
                        Spacer()
                        ShareLink(item: backup)
                        Button("Restore") { selected = backup }.buttonStyle(.bordered)
                    }
                }
            }
            .navigationTitle("Earlier Versions")
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Close") { dismiss() } } }
            .onAppear {
                do { backups = try document.store.backups() } catch { self.error = error.localizedDescription }
            }
            .confirmationDialog("Go back to this version?", isPresented: Binding(
                get: { selected != nil }, set: { if !$0 { selected = nil } }), titleVisibility: .visible) {
                Button("Restore") {
                    guard let selected else { return }
                    do {
                        try SQLiteEditStore.requireCheckpointed(document.store.url)
                        try document.store.save(Data(contentsOf: selected))
                        document.revert()
                        dismiss()
                    } catch { self.error = error.localizedDescription }
                }
                Button("Cancel", role: .cancel) { selected = nil }
            }
            .alert("Restore Failed", isPresented: Binding(get: { error != nil }, set: { if !$0 { error = nil } })) {
                Button("OK", role: .cancel) { error = nil }
            } message: { Text(error ?? "") }
        }
    }
}

/// Explicit focus also makes taps in the blank part of a text editor begin
/// editing, rather than depending on the text layout's current hit point.
struct FileEditorTextFocus: ViewModifier {
    @FocusState private var focused: Bool

    func body(content: Content) -> some View {
        content
            .focused($focused)
            .simultaneousGesture(TapGesture().onEnded { focused = true })
    }
}
