import SwiftUI
import UIKit
import UniformTypeIdentifiers

/// The screens one tap away from the library.
enum LibraryRoute: Hashable {
    case game(InstalledApp)
    case files(InstalledApp, GameSave)
    case moddedFiles(InstalledApp)
    case mods(InstalledApp)
    case players(InstalledApp)
    case date(InstalledApp)
    case look(InstalledApp)
    case trophies(InstalledApp)
    case museum(InstalledApp)
    case remix(InstalledApp)
    case saveEditor(InstalledApp)
    case tweaks(InstalledApp)
    case diary
}

/// Which games the library shows. Offered only when both kinds are installed.
enum LibraryFilter: String, CaseIterable, Identifiable {
    case iphone = "iPhone", android = "Android"
    var id: String { rawValue }

    func usesAndroidHome(layout: String, games: [InstalledApp], forceClassic: Bool) -> Bool {
        if layout == "android" { return true }
        guard layout == "icons", games.contains(where: { $0.info.isAndroid }) else { return false }
        return games.contains(where: { !$0.info.isAndroid }) ? self == .android : !forceClassic
    }

    func includes(_ app: InstalledApp) -> Bool {
        switch self {
        case .iphone: !app.info.isAndroid
        case .android: app.info.isAndroid
        }
    }
}

/// The installed games: tap one for its page, hold it for a menu, or start one from the shelf of
/// recently played games. The settings for all games are in the Settings tab.
struct LibraryView: View {
    @Environment(DeviceDesk.self) private var desk
    let openSettings: () -> Void
    private var androidStyle: Bool {
        filter.usesAndroidHome(layout: layout, games: store.apps, forceClassic: forceClassic)
    }
    @AppStorage("library.forceClassic") private var forceClassic = false
    private var onHome: Bool { (layout == "icons" || androidStyle) && path.isEmpty }

    @State private var store = LibraryStore.shared
    /// A `hydrogenvm://run/<id>` link (Home Screen icon) waiting to be opened.
    @State private var router = LaunchRouter.shared
    @State private var path = NavigationPath()
    @State private var running: InstalledApp?
    @State private var nextBundle: String?
    @State private var goHome = false
    @State private var inAndroid = false
    @AppStorage(AndroidPhone.tabKey) private var tabBoots = true
    /// The game was opened from Android's own home screen, which comes back when it ends.
    @State private var backToAndroid = false
    @State private var detailedRecording = false
    @State private var pickingFile = false
    @State private var query = ""
    @AppStorage("library.filter") private var filter = LibraryFilter.iphone
    @AppStorage(LibrarySettings.keepGoingKey) private var keepGoing = false
    /// "icons": the Home-screen grid (default); "list": one row per game.
    @AppStorage(LibrarySettings.layoutKey) private var layout = "icons"
    /// Bundle ids of the games played last, newest first (RecentlyPlayed).
    @AppStorage(RecentlyPlayed.key) private var recentRaw = ""
    @AppStorage(WhatsNew.seenKey) private var whatsNewSeen = ""
    @State private var showingWhatsNew = false
    @State private var dates = SaveDates()
    @AppStorage(Wallpaper.key) private var wallpaper = Wallpaper.ocean.rawValue

