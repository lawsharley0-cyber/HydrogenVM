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
    @AppStorage private var gles1Emulate: Bool
    @AppStorage private var androidSystem: String
    @AppStorage private var virtualControllerEnabled: Bool
    @AppStorage private var vibration: Bool
    @AppStorage private var dateDays: Int
    @AppStorage private var language: String
    @AppStorage private var tabletVersion: Bool
    @AppStorage private var trophies: Bool
    @AppStorage private var oldPhone: Bool
    @AppStorage private var sharp2D: Bool
    @AppStorage private var look: String
    @AppStorage private var corruptEnabled: Bool
    @AppStorage private var corruptInterval: Double
    @AppStorage private var corruptLimit: Int
    @AppStorage private var corruptMemory: Bool
    @AppStorage private var corruptGraphics: Bool
    @AppStorage private var corruptAudio: Bool
    @AppStorage private var corruptStrength: Int
    @AppStorage private var corruptCode: String
    /// The languages that the game brings along; empty until they were looked up.
    @State private var languages: [String] = []
    @State private var playerCount = 1
    @State private var playerDetail = "One save. Add one for someone else"
    @State private var modsDetail = "Change pictures, sounds and levels"
    @State private var played: String?
    @State private var reloads = 0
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
        _model = State(initialValue: GameFilesModel(save: app.save, bundle: app.bundleDir))
        _allowInternet = AppStorage(wrappedValue: false, RunModel.internetKey(id))
        _unlockFrameRate = AppStorage(wrappedValue: false, RunModel.unlockFPSKey(id))
        _higherResolution = AppStorage(wrappedValue: RunModel.higherResolution(for: id), RunModel.higherResolutionKey(id))
        _fillScreen = State(initialValue: GuestScreenSettings.virtualScreen(bundleID: id))
        _fastLaunchCache = AppStorage(wrappedValue: true, RunModel.fastLaunchCacheKey(id))
        _gles1Emulate = AppStorage(wrappedValue: PlaySettings.choice(id).gles1Emulate, PlaySettings.key(.gles1Emulate, id))
        _androidSystem = AppStorage(wrappedValue: "", PlaySettings.key(.androidSystem, id))
        _softwareRenderer = AppStorage(wrappedValue: RunModel.softwareRendering(for: id), RunModel.softwareRenderingKey(id))
        _vibration = AppStorage(wrappedValue: true, PlaySettings.key(.vibration, id))
        _dateDays = AppStorage(wrappedValue: 0, PlaySettings.key(.dateDays, id))
        _language = AppStorage(wrappedValue: "", PlaySettings.key(.language, id))
        _tabletVersion = AppStorage(wrappedValue: false, PlaySettings.key(.tabletVersion, id))
        _trophies = AppStorage(wrappedValue: false, PlaySettings.key(.trophies, id))
        _sharp2D = AppStorage(wrappedValue: ImprovementPackStore.sharp(id), PlaySettings.key(.sharp2D, id))
        _look = AppStorage(wrappedValue: "", PlaySettings.key(.look, id))
        _corruptEnabled = AppStorage(wrappedValue: false, PlaySettings.key(.corruptEnabled, id))
        _corruptInterval = AppStorage(wrappedValue: 5.0, PlaySettings.key(.corruptInterval, id))
        _corruptLimit = AppStorage(wrappedValue: 0, PlaySettings.key(.corruptLimit, id))
        _corruptMemory = AppStorage(wrappedValue: true, PlaySettings.key(.corruptMemory, id))
        _corruptGraphics = AppStorage(wrappedValue: true, PlaySettings.key(.corruptGraphics, id))
        _corruptAudio = AppStorage(wrappedValue: true, PlaySettings.key(.corruptAudio, id))
        _corruptStrength = AppStorage(wrappedValue: 2, PlaySettings.key(.corruptStrength, id))
        _corruptCode = AppStorage(wrappedValue: "", PlaySettings.key(.corruptCode, id))
        _oldPhone = AppStorage(wrappedValue: false, PlayerSettings.perGameKey(GuestScreenSettings.oldPhoneKey, bundleID: id))
        _virtualControllerEnabled = AppStorage(wrappedValue: false, VirtualControllerLayout.enabledKey(id))
    }

    // One property per card: a single long body is too much for the Swift type checker.
    var body: some View {
        ScrollView {
            VStack(spacing: 0) {
                header
                playButton
                filesCard
                creatorCard
                pictureCard
                worldCard
                controlsCard
                corruptionCard
                GameFixCard(app: app, fastLaunchCache: $fastLaunchCache, softwareRenderer: $softwareRenderer, gles1Emulate: $gles1Emulate, androidSystem: $androidSystem,
                            record: record, reinstall: reinstall)
                manageCard
            }
            .padding(.bottom, 24)
        }
        .background { GroundView() }
        .backName()
        .navigationTitle(app.title)
        .navigationBarTitleDisplayMode(.inline)
        .modifier(FilesMessages(model: model))
        // Another player's turn, or a game that was just left.
        .task(id: LibraryStore.shared.savesChanged) { await reload() }
        .task { await followPlayed() }
        .task { await findLanguages() }
        .onAppear { modsDetail = Self.modsDetail(app.modStore) }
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
        } message: { Text("\(playerCount > 1 ? "The save of whoever plays now starts" : "The game starts") over: its progress and preferences are removed. The game itself, your backups and trophies stay.") }
        .modifier(DeleteGameQuestion(app: app, isPresented: $confirmingDelete, delete: delete))
    }

    private var details: String {
        [played, app.info.version.isEmpty ? nil : "Version \(app.info.version)",
         app.info.isAndroid ? "Android" : app.info.minimumOSVersion.isEmpty ? "iPhone" : "iOS \(app.info.minimumOSVersion) or later"]
            .compactMap { $0 }.joined(separator: " · ")
    }

    private var header: some View {
        HStack(spacing: 16) {
            GlossIcon(path: app.info.iconPath, title: app.title, size: 76)
            VStack(alignment: .leading, spacing: 3) {
                Text(app.title)
                    .font(.old(17, .bold))
                    .foregroundStyle(Gloss.ink)
                    .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
                Text(details).font(.old(13)).foregroundStyle(Gloss.inkSoft)
                Text(app.info.bundleIdentifier).font(.old(12)).foregroundStyle(Gloss.inkSoft).lineLimit(1)
                    .textSelection(.enabled)
                let status = AppRow.status(app.info)
                if app.info.runnable {
                    GlossStatusPill(text: status.text, color: status.color).padding(.top, 2)
                } else {
                    Text(app.info.problem.isEmpty ? status.text : app.info.problem)
                        .font(.old(13, .semibold)).foregroundStyle(status.color)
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

    /// "Saved 2 minutes ago · backed up yesterday"
    private var filesDetail: String {
        guard model.loaded else { return "Back up, restore and edit" }
        guard let saved = SaveCatalog.savedText(SaveCatalog.lastSaved(in: model.saves)) else { return "No saves yet" }
        guard let last = model.backups.first else { return "\(saved) · no backup yet" }
        return "\(saved) · backed up \(last.created.formatted(.relative(presentation: .named)))"
    }

    private func reload() async {
        let saves = app.saves
        reloads += 1
        let turn = reloads
        let (count, current) = await Task.detached(priority: .userInitiated) { (saves.all.count, saves.current) }.value
        guard turn == reloads else { return }   // a later one knows better, whichever is done first
        playerCount = count
        playerDetail = count == 1 && current.name == PlayerSaves.firstName ? "One save. Add one for someone else"
                                                                           : count == 1 ? current.name : "\(current.name) · \(count) saves"
        await model.reload(sizes: false, of: current.save)
    }
    private func followPlayed() async {
        let id = app.info.bundleIdentifier
        await DiaryFile.usual.follow({ $0.read().seconds(of: id) }) { seconds in
            played = seconds > 0 ? "Played \(PlayDiary.text(seconds))" : nil
        }
    }

    private func findLanguages() async {
        guard languages.isEmpty else { return }
        let bundle = app.bundleDir.path(percentEncoded: false)
        languages = await Task.detached(priority: .utility) { HVMEngine.languagesOfApp(atPath: bundle) }.value
    }

    private static func modsDetail(_ store: ModStore) -> String {
        if store.needsRebuild { return "Off: the game changed. Open to switch them on again" }
        let mods = store.mods, on = mods.filter(\.isOn).count
        if mods.isEmpty { return "Change pictures, sounds and levels" }
        return on == 0 ? "\(mods.count) added, all off" : "\(on) of \(mods.count) on"
    }

    private var filesCard: some View {
        GlossCard {
            NavigationLink(value: LibraryRoute.players(app)) {
                GlossLinkLabel(title: "Who plays?", systemImage: "person.2", detail: playerDetail)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-players")
            GlossRule()
            NavigationLink(value: LibraryRoute.files(app, model.save)) {
                GlossLinkLabel(title: "Files & Saves", systemImage: "folder", detail: filesDetail)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-files")
            GlossRule()
            NavigationLink(value: LibraryRoute.saveEditor(app)) {
                GlossLinkLabel(title: "Save editor", systemImage: "slider.horizontal.below.rectangle", detail: "Change coins, lives and levels in your save")
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-save-editor")
            GlossRule()
            NavigationLink(value: LibraryRoute.trophies(app)) {
                GlossLinkLabel(title: "Trophies", systemImage: "trophy", detail: trophies ? "Achievements and high scores" : "Off. Keep achievements and high scores")
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-trophies")
        }
        .padding(.top, 14)
    }

    /// Everything that changes the game itself. All of it ends up among the mods, which the last row switches on and off.
    @ViewBuilder private var creatorCard: some View {
        GlossSectionLabel("Mod creator")
        GlossCard {
            NavigationLink { GameProfilePage(app: app) } label: {
                GlossLinkLabel(title: "Game DNA", systemImage: "waveform.path.ecg", detail: "Compatibility Doctor, assets and behaviors")
            }
            GlossRule()
            NavigationLink { SaveTimeline(app: app) } label: {
                GlossLinkLabel(title: "Time Machine", systemImage: "clock.arrow.circlepath", detail: "Branch from a saved checkpoint")
            }
        }.buttonStyle(.plain).padding(.bottom, 10)
        GlossCard {
            NavigationLink(value: LibraryRoute.museum(app)) {
                GlossLinkLabel(title: "Game museum", systemImage: "building.columns", detail: "Look at its pictures, hear its songs, put in your own")
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-museum")
            GlossRule()
            NavigationLink(value: LibraryRoute.remix(app)) {
                GlossLinkLabel(title: "Remix", systemImage: "shuffle", detail: "Change all pictures and sounds at once")
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-remix")
            GlossRule()
            NavigationLink(value: LibraryRoute.tweaks(app)) {
                GlossLinkLabel(title: "Game tweaks", systemImage: "slider.horizontal.3", detail: "Stronger weapons, higher jumps, lower prices")
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-tweaks")
            GlossRule()
            NavigationLink(value: LibraryRoute.mods(app)) {
                GlossLinkLabel(title: "Game Workshop", systemImage: "paintbrush", detail: modsDetail)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-mods")
        }
    }

    @ViewBuilder private var pictureCard: some View {
        GlossSectionLabel("Picture")
        GlossCard {
            EnhanceRow(app: app) { fillScreen = GuestScreenSettings.virtualScreen(bundleID: app.info.bundleIdentifier) }
            GlossRule()
            NavigationLink(value: LibraryRoute.look(app)) {
                GlossLinkLabel(title: "Sharper and looks", systemImage: "wand.and.stars", detail: lookDetail)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-look")
            GlossRule()
            GlossToggleRow(title: "Fill the screen",
                           hint: "Gives the game a taller screen, shaped like this iPhone. A few games show a black strip instead; turn it off for those.",
                           isOn: fillSwitch)
            GlossRule()
            GlossToggleRow(title: "Old phone look",
                           hint: "Plays the game inside the picture of an early phone, with its fine pixels and a round button that pauses. The game then keeps its own screen shape.",
                           isOn: $oldPhone)
            GlossRule()
            GlossToggleRow(title: "Higher resolution",
                           hint: "Draws 3D games as sharp as this screen. Uses more battery.",
                           isOn: $higherResolution)
                // By hand it is always all of it; "Enhance for me" may choose less.
                .onChange(of: higherResolution) { _, isOn in if !isOn { UserDefaults.standard.removeObject(forKey: PlaySettings.key(.scale, app.info.bundleIdentifier)) } }
            GlossRule()
            GlossToggleRow(title: "Unlock frame rate",
                           hint: "Experimental. Lets a 30 fps game run at 60. Some games then play too fast.",
                           isOn: $unlockFrameRate)
        }
    }

    /// Only the player's own finger writes it: "Enhance for me" and its "Undo" have done so already when they move the switch.
    private var fillSwitch: Binding<Bool> {
        Binding(get: { fillScreen }, set: { isOn in
            fillScreen = isOn
            GuestScreenSettings.setVirtualScreen(isOn, bundleID: app.info.bundleIdentifier)
            // Switching it back on is a new try: forget an earlier "Broken" mark.
            if isOn { GuestScreenSettings.setRecord(.unknown, bundleID: app.info.bundleIdentifier) }
        })
    }

    /// "Sharper 2D · Comic"
    private var lookDetail: String {
        let look = PictureLook(rawValue: look) ?? .none
        let chosen = [sharp2D ? "Sharper 2D" : nil, look == .none ? nil : look.title].compactMap { $0 }
        return chosen.isEmpty ? "Crisp edges, old TV, comic and more" : chosen.joined(separator: " · ")
    }

    /// "German" for "de", in the phone's own language.
    private static func languageName(_ tag: String) -> String { Locale.current.localizedString(forIdentifier: tag) ?? tag }

    /// What the game is told about the phone it runs on.
    @ViewBuilder private var worldCard: some View {
        GlossSectionLabel("What the game sees")
        GlossCard {
            NavigationLink(value: LibraryRoute.date(app)) {
                GlossLinkLabel(title: "Game date", systemImage: "calendar",
                               detail: dateDays == 0 ? "Today. Go to Christmas, or back to 2012" : GameDateView.text(dateDays))
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("game-date")
            if languages.count > 1 {
                GlossRule()
                languageRow
            }
            if app.info.hasTabletVersion {
                GlossRule()
                GlossToggleRow(title: "iPad version",
                               hint: "This game was made for iPad too. It starts as on one, with a larger picture and often another layout.",
                               isOn: $tabletVersion)
            }
        }
    }

    private var languageRow: some View {
        HStack(spacing: 12) {
            Image(systemName: "globe").font(.system(size: 16, weight: .semibold)).foregroundStyle(Gloss.link).frame(width: 24)
            Text("Language").font(.old(16, .bold)).foregroundStyle(Gloss.ink)
            Spacer()
            Picker("Language", selection: $language) {
                // What the game gets when nothing was chosen.
                Text(languages.contains("en") ? Self.languageName("en") : "As before").tag("")
                ForEach(languages.filter { $0 != "en" }, id: \.self) { Text(Self.languageName($0)).tag($0) }
            }
            .labelsHidden()
            .tint(Gloss.link)
            .accessibilityIdentifier("game-language")
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 48)
    }

    @ViewBuilder private var controlsCard: some View {
        GlossSectionLabel("Controls and online")
        GlossCard {
            GlossToggleRow(title: "Vibration",
                           hint: "The phone buzzes when the game wants it to, or the controller, if yours can.",
                           isOn: $vibration)
            GlossRule()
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

    @ViewBuilder private var corruptionCard: some View {
        GlossSectionLabel("Corruption mode")
        GlossCard {
            GlossToggleRow(title: "Corrupt this game",
                           hint: "It starts clean, then falls apart piece by piece: models burst into spikes, textures turn to garbage, sounds get stuck. It plays on a copy of your save, so your real one is safe. The game may crash. That's part of the fun.",
                           isOn: $corruptEnabled)
            if corruptEnabled {
                GlossRule()
                VStack(alignment: .leading, spacing: 8) {
                    Text("How bad").font(.old(16, .bold)).foregroundStyle(Gloss.ink)
                    Picker("How bad", selection: $corruptStrength) {
                        Text("A little").tag(1)
                        Text("Wild").tag(2)
                        Text("Total chaos").tag(3)
                    }
                    .pickerStyle(.segmented)
                    .accessibilityIdentifier("corrupt-strength")
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
                GlossRule()
                VStack(alignment: .leading, spacing: 8) {
                    HStack {
                        Text("A new glitch").font(.old(16, .bold)).foregroundStyle(Gloss.ink)
                        Spacer()
                        Text(String(format: "every %.1f s", corruptInterval))
                            .font(.old(14, .semibold))
                            .foregroundStyle(Gloss.link)
                    }
                    Slider(value: $corruptInterval, in: 0.5...30.0, step: 0.5)
                        .tint(Gloss.link)
                        .accessibilityLabel("Seconds between two glitches")
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
                GlossRule()
                GlossToggleRow(title: "Stop at some point",
                               hint: corruptLimit == 0 ? "It goes on until nothing is left to break." : "No new glitches after \(corruptLimit).",
                               isOn: Binding(get: { corruptLimit > 0 }, set: { corruptLimit = $0 ? max(10, corruptLimit) : 0 }))
                if corruptLimit > 0 {
                    GlossRule()
                    Stepper(value: $corruptLimit, in: 1...200, step: 1) {
                        HStack {
                            Text("Most glitches").font(.old(16, .bold)).foregroundStyle(Gloss.ink)
                            Spacer()
                            Text("\(corruptLimit)").font(.old(15, .semibold)).foregroundStyle(Gloss.link)
                        }
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 48)
                }
                GlossRule()
                GlossToggleRow(title: "Models and textures",
                               hint: "Spikes, stretched limbs, garbage pictures, wrong colors.",
                               isOn: $corruptGraphics)
                GlossRule()
                GlossToggleRow(title: "Sounds",
                               hint: "Wrong, stuck, slow or torn. Never louder than usual.",
                               isOn: $corruptAudio)
                GlossRule()
                GlossToggleRow(title: "Numbers in the game",
                               hint: "Places, speeds and sizes that are off. This is what crashes games most.",
                               isOn: $corruptMemory)
                GlossRule()
                VStack(alignment: .leading, spacing: 6) {
                    HStack {
                        Text("Code").font(.old(16, .bold)).foregroundStyle(Gloss.ink)
                        Spacer()
                        TextField("New each time", text: $corruptCode)
                            .multilineTextAlignment(.trailing)
                            .textInputAutocapitalization(.characters)
                            .autocorrectionDisabled()
                            .font(.old(15, .semibold))
                            .accessibilityIdentifier("corrupt-code")
                    }
                    Text(corruptCode.isEmpty || PlaySettings.corruptSeed(corruptCode) != nil
                         ? "Type a friend's code to get the same glitches. You find yours in the game's controls."
                         : "A code has six characters, 0 to 9 and A to F. Until it does, the glitches are new each time.")
                        .font(.old(13)).foregroundStyle(Gloss.inkSoft)
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
            }
        }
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
        let save = model.save
        model.perform("Resetting…", done: backingUp ? "Backed up and reset" : "Game reset") {
            if backingUp { try SaveBackup.create(of: save, label: "Before reset") }
            try save.startOver()
        }
    }
}

/// "Fix a problem": what to try, in order, when a game looks wrong, stops or won't start.
private struct GameFixCard: View {
    let app: InstalledApp
    @Binding var fastLaunchCache: Bool
    @Binding var softwareRenderer: Bool
    @Binding var gles1Emulate: Bool
    @Binding var androidSystem: String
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
            if app.info.isAndroid && !softwareRenderer {
                GlossToggleRow(title: "OpenGL ES 1 compatibility",
                               hint: "Use shaders for older games with blank walls or models. Takes effect on the next launch.",
                               isOn: $gles1Emulate)
                GlossRule()
            }
            if app.info.isAndroid && AndroidPhone.isIncluded {
                VStack(alignment: .leading, spacing: 8) {
                    Text("Runs on").font(.old(16, .bold)).foregroundStyle(Gloss.ink)
                    Picker("Runs on", selection: $androidSystem) {
                        Text("Automatic").tag(PlaySettings.AndroidSystem.automatic.rawValue)
                        Text("HydrogenVM").tag(PlaySettings.AndroidSystem.engine.rawValue)
                        Text("Android").tag(PlaySettings.AndroidSystem.android.rawValue)
                    }
                    .pickerStyle(.segmented)
                    .accessibilityIdentifier("android-system")
                    Text("Android\u{2019}s own system starts some games that HydrogenVM\u{2019}s doesn\u{2019}t, but takes longer. Automatic tries it after a start that failed. Your save stays the same.")
                        .font(.old(13)).foregroundStyle(Gloss.inkSoft)
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
                GlossRule()
            }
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

private struct SaveTimeline: View {
    let app: InstalledApp
    @State private var checkpoints: [SaveBackup] = []
    @State private var name = ""
    @State private var busy = false
    @State private var status = ""
    @State private var current = ""
    @State private var players: [PlayerSave] = []

    var body: some View {
        List {
            Section {
                Text("Playing as " + current)
                Button("Save checkpoint") { update(nil) }
                TextField("New branch name", text: $name)
                Button("Create sandbox from current save", systemImage: "square.on.square") { sandbox() }
                    .disabled(name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                if !status.isEmpty { Text(status) }
            } footer: {
                Text("Branching switches to a new save at that checkpoint. Your original stays available in Players. Checkpoints include saved progress only.")
            }
            Section {
                ForEach(players) { player in
                    Button {
                        do { try app.saves.choose(player); status = ""; reload() }
                        catch { status = error.localizedDescription }
                    } label: {
                        Label(player.name, systemImage: player.name == current ? "checkmark.circle.fill" : "circle")
                    }
                }
            } header: { Text("Save branches") } footer: {
                Text("Sandbox copies your saved files. Mods and game settings are shared. Games with active mods use their own save.")
            }
            Section("Saved progress") {
                ForEach(checkpoints) { point in
                    VStack(alignment: .leading) {
                        CheckpointImage(url: point.picture)
                        Text(point.name).bold()
                        Text(point.created.formatted()).font(.caption)
                        Button("Start branch here") { update(point) }
                            .disabled(name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                    }
                }
            }
        }.disabled(busy).navigationTitle("Time Machine").task { reload() }
    }

    private func reload() {
        let active = app.saves.current
        players = app.saves.all
        current = active.name
        checkpoints = SaveBackup.all(of: active.save)
    }
    private func sandbox() {
        let saves = app.saves, label = name
        busy = true
        Task {
            defer { busy = false }
            do {
                let copy = try await Task.detached(priority: .userInitiated) {
                    try saves.add(label, copyOf: saves.current.save)
                }.value
                name = ""
                status = "Playing a copy · " + copy.name
                reload()
            } catch { status = error.localizedDescription }
        }
    }
    private func update(_ point: SaveBackup?) {
        guard !busy else { return }
        busy = true
        let saves = app.saves, label = name
        Task {
            do {
                try await Task.detached(priority: .userInitiated) {
                    if let point { _ = try saves.branch(label, at: point) }
                    else { _ = try SaveBackup.create(of: saves.current.save, label: "Checkpoint") }
                }.value
                status = point == nil ? "Checkpoint saved" : "Switched to " + label
                name = ""
                reload()
            } catch { status = error.localizedDescription }
            busy = false
        }
    }
}

struct GameProfilePage: View {
    let app: InstalledApp
    @State private var facts: [String] = []
    @State private var checks: [String] = []
    @State private var scanning = true

    var body: some View {
        List {
            Section("Game DNA") {
                LabeledContent("Version", value: app.info.version)
                LabeledContent("Engine", value: app.info.engine.isEmpty ? "Unknown" : app.info.engine)
                if scanning { ProgressView("Reading game data") }
                ForEach(facts, id: \.self) { Text($0) }
            }
            Section("Compatibility Doctor") {
                if !app.info.runnable { Text("Startup unavailable. Check this game’s architecture and package in Fix a problem.") }
                if let pack = ImprovementPackStore.active?.games[app.info.bundleIdentifier] {
                    Text("Matching improvement pack · " + pack.summary.joined(separator: ", "))
                }
                ForEach(checks, id: \.self) { Text($0) }
            }
        }.navigationTitle("Game DNA").task {
            let folder = CrashReport.directory, game = app
            let result = await Task.detached(priority: .utility) {
                Self.scan(game, folder: folder)
            }.value
            facts = result.0
            checks = result.1
            scanning = false
        }
    }

    nonisolated private static func scan(_ app: InstalledApp, folder: URL) -> ([String], [String]) {
        let id = app.info.bundleIdentifier
        let museum = GameMuseum.look(in: app.bundleDir, with: .engine)
        defer { HVMFinder.forget() }
        let rules = GameRules.read(app.bundleDir)
        let live = PlayRuleStore().book(id).rules
        var facts = ["\(museum.all(.picture).count) pictures · \(museum.all(.figure).count) sprites",
                     "\(museum.all(.song).count) songs · \(museum.all(.sound).count) sounds",
                     "\(rules.items.count) editable records · \(live.count) traced rules"]
        facts += rules.kinds.map { "Tweak · " + $0.rawValue.capitalized }
        facts += live.prefix(10).map { "Trace #\($0.id) · " + $0.name }
        facts.append(live.isEmpty ? "Game Bridge · trace a value to send events" : "Game Bridge · value events available")
        var notes: [String] = [], reports: [String: Int] = [:]
        if museum.unread > 0 { notes.append("\(museum.unread) unread resources. Try Catch pictures during play.") }
        let urls = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.fileSizeKey])) ?? []
        for file in urls.filter({ $0.pathExtension == "json" }).sorted(by: { $0.lastPathComponent > $1.lastPathComponent }).prefix(100) {
            guard let size = try? file.resourceValues(forKeys: [.fileSizeKey]).fileSize, size < 8 << 20,
                  let data = try? Data(contentsOf: file),
                  let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
                  json["bundleId"] as? String == id, let signature = json["signature"] as? String else { continue }
            reports[signature, default: 0] += 1
            let summary = ((json["summary"] as? String ?? "") + " " + (json["exceptionKind"] as? String ?? "")).lowercased()
            if summary.contains("render") || summary.contains("shader") { notes.append("Rendering error recorded. Try the software renderer.") }
            if summary.contains("missing") || summary.contains("not found") { notes.append("Missing resource reported. Check the installation against the original package.") }
            if summary.contains("memory") { notes.append("Memory pressure reported. Try disabling higher resolution.") }
        }
        for signature in reports.keys.sorted() {
            notes.append("\(reports[signature] ?? 0) report(s) · \(signature)")
        }
        if reports.isEmpty { notes.append("No matching crashes in the last 100 local reports.") }
        return (facts, Array(Set(notes)).sorted())
    }
}

private struct CheckpointImage: View {
    let url: URL
    @State private var image: UIImage?
    var body: some View {
        Group {
            if let image { Image(uiImage: image).resizable().scaledToFit().frame(maxHeight: 150).clipShape(.rect(cornerRadius: 8)) }
            else { Color.clear.frame(height: 1) }
        }.task(id: url) {
            let path = url.path
            image = await Task.detached(priority: .utility) {
                AppIcon.decode(path)?.preparingThumbnail(of: CGSize(width: 480, height: 300))
            }.value
        }
    }
}

struct CompatibilityLibrary: View {
    @State private var search = ""
    @State private var history = PlayDiary()
    var body: some View {
        List {
            Section {
                ForEach(LibraryStore.shared.apps.filter { search.isEmpty || $0.title.localizedCaseInsensitiveContains(search) }) { game in
                    let id = game.info.bundleIdentifier
                    NavigationLink {
                        GameProfilePage(app: game)
                    } label: {
                        HStack {
                            AppIcon(path: game.info.iconPath)
                            VStack(alignment: .leading) {
                                Text(game.title).bold()
                                Text((game.info.isAndroid ? "Android" : "iOS") + " · " + game.info.version)
                                Text(!game.info.runnable ? "Launch unavailable" : history.seconds(of: id) > 0 ? "Played on this device" : "No recorded play")
                                if ImprovementPackStore.active?.games[id] != nil { Label("Pack available", systemImage: "shippingbox") }
                            }.font(.subheadline)
                        }
                    }
                }
            } footer: {
                Text("Open a game to check its resources and local crash reports. Play history can include unfinished or interrupted sessions.")
            }
        }.navigationTitle("Compatibility Library").searchable(text: $search)
        .task { history = await Task.detached(priority: .utility) { DiaryFile.usual.read() }.value }
    }
}
