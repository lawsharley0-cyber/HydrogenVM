import SwiftUI
import UniformTypeIdentifiers

/// One game's page: what it is, Play, and below it everything that belongs to this game, grouped by
/// what the player wants to do. Settings for all games are in the Settings tab.
struct GameDetailView: View {
    let app: InstalledApp
    let play: () -> Void
    let record: () -> Void
    let reinstall: (URL) -> Void
    let delete: () -> Void

    @State private var model: GameFilesModel
    @AppStorage private var allowInternet: Bool
    @AppStorage private var unlockFrameRate: Bool
    @AppStorage private var higherResolution: Bool
    @State private var fillScreen: Bool
    @AppStorage private var fastLaunchCache: Bool
    @AppStorage private var softwareRenderer: Bool
    @AppStorage private var virtualControllerEnabled: Bool
    @State private var modsDetail = "Change pictures, sounds and levels"
    @State private var makingShortcut = false
    @State private var configuringController = false
    @State private var confirmingReset = false
    @State private var confirmingDelete = false

    init(app: InstalledApp, play: @escaping () -> Void, record: @escaping () -> Void,
         reinstall: @escaping (URL) -> Void, delete: @escaping () -> Void) {
        self.app = app
        self.play = play
        self.record = record
        self.reinstall = reinstall
        self.delete = delete
        let id = app.info.bundleIdentifier
        _model = State(initialValue: GameFilesModel(home: app.dataDir, bundle: app.bundleDir))
        _allowInternet = AppStorage(wrappedValue: false, RunModel.internetKey(id))
        _unlockFrameRate = AppStorage(wrappedValue: false, RunModel.unlockFPSKey(id))
        _higherResolution = AppStorage(wrappedValue: false, RunModel.higherResolutionKey(id))
        _fillScreen = State(initialValue: GuestScreenSettings.virtualScreen(bundleID: id))
        _fastLaunchCache = AppStorage(wrappedValue: true, RunModel.fastLaunchCacheKey(id))
        _softwareRenderer = AppStorage(wrappedValue: RunModel.softwareRendering(for: id), RunModel.softwareRenderingKey(id))
        _virtualControllerEnabled = AppStorage(wrappedValue: false, VirtualControllerLayout.enabledKey(id))
    }

    // One property per card: a single long body is too much for the Swift type checker.
    var body: some View {
        ScrollView {
            VStack(spacing: 0) {
                header
                playButton
                filesCard
                pictureCard
                controlsCard
                GameFixCard(app: app, fastLaunchCache: $fastLaunchCache, softwareRenderer: $softwareRenderer,
                            record: record, reinstall: reinstall)
                manageCard
            }
            .padding(.bottom, 24)
        }
        .background(LinenBackground())
        .navigationTitle(app.title)
        .navigationBarTitleDisplayMode(.inline)
        .modifier(FilesMessages(model: model))
        .task { await model.reload(sizes: false) }
        .onAppear { modsDetail = Self.modsDetail(ModStore(home: app.dataDir, bundle: app.bundleDir)) }
        .sheet(isPresented: $makingShortcut) { AddToHomeScreenSheet(app: app) }
        .sheet(isPresented: $configuringController) {
            VirtualControllerConfigSheet(bundleID: app.info.bundleIdentifier, gameTitle: app.title)
                .onDisappear {
                    virtualControllerEnabled = VirtualControllerLayout.load(bundleID: app.info.bundleIdentifier).enabled
                }
        }
        .alert("Reset \(app.title)?", isPresented: $confirmingReset) {
            Button("Back Up, Then Reset") { reset(backingUp: true) }
            Button("Reset Without Backup", role: .destructive) { reset(backingUp: false) }
            Button("Cancel", role: .cancel) {}
        } message: { Text("The game starts over: its saves and preferences are removed. The game itself and your backups stay.") }
        .modifier(DeleteGameQuestion(app: app, isPresented: $confirmingDelete, delete: delete))
    }

    private var details: String {
        [app.info.version.isEmpty ? nil : "Version \(app.info.version)",
         app.info.isAndroid ? "Android" : app.info.minimumOSVersion.isEmpty ? "iPhone" : "iOS \(app.info.minimumOSVersion) or later"]
            .compactMap { $0 }.joined(separator: " · ")
    }

    private var header: some View {
        HStack(spacing: 16) {
            GlossIcon(path: app.info.iconPath, title: app.title, size: 76)
            VStack(alignment: .leading, spacing: 3) {
                Text(app.title)
                    .font(.system(size: 17, weight: .bold))
                    .foregroundStyle(Gloss.ink)
                    .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
                Text(details).font(.system(size: 13)).foregroundStyle(Gloss.inkSoft)
                Text(app.info.bundleIdentifier).font(.system(size: 12)).foregroundStyle(Gloss.inkSoft).lineLimit(1)
                    .textSelection(.enabled)
                let status = AppRow.status(app.info)
                if app.info.runnable {
                    GlossStatusPill(text: status.text, color: status.color).padding(.top, 2)
                } else {
                    Text(app.info.problem.isEmpty ? status.text : app.info.problem)
                        .font(.system(size: 13, weight: .semibold)).foregroundStyle(status.color)
                }
            }
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 20)
        .padding(.top, 20)
        .padding(.bottom, 12)
    }