    // One property per part: a single long body is too much for the Swift type checker.
    var body: some View {
        NavigationStack(path: $path) {
            screen
                .backName()
                .navigationTitle("HydrogenVM")
                .navigationBarTitleDisplayMode(.inline)
                .toolbar(onHome ? .hidden : .automatic, for: .navigationBar)
                .toolbar(onHome || androidStyle ? .hidden : .automatic, for: .tabBar)
                .navigationDestination(for: LibraryRoute.self, destination: destination)
                .toolbar {
                    ToolbarItem(placement: .topBarLeading) {
                        Button("Play diary", systemImage: "chart.bar.fill") { path.append(LibraryRoute.diary) }
                            .labelStyle(.iconOnly).barButton()
                            .accessibilityIdentifier("library-diary")
                    }
                    ToolbarItem(placement: .topBarTrailing) {
                        Button("Import", systemImage: "plus") { pickingFile = true }
                            .labelStyle(.iconOnly).barButton()
                    }
                }
        }
        .fileImporter(isPresented: $pickingFile, allowedContentTypes: LibraryStore.importContentTypes,
                      allowsMultipleSelection: true) { result in
            if case .success(let urls) = result { urls.forEach { store.importIPA(at: $0) } }
        }
        .onOpenURL { url in
            if LibraryStore.importExtensions.contains(url.pathExtension.lowercased()) { store.importIPA(at: url) }
        }
        .alert("Import failed", isPresented: Binding(get: { store.lastError != nil }, set: { if !$0 { store.lastError = nil } })) {
            Button("OK") { store.lastError = nil }
        } message: { Text(store.lastError ?? "") }
        // While a game is running its full-screen cover hides this view, so the message is
        // shown from the cover instead (see `.fullScreenCover` below).
        .alert("Can't open that game", isPresented: Binding(get: { router.message != nil && running == nil }, set: { if !$0 { router.message = nil } })) {
            Button("OK") { router.message = nil }
        } message: { Text(router.message ?? "") }
        .fullScreenCover(item: $running, onDismiss: gameLeft) { app in
            let recent = RecentlyPlayed.apps(recentRaw, from: platformApps).filter { $0.info.runnable && $0.id != app.id }
            RunView(app: app, keepGoing: keepGoing, detailedRecording: detailedRecording,
                    recentTitles: recent.map(\.title), leaveFor: { index in
                        goHome = true
                        if let index, recent.indices.contains(index) { nextBundle = recent[index].info.bundleIdentifier }
                    }, android: !backToAndroid ? nil : AndroidVisit(games: androidGames) { game in
                        nextBundle = game?.info.bundleIdentifier
                        backToAndroid = game != nil
                        goHome = true
                    })
                .alert("Can't open that game", isPresented: Binding(get: { router.message != nil }, set: { if !$0 { router.message = nil } })) {
                    Button("OK") { router.message = nil }
                } message: { Text(router.message ?? "") }
        }
        .fullScreenCover(isPresented: $inAndroid, onDismiss: androidLeft) {
            AndroidPhoneView(games: androidGames) { game in
                nextBundle = game?.info.bundleIdentifier
                backToAndroid = game != nil
                inAndroid = false
            }
        }
        .onChange(of: desk.boots) { if running == nil { inAndroid = true } }
        .onChange(of: onHome, initial: true) { _, isFront in desk.onHome = isFront }
        .onChange(of: desk.wentHome) { path = NavigationPath() }
        .onChange(of: router.pending) { _, _ in openPendingLink() }
        .onChange(of: layout) {
            query = ""; folder = nil; homePage = 0; arranging = false
            if layout == "icons" { forceClassic = true; filter = .iphone }
            if layout == "android" { filter = .android }
        }
        .onChange(of: running) { _, app in
            if let app { recentRaw = RecentlyPlayed.noted(app.info.bundleIdentifier, in: recentRaw) }
        }
        .sheet(isPresented: $showingWhatsNew, onDismiss: openPendingLink) { WhatsNewSheet() }
        .task {
            if UserDefaults.standard.string(forKey: "library.filter") == "All" {
                filter = androidStyle ? .android : .iphone
            }
            openPendingLink()
            await offerWhatsNew()
        }
        .task { await runAutomation() }
        .task(id: store.savesChanged) { await dates.look(at: store.apps) }
        .onChange(of: store.apps) { previous, apps in
            Task { await dates.look(at: apps) }
            let old = Set(previous.map(\.id))
            if apps.count > previous.count { desk.notify("Added to library · " + String(apps.count - previous.count), rings: true) }
            if let game = apps.first(where: { !old.contains($0.id) && ImprovementPackStore.active?.games[$0.info.bundleIdentifier] != nil }) {
                matchNotice = game.title + " has a matching improvement pack. Review it in Game DNA."
            }
        }
    }

    /// What it saved shows on every page, and the backup that was made when it started can go to the folder.
    private func gameLeft() {
        detailedRecording = false
        store.savesChanged += 1
        BackupFolder.shared.run()
        if goHome {
            goHome = false
            path = NavigationPath()
            if playNext() { return }
        }
        if backToAndroid { inAndroid = true }
    }

    private func playNext() -> Bool {
        let bundle = nextBundle
        nextBundle = nil
        guard let bundle, let game = store.apps.first(where: { $0.info.bundleIdentifier == bundle && $0.info.runnable }) else { return false }
        play(game)
        return true
    }

    private var androidGames: [InstalledApp] { store.apps.filter { $0.info.isAndroid && $0.info.runnable } }

    /// "Android" next to "iPhone" opens Android itself. Behind it wait the same games with their pages, for who leaves it.
    private func openAndroidTab() {
        if tabBoots, AndroidPhone.isIncluded, running == nil { inAndroid = true }
    }

    private func androidLeft() {
        if router.pending != nil { backToAndroid = false; nextBundle = nil; openPendingLink() }
        else if !playNext() { backToAndroid = false }
    }

    /// Once after an update, unless a game is about to open: then it waits for the next start.
    private func offerWhatsNew() async {
        // A Home Screen icon's link arrives a moment after the app has started.
        try? await Task.sleep(for: .seconds(1))
        guard running == nil, !pickingFile, router.pending == nil, router.message == nil, !RunModel.automation,
              ProcessInfo.processInfo.environment["HVM_TEST_ALL_GAMES"] == nil else { return }
        showingWhatsNew = WhatsNew.shouldShow(seen: whatsNewSeen, hasGames: !store.apps.isEmpty)
        whatsNewSeen = WhatsNew.all.first?.id ?? ""
    }

    @ViewBuilder private var screen: some View {
        if router.pending != nil {
            // A Home Screen link is opening a game: stay black, never flash the library.
            Color.black.ignoresSafeArea()
        } else if layout == "list" && store.apps.isEmpty && store.importing.isEmpty {
            emptyLibrary
        } else {
            Group {
                if androidStyle {
                    VStack(spacing: 0) {
                        importBanner
                        AndroidHome(games: ordered, library: platformApps, mixed: hasBothKinds,
                                    recent: RecentlyPlayed.apps(recentRaw, from: platformApps),
                                    play: play, details: { path.append(LibraryRoute.game($0)) },
                                    forget: { game in
                                        recentRaw = recentRaw.split(separator: "\n").filter { $0 != game.info.bundleIdentifier }.joined(separator: "\n")
                                    },
                                    add: { pickingFile = true }, diary: { path.append(LibraryRoute.diary) },
                                    settings: openSettings, boot: bootAndroid, switchHome: {
                                        layout = "icons"
                                        filter = .iphone
                                        forceClassic = true
                                    })
                    }
                } else if layout == "icons" { iconGrid } else { gameList.glossSearch($query, "Find a game") }
            }
            .autocorrectionDisabled()
            .refreshable { store.refresh() }
        }
    }

    private var bootAndroid: (() -> Void)? {
        guard AndroidPhone.isIncluded else { return nil }
        return { desk.bootAndroid() }
    }

    private func destination(_ route: LibraryRoute) -> some View {
        page(route).toolbar(androidStyle ? .hidden : .automatic, for: .tabBar)
    }

    @ViewBuilder private func page(_ route: LibraryRoute) -> some View {
        switch route {
        case .game(let opened):
            // A reinstall replaces the game's entry; show the current one.
            let app = store.apps.first { $0.id == opened.id } ?? opened
            GameDetailView(app: app) {
                play(app)
            } record: {
                detailedRecording = true
                play(app)
            } reinstall: { url in
                store.importIPA(at: url)
            } delete: {
                path = NavigationPath()
                store.delete(app)
            }
            .modifier(GameZoom(active: !reduceMotion && layout == "icons" && !androidStyle && homePage != -1, id: app.id, space: launch))
        case .files(let app, let save):
            GameFilesView(app: app, save: save)
        case .moddedFiles(let app):
            ModdedFilesView(app: app)
        case .mods(let app):
            ModsView(app: app)
        case .players(let app):
            WhoPlaysView(app: app)
        case .date(let app):
            GameDateView(app: app)
        case .look(let app):
            GameLookView(app: app)
        case .trophies(let app):
            TrophiesView(app: app)
        case .museum(let app):
            MuseumView(app: app)
        case .remix(let app):
            MuseumView(app: app, remixes: true)
        case .saveEditor(let app):
            SaveEditorPage(app: app)
        case .tweaks(let app):
            TweaksPage(app: app)
        case .diary:
            PlayDiaryView()
        }
    }

    private func play(_ app: InstalledApp) {
        if app.info.runnable { running = app } else { path.append(LibraryRoute.game(app)) }
    }

    // MARK: The games

    private var hasBothKinds: Bool {
        store.apps.contains { $0.info.isAndroid } && store.apps.contains { !$0.info.isAndroid }
    }

    // With one platform installed keep it reachable in either visual theme.
    private var platformApps: [InstalledApp] {
        guard hasBothKinds else { return store.apps }
        let platform: LibraryFilter = androidStyle ? .android : filter
        return store.apps.filter(platform.includes)
    }

    private var shownApps: [InstalledApp] {
        let text = query.trimmingCharacters(in: .whitespacesAndNewlines)
        if !text.isEmpty { return platformApps.filter { $0.title.localizedCaseInsensitiveContains(text) } }
        return platformApps
    }

    private var emptyLibrary: some View {
        ZStack {
            GroundView()
            ContentUnavailableView {
                Label("No games yet", systemImage: "shippingbox")
            } description: {
                Text("Import a decrypted 32-bit .ipa (iOS 3–10), or an Android .apk with 32-bit ARM code and its .obb files. You can also drop them into HydrogenVM's folder in the Files app.")
            } actions: {
                Button("Import a game") { pickingFile = true }
                    .buttonStyle(GlossButtonStyle(kind: .blue, height: 44))
                    .frame(maxWidth: 220)
            }
            .foregroundStyle(Gloss.ink)
        }
    }

    private func row(_ app: InstalledApp, tile: Bool, size: CGFloat = 60) -> some View {
        LibraryAppRow(app: app, tile: tile, iconSize: size, isNew: dates.isNew(app) && !recentRaw.split(separator: "\n").contains { $0 == app.info.bundleIdentifier }, saved: SaveCatalog.savedText(dates.last[app.id])) {
            play(app)
        } open: {
            if tile && arranging { folderName = folders[app.info.bundleIdentifier] ?? ""; filing = app }
            else { withAnimation(reduceMotion ? nil : .easeInOut(duration: 0.3)) { path.append(LibraryRoute.game(app)) } }
        } files: {
            path.append(LibraryRoute.files(app, app.save))
        } rearrange: {
            arranging = true
        } organize: {
            folderName = folders[app.info.bundleIdentifier] ?? ""
            filing = app
        } delete: {
            store.delete(app)
        }
    }

    @ViewBuilder private var importBanner: some View {
        if let matchNotice { Button(matchNotice + "  ×") { self.matchNotice = nil }.font(.caption).padding(6).background(.regularMaterial, in: Capsule()) }
        if !store.importItems.isEmpty {
            ImportProgressBanner(items: store.importItems)
        }
    }