    @ViewBuilder private var playButton: some View {
        Button(action: play) { Label("Play", systemImage: "play.fill") }
            .buttonStyle(GlossButtonStyle(kind: .green))
            .disabled(!app.info.runnable)
            .opacity(app.info.runnable ? 1 : 0.5)
            .padding(.horizontal, 16)
        if app.info.runnable {
            // Nothing is drawn over a running game, so this is where the way out is explained.
            GlossFootnote("To pause or quit, hold three fingers on the screen for a moment.")
        }
    }

    /// "12 saves · backed up 2 days ago"
    private var filesDetail: String {
        guard model.loaded else { return "Back up, restore and edit" }
        let count = model.saves.count
        let saves = count == 0 ? "No saves yet" : "\(count) save file\(count == 1 ? "" : "s")"
        guard let last = model.backups.first else { return count == 0 ? saves : "\(saves) · no backup yet" }
        return "\(saves) · backed up \(last.created.formatted(.relative(presentation: .named)))"
    }

    private static func modsDetail(_ store: ModStore) -> String {
        if store.needsRebuild { return "Off: the game was updated. Open to switch them on again" }
        let mods = store.mods, on = mods.filter(\.isOn).count
        if mods.isEmpty { return "Change pictures, sounds and levels" }
        return on == 0 ? "\(mods.count) added, all off" : "\(on) of \(mods.count) on"
    }