    @ViewBuilder private var filterPicker: some View {
        if hasBothKinds && query.isEmpty {
            Picker("Show", selection: Binding(get: { filter }, set: { filter = $0; if $0 == .android { openAndroidTab() } })) {
                ForEach(LibraryFilter.allCases) { Text($0.rawValue).tag($0) }
            }
            .pickerStyle(.segmented)
        }
    }

    private var gamesHeader: some View {
        HStack(alignment: .firstTextBaseline) {
            Text(query.isEmpty ? "Your games" : "Found")
                .font(.old(13, .semibold))
                .foregroundStyle(Gloss.groundInk)
                .accessibilityAddTraits(.isHeader)
            Spacer()
            Text("\(shownApps.count) game\(shownApps.count == 1 ? "" : "s")")
                .font(.old(12)).foregroundStyle(Gloss.inkSoft)
        }
        .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
        .textCase(nil)
    }

    private var gameList: some View {
        List {
            if !store.importItems.isEmpty || matchNotice != nil {
                importBanner.listRowBackground(Color.clear).listRowInsets(EdgeInsets())
            }
            if hasBothKinds && query.isEmpty {
                filterPicker
                    .listRowBackground(Color.clear)
                    .listRowInsets(EdgeInsets(top: 4, leading: 4, bottom: 4, trailing: 4))
            }
            if AndroidPhone.isIncluded, query.isEmpty, !androidGames.isEmpty, filter == .android || !hasBothKinds {
                GlossSection {
                    Button("Boot into Android", systemImage: "power") { inAndroid = true }.accessibilityIdentifier("library-boot-android")
                }.listRowBackground(GlossRow())
            }
            GlossSection {
                ForEach(shownApps) { app in row(app, tile: false).listRowBackground(Gloss.card) }
            } header: {
                gamesHeader
            }
        }
        .listStyle(.insetGrouped)
        .glossList()
        .overlay { noMatch }
    }

    @AppStorage("library.homeOrder") private var orderData = Data()
    @AppStorage("library.homeFolders") private var foldersData = Data()
    @State private var folder: String?
    @State private var filing: InstalledApp?
    @State private var folderName = ""
    @State private var matchNotice: String?
    private var folders: [String: String] { (try? JSONDecoder().decode([String: String].self, from: foldersData)) ?? [:] }
    private var ordered: [InstalledApp] {
        let order = (try? JSONDecoder().decode([String].self, from: orderData)) ?? []
        let ranks = Dictionary(order.enumerated().map { ($0.element, $0.offset) }, uniquingKeysWith: min)
        return shownApps.sorted { (ranks[$0.info.bundleIdentifier] ?? Int.max) < (ranks[$1.info.bundleIdentifier] ?? Int.max) }
    }
    private func move(_ ids: [String], before target: InstalledApp) -> Bool {
        var order = ordered.map(\.info.bundleIdentifier)
        guard let id = ids.first, let from = order.firstIndex(of: id), let to = order.firstIndex(of: target.info.bundleIdentifier), from != to else { return false }
        order.remove(at: from)
        order.insert(id, at: to)
        let visible = Set(order)
        order += store.apps.map(\.info.bundleIdentifier).filter { !visible.contains($0) }
        withAnimation(reduceMotion ? nil : .spring(duration: 0.32)) {
            orderData = (try? JSONEncoder().encode(order)) ?? orderData
        }
        return true
    }
    private func fileGame(_ game: InstalledApp, in name: String) {
        var map = folders
        let value = name.trimmingCharacters(in: .whitespacesAndNewlines)
        map[game.info.bundleIdentifier] = value.isEmpty ? nil : String(value.prefix(40))
        foldersData = (try? JSONEncoder().encode(map)) ?? foldersData
        folder = nil
        filing = nil
        homePage = 0
    }
    private var homeApps: [InstalledApp] {
        let map = folders
        var seen = Set<String>()
        return ordered.filter { game in
            if !query.isEmpty { return true }
            let name = map[game.info.bundleIdentifier]
            if let folder { return name == folder }
            if let name { return seen.insert(name).inserted }
            return true
        }
    }
    @ViewBuilder private func homeIcon(_ game: InstalledApp, size: CGFloat) -> some View {
        if let name = folders[game.info.bundleIdentifier], folder == nil, query.isEmpty {
            Button {
                withAnimation(reduceMotion ? nil : .spring(duration: 0.3)) { folder = name; homePage = 0 }
            } label: {
                VStack(spacing: 5) {
                    folderFace(name, size: size)
                    IconName(text: name)
                }.frame(maxWidth: .infinity).contentShape(.rect)
            }
        } else {
            row(game, tile: true, size: size)
        }
    }

    private func folderFace(_ name: String, size: CGFloat) -> some View {
        let map = folders
        let members = ordered.lazy.filter { map[$0.info.bundleIdentifier] == name }.prefix(9)
        let cell = size * 0.235
        let box = RoundedRectangle(cornerRadius: size * 0.21)
        return LazyVGrid(columns: Array(repeating: GridItem(.fixed(cell), spacing: size * 0.045), count: 3), spacing: size * 0.045) {
            ForEach(Array(members)) { member in
                GlossIcon(path: member.info.iconPath, title: member.title, size: cell)
            }
        }
        .padding(.top, size * 0.10)
        .frame(width: size, height: size, alignment: .top)
        .background { GroundView(.leather).clipShape(box) }
        .overlay { box.strokeBorder(.white.opacity(0.65), lineWidth: 2) }
        .shadow(color: .black.opacity(0.6), radius: 2, y: 2)
        .accessibilityHidden(true)
    }

    @State private var homePage = 0
    @State private var arranging = false
    @AppStorage("library.classicEra") private var era = 6
    @Namespace private var launch
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    /// The Home screen of iOS 6: games on pages of twenty, the built-in apps on the last one, the search to the left of the
    /// first, and the dock.
    private var iconGrid: some View {
        let pages = HomePages.split(homeApps, rows: era == 6 ? 5 : 4)
        let recent = RecentlyPlayed.apps(recentRaw, from: platformApps.filter { $0.info.runnable })
        // A folder's games are all there is while it is open.
        let count = folder == nil ? pages.count + 1 : max(1, pages.count)
        return VStack(spacing: 0) {
            importBanner
            if let folder {
                HStack {
                    Text(folder).font(.old(17, .bold)).foregroundStyle(.white).shadow(color: .black.opacity(0.7), radius: 0, y: -1)
                    Spacer()
                    Button("Close") { withAnimation(reduceMotion ? nil : .easeInOut) { self.folder = nil; homePage = 0 } }.barButton()
                }
                .padding(.horizontal, 12).background { GroundView(.leather).ignoresSafeArea(edges: .horizontal) }
                .overlay(alignment: .bottom) { Rectangle().fill(.white.opacity(0.35)).frame(height: 1) }
            }
            TabView(selection: $homePage) {
                HomeSpotlight(library: platformApps, settings: openSettings).tag(-1)
                ForEach(0..<count, id: \.self) { index in
                    Group { if index < pages.count { homeGrid(pages[index]) } else { builtInApps } }.tag(index)
                }
            }
            .tabViewStyle(.page(indexDisplayMode: .never))
            if arranging {
                Button("Done") { arranging = false }.barButton(.done).frame(height: 38)
            } else {
                pageDots(pages, count: count)
            }
            HomeDock(recent: recent, play: play, add: { pickingFile = true },
                     diary: { path.append(LibraryRoute.diary) }, settings: openSettings, music: { desk.open(.music) })
        }
        .alert("Move to folder", isPresented: Binding(get: { filing != nil }, set: { if !$0 { filing = nil } })) {
            TextField("New or existing folder", text: $folderName)
            Button("Move") { if let filing { fileGame(filing, in: folderName) } }
            Button("Move to Home") { if let filing { fileGame(filing, in: "") } }
            Button("Cancel", role: .cancel) {}
        }
        .onChange(of: count) { _, count in homePage = HomePages.valid(homePage, count: count) }
        .onChange(of: filter) { arranging = false; folder = nil; homePage = 0; query = "" }
        .background { Group { if era == 3 { Color.black } else { WallpaperView(name: wallpaper) } }.ignoresSafeArea() }
    }

    /// A small glass for the search, and a dot for each page.
    private func pageDots(_ pages: [ArraySlice<InstalledApp>], count: Int) -> some View {
        HStack(spacing: 0) {
            Button { withAnimation(reduceMotion ? nil : .easeInOut) { homePage = homePage == -1 ? 0 : -1 } } label: {
                Image(systemName: "magnifyingglass").font(.system(size: 9, weight: .heavy)).foregroundStyle(.white.opacity(homePage == -1 ? 1 : 0.45))
                    .frame(width: 22, height: 38).contentShape(.rect)
            }
            .accessibilityLabel(homePage == -1 ? "Close search" : "Find a game")
            ForEach(0..<count, id: \.self) { index in
                Button { withAnimation(reduceMotion ? nil : .easeInOut) { homePage = index } } label: {
                    Circle().fill(.white.opacity(homePage == index ? 1 : 0.35)).frame(width: 6, height: 6)
                        .frame(width: count > 12 ? 12 : 17, height: 38).contentShape(.rect)
                }
                .dropDestination(for: String.self) { ids, _ in
                    guard index < pages.count, let first = pages[index].first, move(ids, before: first) else { return false }
                    homePage = index
                    return true
                }
                .accessibilityLabel("Page \(index + 1) of \(count)")
                .accessibilityAddTraits(homePage == index ? .isSelected : [])
            }
        }.frame(maxWidth: .infinity).buttonStyle(.plain)
    }

    private func iconSize(_ place: CGSize) -> (row: CGFloat, icon: CGFloat) {
        let row = max(58, (place.height - 14) / CGFloat(era == 6 ? 5 : 4))
        return (row, max(34, min(64, row - 25, place.width * 0.17)))
    }