    private var filesCard: some View {
        GlossCard {
            NavigationLink(value: LibraryRoute.files(app)) {
                GlossLinkLabel(title: "Files & Saves", systemImage: "folder", detail: filesDetail)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-files")
            GlossRule()
            NavigationLink(value: LibraryRoute.mods(app)) {
                GlossLinkLabel(title: "Mods", systemImage: "paintbrush", detail: modsDetail)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-mods")
        }
        .padding(.top, 14)
    }

    @ViewBuilder private var pictureCard: some View {
        GlossSectionLabel("Picture")
        GlossCard {
            GlossToggleRow(title: "Fill the screen",
                           hint: "Gives the game a taller screen, shaped like this iPhone. A few games show a black strip instead; turn it off for those.",
                           isOn: $fillScreen)
                .onChange(of: fillScreen) { _, isOn in
                    GuestScreenSettings.setVirtualScreen(isOn, bundleID: app.info.bundleIdentifier)
                    // Switching it back on is a new try: forget an earlier "Broken" mark.
                    if isOn { GuestScreenSettings.setRecord(.unknown, bundleID: app.info.bundleIdentifier) }
                }
            GlossRule()
            GlossToggleRow(title: "Higher resolution",
                           hint: "Draws 3D games as sharp as this screen. Uses more battery.",
                           isOn: $higherResolution)
            GlossRule()
            GlossToggleRow(title: "Unlock frame rate",
                           hint: "Experimental. Lets a 30 fps game run at 60. Some games then play too fast.",
                           isOn: $unlockFrameRate)
        }
    }

    @ViewBuilder private var controlsCard: some View {
        GlossSectionLabel("Controls and online")
        GlossCard {
            GlossToggleRow(title: "On-screen controller",
                           hint: "A thumbstick and buttons that press the game's own controls for you.",
                           isOn: $virtualControllerEnabled)
                .onChange(of: virtualControllerEnabled) { _, isOn in
                    VirtualControllerLayout.setEnabled(isOn, bundleID: app.info.bundleIdentifier)
                }
            if virtualControllerEnabled {
                GlossRule()
                GlossLinkRow(title: "Arrange the controller", systemImage: "gamecontroller") { configuringController = true }
            }
            GlossRule()
            GlossToggleRow(title: "Allow internet",
                           hint: "Off: the game stays offline, with stand-in servers where HydrogenVM has them.",
                           isOn: $allowInternet)
        }
        GlossFootnote("Changes apply the next time the game starts.")
    }

    @ViewBuilder private var manageCard: some View {
        GlossSectionLabel("Manage")
        GlossCard {
            GlossLinkRow(title: "Add to Home Screen", systemImage: "plus.app") { makingShortcut = true }
            GlossRule()
            GlossLinkRow(title: "Reset game", systemImage: "arrow.counterclockwise", detail: "Start over without its saves",
                         tint: Gloss.warn) { confirmingReset = true }
            GlossRule()
            GlossLinkRow(title: "Delete game", systemImage: "trash", tint: Gloss.bad) { confirmingDelete = true }
        }
    }

    private func reset(backingUp: Bool) {
        let home = app.dataDir
        model.perform("Resetting…", done: backingUp ? "Backed up and reset" : "Game reset") {
            if backingUp { try SaveBackup.create(home: home, label: "Before reset") }
            try SaveSnapshotStore.reset(home: home)
        }
    }
}

/// "Fix a problem": what to try, in order, when a game looks wrong, stops or won't start.
private struct GameFixCard: View {
    let app: InstalledApp
    @Binding var fastLaunchCache: Bool
    @Binding var softwareRenderer: Bool
    let record: () -> Void
    let reinstall: (URL) -> Void

    @State private var confirmingRecording = false
    @State private var confirmingReinstall = false
    @State private var pickingOriginal = false
    @State private var checking = false
    @State private var checked: CheckResult?

    private struct CheckResult: Sendable {
        let title: String
        let message: String
        let offersReinstall: Bool
    }

    /// "ipa" or "apk": the kind of file this game was imported from.
    private var packageExtension: String { app.info.isAndroid ? "apk" : "ipa" }

    var body: some View {
        GlossSectionLabel("Fix a problem")
        GlossCard {
            GlossToggleRow(title: "Software renderer",
                           hint: "For games that draw wrongly. Slower.",
                           isOn: $softwareRenderer)
            GlossRule()
            GlossToggleRow(title: "Fast launch cache",
                           hint: "Makes the next start quicker. Turn it off if a game stops while loading.",
                           isOn: $fastLaunchCache)
            GlossRule()
            GlossLinkRow(title: checking ? "Checking…" : "Check the game's files", systemImage: "checkmark.seal",
                         detail: "Finds files that are missing or damaged", action: check)
                .disabled(checking)
            GlossRule()
            GlossLinkRow(title: "Reinstall", systemImage: "arrow.down.app", detail: "Puts the game's files back. Keeps your saves",
                         action: askReinstall)
            if app.info.runnable {
                GlossRule()
                GlossLinkRow(title: "Record a problem", systemImage: "record.circle",
                             detail: "Plays the game and records it for a report") { confirmingRecording = true }
            }
        }
        .alert("Record this launch?", isPresented: $confirmingRecording) {
            Button("Record and play", action: record)
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("The private replay can contain saves and network replies. GitHub reports include only the input recording.")
        }
        .alert("Reinstall \(app.title)?", isPresented: $confirmingReinstall) {
            if let original = LibraryStore.keptOriginal(of: app) {
                Button("Reinstall") { reinstall(original) }
            } else {
                Button("Choose the .\(packageExtension)…") { pickingOriginal = true }
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text(LibraryStore.keptOriginal(of: app) == nil
                 ? "The .\(packageExtension) this game came from isn't kept on this iPhone, so choose it from your files. Your saves are kept."
                 : "Your saves are kept.")
        }
        .fileImporter(isPresented: $pickingOriginal, allowedContentTypes: [UTType(filenameExtension: packageExtension) ?? .zip, .zip]) { result in
            if case .success(let url) = result { reinstall(url) }
        }
        .alert(checked?.title ?? "", isPresented: Binding(get: { checked != nil }, set: { if !$0 { checked = nil } }),
               presenting: checked) { result in
            if result.offersReinstall {
                Button("Reinstall", action: askReinstall)
                Button("Cancel", role: .cancel) {}
            } else {
                Button("OK", role: .cancel) {}
            }
        } message: { Text($0.message) }
    }

    private func askReinstall() { confirmingReinstall = true }

    /// Compares every installed file with the kept original, in the background: a big game has
    /// hundreds of megabytes to read.
    private func check() {
        guard let original = LibraryStore.keptOriginal(of: app) else {
            checked = CheckResult(title: "Nothing to compare with",
                                  message: "The .\(packageExtension) this game came from isn't kept on this iPhone. Reinstall the game from it to keep a copy.",
                                  offersReinstall: true)
            return
        }
        let bundle = app.bundleDir
        checking = true
        Task {
            checked = await Task.detached(priority: .userInitiated) { Self.compare(bundle, with: original) }.value
            checking = false
        }
    }

    private nonisolated static func compare(_ bundle: URL, with original: URL) -> CheckResult {
        do {
            let result = try verifyAppFiles(appBundleURL: bundle, ipaURL: original)
            let missing = result.missing.isEmpty ? nil : "\(result.missing.count) missing"
            let damaged = result.mismatched.isEmpty ? nil : "\(result.mismatched.count) changed"
            guard missing != nil || damaged != nil else {
                return CheckResult(title: "All good", message: "All \(result.matchCount) files match the original.", offersReinstall: false)
            }
            return CheckResult(title: "Some files are wrong",
                               message: [missing, damaged].compactMap { $0 }.joined(separator: ", ") + ". Reinstalling puts them back and keeps your saves.",
                               offersReinstall: true)
        } catch {
            return CheckResult(title: "Couldn't check the files", message: error.localizedDescription, offersReinstall: false)
        }
    }
}