    private func homeGrid(_ games: ArraySlice<InstalledApp>) -> some View {
        GeometryReader { geometry in
            let (height, size) = iconSize(geometry.size)
            ScrollView {
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: HomePages.columns), spacing: 0) {
                    ForEach(games) { app in
                        homeIcon(app, size: size).frame(height: height)
                            .modifier(RearrangeMotion(active: arranging))
                            .matchedTransitionSource(id: app.id, in: launch)
                            .draggable(app.info.bundleIdentifier)
                            .dropDestination(for: String.self) { ids, _ in move(ids, before: app) }
                    }
                }
                .padding(.horizontal, 8).padding(.top, 14)
            }
            .scrollBounceBehavior(.always)
        }
    }

    /// The last page: what every phone came with, and what is only here.
    private var builtInApps: some View {
        GeometryReader { geometry in
            let (height, size) = iconSize(geometry.size)
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: HomePages.columns), spacing: 0) {
                ForEach(DeskApp.allCases) { app in
                    Button { if app == .settings { openSettings() } else { desk.open(app) } } label: { DeskIcon(app: app, size: size) }
                        .frame(height: height).accessibilityIdentifier("desk-" + app.id)
                }
                shortcut("Play Diary", .diary, size) { path.append(LibraryRoute.diary) }.frame(height: height)
                if hasBothKinds { shortcut("Android", .robot, size) { filter = .android; forceClassic = false; openAndroidTab() }.frame(height: height) }
            }
            .padding(.horizontal, 8).padding(.top, 14)
        }.buttonStyle(.plain)
    }
    private func shortcut(_ name: String, _ kind: ShortcutArt.Kind, _ size: CGFloat, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 5) { ShortcutArt(kind: kind, size: size); IconName(text: name) }.frame(maxWidth: .infinity).contentShape(.rect)
        }.accessibilityLabel(name)
    }

    @ViewBuilder private var noMatch: some View {
        if shownApps.isEmpty && !query.isEmpty { ContentUnavailableView.search(text: query) }
    }

    // MARK: Links and automation

    /// Hooks for the automated phone tests; nothing happens without their environment variables.
    private func runAutomation() async {
        // Headless Test All Games CI hook
        if ProcessInfo.processInfo.environment["HVM_TEST_ALL_GAMES"] != nil {
            store.refresh()
            let runner = BatchTestRunner()
            let seconds = Int(ProcessInfo.processInfo.environment["HVM_TEST_ALL_GAMES_SECONDS"] ?? "10") ?? 10
            let modeStr = (ProcessInfo.processInfo.environment["HVM_TEST_ALL_GAMES_MODE"] ?? "both").lowercased()
            let mode = BatchRendererMode(rawValue: modeStr) ?? .both
            let options = BatchTestOptions(secondsPerApp: seconds, rendererMode: mode, keepGoing: true)
            RunModel.console("[hvm-batch-start] starting headless batch test for \(store.apps.filter(\.info.runnable).count) apps")
            runner.startNewBatch(apps: store.apps, options: options)

            while runner.status == .running {
                try? await Task.sleep(for: .milliseconds(500))
            }

            let reportsDir = BatchTestRunner.reportsDir
            try? FileManager.default.createDirectory(at: reportsDir, withIntermediateDirectories: true)

            let jsonDict = runner.buildCompatReportJSON()
            if let jsonData = try? JSONSerialization.data(withJSONObject: jsonDict, options: [.prettyPrinted, .sortedKeys]) {
                try? jsonData.write(to: reportsDir.appending(path: "batch_report.json"), options: .atomic)
                try? jsonData.write(to: reportsDir.appending(path: "latest_batch_report.json"), options: .atomic)
            }

            let mdText = runner.buildMarkdownReport()
            try? mdText.write(to: reportsDir.appending(path: "batch_report.md"), atomically: true, encoding: .utf8)
            try? mdText.write(to: reportsDir.appending(path: "latest_batch_report.md"), atomically: true, encoding: .utf8)

            RunModel.console("[hvm-batch-exit] batch test finished with \(runner.results.count) results")
            return
        }

        // CI hook (see RunModel.automation): launch an installed app by bundle id.
        if let id = ProcessInfo.processInfo.environment["HVM_AUTORUN"], running == nil {
            store.refresh()
            if let app = store.apps.first(where: { $0.info.bundleIdentifier == id }) {
                running = app
            } else {
                RunModel.console("[hvm-exit] autorun: no installed app with bundle id \(id)")
            }
        }
    }

    /// Open the game a Home Screen icon asked for. Unknown or uninstalled ids get a
    /// clear message instead of an empty run screen.
    private func openPendingLink() {
        guard let url = router.pending else { return }
        // A game can't open over a sheet: close it, and come back here when it is gone.
        if showingWhatsNew { showingWhatsNew = false; return }
        if inAndroid { inAndroid = false; return }
        router.pending = nil
        switch GameLink.resolve(url, installed: store.apps.map { $0.info.bundleIdentifier }) {
        case .failure(let error):
            router.message = error.message
            #if COLD_START_URL_TEST && targetEnvironment(simulator)
            ColdStartURLTest.record("error", value: error.message)
            #endif
        case .success(let id):
            guard let app = store.apps.first(where: { $0.info.bundleIdentifier == id }) else {
                router.message = GameLinkError.unknownGame(id).message
                return
            }
            guard app.info.runnable else {
                router.message = "\(app.title) is installed but cannot run here: \(app.info.problem)"
                return
            }
            switch GameLink.startDecision(wanted: app.info.bundleIdentifier, running: running?.info.bundleIdentifier) {
            case .start:
                running = app
                #if COLD_START_URL_TEST && targetEnvironment(simulator)
                if ColdStartURLTest.queued(url) {
                    ColdStartURLTest.record("routed", value: app.info.bundleIdentifier)
                }
                #endif
            case .alreadyRunning:
                break
            case .busy:
                router.message = "Close \(running?.title ?? "the current game") first, then open \(app.title) again."
            }
        }
    }
}

/// When each game was last saved, looked up in the background.
@MainActor
@Observable
final class SaveDates {
    private(set) var last: [InstalledApp.ID: Date] = [:]
    /// Those that were looked at and have no save, and those in the play diary.
    private var unsaved: Set<InstalledApp.ID> = []
    private var played: Set<String> = []

    /// No save, and never played.
    func isNew(_ app: InstalledApp) -> Bool { unsaved.contains(app.id) && !played.contains(app.info.bundleIdentifier) }

    func look(at apps: [InstalledApp]) async {
        played = await Task.detached(priority: .utility) { Set(DiaryFile.usual.read().visits.map(\.game)) }.value
        for app in apps {
            let (date, hasSave) = await Task.detached(priority: .utility) { () -> (Date?, Bool) in
                // With mods on, the game has another save.
                let homes = [app.save.home] + (app.modStore.moddedSave.map { [$0.home] } ?? [])
                let all = homes.flatMap { SaveCatalog.scan(home: $0) }
                return (SaveCatalog.lastSaved(in: all), SaveCatalog.hasSave(in: all))
            }.value
            guard !Task.isCancelled else { return }
            if last[app.id] != date { last[app.id] = date }
            if unsaved.contains(app.id) == hasSave { if hasSave { unsaved.remove(app.id) } else { unsaved.insert(app.id) } }
        }
    }
}

/// One game in the library, as a Home-screen icon or a list row, with the same menu either way.
/// Everything rarer (reset, reinstall, checks) is on the game's page.
private struct LibraryAppRow: View {
    let app: InstalledApp
    /// Drawn as a Home-screen icon (the icon layout) instead of a list row.
    let tile: Bool
    let iconSize: CGFloat
    let isNew: Bool
    /// "Saved 2 minutes ago"
    let saved: String?
    let play: () -> Void
    let open: () -> Void
    let files: () -> Void
    let rearrange: () -> Void
    let organize: () -> Void
    let delete: () -> Void

    @State private var makingShortcut = false
    @State private var confirmingDelete = false

    var body: some View {
        Button(action: open) {
            if tile {
                LibraryTile(app: app, iconSize: iconSize, isNew: isNew)
            } else {
                AppRow(app: app, play: app.info.runnable ? play : nil, saved: saved)
            }
        }
        .buttonStyle(.plain)
        .swipeActions(edge: .leading) {
            Button("Files", systemImage: "folder", action: files).tint(.blue)
        }
        .swipeActions(edge: .trailing, allowsFullSwipe: false) {
            // Not a destructive role: that would take the row away before the question is answered.
            Button("Delete", systemImage: "trash") { confirmingDelete = true }.tint(.red)
        }
        .contextMenu {
            if app.info.runnable { Button("Play", systemImage: "play.fill", action: play) }
            Button("Files & Saves", systemImage: "folder", action: files)
            if tile { Button("Move to folder", systemImage: "folder.badge.plus", action: organize) }
            if tile { Button("Move icons", systemImage: "square.grid.2x2", action: rearrange) }
            Button("Settings", systemImage: "slider.horizontal.3", action: open)
            Button("Add to Home Screen", systemImage: "plus.app") { makingShortcut = true }
            Divider()
            Button("Delete…", systemImage: "trash", role: .destructive) { confirmingDelete = true }
        }
        .sheet(isPresented: $makingShortcut) { AddToHomeScreenSheet(app: app) }
        .modifier(DeleteGameQuestion(app: app, isPresented: $confirmingDelete, delete: delete))
    }
}

/// Asked before a game is deleted, wherever that starts.
struct DeleteGameQuestion: ViewModifier {
    let app: InstalledApp
    @Binding var isPresented: Bool
    let delete: () -> Void

    @MainActor private var whatGoes: String {
        guard isPresented else { return "" }
        let count = app.saves.all.count
        let what = count == 1 ? "The game, its save and its backups are removed." : "The game, all \(count) saves and their backups are removed."
        return what + BackupFolder.shared.notCopied(of: app)
    }

    func body(content: Content) -> some View {
        content.alert("Delete \(app.title)?", isPresented: $isPresented) {
            Button("Delete Game", role: .destructive, action: delete)
            Button("Cancel", role: .cancel) {}
        } message: { Text("\(whatGoes) This can't be undone.") }
    }
}

struct AppRow: View {
    let app: InstalledApp
    /// Runs the game straight from the row; nil for games that cannot run here.
    var play: (() -> Void)? = nil
    var saved: String? = nil

    /// What kind of game it is, and when it was saved last. The version is on the game's page; it shows here until there is a save.
    private var facts: String {
        let kind = app.info.isAndroid ? (app.info.engine.isEmpty ? "Android" : "Android · \(app.info.engine)") : nil
        if let saved { return [kind, saved].compactMap { $0 }.joined(separator: " · ") }
        return [app.info.version.isEmpty ? nil : app.info.version,
                kind ?? (app.info.minimumOSVersion.isEmpty ? nil : "iOS \(app.info.minimumOSVersion)+")].compactMap { $0 }.joined(separator: " · ")
    }

    /// One short status, in words a player reads at a glance.
    static func status(_ info: HVMAppInfo) -> (text: String, color: Color) {
        if info.runnable { return ("Ready", Gloss.ok) }
        if info.encrypted { return ("Encrypted", Gloss.warn) }
        if info.problem.localizedCaseInsensitiveContains("64") { return ("64-bit only", Gloss.warn) }
        return ("Can't run", Gloss.warn)
    }

    var body: some View {
        HStack(spacing: 12) {
            GlossIcon(path: app.info.iconPath, title: app.title, size: 48)
            VStack(alignment: .leading, spacing: 2) {
                Text(app.title).font(.old(16, .semibold)).foregroundStyle(Gloss.ink).lineLimit(1)
                Text(facts)
                    .font(.old(13)).foregroundStyle(Gloss.inkSoft).lineLimit(1)
                if app.info.isAndroid && !app.info.engine.isEmpty && !app.info.engineSupported {
                    Label("\(app.info.engine) isn't supported yet", systemImage: "exclamationmark.triangle")
                        .font(.old(12)).foregroundStyle(Gloss.warn).lineLimit(1)
                }
            }
            Spacer(minLength: 8)
            let s = Self.status(app.info)
            Text(s.text).font(.old(12, .semibold)).foregroundStyle(s.color)
            if let play {
                Button(action: play) {
                    Image(systemName: "play.fill")
                        .font(.system(size: 14, weight: .bold))
                        .frame(width: 44, height: 44)
                        .foregroundStyle(Gloss.link)
                }
                .buttonStyle(.borderless)
                .accessibilityLabel("Play \(app.title)")
            } else {
                Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(Gloss.chevron)
                    .accessibilityHidden(true)
            }
        }
        .padding(.vertical, 4)
        .contentShape(.rect)
        .opacity(app.info.runnable ? 1 : 0.85)
    }
}

/// Adaptive Gloss banner displayed at the top of the library while archives (especially large >200 MB
/// `.ipa` / `.apk` / `.obb` packages) are importing in the foreground or via `BGContinuedProcessingTask`.
struct ImportProgressBanner: View {
    let items: [ImportProgressItem]

    private static func formatBytes(_ bytes: Int64) -> String {
        ByteCountFormatter.string(fromByteCount: bytes, countStyle: .file)
    }

    var body: some View {
        GlossCard {
            VStack(alignment: .leading, spacing: 10) {
                ForEach(Array(items.enumerated()), id: \.element.id) { index, item in
                    if index > 0 { GlossRule() }
                    VStack(alignment: .leading, spacing: 6) {
                        HStack(spacing: 8) {
                            ProgressView()
                                .controlSize(.small)
                            Text(item.fileName)
                                .font(.old(14, .semibold))
                                .foregroundStyle(Gloss.ink)
                                .lineLimit(1)
                            Spacer(minLength: 4)
                            if item.backgroundContinued {
                                Text("Background")
                                    .font(.old(11, .semibold))
                                    .foregroundStyle(Gloss.link)
                                    .padding(.horizontal, 7)
                                    .padding(.vertical, 2)
                                    .background(Gloss.link.opacity(0.14), in: Capsule())
                            }
                            Text("\(Int((item.fractionCompleted * 100).rounded()))%")
                                .font(.system(size: 12, weight: .bold).monospacedDigit())
                                .foregroundStyle(Gloss.inkSoft)
                        }
                        ProgressView(value: item.fractionCompleted)
                            .tint(Gloss.link)
                        HStack {
                            Text(item.phase)
                                .font(.old(12))
                                .foregroundStyle(Gloss.inkSoft)
                                .lineLimit(1)
                            Spacer()
                            if item.totalBytes > 1 {
                                Text("\(Self.formatBytes(item.completedBytes)) / \(Self.formatBytes(item.totalBytes))")
                                    .font(.system(size: 11).monospacedDigit())
                                    .foregroundStyle(Gloss.inkSoft)
                            }
                        }
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 10)
                }
            }
        }
        .accessibilityIdentifier("library-import-progress-banner")
    }
}

/// The files of a game with mods, in the save it has now: that one can be started over while the page is open.
private struct ModdedFilesView: View {
    let app: InstalledApp

    var body: some View {
        let _ = LibraryStore.shared.savesChanged
        let save = app.modStore.moddedSave ?? app.save
        GameFilesView(app: app, save: save).id(save)
    }
}

private struct GameZoom: ViewModifier {
    let active: Bool
    let id: String
    let space: Namespace.ID
    @ViewBuilder func body(content: Content) -> some View {
        if active { content.navigationTransition(.zoom(sourceID: id, in: space)) }
        else { content }
    }
}
